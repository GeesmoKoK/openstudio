// Delay, Reverb (FDN), Convolver, ConvReverb
#include "dyn.h"
#include "sonora/dsp_api.h"
#include <chrono>
#include <mutex>
#include <thread>
namespace sonora { namespace dsp {

// ------------------------------------------------------------------ sonora.delay
class Delay : public Base {
 public:
  enum { MODE, TL, TR, SL, SR, FB, LC, HC, MIX, MOD, SAT, CROSS };
  Delay() {
    add("Mode", "", 0, 2, 0, true, 3);  // 0 stereo 1 ping-pong 2 tape
    add("Time L", "ms", 1, 2000, 375); add("Time R", "ms", 1, 2000, 500); add("Sync L", "", 0, 14, 0, true, 15); add("Sync R", "", 0, 14, 0, true, 15);
    add("Feedback", "%", 0, 100, 40); add("Low Cut", "Hz", 20, 2000, 80); add("High Cut", "Hz", 500, 20000, 8000); add("Mix", "%", 0, 100, 30);
    add("Modulation", "%", 0, 100, 0); add("Saturation", "%", 0, 100, 0); add("Cross Feedback", "%", 0, 100, 0);
  }
  void onPrepare() override { for (auto& d : dl_) d.init((int)(2.05 * sr_)); for (auto& s : tm_) s.setTime(0.08f, sr_); reset(); }
  void reset() override { for (auto& d : dl_) d.clear(); for (auto& f : hp_) f.reset(); for (auto& f : lp_) f.reset(); fb_[0] = fb_[1] = 0; ph_ = 0; for (auto& s : tm_) s.init = false; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    const int mode = pi(MODE); const double bpm = t.bpm;
    float tms[2]; tms[0] = pi(SL) ? syncBeats(pi(SL)) * 60000.f / (float)(bpm > 1 ? bpm : 120) : p(TL); tms[1] = pi(SR) ? syncBeats(pi(SR)) * 60000.f / (float)(bpm > 1 ? bpm : 120) : p(TR);
    if (mode == 1) tms[1] = tms[0];
    for (int c = 0; c < 2; ++c) { tm_[c].set(clampf(tms[c], 1.f, 2000.f) * 0.001f * (float)sr_); hp_[c].set(FT::Highpass, sr_, p(LC), 0.707); lp_[c].set(FT::Lowpass, sr_, p(HC), 0.707); }
    const float fb = p(FB) * 0.01f * (mode == 2 ? 1.05f : 1.f), mix = p(MIX) * 0.01f, md = p(MOD) * 0.01f, sat = p(SAT) * 0.01f, xf = p(CROSS) * 0.01f;
    for (int i = 0; i < N; ++i) {
      ph_ += 0.7f / (float)sr_; if (ph_ >= 1) ph_ -= 1; float wob = std::sin(2 * kPi * ph_) * md * 0.002f * (float)sr_ + std::sin(2 * kPi * ph_ * 9.3f) * md * 0.0002f * (float)sr_;
      float in[2], wet[2];
      for (int c = 0; c < 2; ++c) in[c] = a.ch[std::min(c, C - 1)][i];
      for (int c = 0; c < 2; ++c) wet[c] = dl_[c].read(std::max(1.f, tm_[c].next() - 1.f + (mode == 2 ? wob : 0.f)));
      for (int c = 0; c < 2; ++c) {
        float src = in[c], fbk;
        if (mode == 1) { fbk = wet[1 - c]; src = c == 0 ? 0.5f * (in[0] + in[1]) : 0.f; }   // ping-pong: input to L only, bounce
        else fbk = wet[c] * (1 - xf) + wet[1 - c] * xf;
        if (p(LC) > 20.5f) fbk = hp_[c].process(fbk); if (p(HC) < 19999.f) fbk = lp_[c].process(fbk);
        if (mode == 2 || sat > 0) { float k = 1.f + sat * 4.f + (mode == 2 ? 0.8f : 0.f); fbk = fastTanh(fbk * k) / k; }
        dl_[c].push(undenorm(src + fbk * fb));
      }
      for (int c = 0; c < C; ++c) a.ch[c][i] = in[c] * (1 - mix * 0.f) + wet[c] * mix;
    }
  }
 private: DelayLine dl_[2]; Smooth tm_[2]; Biquad hp_[2], lp_[2]; float fb_[2] = {0, 0}, ph_ = 0;
};
SONORA_REGISTER("sonora.delay", Delay, "Delay", "Delay (Stereo/Ping-Pong/Tape)", false);

// ------------------------------------------------------------------ sonora.reverb  (8-line FDN, Hadamard)
class Reverb : public Base {
 public:
  enum { SIZE, DECAY, PRE, DAMP, DIFF, MOD, ER, WIDTH, MIX, LC, HC, FREEZE, BASSX };
  Reverb() {
    add("Size", "", 0.3f, 2.5f, 1); add("Decay", "s", 0.1f, 30, 2.5f); add("Predelay", "ms", 0, 250, 15); add("Damping", "Hz", 500, 20000, 7000); add("Diffusion", "%", 0, 100, 70);
    add("Modulation", "%", 0, 100, 30); add("Early Refl", "dB", -60, 6, -8); add("Width", "%", 0, 100, 100); add("Mix", "%", 0, 100, 30); add("Low Cut", "Hz", 20, 1000, 80); add("High Cut", "Hz", 1000, 20000, 12000);
    add("Freeze", "", 0, 1, 0, true, 2); add("Bass Decay x", "", 0.3f, 2, 1);
  }
  void onPrepare() override {
    for (int i = 0; i < 8; ++i) line_[i].init((int)(0.35 * sr_)); pre_[0].init((int)(0.26 * sr_)); pre_[1].init((int)(0.26 * sr_));
    for (int i = 0; i < 8; ++i) ap_[i].init((int)(0.03 * sr_)); reset();
  }
  void reset() override { for (auto& l : line_) l.clear(); for (auto& l : pre_) l.clear(); for (auto& l : ap_) l.clear(); std::memset(dmp_, 0, sizeof dmp_); std::memset(lo_, 0, sizeof lo_); for (auto& f : hc_) f.reset(); for (auto& f : lc_) f.reset(); ph_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    static const float baseMs[8] = {29.7f, 37.1f, 41.1f, 43.7f, 53.9f, 61.3f, 67.9f, 79.3f}; static const float apMs[4] = {5.3f, 7.7f, 11.3f, 16.1f};
    const float size = p(SIZE); float len[8], g[8], lg[8]; const bool frz = pb(FREEZE);
    for (int i = 0; i < 8; ++i) { len[i] = baseMs[i] * size * 0.001f * (float)sr_; float rt = frz ? 1e6f : p(DECAY); g[i] = std::pow(10.f, -3.f * len[i] / ((float)sr_ * rt)); lg[i] = std::pow(10.f, -3.f * len[i] / ((float)sr_ * rt * p(BASSX))); }
    const float dc = std::exp(-2 * kPi * p(DAMP) / (float)sr_), lc = std::exp(-2 * kPi * 150.f / (float)sr_);
    const float mix = p(MIX) * 0.01f, wd = p(WIDTH) * 0.01f, md = p(MOD) * 0.01f * 0.0012f * (float)sr_, er = dB2lin(p(ER)), diff = 0.2f + 0.5f * p(DIFF) * 0.01f, pd = p(PRE) * 0.001f * (float)sr_;
    for (int c = 0; c < 2; ++c) { hc_[c].set(FT::Lowpass, sr_, p(HC), 0.707); lc_[c].set(FT::Highpass, sr_, p(LC), 0.707); }
    for (int n = 0; n < N; ++n) {
      float inL = a.ch[0][n], inR = C > 1 ? a.ch[1][n] : inL, dry[2] = {inL, inR};
      pre_[0].push(inL); pre_[1].push(inR);
      float xl = pre_[0].read(std::max(1.f, pd)), xr = pre_[1].read(std::max(1.f, pd));
      // early reflections (stereo taps)
      float e = 0, e2 = 0; static const float et[6] = {0.0113f, 0.0173f, 0.0237f, 0.0307f, 0.0391f, 0.0457f}; static const float eg[6] = {0.8f, -0.7f, 0.6f, -0.5f, 0.45f, -0.4f};
      for (int k = 0; k < 6; ++k) { float d = std::max(1.f, pd + et[k] * size * (float)sr_); e += eg[k] * pre_[0].read(d); e2 += eg[k] * pre_[1].read(d * 1.07f); }
      // input diffusion
      float d1 = 0.5f * (xl + xr), d2 = 0.5f * (xl - xr);
      float s1 = d1, s2 = d2;
      for (int k = 0; k < 2; ++k) { float v = ap_[k].read(std::max(1.f, apMs[k] * 0.001f * (float)sr_)); float y = -diff * s1 + v; ap_[k].push(s1 + diff * y); s1 = y; }
      for (int k = 2; k < 4; ++k) { float v = ap_[k].read(std::max(1.f, apMs[k] * 0.001f * (float)sr_)); float y = -diff * s2 + v; ap_[k].push(s2 + diff * y); s2 = y; }
      if (frz) { s1 = s2 = 0; }
      ph_ += 0.3f / (float)sr_; if (ph_ >= 1) ph_ -= 1;
      float v[8];
      for (int i = 0; i < 8; ++i) { float m = std::sin(2 * kPi * (ph_ * (1.f + 0.13f * i) + i * 0.125f)) * md; v[i] = line_[i].read(std::max(2.f, len[i] + m)); }
      // damping + decay
      for (int i = 0; i < 8; ++i) { dmp_[i] = v[i] * (1 - dc) + dmp_[i] * dc; float hi = dmp_[i]; lo_[i] = hi * (1 - lc) + lo_[i] * lc; float y = lo_[i] + (hi - lo_[i]) * (lg[i] / g[i] > 1.f ? 1.f : 1.f); v[i] = (lg[i] != g[i]) ? (hi - lo_[i]) * g[i] + lo_[i] * lg[i] : hi * g[i]; }
      // Hadamard 8x8 (fast Walsh) normalised
      for (int h = 1; h < 8; h <<= 1) for (int i = 0; i < 8; i += h << 1) for (int j = i; j < i + h; ++j) { float a0 = v[j], b0 = v[j + h]; v[j] = a0 + b0; v[j + h] = a0 - b0; }
      const float nrm = 0.35355339f;
      for (int i = 0; i < 8; ++i) { float inj = (i & 1) ? s2 : s1; inj *= (i < 4 ? 1.f : -1.f); line_[i].push(undenorm(v[i] * nrm + inj * 0.5f)); }
      float oL = 0, oR = 0; for (int i = 0; i < 8; i += 2) { oL += (i & 2 ? -1.f : 1.f) * v[i]; oR += (i & 2 ? -1.f : 1.f) * v[i + 1]; }
      oL = oL * 0.35f + e * er * 0.3f; oR = oR * 0.35f + e2 * er * 0.3f;
      float mm = 0.5f * (oL + oR), ss = 0.5f * (oL - oR) * wd; oL = mm + ss; oR = mm - ss;
      oL = hc_[0].process(lc_[0].process(oL)); oR = hc_[1].process(lc_[1].process(oR));
      a.ch[0][n] = dry[0] * (1 - mix) + oL * mix; if (C > 1) a.ch[1][n] = dry[1] * (1 - mix) + oR * mix;
    }
  }
 private:
  DelayLine line_[8], pre_[2], ap_[8]; float dmp_[8] = {}, lo_[8] = {}; Biquad hc_[2], lc_[2]; float ph_ = 0;
};
SONORA_REGISTER("sonora.reverb", Reverb, "Reverb", "Reverb (Algorithmic FDN)", false);

// ------------------------------------------------------------------ Convolution engine shared by convolver / convreverb
namespace {
struct IRSet { PartConvolver cv[2]; int nch = 1; };
std::vector<float> resampleHermite(const float* in, int n, double ratio /*out/in*/) {
  int m = std::max(1, (int)std::floor(n * ratio)); std::vector<float> o(m);
  for (int i = 0; i < m; ++i) {
    double pos = i / ratio; int k = (int)pos; float f = (float)(pos - k);
    auto at = [&](int j) { return (j < 0 || j >= n) ? 0.f : in[j]; };
    float y0 = at(k - 1), y1 = at(k), y2 = at(k + 1), y3 = at(k + 2);
    float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    o[i] = ((c3 * f + c2) * f + c1) * f + y1;
  }
  return o;
}
}
class ConvBase : public Base, public IRLoadable {
 public:
  static constexpr int kBlock = 256;
  ~ConvBase() override { stopWorker(); delete cur_.load(); delete retired_; }
  void setIR(const float* x, int frames, int channels, double irSr) override {
    if (frames <= 0 || channels <= 0) return;
    { std::lock_guard<std::mutex> g(mu_); raw_.assign(x, x + (size_t)frames * channels); rawCh_ = channels; rawSr_ = irSr; haveRaw_ = true; }
    dirty_ = true;
  }
  bool loadIRFile(const std::string& path) override { WavData w; if (!loadWavFile(path, w)) return false; setIR(w.data.data(), w.frames, w.channels, w.sampleRate); return true; }
  void onPrepare() override { stopWorker(); lastHash_ = hashParams(); hasPeek_ = true; startWorker(); dirty_ = true; for (auto& d : dry_) d.init(kBlock + 8); for (auto& d : pd_) d.init((int)(0.5 * sr_)); }
  int latencySamples() const override { return kBlock; }
  void reset() override { IRSet* s = cur_.load(); if (s) for (auto& c : s->cv) c.reset(); for (auto& d : dry_) d.clear(); for (auto& d : pd_) d.clear(); }
 protected:
  virtual void shape(std::vector<float> irL[2], int& nch) = 0;  // produce final IR from raw_/params (worker thread)
  virtual int hashParams() const = 0;
  void startWorker() { run_ = true; th_ = std::thread([this] { while (run_) { std::this_thread::sleep_for(std::chrono::milliseconds(15)); if (dirty_.exchange(false)) rebuild(); } }); }
  void stopWorker() { run_ = false; if (th_.joinable()) th_.join(); }
  void rebuild() {
    std::vector<float> ir[2]; int nch = 1; shape(ir, nch);
    if (ir[0].empty()) return;
    auto* s = new IRSet; s->nch = nch;
    for (int c = 0; c < nch; ++c) s->cv[c].init(kBlock, ir[c].data(), (int)ir[c].size());
    if (nch == 1) s->cv[1].init(kBlock, ir[0].data(), (int)ir[0].size());
    IRSet* old = cur_.exchange(s);
    if (old) { std::this_thread::sleep_for(std::chrono::milliseconds(30)); delete retired_; retired_ = old; }  // audio thread finishes its block long before this
  }
  void run(AudioBuf& a, float mix, float gain, float preMs, float lc, float hc) {
    const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    if (!hasPeek_ || (hashParams() != lastHash_)) { lastHash_ = hashParams(); hasPeek_ = true; dirty_ = true; }
    IRSet* s = cur_.load(std::memory_order_acquire); const int pd = (int)(preMs * 0.001 * sr_);
    for (int c = 0; c < 2; ++c) { hp_[c].set(FT::Highpass, sr_, lc, 0.707); lp_[c].set(FT::Lowpass, sr_, hc, 0.707); }
    for (int c = 0; c < C; ++c) {
      float* x = a.ch[c];
      for (int i = 0; i < N; ++i) {
        float in = x[i]; dry_[c].push(in); float d = dry_[c].tap(kBlock - 1);
        float w = 0; if (s) { pd_[c].push(in); float pin = pd > 0 ? pd_[c].tap(pd - 1) : in; w = s->cv[c].tick(pin) * gain; }
        // (mono IR: one convolver fed by both channels would double-count; use separate state)
        if (lc > 20.5f) w = hp_[c].process(w); if (hc < 19999.f) w = lp_[c].process(w); x[i] = d * (1 - mix) + w * mix;
      }
    }
  }
  std::atomic<IRSet*> cur_{nullptr}; IRSet* retired_ = nullptr; std::thread th_; std::atomic<bool> run_{false}, dirty_{false};
  std::mutex mu_; std::vector<float> raw_; int rawCh_ = 1; double rawSr_ = 48000; bool haveRaw_ = false; int lastHash_ = 0; bool hasPeek_ = false;
  DelayLine dry_[2], pd_[2]; Biquad hp_[2], lp_[2];
};

class Convolver : public ConvBase {
 public:
  enum { MIX, PRE, GAIN, TRIM, LC, HC, REV, STRETCH, NORM };
  Convolver() { add("Mix", "%", 0, 100, 100); add("Predelay", "ms", 0, 400, 0); add("IR Gain", "dB", -24, 24, 0); add("Trim", "%", 1, 100, 100); add("Low Cut", "Hz", 20, 1000, 20); add("High Cut", "Hz", 1000, 20000, 20000); add("Reverse", "", 0, 1, 0, true, 2); add("Stretch", "%", 25, 400, 100); add("Normalize", "", 0, 1, 1, true, 2); }
  ~Convolver() override { stopWorker(); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override { DenormGuard dg; run(a, p(MIX) * 0.01f, dB2lin(p(GAIN)), p(PRE), p(LC), p(HC)); }
 protected:
  int hashParams() const override { return (int)(p(TRIM) * 100) ^ ((int)(p(STRETCH) * 10) << 8) ^ (pi(REV) << 20) ^ (pi(NORM) << 21); }
  void shape(std::vector<float> o[2], int& nch) override {
    std::vector<float> raw; int ch; double rsr; { std::lock_guard<std::mutex> g(mu_); if (!haveRaw_) return; raw = raw_; ch = rawCh_; rsr = rawSr_; }
    int frames = (int)(raw.size() / ch); nch = ch >= 2 ? 2 : 1; double ratio = (sr_ / rsr) * (p(STRETCH) / 100.0); float peak = 1e-9f;
    for (int c = 0; c < nch; ++c) {
      std::vector<float> m(frames); for (int i = 0; i < frames; ++i) m[i] = raw[(size_t)i * ch + c];
      if (std::fabs(ratio - 1.0) > 1e-6) m = resampleHermite(m.data(), frames, ratio);
      int keep = std::max(1, (int)(m.size() * p(TRIM) / 100.f)); m.resize(keep);
      for (int i = 0; i < 64 && i < keep; ++i) {} int fade = std::min(keep / 8, 2048); for (int i = 0; i < fade; ++i) m[keep - 1 - i] *= (float)i / fade;
      if (pb(REV)) std::reverse(m.begin(), m.end());
      for (float v : m) peak = std::max(peak, std::fabs(v)); o[c] = std::move(m);
    }
    if (pb(NORM)) { double e = 0; for (int c = 0; c < nch; ++c) for (float v : o[c]) e += (double)v * v; float k = (float)(0.3 / std::sqrt(std::max(e / nch, 1e-12))); k = std::min(k, 40.f); for (int c = 0; c < nch; ++c) for (float& v : o[c]) v *= k; }
  }
};
SONORA_REGISTER("sonora.convolver", Convolver, "Reverb", "Convolver (IR Loader)", false);

class ConvReverb : public ConvBase {
 public:
  enum { MIX, PRE, DECAY, SIZE, DAMP, TYPE, LC, HC, USEIR, GAIN, WIDTH };
  ConvReverb() { add("Mix", "%", 0, 100, 30); add("Predelay", "ms", 0, 400, 10); add("Decay", "s", 0.2f, 8, 2); add("Size", "", 0.3f, 2, 1); add("Damping", "Hz", 1000, 20000, 9000); add("Type", "", 0, 2, 1, true, 3);
    add("Low Cut", "Hz", 20, 1000, 80); add("High Cut", "Hz", 1000, 20000, 14000); add("Use Loaded IR", "", 0, 1, 1, true, 2); add("Gain", "dB", -24, 24, 0); add("Width", "%", 0, 100, 100); }
  ~ConvReverb() override { stopWorker(); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override { DenormGuard dg; run(a, p(MIX) * 0.01f, dB2lin(p(GAIN)), p(PRE), p(LC), p(HC)); }
 protected:
  int hashParams() const override { return (int)(p(DECAY) * 100) ^ ((int)(p(SIZE) * 100) << 10) ^ ((int)p(DAMP) << 3) ^ (pi(TYPE) << 28) ^ (pi(USEIR) << 27) ^ ((int)p(WIDTH) << 19); }
  void shape(std::vector<float> o[2], int& nch) override {
    nch = 2; const int n = (int)(std::min(p(DECAY) * 1.3f, 10.f) * (float)sr_); uint32_t rng = 0x9e3779b9u; const int type = pi(TYPE);
    float lpA = std::exp(-2 * kPi * p(DAMP) / (float)sr_);
    for (int c = 0; c < 2; ++c) {
      o[c].assign(n, 0.f); float lp = 0; rng ^= c * 0x85ebca6bu;
      for (int i = 0; i < n; ++i) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; float nz = (int32_t)rng / 2147483648.f; float t = i / (float)sr_;
        float env = std::exp(-6.9078f * t / p(DECAY)); float k = std::min(0.995f, lpA + (1.f - lpA) * 0.f + t * (type == 2 ? 0.f : 0.06f));  // darker with time
        lp = lp * k + nz * (1 - k); float v = lp * env;
        if (type == 2) v = nz * env;                                    // plate: dense, bright
        v *= std::min(1.f, t * (type == 1 ? 40.f : 200.f) / p(SIZE));  // build-up
        o[c][i] = v;
      }
      static const float er[8] = {0.007f, 0.013f, 0.019f, 0.027f, 0.034f, 0.043f, 0.052f, 0.061f};
      for (int k = 0; k < 8; ++k) { int pos = (int)((er[k] * p(SIZE) * (1.f + 0.11f * c)) * (float)sr_); if (pos < n) o[c][pos] += ((k & 1) ? -0.5f : 0.6f) * (type == 2 ? 0.f : 1.f); }
    }
    { std::lock_guard<std::mutex> g(mu_); if (pb(USEIR) && haveRaw_) {   // loaded IR overrides synthesised one
        int frames = (int)(raw_.size() / rawCh_); int cch = rawCh_ >= 2 ? 2 : 1; double r = sr_ / rawSr_ * p(SIZE);
        for (int c = 0; c < 2; ++c) { std::vector<float> m(frames); for (int i = 0; i < frames; ++i) m[i] = raw_[(size_t)i * rawCh_ + std::min(c, cch - 1)]; o[c] = resampleHermite(m.data(), frames, r); } } }
    float wd = p(WIDTH) * 0.01f; for (size_t i = 0; i < std::min(o[0].size(), o[1].size()); ++i) { float m = 0.5f * (o[0][i] + o[1][i]), s = 0.5f * (o[0][i] - o[1][i]) * wd; o[0][i] = m + s; o[1][i] = m - s; }
    double e = 0; for (int c = 0; c < 2; ++c) for (float v : o[c]) e += (double)v * v; float k = (float)(0.3 / std::sqrt(std::max(e / 2, 1e-12))); for (int c = 0; c < 2; ++c) for (float& v : o[c]) v *= k;
  }
};
SONORA_REGISTER("sonora.convreverb", ConvReverb, "Reverb", "Convolution Reverb", false);
}}
