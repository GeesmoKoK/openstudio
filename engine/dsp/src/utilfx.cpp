// Utility, Stereo Imager, Channel Strip, Filter, generators, Metronome
#include "dyn.h"
#include <cstdio>
namespace sonora { namespace dsp {

class Utility : public Base {
 public:
  Utility() { add("Gain", "dB", -60, 24, 0); add("Pan", "", -1, 1, 0); add("Width", "%", 0, 200, 100); add("Invert L", "", 0, 1, 0, true, 2); add("Invert R", "", 0, 1, 0, true, 2); add("Mono", "", 0, 1, 0, true, 2);
    add("Swap L/R", "", 0, 1, 0, true, 2); add("Mute", "", 0, 1, 0, true, 2); add("DC Filter", "", 0, 1, 0, true, 2); add("Mid Gain", "dB", -24, 24, 0); add("Side Gain", "dB", -24, 24, 0); }
  void reset() override { for (auto& d : dc_) d = DCBlock(); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (!C) return; sm_.setTime(0.01f, sr_); sm_.set(dB2lin(p(0)) * (pb(7) ? 0.f : 1.f));
    const float w = p(2) * 0.01f, mg = dB2lin(p(9)), sg = dB2lin(p(10)); const float pan = p(1), pl = std::cos((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f, pr = std::sin((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f;
    for (int i = 0; i < N; ++i) {
      float g = sm_.next();
      if (C >= 2) {
        float l = a.ch[0][i], r = a.ch[1][i]; if (pb(3)) l = -l; if (pb(4)) r = -r; if (pb(6)) std::swap(l, r);
        float m = 0.5f * (l + r) * mg, s = 0.5f * (l - r) * w * sg; if (pb(5)) s = 0;
        l = (m + s) * g * pl; r = (m - s) * g * pr;
        if (pb(8)) { l = dc_[0].tick(l); r = dc_[1].tick(r); } a.ch[0][i] = l; a.ch[1][i] = r;
        for (int c = 2; c < C; ++c) a.ch[c][i] *= g;
      } else { float x = a.ch[0][i] * g; if (pb(3)) x = -x; if (pb(8)) x = dc_[0].tick(x); a.ch[0][i] = x; }
    }
  }
 private: Smooth sm_; DCBlock dc_[2];
};
SONORA_REGISTER("sonora.utility", Utility, "Utility", "Utility (Gain/Phase/Width/Mono)", false);

class StereoImager : public Base {
 public:
  StereoImager() { add("Width Low", "%", 0, 200, 0); add("Width Mid", "%", 0, 200, 100); add("Width High", "%", 0, 200, 120); add("Xover 1", "Hz", 50, 1000, 200); add("Xover 2", "Hz", 1000, 12000, 4000);
    add("Balance", "", -1, 1, 0); add("Output", "dB", -12, 12, 0); add("Correlation Safe", "", 0, 1, 0, true, 2); }
  void reset() override { for (auto& l : lr_) for (auto& x : l) { x.reset(); } corr_ = 1; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; if (a.nch < 2) return; const int N = a.nframes; const float og = dB2lin(p(6)), bal = p(5);
    for (int c = 0; c < 2; ++c) { x1_[c].set(sr_, p(3)); x2_[c].set(sr_, p(4)); }
    const float w[3] = {p(0) * 0.01f, p(1) * 0.01f, p(2) * 0.01f}; const float gl = bal > 0 ? 1.f - bal : 1.f, gr = bal < 0 ? 1.f + bal : 1.f; double sLR = 0, sLL = 0, sRR = 0;
    for (int i = 0; i < N; ++i) {
      float l[3], r[3];
      for (int ch = 0; ch < 2; ++ch) { float x = a.ch[ch][i], lo, hi, lo2, hi2; x1_[ch].split(x, lo, hi); x2_[ch].split(hi, lo2, hi2); (ch ? r : l)[0] = lo; (ch ? r : l)[1] = lo2; (ch ? r : l)[2] = hi2; }
      float oL = 0, oR = 0;
      for (int b = 0; b < 3; ++b) { float m = 0.5f * (l[b] + r[b]), s = 0.5f * (l[b] - r[b]) * w[b]; oL += m + s; oR += m - s; }
      oL *= gl * og; oR *= gr * og; a.ch[0][i] = oL; a.ch[1][i] = oR; sLR += oL * oR; sLL += oL * oL; sRR += oR * oR;
    }
    corr_ = (float)(sLR / std::sqrt(std::max(1e-12, sLL * sRR))); feed_.put1(0, corr_);
  }
  void onPrepare() override {}
 private:
  struct LR4 { Biquad l[2], h[2]; void set(double sr, double f) { for (int i = 0; i < 2; ++i) { l[i].set(FT::Lowpass, sr, f, 0.7071); h[i].set(FT::Highpass, sr, f, 0.7071); } } void split(float x, float& lo, float& hi) { lo = l[1].process(l[0].process(x)); hi = h[1].process(h[0].process(x)); } void reset() { for (int i = 0; i < 2; ++i) { l[i].reset(); h[i].reset(); } } };
  struct R { void reset() {} };
  LR4 x1_[2], x2_[2]; R lr_[1][1]; float corr_ = 1; Feed<1> feed_;
 public:
  struct Feeds : FeedSource { const StereoImager* s; int feedCount() const override { return 1; } const char* feedName(int) const override { return "correlation"; } int readFeed(int, float* o, int c) const override { return s->feed_.get(o, c); } };
};
SONORA_REGISTER("sonora.imager", StereoImager, "Utility", "Stereo Imager", false);

// ------------------------------------------------------------------ channel strip
class ChannelStrip : public Base {
 public:
  ChannelStrip() {
    add("Input Gain", "dB", -24, 24, 0); add("Phase", "", 0, 1, 0, true, 2); add("HPF", "Hz", 20, 600, 20); add("Gate Thresh", "dB", -80, 0, -80); add("Comp Thresh", "dB", -40, 0, 0); add("Comp Ratio", ":1", 1, 20, 3);
    add("Comp Attack", "ms", 0.1f, 100, 10); add("Comp Release", "ms", 10, 1000, 120); add("Comp Makeup", "dB", 0, 24, 0); add("Low Gain", "dB", -15, 15, 0); add("Low Freq", "Hz", 30, 400, 100);
    add("LowMid Gain", "dB", -15, 15, 0); add("LowMid Freq", "Hz", 100, 2000, 400); add("LowMid Q", "", 0.3f, 8, 1); add("HighMid Gain", "dB", -15, 15, 0); add("HighMid Freq", "Hz", 800, 12000, 3000); add("HighMid Q", "", 0.3f, 8, 1);
    add("High Gain", "dB", -15, 15, 0); add("High Freq", "Hz", 2000, 18000, 8000); add("Drive", "dB", 0, 24, 0); add("Pan", "", -1, 1, 0); add("Fader", "dB", -60, 12, 0); add("EQ Before Comp", "", 0, 1, 0, true, 2); }
  void reset() override { for (auto& b : f_) for (auto& x : b) x.reset(); for (auto& h : hp_) h.reset(); gr_ = 0; ge_ = 0; env_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return;
    for (int c = 0; c < 2; ++c) { hp_[c].set(FT::Highpass, sr_, p(2), 0.707); f_[0][c].set(FT::LowShelf, sr_, p(10), 0.7, p(9)); f_[1][c].set(FT::Peak, sr_, p(12), p(13), p(11)); f_[2][c].set(FT::Peak, sr_, p(15), p(16), p(14)); f_[3][c].set(FT::HighShelf, sr_, p(18), 0.7, p(17)); }
    const float ig = dB2lin(p(0)) * (pb(1) ? -1.f : 1.f), drv = dB2lin(p(19)), fg = dB2lin(p(21) + p(8)); const float ac = std::exp(-1.f / (p(6) * 0.001f * (float)sr_)), rc = std::exp(-1.f / (p(7) * 0.001f * (float)sr_));
    const float pan = p(20), pl = std::cos((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f, pr = std::sin((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f; const bool eqFirst = pb(22);
    for (int i = 0; i < N; ++i) {
      float x[2] = {0, 0}; for (int c = 0; c < C; ++c) x[c] = hp_[c].process(a.ch[c][i] * ig);
      if (eqFirst) for (int c = 0; c < C; ++c) for (int b = 0; b < 4; ++b) x[c] = f_[b][c].process(x[c]);
      float mx = std::max(std::fabs(x[0]), std::fabs(x[C - 1])); env_ = mx > env_ ? mx : env_ * 0.9995f; float lv = lin2dB(env_);
      float ge = lv < p(3) ? 40.f : 0.f; ge_ += (ge > ge_ ? 0.0005f : 0.01f) * (ge - ge_);
      float gr = compGR(lv, p(4), p(5), 6.f); gr_ = (gr > gr_ ? ac : rc) * gr_ + (1 - (gr > gr_ ? ac : rc)) * gr; float g = dB2lin(-gr_ - ge_);
      for (int c = 0; c < C; ++c) { float y = x[c] * g; if (!eqFirst) for (int b = 0; b < 4; ++b) y = f_[b][c].process(y);
        if (drv > 1.001f) y = fastTanh(y * drv) / drv * (1.f + (drv - 1.f) * 0.3f); a.ch[c][i] = y * fg * (C > 1 ? (c ? pr : pl) : 1.f); }
    }
  }
 private: Biquad f_[4][2], hp_[2]; float gr_ = 0, ge_ = 0, env_ = 0;
};
SONORA_REGISTER("sonora.channelstrip", ChannelStrip, "Utility", "Channel Strip", false);

// ------------------------------------------------------------------ multimode filter with envelope follower + LFO
class FilterFx : public Base, public FeedSource {
 public:
  FilterFx() { add("Mode", "", 0, 8, 0, true, 9); /*LP12 LP24 HP12 HP24 BP Notch Peak Allpass Ladder*/ add("Cutoff", "Hz", 20, 20000, 1000); add("Resonance", "", 0.5f, 20, 1); add("Drive", "dB", 0, 24, 0);
    add("Env Amount", "oct", -6, 6, 0); add("Env Attack", "ms", 0.1f, 200, 5); add("Env Release", "ms", 5, 2000, 150); add("LFO Rate", "Hz", 0.05f, 20, 1); add("LFO Depth", "oct", 0, 4, 0); add("LFO Sync", "", 0, 14, 0, true, 15); add("Mix", "%", 0, 100, 100); add("External SC", "", 0, 1, 0, true, 2); add("Env Sens", "dB", 0, 40, 0); }
  void reset() override { for (auto& s : f_) for (auto& x : s) x.reset(); for (auto& l : lad_) for (float& z : l) z = 0; env_.env = 0; ph_ = 0; }
  void process(AudioBuf& a, const AudioBuf* sc, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (!C) return; const int mode = pi(0); const float drv = dB2lin(p(3)), mix = p(10) * 0.01f, lh = syncHz(pi(9), p(7), t.bpm), sens = dB2lin(p(12)); const bool ext = pb(11) && sc && sc->nch > 0;
    env_.set(p(5), p(6), sr_); float lastCut = 0;
    for (int i = 0; i < N; ++i) {
      float det = 0; for (int c = 0; c < C; ++c) det = std::max(det, std::fabs(ext ? sc->ch[std::min(c, sc->nch - 1)][i] : a.ch[c][i])); float e = env_.process(det * sens);
      ph_ += lh / (float)sr_; if (ph_ >= 1) ph_ -= 1; float lf = std::sin(2 * kPi * ph_);
      float cut = p(1) * std::pow(2.f, p(4) * clampf(e * 2.f, 0.f, 1.f) + p(8) * lf); lastCut = cut; if ((i & 7) == 0) { for (int c = 0; c < kMaxCh; ++c) { f_[0][c].set(sr_, cut, p(2)); f_[1][c].set(sr_, cut, p(2)); } lc_ = clampf(cut, 20.f, (float)sr_ * 0.45f); }
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i], in = drv > 1.001f ? fastTanh(x * drv) / std::sqrt(drv) : x, lp, bp, hp, y;
        if (mode == 8) { float g = std::tan(kPi * lc_ / (float)sr_); g = g / (1.f + g); float fb = clampf((p(2) - 0.5f) / 19.5f * 4.2f, 0.f, 4.2f); float u = in - fb * lad_[c][3]; u = fastTanh(u);
          float v = u; for (int s = 0; s < 4; ++s) { lad_[c][s] += g * (v - lad_[c][s]); v = lad_[c][s]; } y = v; }
        else { f_[0][c].tick(in, lp, bp, hp);
          switch (mode) { case 0: y = lp; break; case 1: { float l2, b2, h2; f_[1][c].tick(lp, l2, b2, h2); y = l2; break; } case 2: y = hp; break;
            case 3: { float l2, b2, h2; f_[1][c].tick(hp, l2, b2, h2); y = h2; break; } case 4: y = bp * f_[0][c].k; break; case 5: y = in - bp * f_[0][c].k; break;
            case 6: y = in + bp * f_[0][c].k * (p(2) - 1.f); break; default: y = in - 2.f * f_[0][c].k * bp; break; } }
        a.ch[c][i] = x * (1 - mix) + y * mix;
      }
    }
    feed_.put1(0, lastCut); feed_.put1(1, env_.env);
  }
  int feedCount() const override { return 1; } const char* feedName(int) const override { return "cutoff_hz,envelope"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, std::min(c, 2)); }
 private: SVF f_[2][kMaxCh]; float lad_[kMaxCh][4] = {}; EnvFollower env_; float ph_ = 0, lc_ = 1000; Feed<2> feed_;
};
SONORA_REGISTER("sonora.filter", FilterFx, "Filter", "Filter (Multimode + Envelope)", false);

// ------------------------------------------------------------------ generators
class TestTone : public Base {
 public:
  TestTone() { add("Waveform", "", 0, 9, 0, true, 10); /*sine sq saw tri sweep white pink brown impulse silence*/ add("Frequency", "Hz", 20, 20000, 1000); add("Level", "dBFS", -90, 0, -18); add("Pan", "", -1, 1, 0); add("Channel", "", 0, 2, 0, true, 3); add("Sweep Time", "s", 0.5f, 30, 5); add("Enabled", "", 0, 1, 1, true, 2); add("Add To Input", "", 0, 1, 0, true, 2); }
  void reset() override { ph_ = 0; swp_ = 0; b0_ = b1_ = b2_ = b3_ = b4_ = b5_ = b6_ = 0; brown_ = 0; imp_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); const int w = pi(0); const float lv = dB2lin(p(2)) * (pb(6) ? 1.f : 0.f), pan = p(3), gl = std::cos((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f, gr = std::sin((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f;
    for (int i = 0; i < N; ++i) {
      float s = 0, f = p(1);
      switch (w) {
        case 0: s = std::sin(2 * kPi * ph_); break; case 1: s = ph_ < 0.5f ? 1.f : -1.f; break; case 2: s = 2 * ph_ - 1; break; case 3: s = 4 * std::fabs(ph_ - 0.5f) - 1; break;
        case 4: { swp_ += 1.0 / (p(5) * sr_); if (swp_ >= 1) swp_ -= 1; f = 20.f * std::pow(1000.f, (float)swp_); s = std::sin(2 * kPi * ph_); break; }
        case 5: s = rnd(); break;
        case 6: { float wn = rnd(); b0_ = 0.99886f * b0_ + wn * 0.0555179f; b1_ = 0.99332f * b1_ + wn * 0.0750759f; b2_ = 0.96900f * b2_ + wn * 0.1538520f; b3_ = 0.86650f * b3_ + wn * 0.3104856f; b4_ = 0.55000f * b4_ + wn * 0.5329522f; b5_ = -0.7616f * b5_ - wn * 0.0168980f; s = (b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + wn * 0.5362f) * 0.11f; b6_ = wn * 0.115926f; break; }
        case 7: brown_ = (brown_ + 0.02f * rnd()) / 1.02f; s = brown_ * 3.5f; break;
        case 8: s = (++imp_ >= (int)sr_) ? (imp_ = 0, 1.f) : 0.f; break; default: s = 0;
      }
      ph_ += f / (float)sr_; if (ph_ >= 1.f) ph_ -= 1.f; s *= lv;
      for (int c = 0; c < C; ++c) { float g = (pi(4) == 1 && c != 0) || (pi(4) == 2 && c != 1) ? 0.f : (c == 0 ? gl : (c == 1 ? gr : 1.f)); if (pi(4) != 0) g = (pi(4) == 1 ? (c == 0) : (c == 1)) ? 1.f : 0.f; a.ch[c][i] = (pb(7) ? a.ch[c][i] : 0.f) + s * g; }
    }
  }
 private: float rnd() { rng_ = rng_ * 1664525u + 1013904223u; return ((int32_t)rng_) / 2147483648.f; } float ph_ = 0; double swp_ = 0; float b0_ = 0, b1_ = 0, b2_ = 0, b3_ = 0, b4_ = 0, b5_ = 0, b6_ = 0, brown_ = 0; int imp_ = 0; uint32_t rng_ = 22222;
};
SONORA_REGISTER("sonora.testtone", TestTone, "Generator", "Test Tone Generator", false);

class NoiseGen : public Base {
 public:
  NoiseGen() { add("Color", "", 0, 3, 0, true, 4); /*white pink brown blue*/ add("Level", "dBFS", -90, 0, -24); add("Stereo", "", 0, 1, 1, true, 2); add("Low Cut", "Hz", 20, 2000, 20); add("High Cut", "Hz", 200, 20000, 20000); add("Gate Rate", "Hz", 0, 30, 0); add("Add To Input", "", 0, 1, 0, true, 2); }
  void reset() override { std::memset(st_, 0, sizeof st_); for (auto& f : hp_) f.reset(); for (auto& f : lp_) f.reset(); gph_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); const float lv = dB2lin(p(1)); for (int c = 0; c < 2; ++c) { hp_[c].set(FT::Highpass, sr_, p(3), 0.707); lp_[c].set(FT::Lowpass, sr_, p(4), 0.707); }
    for (int i = 0; i < N; ++i) { float gate = 1.f; if (p(5) > 0) { gph_ += p(5) / (float)sr_; if (gph_ >= 1) gph_ -= 1; gate = gph_ < 0.5f ? 1.f : 0.f; }
      float shared = rnd(); for (int c = 0; c < C; ++c) { float w = (pb(2) || c == 0) ? (c == 0 ? shared : rnd()) : shared, s;
        switch (pi(0)) { case 0: s = w; break; case 1: { float* b = st_[c]; b[0] = 0.99886f * b[0] + w * 0.0555179f; b[1] = 0.99332f * b[1] + w * 0.0750759f; b[2] = 0.96900f * b[2] + w * 0.1538520f; b[3] = 0.86650f * b[3] + w * 0.3104856f; b[4] = 0.55000f * b[4] + w * 0.5329522f; b[5] = -0.7616f * b[5] - w * 0.0168980f; s = (b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362f) * 0.11f; b[6] = w * 0.115926f; break; }
          case 2: st_[c][7] = (st_[c][7] + 0.02f * w) / 1.02f; s = st_[c][7] * 3.5f; break; default: s = w - st_[c][8]; st_[c][8] = w; s *= 0.5f; }
        s = lp_[c].process(hp_[c].process(s)) * lv * gate; a.ch[c][i] = (pb(6) ? a.ch[c][i] : 0.f) + s; } }
  }
 private: float rnd() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return (int32_t)rng_ / 2147483648.f; } float st_[2][9] = {}; Biquad hp_[2], lp_[2]; float gph_ = 0; uint32_t rng_ = 2463534242u;
};
SONORA_REGISTER("sonora.noisegen", NoiseGen, "Generator", "Noise Generator", false);

// ------------------------------------------------------------------ metronome click source
class Metronome : public Base {
 public:
  Metronome() { add("Level", "dB", -60, 6, -6); add("Sound", "", 0, 3, 0, true, 4); /*0 click 1 wood 2 hat 3 beep*/ add("Accent", "dB", 0, 12, 4); add("Subdivision", "", 1, 4, 1, true, 4); add("Pitch", "Hz", 400, 3000, 1000); add("Play When Stopped", "", 0, 1, 0, true, 2); add("Count In Beats", "", 0, 8, 0, true, 9); add("Pan", "", -1, 1, 0); }
  void reset() override { age_ = 1 << 30; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); for (int c = 0; c < C; ++c) std::fill(a.ch[c], a.ch[c] + N, 0.f);
    if (!t.playing && !pb(5)) { lastTick_ = -1; return; }
    const double bpm = t.bpm > 1 ? t.bpm : 120, bps = bpm / 60.0 / sr_ * pi(3); const int beatsPerBar = std::max(1, t.tsNum); const float lv = dB2lin(p(0));
    if (!t.playing) { stoppedPos_ += N * bps / pi(3) ; }
    const double base = t.playing ? t.ppq : stoppedPos_ - N * bps / pi(3);
    for (int i = 0; i < N; ++i) {
      double pos = (base * pi(3) + i * bps); long tick = (long)std::floor(pos + 1e-9);
      if (tick != lastTick_) { lastTick_ = tick; age_ = 0; accent_ = ((tick / pi(3)) % beatsPerBar == 0) && (tick % pi(3) == 0); sub_ = (tick % pi(3)) != 0; }
      float s = 0; if (age_ < (int)(0.08 * sr_)) {
        float t2 = age_ / (float)sr_, f = p(4) * (accent_ ? 1.5f : 1.f) * (sub_ ? 0.8f : 1.f), env;
        switch (pi(1)) { case 0: env = std::exp(-t2 * 400.f); s = (std::sin(2 * kPi * f * t2) + 0.4f * rnd()) * env; break; case 1: env = std::exp(-t2 * 60.f); s = (std::sin(2 * kPi * f * 0.6f * t2) + 0.5f * std::sin(2 * kPi * f * 1.5f * t2)) * env; break;
          case 2: env = std::exp(-t2 * 120.f); s = rnd() * env; break; default: env = std::exp(-t2 * 40.f); s = std::sin(2 * kPi * f * t2) * env; }
        s *= lv * (accent_ ? dB2lin(p(2)) : (sub_ ? 0.5f : 1.f)); ++age_; }
      const float pan = p(7); for (int c = 0; c < C; ++c) a.ch[c][i] = s * (c == 0 ? std::cos((pan * 0.5f + 0.5f) * kPi * 0.5f) : (c == 1 ? std::sin((pan * 0.5f + 0.5f) * kPi * 0.5f) : 1.f)) * 1.4142f;
    }
  }
 private: float rnd() { rng_ = rng_ * 1664525u + 1013904223u; return (int32_t)rng_ / 2147483648.f; } int age_ = 1 << 30; long lastTick_ = -1; bool accent_ = false, sub_ = false; double stoppedPos_ = 0; uint32_t rng_ = 7;
};
SONORA_REGISTER("sonora.metronome", Metronome, "Generator", "Metronome Click", false);
}}
