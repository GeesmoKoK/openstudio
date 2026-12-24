// Analysis feeds: spectrum, scope, goniometer, phase meter, LUFS meter, tuner (audio passes through unchanged)
#include "dyn.h"
#include "spec.h"
#include "sonora/dsp_api.h"
namespace sonora { namespace dsp {

class SpectrumAnalyzer : public Base, public FeedSource {
 public:
  SpectrumAnalyzer() { add("FFT Size", "", 0, 3, 2, true, 4); /*1024..8192*/ add("Smoothing", "%", 0, 95, 60); add("Peak Hold", "", 0, 1, 1, true, 2); add("Channel", "", 0, 3, 0, true, 4); /*0 mid 1 L 2 R 3 side*/ spec_.init(4096); }
  void reset() override { for (auto& x : hold_) x = -120.f; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    int sz = 1024 << pi(0); if (sz != spec_.n) { spec_.init(sz); } spec_.smoothK = p(1) * 0.01f; const int N = a.nframes, ch = pi(3);
    for (int i = 0; i < N; ++i) { float l = a.ch[0][i], r = a.nch > 1 ? a.ch[1][i] : l; float x = ch == 1 ? l : ch == 2 ? r : ch == 3 ? 0.5f * (l - r) : 0.5f * (l + r);
      if (spec_.push(x)) { int K = std::min(spec_.n / 2, 4096); for (int k = 0; k < K; ++k) { fe_.put1(k, spec_.db[k]); hold_[k] = std::max(hold_[k] - 0.3f, spec_.db[k]); fh_.put1(k, hold_[k]); } nb_ = K; } }
  }
  int feedCount() const override { return 2; } const char* feedName(int i) const override { return i ? "peak_hold_db" : "spectrum_db"; }
  int readFeed(int i, float* o, int c) const override { return (i ? fh_ : fe_).get(o, std::min(c, std::max(nb_, 1))); }
 private: SpecAnalyzer spec_; Feed<4096> fe_, fh_; float hold_[4096] = {}; int nb_ = 0;
};
SONORA_REGISTER("sonora.spectrum", SpectrumAnalyzer, "Analysis", "Spectrum Analyzer", false);

class Oscilloscope : public Base, public FeedSource {
 public:
  Oscilloscope() { add("Time", "ms", 1, 200, 20); add("Trigger", "", 0, 1, 1, true, 2); add("Trigger Level", "", -1, 1, 0); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    const int N = a.nframes, C = std::min(chans(a), 2); const int win = std::max(8, (int)(p(0) * 0.001 * sr_)); const float step = (float)win / kPts;
    for (int i = 0; i < N; ++i) { for (int c = 0; c < C; ++c) ring_[c][w_ & (kRing - 1)] = a.ch[c][i]; ++w_;
      if (++cnt_ >= win / 2) { cnt_ = 0; long end = w_; long st = end - win; if (pb(1)) { for (long k = end - win / 2; k > end - kRing + win && k > 1; --k) { if (ring_[0][(k - 1) & (kRing - 1)] < p(2) && ring_[0][k & (kRing - 1)] >= p(2)) { st = k - win / 4; break; } } }
        for (int c = 0; c < C; ++c) for (int j = 0; j < kPts; ++j) { long idx = st + (long)(j * step); if (idx < 0) idx = 0; f_[c].put1(j, ring_[c][idx & (kRing - 1)]); } } }
  }
  int feedCount() const override { return 2; } const char* feedName(int i) const override { return i ? "right_256" : "left_256"; }
  int readFeed(int i, float* o, int c) const override { return f_[std::min(i, 1)].get(o, c); }
 private: static constexpr int kPts = 256, kRing = 1 << 16; float ring_[2][kRing] = {}; long w_ = 0; int cnt_ = 0; Feed<kPts> f_[2];
};
SONORA_REGISTER("sonora.scope", Oscilloscope, "Analysis", "Oscilloscope", false);

class Goniometer : public Base, public FeedSource {
 public:
  Goniometer() { add("Decay", "ms", 10, 500, 100); add("Gain", "dB", -24, 24, 0); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    const int N = a.nframes; if (a.nch < 2) return; const float g = dB2lin(p(1)); double sLR = 0, sLL = 0, sRR = 0; int stride = std::max(1, N / 128);
    for (int i = 0; i < N; ++i) { float l = a.ch[0][i], r = a.ch[1][i]; sLR += l * r; sLL += l * l; sRR += r * r; if (i % stride == 0 && pos_ < 256) { xy_[pos_++] = (l - r) * 0.7071f * g; xy_[pos_++] = (l + r) * 0.7071f * g; } }
    if (pos_ >= 256) { fe_.put(xy_, 256); pos_ = 0; } corr_ = (float)(sLR / std::sqrt(std::max(1e-12, sLL * sRR))); fc_.put1(0, corr_);
  }
  int feedCount() const override { return 2; } const char* feedName(int i) const override { return i ? "correlation" : "xy_pairs_128 (x=S,y=M)"; }
  int readFeed(int i, float* o, int c) const override { return i ? fc_.get(o, c) : fe_.get(o, c); }
 private: float xy_[256] = {}; int pos_ = 0; float corr_ = 0; Feed<256> fe_; Feed<1> fc_;
};
SONORA_REGISTER("sonora.gonio", Goniometer, "Analysis", "Goniometer", false);

class PhaseMeter : public Base, public FeedSource {
 public:
  PhaseMeter() { add("Window", "ms", 50, 3000, 400); }
  void reset() override { lr_ = ll_ = rr_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    if (a.nch < 2) return; const double k = 1.0 - std::exp(-1.0 / (p(0) * 0.001 * sr_));
    for (int i = 0; i < a.nframes; ++i) { double l = a.ch[0][i], r = a.ch[1][i]; lr_ += k * (l * r - lr_); ll_ += k * (l * l - ll_); rr_ += k * (r * r - rr_); }
    float v[2] = {(float)(lr_ / std::sqrt(std::max(1e-12, ll_ * rr_))), (float)(0.5 * (std::sqrt(rr_) - std::sqrt(ll_)) / std::max(1e-9, 0.5 * (std::sqrt(rr_) + std::sqrt(ll_))))}; f_.put(v, 2);
  }
  int feedCount() const override { return 1; } const char* feedName(int) const override { return "correlation,balance(-1..1)"; } int readFeed(int, float* o, int c) const override { return f_.get(o, std::min(c, 2)); }
 private: double lr_ = 0, ll_ = 0, rr_ = 0; Feed<2> f_;
};
SONORA_REGISTER("sonora.phasemeter", PhaseMeter, "Analysis", "Phase / Correlation Meter", false);

// ITU-R BS.1770-4 / EBU R128 loudness. Feed: momentary, short-term, integrated LUFS, LRA (LU), true peak dBTP, sample peak dBFS
class LufsMeter : public Base, public FeedSource {
 public:
  LufsMeter() { add("Reset", "", 0, 1, 0, true, 2); add("Target", "LUFS", -36, 0, -14); }
  void onPrepare() override { blk_ = (int)(0.1 * sr_); reset(); }
  void reset() override { for (int c = 0; c < 2; ++c) { kweight(s1_[c], s2_[c]); } std::memset(hist_, 0, sizeof hist_); std::memset(histP_, 0, sizeof histP_); std::memset(histS_, 0, sizeof histS_); std::memset(ring_, 0, sizeof ring_); acc_ = 0; n_ = 0; rp_ = 0; filled_ = 0; tp_ = 0; sp_ = 0; for (auto& t : tpk_) t = TruePeak(); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    if (pb(0)) { reset(); setParam(0, 0); } const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    for (int i = 0; i < N; ++i) { double e = 0; for (int c = 0; c < C; ++c) { float x = a.ch[c][i]; sp_ = std::max(sp_, std::fabs(x)); tp_ = std::max(tp_, tpk_[c].push(x)); float y = s2_[c].process(s1_[c].process(x)); e += (double)y * y; }
      acc_ += e; if (++n_ >= blk_) { double ms = acc_ / n_; acc_ = 0; n_ = 0; ring_[rp_ % 30] = ms; ++rp_; if (filled_ < 30) ++filled_; blockDone(); } }
    if (a.nframes > 0) { float v[6] = {mom_, st_, integ(), lra(), lin2dB(tp_), lin2dB(sp_)}; f_.put(v, 6); }
  }
  int feedCount() const override { return 1; } const char* feedName(int) const override { return "momentary,shortterm,integrated,lra,truepeak_dbtp,samplepeak_dbfs"; } int readFeed(int, float* o, int c) const override { return f_.get(o, std::min(c, 6)); }
 private:
  void kweight(Biquad& sh, Biquad& hp) const {   // BS.1770-4 K-weighting (libebur128 form, any sample rate)
    double f0 = 1681.974450955533, Q = 0.7071752369554196, Vh = std::pow(10.0, 3.999843853973347 / 20), Vb = std::pow(Vh, 0.4996667741545416), K = std::tan(kPiD * f0 / sr_), a0 = 1 + K / Q + K * K;
    sh.c.b0 = (Vh + Vb * K / Q + K * K) / a0; sh.c.b1 = 2 * (K * K - Vh) / a0; sh.c.b2 = (Vh - Vb * K / Q + K * K) / a0; sh.c.a1 = 2 * (K * K - 1) / a0; sh.c.a2 = (1 - K / Q + K * K) / a0; sh.reset();
    f0 = 38.13547087613982; Q = 0.5003270373253953; K = std::tan(kPiD * f0 / sr_); a0 = 1 + K / Q + K * K; hp.c.b0 = 1; hp.c.b1 = -2; hp.c.b2 = 1; hp.c.a1 = 2 * (K * K - 1) / a0; hp.c.a2 = (1 - K / Q + K * K) / a0; hp.reset(); }
  static float toL(double ms) { return ms > 1e-12 ? (float)(-0.691 + 10.0 * std::log10(ms)) : -120.f; }
  static int bin(float l) { return std::max(0, std::min(kBins - 1, (int)std::floor((l + 70.f) * 10.f))); }
  void blockDone() {
    if (filled_ >= 4) { double s = 0; for (int i = 0; i < 4; ++i) s += ring_[(rp_ - 1 - i) % 30]; mom_ = toL(s / 4); if (mom_ > -70.f) { hist_[bin(mom_)] += 1; histP_[bin(mom_)] += s / 4; } }
    if (filled_ >= 30) { double s = 0; for (int i = 0; i < 30; ++i) s += ring_[i]; st_ = toL(s / 30); if (st_ > -70.f && (rp_ % 10) == 0) histS_[bin(st_)] += 1; }
  }
  float integ() const { double sum = 0, cnt = 0; for (int i = 0; i < kBins; ++i) { sum += histP_[i]; cnt += hist_[i]; } if (cnt < 1) return -120.f; float rel = toL(sum / cnt) - 10.f; sum = cnt = 0; for (int i = bin(rel); i < kBins; ++i) { sum += histP_[i]; cnt += hist_[i]; } return cnt > 0 ? toL(sum / cnt) : -120.f; }
  float lra() const { double tot = 0, sum = 0; for (int i = 0; i < kBins; ++i) { tot += histS_[i]; sum += histS_[i] * std::pow(10.0, ((i / 10.0f) - 70.0 + 0.05 + 0.691) / 10.0); } if (tot < 2) return 0.f; float rel = toL(sum / tot) - 20.f; double c = 0; for (int i = bin(rel); i < kBins; ++i) c += histS_[i]; if (c < 2) return 0.f; double acc = 0; float lo = 0, hi = 0; bool gl = false; for (int i = bin(rel); i < kBins; ++i) { acc += histS_[i]; if (!gl && acc >= 0.1 * c) { lo = i / 10.f - 70.f; gl = true; } if (acc >= 0.95 * c) { hi = i / 10.f - 70.f; break; } } return hi - lo; }
  static constexpr int kBins = 800; Biquad s1_[2], s2_[2]; TruePeak tpk_[2]; double hist_[kBins], histP_[kBins] = {}, histS_[kBins], ring_[30]; double acc_ = 0; int n_ = 0, blk_ = 4800; long rp_ = 0; int filled_ = 0; float mom_ = -120.f, st_ = -120.f, tp_ = 0, sp_ = 0; Feed<6> f_;
};
SONORA_REGISTER("sonora.lufs", LufsMeter, "Analysis", "Loudness Meter (LUFS)", false);

class Tuner : public Base, public FeedSource {
 public:
  Tuner() { add("Reference A4", "Hz", 400, 480, 440); add("Min Freq", "Hz", 20, 200, 40); add("Max Freq", "Hz", 400, 4000, 1500); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    const int N = a.nframes; for (int i = 0; i < N; ++i) { buf_[w_] = (a.nch > 1 ? 0.5f * (a.ch[0][i] + a.ch[1][i]) : a.ch[0][i]); w_ = (w_ + 1) % kBuf; if (++cnt_ >= 2048) { cnt_ = 0; analyse(); } }
  }
  int feedCount() const override { return 1; } const char* feedName(int) const override { return "freq_hz,midi_note,cents,confidence"; } int readFeed(int, float* o, int c) const override { return f_.get(o, std::min(c, 4)); }
 private:
  static constexpr int kBuf = 8192;
  void analyse() { static thread_local std::vector<float> tmp; int win = std::min(kBuf, std::max(2048, (int)(sr_ / p(1) * 2.2))); tmp.resize(win); for (int i = 0; i < win; ++i) tmp[i] = buf_[(w_ + kBuf - win + i) % kBuf]; double e = 0; for (float v : tmp) e += v * v; float conf = 0, f = 0; if (e / win > 1e-7) f = detectPitchYin(tmp.data(), win, sr_, &conf, p(1), p(2));
    float v[4] = {0, 0, 0, conf}; if (f > 0) { float m = 69.f + 12.f * std::log2(f / p(0)); float r = std::round(m); v[0] = f; v[1] = r; v[2] = (m - r) * 100.f; } f_.put(v, 4); }
  float buf_[kBuf] = {}; int w_ = 0, cnt_ = 0; Feed<4> f_;
};
SONORA_REGISTER("sonora.tuner", Tuner, "Analysis", "Tuner", false);
}}
