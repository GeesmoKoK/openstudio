// TimeStretcher implementations: phase vocoder (transient preserving, identity phase locking, optional formant
// preservation), WSOLA (monophonic / rhythmic), granular (tiny grains, no search). Pitch is independent: the
// stretch stage runs at ratio R*P and a Hermite resampler reads it at rate P.
#include "base.h"
#include "sonora/timestretch.h"
#include <cstdint>
namespace sonora { namespace dsp {
namespace {
inline float princarg(float x) { return x - 2 * kPi * std::floor(x / (2 * kPi) + 0.5f); }

class StretchBase : public TimeStretcher {
 public:
  void prepare(double sr, int nch, int maxBlock) override {
    sr_ = sr; nch_ = std::max(1, std::min(nch, kMaxCh)); maxBlock_ = maxBlock; frameInit();
    int ci = 1; while (ci < frameLen() * 4 + maxBlock * 24 + 65536) ci <<= 1; capIn_ = ci;
    for (int c = 0; c < nch_; ++c) { in_[c].assign(capIn_, 0.f); mid_[c].assign(kMid, 0.f); }
    reset();
  }
  void setRatio(double r, double semis) override { R_ = std::min(20.0, std::max(0.05, r)); P_ = std::pow(2.0, semis / 12.0); }
  void setFormantPreserve(bool f) override { formant_ = f; }
  int inputRequired(int nOut) const override { return std::max(0, (int)std::floor(carry_ + nOut / R_ + 1e-9)); }
  int latencySamples() const override { return frameLen(); }
  void reset() override {
    inTotal_ = 0; ip_ = 0; midW_ = 0; rp_ = 0; carry_ = 0; first_ = true;
    for (int c = 0; c < nch_; ++c) { std::fill(in_[c].begin(), in_[c].end(), 0.f); std::fill(mid_[c].begin(), mid_[c].end(), 0.f); }
    frameReset();
  }
  // A frame keeps its middle in place, so input x comes out at (x - N/2) R + N/2P. The first N outputs of the resynthesis
  // still lack overlapping frames and are dropped; the input primed keeps every later frame complete.
  Lead lead() const override {
    const double n = frameLen();
    Lead l;
    l.skip = (int)std::ceil(n / P_) + 1;
    l.before = n / 2 + (l.skip - n / (2 * P_)) / R_;
    l.ahead = 2 * frameLen() + 16 + (int)std::ceil((1 + 4 / P_) / R_);
    return l;
  }
  void prime(const float* const* in, int n) override {
    for (int i = 0; i < n; ++i) { for (int c = 0; c < nch_; ++c) in_[c][(inTotal_) & (capIn_ - 1)] = in[c][i]; ++inTotal_; }
  }
  void process(const float* const* in, int inFrames, float* const* out, int nOut) override {
    DenormGuard dg;
    carry_ += nOut / R_ - inFrames; if (carry_ > 1e6) carry_ = 1e6; if (carry_ < -1e6) carry_ = -1e6;
    prime(in, inFrames);
    for (int o = 0; o < nOut; ++o) {
      while (midW_ < (long)std::floor(rp_) + 4 && frameAvailable()) makeFrame();
      if (midW_ >= (long)std::floor(rp_) + 4) {
        long k = (long)std::floor(rp_); float f = (float)(rp_ - k);
        for (int c = 0; c < nch_; ++c) {
          const std::vector<float>& m = mid_[c]; float y0 = m[(k - 1) & (kMid - 1)], y1 = m[k & (kMid - 1)], y2 = m[(k + 1) & (kMid - 1)], y3 = m[(k + 2) & (kMid - 1)];
          float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
          out[c][o] = ((c3 * f + c2) * f + c1) * f + y1;
        }
        rp_ += P_;
      } else for (int c = 0; c < nch_; ++c) out[c][o] = 0.f;
    }
  }
 protected:
  virtual int frameLen() const = 0; virtual void frameInit() = 0; virtual void frameReset() = 0;
  virtual bool frameAvailable() const = 0; virtual void makeFrame() = 0;
  inline float inAt(int c, long idx) const { return idx < 0 ? 0.f : in_[c][idx & (capIn_ - 1)]; }
  void emit(int c, const float* d, int n) { for (int i = 0; i < n; ++i) mid_[c][(midW_ + i) & (kMid - 1)] = d[i]; }
  void advanceMid(int n) { midW_ += n; }
  double sr_ = 48000, R_ = 1, P_ = 1, ip_ = 0, rp_ = 0, carry_ = 0; int nch_ = 1, maxBlock_ = 512, capIn_ = 0; long inTotal_ = 0, midW_ = 0; bool formant_ = false, first_ = true;
  static constexpr int kMid = 1 << 16;
  std::vector<float> in_[kMaxCh], mid_[kMaxCh];
  double stageRatio() const { return R_ * P_; }
};

// ------------------------------------------------------------------ phase vocoder
class PhaseVocoder : public StretchBase {
 public:
  int frameLen() const override { return N_; }
 protected:
  void frameInit() override {
    N_ = sr_ <= 52000 ? 4096 : (sr_ <= 110000 ? 8192 : 16384); Hs_ = N_ / 4; fft_.init(N_); win_.resize(N_); for (int i = 0; i < N_; ++i) win_[i] = hann(i, N_);
    for (int c = 0; c < nch_; ++c) { re_[c].assign(N_, 0); im_[c].assign(N_, 0); mag_[c].assign(N_ / 2 + 1, 0); ph_[c].assign(N_ / 2 + 1, 0); pph_[c].assign(N_ / 2 + 1, 0); sph_[c].assign(N_ / 2 + 1, 0); pmag_[c].assign(N_ / 2 + 1, 0); ola_[c].assign(N_, 0); }
    tre_.assign(N_, 0); tim_.assign(N_, 0); env_.assign(N_ / 2 + 1, 1.f);
  }
  void frameReset() override { for (int c = 0; c < nch_; ++c) { std::fill(pph_[c].begin(), pph_[c].end(), 0.f); std::fill(sph_[c].begin(), sph_[c].end(), 0.f); std::fill(pmag_[c].begin(), pmag_[c].end(), 0.f); std::fill(ola_[c].begin(), ola_[c].end(), 0.f); } prevStart_ = -1; }
  bool frameAvailable() const override { long s = (long)std::floor(ip_ + 0.5); return s + N_ <= inTotal_; }
  void makeFrame() override {
    const int K = N_ / 2 + 1; const long start = (long)std::floor(ip_ + 0.5);
    const double Ha = prevStart_ < 0 ? Hs_ / stageRatio() : (double)(start - prevStart_);
    bool transient = false; const bool firstF = prevStart_ < 0;
    for (int c = 0; c < nch_; ++c) {
      for (int i = 0; i < N_; ++i) { re_[c][i] = inAt(c, start + i) * win_[i]; im_[c][i] = 0; }
      fft_.forward(re_[c].data(), im_[c].data());
      float flux = 0, tot = 1e-9f, ptot = 1e-9f; const int kmin = std::max(1, (int)(1500.0 / sr_ * N_));
      for (int k = 0; k < K; ++k) { mag_[c][k] = std::sqrt(re_[c][k] * re_[c][k] + im_[c][k] * im_[c][k]); ph_[c][k] = std::atan2(im_[c][k], re_[c][k]); }
      for (int k = kmin; k < K; ++k) { flux += std::max(0.f, mag_[c][k] - pmag_[c][k]); tot += mag_[c][k]; ptot += pmag_[c][k]; }
      if (!firstF && flux / ptot > 0.9f && tot > 1.4f * ptot && ptot > 1e-3f) transient = true;
    }
    const float scale = 1.f / 1.5f;
    for (int c = 0; c < nch_; ++c) {
      float* mag = mag_[c].data(); float* ph = ph_[c].data(); float* sph = sph_[c].data(); float* pph = pph_[c].data();
      if (firstF || transient) { for (int k = 0; k < K; ++k) sph[k] = ph[k]; }
      else {
        // peaks
        int lastPeak = -1; static thread_local std::vector<int> pk; pk.clear();
        for (int k = 2; k < K - 2; ++k) if (mag[k] > mag[k - 1] && mag[k] > mag[k - 2] && mag[k] >= mag[k + 1] && mag[k] >= mag[k + 2]) pk.push_back(k);
        if (pk.empty()) pk.push_back(K / 2);
        auto trueFreqPhase = [&](int k) { float om = 2 * kPi * k / N_; float dev = princarg(ph[k] - pph[k] - om * (float)Ha); return (om + dev / (float)Ha) * (float)Hs_; };
        for (size_t pi2 = 0; pi2 < pk.size(); ++pi2) {
          int p = pk[pi2]; int lo = pi2 == 0 ? 0 : (pk[pi2 - 1] + p) / 2 + 1, hi = pi2 + 1 == pk.size() ? K - 1 : (p + pk[pi2 + 1]) / 2;
          float sp = princarg(sph[p] + trueFreqPhase(p)); (void)lastPeak;
          for (int k = lo; k <= hi; ++k) sph[k] = sp + (ph[k] - ph[p]);
          sph[p] = sp;
        }
      }
      // formant preservation (spectral envelope ratio, cepstral)
      if (formant_ && std::fabs(P_ - 1.0) > 1e-3) formantFix(mag, K);
      for (int k = 0; k < K; ++k) { pph[k] = ph[k]; }
      for (int k = 0; k < K; ++k) { tre_[k] = mag[k] * std::cos(sph[k]); tim_[k] = mag[k] * std::sin(sph[k]); }
      for (int k = 1; k < N_ / 2; ++k) { tre_[N_ - k] = tre_[k]; tim_[N_ - k] = -tim_[k]; }
      tim_[0] = 0; tim_[N_ / 2] = 0;
      fft_.inverse(tre_.data(), tim_.data());
      float* o = ola_[c].data(); for (int i = 0; i < N_; ++i) o[i] += tre_[i] * win_[i] * scale;
      emit(c, o, Hs_); std::memmove(o, o + Hs_, (N_ - Hs_) * sizeof(float)); std::memset(o + N_ - Hs_, 0, Hs_ * sizeof(float));
      for (int k = 0; k < K; ++k) pmag_[c][k] = mag_[c][k];   // (note: formant-modified mag only affects synthesis since pmag copied post-fix; harmless)
    }
    advanceMid(Hs_); prevStart_ = start; ip_ += Hs_ / stageRatio();
    // ip_ advanced by Ha_nominal; keep rounding error bounded
  }
 private:
  void formantFix(float* mag, int K) {
    // log-magnitude cepstral envelope, lifter ~ N/80 quefrencies; mag[k] *= E(k*P)/E(k)
    const int lifter = std::max(8, N_ / 80);
    for (int k = 0; k < K; ++k) { tre_[k] = std::log(mag[k] + 1e-7f); tim_[k] = 0; }
    for (int k = 1; k < N_ / 2; ++k) { tre_[N_ - k] = tre_[k]; tim_[N_ - k] = 0; } tim_[N_ / 2] = 0;
    fft_.inverse(tre_.data(), tim_.data());
    for (int q = lifter; q < N_ - lifter; ++q) { tre_[q] = 0; tim_[q] = 0; } for (int q = 0; q < N_; ++q) { tim_[q] = 0; }
    tre_[0] *= 1.f; fft_.forward(tre_.data(), tim_.data());
    for (int k = 0; k < K; ++k) env_[k] = tre_[k];   // smooth log envelope
    for (int k = 0; k < K; ++k) { float kp = k * (float)P_; int i0 = (int)kp; float f = kp - i0; float e2 = i0 + 1 < K ? env_[i0] * (1 - f) + env_[i0 + 1] * f : (i0 < K ? env_[i0] : env_[K - 1]); mag[k] *= std::exp(clampf(e2 - env_[k], -3.f, 3.f)); }
  }
  int N_ = 4096, Hs_ = 1024; FFT fft_; std::vector<float> win_, re_[kMaxCh], im_[kMaxCh], mag_[kMaxCh], ph_[kMaxCh], pph_[kMaxCh], sph_[kMaxCh], pmag_[kMaxCh], ola_[kMaxCh], tre_, tim_, env_; long prevStart_ = -1;
};

// ------------------------------------------------------------------ WSOLA / granular
class Wsola : public StretchBase {
 public:
  explicit Wsola(bool granular = false) : gran_(granular) {}
  int frameLen() const override { return W_; }
 protected:
  void frameInit() override {
    Hs_ = (int)((gran_ ? 0.008 : 0.016) * sr_); W_ = 2 * Hs_; tol_ = Hs_ / 2; win_.resize(W_); for (int i = 0; i < W_; ++i) win_[i] = hann(i, W_);
    for (int c = 0; c < nch_; ++c) ola_[c].assign(W_, 0.f);
    ref_.assign(W_, 0.f); cand_.assign(W_ + 8, 0.f);
  }
  void frameReset() override { for (int c = 0; c < nch_; ++c) std::fill(ola_[c].begin(), ola_[c].end(), 0.f); lastS_ = -1; }
  bool frameAvailable() const override { long c0 = (long)std::floor(ip_ + 0.5); long need = std::max(c0 + tol_, lastS_ >= 0 ? lastS_ + Hs_ : 0) + W_; return need <= inTotal_ && c0 - tol_ >= 0 - Hs_; }
  float mono(long i) const { float s = 0; for (int c = 0; c < nch_; ++c) s += inAt(c, i); return s / nch_; }
  void makeFrame() override {
    long c0 = (long)std::floor(ip_ + 0.5), s = c0;
    if (lastS_ >= 0 && tol_ > 0) {
      // reference = natural continuation of the previous segment; coarse search on /4 decimated, refine +-4
      const int D = 4; const long rbase = lastS_ + Hs_; float best = -1e30f; long bestS = c0;
      auto corr = [&](long cs, int step) { double a = 0, nb = 1e-9; for (int i = 0; i < W_; i += step) { float r = mono(rbase + i), x = mono(cs + i); a += (double)r * x; nb += (double)x * x; } return (float)(a / std::sqrt(nb)); };
      for (long d = -tol_; d <= tol_; d += D) { long cs = c0 + d; if (cs < 0) continue; float v = corr(cs, D * 2); if (v > best) { best = v; bestS = cs; } }
      best = -1e30f; long c1 = bestS; for (long d = -D; d <= D; ++d) { long cs = c1 + d; if (cs < 0 || cs + W_ > inTotal_) continue; float v = corr(cs, 2); if (v > best) { best = v; s = cs; } }
    }
    for (int c = 0; c < nch_; ++c) {
      float* o = ola_[c].data(); for (int i = 0; i < W_; ++i) o[i] += inAt(c, s + i) * win_[i];
      emit(c, o, Hs_); std::memmove(o, o + Hs_, (W_ - Hs_) * sizeof(float)); std::memset(o + W_ - Hs_, 0, Hs_ * sizeof(float));
    }
    advanceMid(Hs_); lastS_ = s; ip_ += Hs_ / stageRatio();
  }
 private:
  bool gran_; int Hs_ = 768, W_ = 1536, tol_ = 384; long lastS_ = -1; std::vector<float> win_, ola_[kMaxCh], ref_, cand_;
};
class Granular : public Wsola { public: Granular() : Wsola(true) {} };
}  // namespace

SONORA_REGISTER_STRETCHER("sonora.phasevocoder", PhaseVocoder, "Phase Vocoder (polyphonic, transient-preserving)", true);
SONORA_REGISTER_STRETCHER("sonora.wsola", Wsola, "WSOLA (monophonic / vocals)", true);
SONORA_REGISTER_STRETCHER("sonora.granular", Granular, "Granular (percussive / rhythmic)", true);

// Public factory used by pitch plugins
std::unique_ptr<TimeStretcher> makePhaseVocoder() { return std::unique_ptr<TimeStretcher>(new PhaseVocoder()); }
std::unique_ptr<TimeStretcher> makeWsola() { return std::unique_ptr<TimeStretcher>(new Wsola()); }
}}
