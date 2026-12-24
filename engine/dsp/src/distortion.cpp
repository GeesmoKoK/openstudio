// Saturator, Tape, Tube, Bitcrusher, Waveshaper
#include "dyn.h"
#include <cstdio>
namespace sonora { namespace dsp {
namespace {
// Common: input drive -> (2x oversampled) nonlinearity -> DC block -> tone LP -> mix/out
class NL : public Base {
 public:
  void reset() override { for (int c = 0; c < kMaxCh; ++c) { os_[c].reset(); dc_[c] = DCBlock(); tone_[c].reset(); } onReset(); }
  int latencySamples() const override { return osOn() ? Oversampler2x::latency() : 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); const float drv = dB2lin(drive()), mix = mixv(), og = dB2lin(outv()); const bool os = osOn();
    blockStart();
    for (int c = 0; c < C; ++c) {
      float* x = a.ch[c]; tone_[c].set(FT::Lowpass, sr_, toneHz(), 0.707);
      for (int i = 0; i < N; ++i) {
        float in = x[i], y;
        if (os) { float u0, u1; os_[c].up(in * drv, u0, u1); y = os_[c].down(nl(c, u0), nl(c, u1)); }
        else y = nl(c, in * drv);
        if (dcOn()) y = dc_[c].tick(y);
        if (toneHz() < 19000.f) y = tone_[c].process(y);
        // keep latency-aligned dry when oversampling
        float dry = in; if (os) { dryD_[c].push(in); dry = dryD_[c].tap(Oversampler2x::latency() - 1); }
        x[i] = (dry * (1 - mix) + y * mix * compensate()) * og;
      }
    }
  }
 protected:
  NL() { for (auto& d : dryD_) d.init(32); }
  virtual float nl(int ch, float x) = 0;
  virtual float drive() const = 0; virtual float mixv() const { return 1.f; } virtual float outv() const { return 0.f; }
  virtual float toneHz() const { return 20000.f; } virtual bool osOn() const { return true; } virtual bool dcOn() const { return true; }
  virtual float compensate() const { return 1.f; } virtual void blockStart() {} virtual void onReset() {}
  Oversampler2x os_[kMaxCh]; DCBlock dc_[kMaxCh]; Biquad tone_[kMaxCh]; DelayLine dryD_[kMaxCh];
};
}
// ---------------------------------------------------------------- sonora.saturator
class Saturator : public NL {
 public:
  enum { DRIVE, TYPE, TONE, MIX, OUT, OS, BIAS };
  Saturator() { add("Drive", "dB", 0, 36, 6); add("Type", "", 0, 5, 0, true, 6); /*0 soft tanh,1 hard clip,2 tube-asym,3 foldback,4 sine,5 rectify-ish*/ add("Tone", "Hz", 500, 20000, 20000); add("Mix", "%", 0, 100, 100); add("Output", "dB", -24, 12, 0); add("Oversample", "", 0, 1, 1, true, 2); add("Bias", "", -0.5f, 0.5f, 0); }
  float nl(int, float x) override {
    float b = p(BIAS); x += b;
    float y;
    switch (pi(TYPE)) {
      case 0: y = fastTanh(x); break;
      case 1: y = clampf(x, -1.f, 1.f); break;
      case 2: y = x > 0 ? fastTanh(x) : fastTanh(x * 0.6f) / 0.6f * 0.8f; break;
      case 3: { float t = x; for (int k = 0; k < 4 && std::fabs(t) > 1.f; ++k) t = t > 1 ? 2 - t : (t < -1 ? -2 - t : t); y = t; break; }
      case 4: y = std::sin(clampf(x, -1.57f, 1.57f)); break;
      default: y = fastTanh(std::fabs(x) * 1.5f - 0.3f) * (x < 0 ? -0.6f : 1.f); break;
    }
    return y - (b != 0 ? fastTanh(b) : 0.f);
  }
  float drive() const override { return p(DRIVE); } float mixv() const override { return p(MIX) * 0.01f; } float outv() const override { return p(OUT); }
  float toneHz() const override { return p(TONE); } bool osOn() const override { return pb(OS); }
};
SONORA_REGISTER("sonora.saturator", Saturator, "Distortion", "Saturator", false);

// ---------------------------------------------------------------- sonora.tape
class Tape : public NL {
 public:
  enum { DRIVE, BIAS, HF, BUMP, WOW, FLUTTER, HISS, MIX, OUT };
  Tape() { add("Drive", "dB", 0, 30, 8); add("Bias", "", 0, 1, 0.3f); add("HF Loss", "Hz", 3000, 20000, 14000); add("Head Bump", "dB", 0, 6, 2); add("Wow", "%", 0, 100, 10); add("Flutter", "%", 0, 100, 10); add("Hiss", "dB", -90, -40, -90); add("Mix", "%", 0, 100, 100); add("Output", "dB", -24, 12, 0);
    for (auto& d : mod_) d.init(2048); }
  void onPrepare() override { for (auto& d : mod_) d.init((int)(0.03 * sr_) + 64); }
  void blockStart() override { for (int c = 0; c < 2; ++c) bump_[c].set(FT::LowShelf, sr_, 90, 0.7, p(BUMP)); }
  float nl(int c, float x) override {
    float b = p(BIAS) * 0.4f; float y = fastTanh(x + b) - fastTanh(b);
    y = y + 0.1f * y * y * (1.f - std::fabs(y)) * 0.f;
    return y * (1.f + 0.2f * (1.f - std::fabs(y)));  // slight gentle-curve compensation
  }
  void process(AudioBuf& a, const AudioBuf* s, const MidiBuf& m, MidiBuf& mo, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a);
    NL::process(a, s, m, mo, t);
    // transport: head bump, hf loss, wow/flutter, hiss (post stage)
    const float wow = p(WOW) * 0.01f, fl = p(FLUTTER) * 0.01f, hiss = dB2lin(p(HISS)); const bool hs = p(HISS) > -89.f;
    for (int c = 0; c < C; ++c) {
      hf_[c].set(FT::Lowpass, sr_, p(HF), 0.707); float* x = a.ch[c];
      for (int i = 0; i < N; ++i) {
        float y = bump_[std::min(c, 1)].process(x[i]); y = hf_[c].process(y);
        float mod = (lfoW_[c].tick(0, 0.6f, sr_) * wow * 0.0006f + lfoF_[c].tick(0, 9.f, sr_, 0.25f * c) * fl * 0.00012f) * (float)sr_ + 0.02f * (float)sr_ * 0.5f * 0.f;
        mod_[c].push(y); float d = 0.004f * (float)sr_ + mod; y = (wow > 0 || fl > 0) ? mod_[c].read(std::max(1.f, d)) : y;
        if (hs) { rng_ = rng_ * 1664525u + 1013904223u; y += hiss * ((int32_t)rng_ / 2147483648.f); }
        x[i] = y;
      }
    }
  }
  int latencySamples() const override { return NL::latencySamples() + (int)(0.004 * sr_); }
  float drive() const override { return p(DRIVE); } float mixv() const override { return p(MIX) * 0.01f; } float outv() const override { return p(OUT); }
 private: Biquad bump_[2], hf_[kMaxCh]; DelayLine mod_[kMaxCh]; LFO lfoW_[kMaxCh], lfoF_[kMaxCh]; uint32_t rng_ = 12345;
};
SONORA_REGISTER("sonora.tape", Tape, "Distortion", "Tape Saturation", false);

// ---------------------------------------------------------------- sonora.tube
class Tube : public NL {
 public:
  Tube() { add("Drive", "dB", 0, 36, 10); add("Bias", "", 0, 1, 0.35f); add("Tone", "Hz", 1000, 20000, 12000); add("Mix", "%", 0, 100, 100); add("Output", "dB", -24, 12, 0); add("Character", "", 0, 1, 0.5f); }
  float nl(int, float x) override {
    float b = p(1) * 0.6f, k = 1.f + p(5) * 2.f;
    float g = x + b; float y = g >= 0 ? 1.f - std::exp(-g * k) : -(1.f - std::exp(g * k * 0.7f)) * 0.9f;   // asymmetric triode-ish curve
    float b0 = 1.f - std::exp(-b * k); return (y - b0) * 0.9f;
  }
  float drive() const override { return p(0); } float mixv() const override { return p(3) * 0.01f; } float outv() const override { return p(4); } float toneHz() const override { return p(2); }
};
SONORA_REGISTER("sonora.tube", Tube, "Distortion", "Tube Saturation", false);

// ---------------------------------------------------------------- sonora.bitcrusher
class Bitcrusher : public Base {
 public:
  Bitcrusher() { add("Bits", "bit", 1, 24, 8); add("Downsample", "x", 1, 64, 1); add("Dither", "%", 0, 100, 0); add("Mix", "%", 0, 100, 100); add("Output", "dB", -24, 12, 0); add("Jitter", "%", 0, 100, 0); }
  void reset() override { for (auto& h : hold_) h = 0; for (auto& c : cnt_) c = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); const float levels = std::pow(2.f, p(0) - 1.f), ds = p(1), mix = p(3) * 0.01f, og = dB2lin(p(4)), dith = p(2) * 0.01f, jit = p(5) * 0.01f;
    for (int c = 0; c < C; ++c) {
      float* x = a.ch[c];
      for (int i = 0; i < N; ++i) {
        float in = x[i]; cnt_[c] += 1.f;
        if (cnt_[c] >= ds) { rng_ = rng_ * 1664525u + 1013904223u; float r = (rng_ >> 8) / 16777216.f;
          cnt_[c] -= ds * (1.f + jit * (r - 0.5f)); if (cnt_[c] < 0) cnt_[c] = 0;
          rng_ = rng_ * 1664525u + 1013904223u; float r2 = (rng_ >> 8) / 16777216.f - 0.5f, r3 = (rng_ & 255) / 256.f - 0.5f;
          float v = in + dith * (r2 + r3) / levels; hold_[c] = std::round(clampf(v, -1.f, 1.f) * levels) / levels; }
        x[i] = (in * (1 - mix) + hold_[c] * mix) * og;
      }
    }
  }
 private: float hold_[kMaxCh] = {}, cnt_[kMaxCh] = {}; uint32_t rng_ = 1;
};
SONORA_REGISTER("sonora.bitcrusher", Bitcrusher, "Distortion", "Bitcrusher", false);

// ---------------------------------------------------------------- sonora.waveshaper (Chebyshev harmonics or custom table)
class Waveshaper : public NL {
 public:
  Waveshaper() { add("Drive", "dB", -12, 36, 0); add("H2", "", -1, 1, 0.3f); add("H3", "", -1, 1, 0.2f); add("H4", "", -1, 1, 0); add("H5", "", -1, 1, 0); add("H6", "", -1, 1, 0); add("Use Table", "", 0, 1, 0, true, 2); add("Mix", "%", 0, 100, 100); add("Output", "dB", -24, 12, 0); add("Tone", "Hz", 1000, 20000, 20000); }
  // custom transfer table (domain -1..1), n>=2; call from non-audio thread
  void setTable(const float* t, int n) { tab_.assign(t, t + n); }
  float nl(int, float x) override {
    x = clampf(x, -1.f, 1.f);
    if (pb(6) && tab_.size() > 1) { float f = (x * 0.5f + 0.5f) * (tab_.size() - 1); int i = (int)f; if (i >= (int)tab_.size() - 1) return tab_.back(); return tab_[i] + (tab_[i + 1] - tab_[i]) * (f - i); }
    float t0 = 1, t1 = x, y = x;
    for (int k = 2; k <= 6; ++k) { float t = 2 * x * t1 - t0; y += p(k - 1) * t; t0 = t1; t1 = t; }
    return clampf(y / (1.f + std::fabs(p(1)) + std::fabs(p(2)) + std::fabs(p(3)) + std::fabs(p(4)) + std::fabs(p(5))) * 1.5f, -1.f, 1.f);
  }
  float drive() const override { return p(0); } float mixv() const override { return p(7) * 0.01f; } float outv() const override { return p(8); } float toneHz() const override { return p(9); }
  void saveExtra(std::vector<uint8_t>& o) const override { putU32(o, (uint32_t)tab_.size()); for (float f : tab_) { uint32_t u; std::memcpy(&u, &f, 4); putU32(o, u); } }
  bool loadExtra(const uint8_t* b, size_t n) override { if (n < 4) return true; uint32_t k = getU32(b); if (n < 4 + 4ull * k) return false; tab_.resize(k); for (uint32_t i = 0; i < k; ++i) { uint32_t u = getU32(b + 4 + 4 * i); std::memcpy(&tab_[i], &u, 4); } return true; }
 private: std::vector<float> tab_;
};
SONORA_REGISTER("sonora.waveshaper", Waveshaper, "Distortion", "Waveshaper", false);
}}
