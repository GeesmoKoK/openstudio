// Chorus, Flanger, Phaser, Tremolo, Vibrato, AutoPan, Rotary
#include "dyn.h"
namespace sonora { namespace dsp {
namespace {
inline float lfoShape(int t, float ph) {  // 0 sine 1 tri 2 square(soft) 3 saw
  ph -= std::floor(ph);
  switch (t) { case 0: return std::sin(2 * kPi * ph); case 1: return 4.f * std::fabs(ph - 0.5f) - 1.f; case 2: return fastTanh(4.f * std::sin(2 * kPi * ph)); default: return 2.f * ph - 1.f; }
}
}

class Chorus : public Base {
 public:
  Chorus() { add("Rate", "Hz", 0.05f, 10, 0.8f); add("Depth", "ms", 0, 10, 3); add("Delay", "ms", 3, 40, 14); add("Voices", "", 1, 6, 3, true, 6); add("Spread", "%", 0, 100, 80);
    add("Mix", "%", 0, 100, 50); add("Sync", "", 0, 14, 0, true, 15); add("Feedback", "%", -50, 50, 0); add("Hi Cut", "Hz", 1000, 20000, 12000); }
  void onPrepare() override { for (auto& d : dl_) d.init((int)(0.06 * sr_)); reset(); }
  void reset() override { for (auto& d : dl_) d.clear(); ph_ = 0; for (auto& f : hc_) f.reset(); fb_[0] = fb_[1] = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    const float hz = syncHz(pi(6), p(0), t.bpm), mix = p(5) * 0.01f, dep = p(1) * 0.001f * (float)sr_, base = p(2) * 0.001f * (float)sr_, sp = p(4) * 0.01f, fb = p(7) * 0.01f;
    const int V = pi(3); for (auto& f : hc_) f.set(FT::Lowpass, sr_, p(8), 0.707);
    for (int i = 0; i < N; ++i) {
      ph_ += hz / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f;
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i]; dl_[c].push(x + fb_[c] * fb); float w = 0;
        for (int v = 0; v < V; ++v) { float phv = ph_ + (float)v / V + c * 0.5f * sp / V * 0 + (c ? 0.25f * sp : 0.f); w += dl_[c].read(std::max(1.f, base + dep * lfoShape(0, phv))); }
        w = hc_[c].process(w / std::sqrt((float)V)); fb_[c] = w;
        a.ch[c][i] = x * (1 - mix) + w * mix;
      }
    }
  }
 private: DelayLine dl_[2]; Biquad hc_[2]; float ph_ = 0, fb_[2] = {0, 0};
};
SONORA_REGISTER("sonora.chorus", Chorus, "Modulation", "Chorus", false);

class Flanger : public Base {
 public:
  Flanger() { add("Rate", "Hz", 0.02f, 10, 0.3f); add("Depth", "ms", 0, 10, 2.5f); add("Manual", "ms", 0.1f, 10, 1.5f); add("Feedback", "%", -95, 95, 60); add("Mix", "%", 0, 100, 50); add("Stereo Phase", "deg", 0, 180, 90); add("Sync", "", 0, 14, 0, true, 15); add("Through-zero", "", 0, 1, 0, true, 2); }
  void onPrepare() override { for (auto& d : dl_) d.init((int)(0.03 * sr_)); reset(); }
  void reset() override { for (auto& d : dl_) d.clear(); ph_ = 0; fb_[0] = fb_[1] = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    const float hz = syncHz(pi(6), p(0), t.bpm), mix = p(4) * 0.01f, dep = p(1) * 0.001f * (float)sr_, man = p(2) * 0.001f * (float)sr_, fb = p(3) * 0.01f, sph = p(5) / 360.f; const bool tz = pb(7);
    for (int i = 0; i < N; ++i) {
      ph_ += hz / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f;
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i]; dl_[c].push(x + fb_[c] * fb);
        float lf = 0.5f + 0.5f * lfoShape(1, ph_ + c * sph), d = std::max(1.f, man + dep * lf);
        float w = dl_[c].read(d); fb_[c] = undenorm(w);
        float dry = x; if (tz) { dry = dl_[c].read(std::max(1.f, man + dep)); w = dl_[c].read(d); }   // through-zero: dry is delayed by max, wet sweeps through it
        a.ch[c][i] = dry * (1 - mix) + w * mix * (tz ? 1.f : 1.f);
      }
    }
  }
 private: DelayLine dl_[2]; float ph_ = 0, fb_[2] = {0, 0};
};
SONORA_REGISTER("sonora.flanger", Flanger, "Modulation", "Flanger", false);

class Phaser : public Base {
 public:
  Phaser() { add("Rate", "Hz", 0.02f, 10, 0.4f); add("Depth", "%", 0, 100, 70); add("Center", "Hz", 100, 5000, 800); add("Feedback", "%", -95, 95, 50); add("Stages", "", 2, 12, 6, true, 6); add("Mix", "%", 0, 100, 50); add("Stereo Phase", "deg", 0, 180, 90); add("Sync", "", 0, 14, 0, true, 15); }
  void reset() override { std::memset(z_, 0, sizeof z_); fb_[0] = fb_[1] = 0; ph_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    const float hz = syncHz(pi(7), p(0), t.bpm), mix = p(5) * 0.01f, dep = p(1) * 0.01f, fb = p(3) * 0.01f, sph = p(6) / 360.f; const int S = std::max(2, pi(4) & ~1);
    float coef[2] = {0, 0};
    for (int i = 0; i < N; ++i) {
      ph_ += hz / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f;
      if ((i & 3) == 0) for (int c = 0; c < C; ++c) {
        float lf = 0.5f + 0.5f * lfoShape(0, ph_ + c * sph); float f = p(2) * std::pow(2.f, (lf - 0.5f) * 2.f * dep * 3.f);
        float w = std::tan(kPi * clampf(f, 20.f, (float)sr_ * 0.45f) / (float)sr_); coef[c] = (1 - w) / (1 + w);
      }
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i], y = x + fb_[c] * fb;
        for (int s = 0; s < S; ++s) { float o = coef[c] * (y - z_[c][s]) + z_[c][s] * 0.f; float yy = -coef[c] * y + z_[c][s]; z_[c][s] = y + coef[c] * yy; (void)o; y = yy; if (std::fabs(z_[c][s]) < 1e-20f) z_[c][s] = 0; }
        fb_[c] = y; a.ch[c][i] = x * (1.f - mix * 0.5f) + y * mix * 0.5f * 1.f - (mix > 0.5f ? 0.f : 0.f);
        a.ch[c][i] = x * (1 - mix) + (x + y) * 0.5f * mix;
      }
    }
  }
 private: float z_[2][12] = {}; float fb_[2] = {0, 0}, ph_ = 0;
};
SONORA_REGISTER("sonora.phaser", Phaser, "Modulation", "Phaser", false);

class Tremolo : public Base {
 public:
  Tremolo() { add("Rate", "Hz", 0.1f, 20, 5); add("Depth", "%", 0, 100, 60); add("Shape", "", 0, 3, 0, true, 4); add("Stereo Phase", "deg", 0, 180, 0); add("Sync", "", 0, 14, 0, true, 15); }
  void reset() override { ph_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); const float hz = syncHz(pi(4), p(0), t.bpm), d = p(1) * 0.01f, sph = p(3) / 360.f; const int sh = pi(2);
    for (int i = 0; i < N; ++i) { ph_ += hz / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f;
      for (int c = 0; c < C; ++c) a.ch[c][i] *= 1.f - d * (0.5f + 0.5f * lfoShape(sh, ph_ + (c & 1) * sph)); }
  }
 private: float ph_ = 0;
};
SONORA_REGISTER("sonora.tremolo", Tremolo, "Modulation", "Tremolo", false);

class Vibrato : public Base {
 public:
  Vibrato() { add("Rate", "Hz", 0.1f, 15, 5); add("Depth", "cents", 0, 100, 25); add("Sync", "", 0, 14, 0, true, 15); add("Shape", "", 0, 3, 0, true, 4); }
  void onPrepare() override { for (auto& d : dl_) d.init((int)(0.05 * sr_)); reset(); }
  void reset() override { for (auto& d : dl_) d.clear(); ph_ = 0; }
  int latencySamples() const override { return (int)(0.004 * sr_); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); const float hz = syncHz(pi(2), p(0), t.bpm);
    // delay modulation depth for +-cents at rate hz: dDelay/dt = -(ratio-1)  =>  maxDelay = (2^(c/1200)-1)/(2 pi f)
    const float amp = (std::pow(2.f, p(1) / 1200.f) - 1.f) / (2 * kPi * hz) * (float)sr_, base = 0.004f * (float)sr_;
    for (int i = 0; i < N; ++i) { ph_ += hz / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f;
      for (int c = 0; c < C; ++c) { dl_[std::min(c, 1)].push(a.ch[c][i]); a.ch[c][i] = dl_[std::min(c, 1)].read(std::max(1.f, base + amp * lfoShape(pi(3), ph_))); } }
  }
 private: DelayLine dl_[2]; float ph_ = 0;
};
SONORA_REGISTER("sonora.vibrato", Vibrato, "Modulation", "Vibrato", false);

class AutoPan : public Base {
 public:
  AutoPan() { add("Rate", "Hz", 0.05f, 20, 1); add("Depth", "%", 0, 100, 80); add("Shape", "", 0, 3, 0, true, 4); add("Phase", "deg", 0, 360, 0); add("Sync", "", 0, 14, 0, true, 15); }
  void reset() override { ph_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes; if (a.nch < 2) return; const float hz = syncHz(pi(4), p(0), t.bpm), d = p(1) * 0.01f;
    for (int i = 0; i < N; ++i) { ph_ += hz / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f;
      float l = lfoShape(pi(2), ph_ + p(3) / 360.f) * d * 0.5f + 0.5f;  // 0..1 position
      float gl = std::cos(l * kPi * 0.5f), gr = std::sin(l * kPi * 0.5f); a.ch[0][i] *= gl * 1.4142f; a.ch[1][i] *= gr * 1.4142f; }
  }
 private: float ph_ = 0;
};
SONORA_REGISTER("sonora.autopan", AutoPan, "Modulation", "Auto-Pan", false);

class Rotary : public Base {
 public:
  Rotary() { add("Speed", "", 0, 2, 1, true, 3); /*0 stop 1 slow 2 fast*/ add("Horn Slow", "Hz", 0.2f, 2, 0.8f); add("Horn Fast", "Hz", 3, 10, 6.7f); add("Ramp", "s", 0.2f, 6, 1.5f);
    add("Crossover", "Hz", 400, 1500, 800); add("Horn Level", "dB", -12, 6, 0); add("Drum Level", "dB", -12, 6, 0); add("Doppler", "%", 0, 100, 60); add("Drive", "dB", 0, 18, 3); add("Mix", "%", 0, 100, 100); add("Distance", "%", 0, 100, 50); }
  void onPrepare() override { for (auto& d : hd_) d.init((int)(0.01 * sr_)); for (auto& d : dd_) d.init((int)(0.01 * sr_)); reset(); }
  void reset() override { for (auto& d : hd_) d.clear(); for (auto& d : dd_) d.clear(); for (auto& f : lp_) f.reset(); for (auto& f : hp_) f.reset(); hph_ = dph_ = 0; hs_ = ds_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes; if (a.nch < 1) return; const bool st = a.nch >= 2;
    const int sp = pi(0); float ht = sp == 0 ? 0.f : (sp == 1 ? p(1) : p(2)), dt = ht * 0.85f * (sp == 2 ? 0.9f : 1.f); // drum slightly slower
    const float rc = 1.f - std::exp(-1.f / (p(3) * 0.35f * (float)sr_)), dop = p(7) * 0.01f * 0.0004f * (float)sr_, hg = dB2lin(p(5)), dgn = dB2lin(p(6)), mix = p(9) * 0.01f, drive = dB2lin(p(8)), dist = p(10) * 0.01f;
    lp_[0].set(FT::Lowpass, sr_, p(4), 0.5); hp_[0].set(FT::Highpass, sr_, p(4), 0.5); lp_[1].c = lp_[0].c; hp_[1].c = hp_[0].c;
    for (int i = 0; i < N; ++i) {
      hs_ += rc * (ht - hs_); ds_ += rc * (dt - ds_); hph_ += hs_ / (float)sr_; dph_ += ds_ / (float)sr_; hph_ -= std::floor(hph_); dph_ -= std::floor(dph_);
      float in = st ? 0.5f * (a.ch[0][i] + a.ch[1][i]) : a.ch[0][i]; float x = fastTanh(in * drive) / std::max(1.f, drive * 0.6f);
      float lo = lp_[1].process(lp_[0].process(x)), hi = hp_[1].process(hp_[0].process(x)); float o[2];
      hd_[0].push(hi); dd_[0].push(lo);
      for (int c = 0; c < 2; ++c) {
        float ang = 2 * kPi * (c ? 0.25f : 0.f), hp = std::sin(2 * kPi * hph_ + ang), dp = std::sin(2 * kPi * dph_ + ang + 1.f);
        float h = hd_[0].read(std::max(1.f, dop * (1.f + hp) + 2.f)) * (1.f + (0.45f + 0.3f * dist) * hp) * hg, d = dd_[0].read(std::max(1.f, dop * 0.5f * (1.f + dp) + 2.f)) * (1.f + 0.25f * dp) * dgn;
        o[c] = h * 0.7f + d * 0.8f;
      }
      if (st) { a.ch[0][i] = in * (1 - mix) + o[0] * mix; a.ch[1][i] = in * (1 - mix) + o[1] * mix; } else a.ch[0][i] = in * (1 - mix) + 0.5f * (o[0] + o[1]) * mix;
    }
  }
 private: DelayLine hd_[1], dd_[1]; Biquad lp_[2], hp_[2]; float hph_ = 0, dph_ = 0, hs_ = 0, ds_ = 0;
};
SONORA_REGISTER("sonora.rotary", Rotary, "Modulation", "Rotary Speaker", false);
}}
