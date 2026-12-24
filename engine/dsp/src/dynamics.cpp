// Dynamics: comp, mbcomp, limiter, gate, deesser, transient, gainride, ducker
#include "dyn.h"
#include "spec.h"
#include <cstdio>
namespace sonora { namespace dsp {

// ------------------------------------------------------------------ sonora.comp
class Compressor : public Base, public FeedSource {
 public:
  enum { THR, RATIO, ATT, REL, KNEE, MAKEUP, AUTO, MIX, STYLE, LOOK, SCHPF, EXT, LINK, DET, OUT };
  Compressor() {
    add("Threshold", "dB", -60, 0, -18); add("Ratio", ":1", 1, 100, 4); add("Attack", "ms", 0.01f, 250, 10); add("Release", "ms", 5, 2500, 120);
    add("Knee", "dB", 0, 24, 6); add("Makeup", "dB", -12, 36, 0); add("Auto Makeup", "", 0, 1, 0, true, 2); add("Mix", "%", 0, 100, 100);
    add("Style", "", 0, 2, 0, true, 3);  // 0 VCA 1 Opto 2 FET
    add("Lookahead", "ms", 0, 10, 0); add("SC HPF", "Hz", 20, 1000, 20); add("External SC", "", 0, 1, 0, true, 2);
    add("Stereo Link", "%", 0, 100, 100); add("Detector", "", 0, 1, 0, true, 2); add("Output", "dB", -24, 24, 0);
  }
  void onPrepare() override { for (auto& d : dly_) d.init((int)(0.011 * sr_) + 8); sm_.setTime(0.02f, sr_); reset(); }
  void reset() override { for (auto& d : dly_) d.clear(); for (auto& h : hp_) h.reset(); ar_[0].v = ar_[1].v = 0; ms_ = 0; ms2_ = 0; }
  int latencySamples() const override { return (int)(p(LOOK) * 0.001 * sr_); }
  void process(AudioBuf& a, const AudioBuf* sc, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (C < 1) return;
    const int style = pi(STYLE); const float thr = p(THR), ratio = p(RATIO), knee = std::max(p(KNEE), style == 1 ? 6.f : 0.f);
    float attMs = p(ATT), relMs = p(REL); if (style == 2) attMs *= 0.25f;
    const int la = (int)(p(LOOK) * 0.001 * sr_);
    const float mk = p(AUTO) > 0.5f ? -thr * (1.f - 1.f / ratio) * 0.5f : p(MAKEUP);
    const float outG = dB2lin(mk + p(OUT)), mix = p(MIX) * 0.01f, link = p(LINK) * 0.01f;
    for (int c = 0; c < 2; ++c) hp_[c].set(FT::Highpass, sr_, p(SCHPF), 0.707);
    const bool ext = pb(EXT) && sc && sc->nch > 0; const bool rms = pi(DET) == 1;
    ar_[0].set(attMs, relMs, sr_); float peakGR = 0;
    for (int i = 0; i < N; ++i) {
      float lv[kMaxCh]; float mx = 0, sum = 0;
      for (int c = 0; c < C; ++c) {
        float s = ext ? sc->ch[std::min(c, sc->nch - 1)][i] : a.ch[c][i];
        s = hp_[std::min(c, 1)].process(s); lv[c] = std::fabs(s); mx = std::max(mx, lv[c]); sum += lv[c];
      }
      float det = link * mx + (1 - link) * (sum / C);  // simple linked detector (link<1 blends toward mean)
      if (rms) { ms_ += 0.002f * (det * det - ms_); det = std::sqrt(ms_); }
      float gr = compGR(lin2dB(det), thr, ratio, knee);
      if (style == 1) { // opto: program dependent release
        ar_[0].r = std::exp(-1.f / (std::max(5.f, relMs * (1.f + gr * 0.2f)) * 0.001f * (float)sr_)); }
      float s = ar_[0].tick(gr); peakGR = std::max(peakGR, s);
      float g = dB2lin(-s) * outG;
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i], d = x;
        if (la > 0) { dly_[c].push(x); d = dly_[c].tap(la - 1 < 0 ? 0 : la - 1); if (la == 0) d = x; }
        float y = d * g;
        if (style == 2) y = fastTanh(y * 1.15f) / 1.15f * (1.f + 0.0f);   // FET: subtle odd harmonics
        a.ch[c][i] = mix >= 0.999f ? y : (d * outG * (1 - mix) + y * mix);
      }
    }
    feed_.put1(0, peakGR);
  }
  int feedCount() const override { return 1; }
  const char* feedName(int) const override { return "gain_reduction_db"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, c); }
 private:
  DelayLine dly_[kMaxCh]; Biquad hp_[2]; AR ar_[2]; Smooth sm_; float ms_ = 0, ms2_ = 0; Feed<1> feed_;
};
SONORA_REGISTER("sonora.comp", Compressor, "Dynamics", "Compressor", false);

// ------------------------------------------------------------------ sonora.mbcomp  (4-band, sum-exact crossovers)
class MultibandComp : public Base, public FeedSource {
 public:
  static constexpr int NBd = 4; // per band: thr ratio att rel gain bypass
  MultibandComp() {
    add("Xover 1", "Hz", 40, 1000, 120); add("Xover 2", "Hz", 200, 6000, 800); add("Xover 3", "Hz", 1000, 16000, 5000);
    add("Output", "dB", -24, 24, 0); add("Mix", "%", 0, 100, 100);
    static const char* nm[NBd][6]; static char buf[NBd][6][24]; static bool once = false;
    if (!once) { const char* s[6] = {"Thresh", "Ratio", "Attack", "Release", "Gain", "Bypass"}; for (int b = 0; b < NBd; ++b) for (int k = 0; k < 6; ++k) { std::snprintf(buf[b][k], 24, "Band%d %s", b + 1, s[k]); nm[b][k] = buf[b][k]; } once = true; }
    for (int b = 0; b < NBd; ++b) {
      add(nm[b][0], "dB", -60, 0, -20); add(nm[b][1], ":1", 1, 20, 3); add(nm[b][2], "ms", 0.1f, 200, 10 + b * -2);
      add(nm[b][3], "ms", 10, 1000, 150); add(nm[b][4], "dB", -24, 24, 0); add(nm[b][5], "", 0, 1, 0, true, 2);
    }
  }
  void reset() override { for (auto& x : xo_) for (auto& s : x) for (int i = 0; i < 2; ++i) { s.l[i].reset(); s.h[i].reset(); } for (auto& x : ap_) for (auto& s : x) for (int i = 0; i < 2; ++i) { s.l[i].reset(); s.h[i].reset(); } for (auto& e : env_) e = AR(); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2);
    for (int c = 0; c < 2; ++c) { xo_[0][c].set(sr_, p(0)); xo_[1][c].set(sr_, p(1)); xo_[2][c].set(sr_, p(2)); ap_[0][c].set(sr_, p(1)); ap_[1][c].set(sr_, p(2)); ap_[2][c].set(sr_, p(2)); }
    for (int b = 0; b < NBd; ++b) env_[b].set(p(5 + b * 6 + 2), p(5 + b * 6 + 3), sr_);
    const float og = dB2lin(p(3 + 0)), mix = p(4) * 0.01f; float grMax[NBd] = {0, 0, 0, 0};
    for (int i = 0; i < N; ++i) {
      float dry[2], y[2] = {0, 0}; float bd[NBd][2];
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i]; dry[c] = x; float lo1, hi1, lo2, hi2, lo3, hi3;
        xo_[0][c].split(x, lo1, hi1); xo_[1][c].split(hi1, lo2, hi2); xo_[2][c].split(hi2, lo3, hi3);
        bd[0][c] = ap_[1][c].all(ap_[0][c].all(lo1));   // phase-align low band with the later crossovers (LR4 allpass)
        bd[1][c] = ap_[2][c].all(lo2); bd[2][c] = lo3; bd[3][c] = hi3;
      }
      for (int b = 0; b < NBd; ++b) {
        const int o = 5 + b * 6;
        if (p(o + 5) < 0.5f) {
          float mx = 0; for (int c = 0; c < C; ++c) mx = std::max(mx, std::fabs(bd[b][c]));
          float gr = env_[b].tick(compGR(lin2dB(mx), p(o), p(o + 1), 6.f)); grMax[b] = std::max(grMax[b], gr);
          float g = dB2lin(-gr + p(o + 4)); for (int c = 0; c < C; ++c) bd[b][c] *= g;
        }
        for (int c = 0; c < C; ++c) y[c] += bd[b][c];
      }
      for (int c = 0; c < C; ++c) a.ch[c][i] = (dry[c] * (1 - mix) + y[c] * mix) * og;
    }
    feed_.put(grMax, NBd);
  }
  int feedCount() const override { return 1; }
  const char* feedName(int) const override { return "band_gain_reduction_db_x4"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, c); }
 private:
  struct LR4 { Biquad l[2], h[2]; void set(double sr, double f) { for (int i = 0; i < 2; ++i) { l[i].set(FT::Lowpass, sr, f, 0.7071); h[i].set(FT::Highpass, sr, f, 0.7071); } }
    void split(float x, float& lo, float& hi) { lo = l[1].process(l[0].process(x)); hi = h[1].process(h[0].process(x)); } float all(float x) { float lo, hi; split(x, lo, hi); return lo + hi; } };
  LR4 xo_[3][2], ap_[3][2]; AR env_[NBd]; Feed<NBd> feed_;
};
SONORA_REGISTER("sonora.mbcomp", MultibandComp, "Dynamics", "Multiband Compressor", false);

// ------------------------------------------------------------------ sonora.limiter (true-peak, lookahead)
class Limiter : public Base, public FeedSource {
 public:
  enum { IN, CEIL, REL, LOOK, TP, OUT };
  Limiter() { initTP(); add("Input Gain", "dB", 0, 30, 0); add("Ceiling", "dB", -20, 0, -1); add("Release", "ms", 1, 1000, 80); add("Lookahead", "ms", 0.5f, 10, 3); add("True Peak", "", 0, 1, 1, true, 2); add("Output", "dB", -12, 12, 0); }
  void onPrepare() override { for (auto& d : dly_) d.init((int)(0.0105 * sr_) + 8); L_ = 1; reset(); }
  void reset() override { for (auto& d : dly_) d.clear(); sm_.clear(); gs_ = 1; std::memset(hist_, 0, sizeof hist_); box_.assign(box_.size(), 1.f); bsum_ = box_.size(); bpos_ = 0; }
  int latencySamples() const override { return std::max(1, (int)(p(LOOK) * 0.001 * sr_)); }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (C < 1) return;
    int L = latencySamples();
    if (L != L_) { L_ = L; sm_.init(L); box_.assign(L, 1.f); bsum_ = L; bpos_ = 0; }
    const float ceil = dB2lin(p(CEIL)), ig = dB2lin(p(IN)), og = dB2lin(p(OUT)); const bool tp = pb(TP);
    const float rc = std::exp(-1.f / (p(REL) * 0.001f * (float)sr_)); float minG = 1;
    for (int i = 0; i < N; ++i) {
      float pk = 0;
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i] * ig; a.ch[c][i] = x;
        float m = std::fabs(x);
        if (tp) { float* h = hist_[c]; // 4x interpolation at 3 fractional phases (windowed-sinc, 8 taps)
          h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = h[4]; h[4] = h[5]; h[5] = h[6]; h[6] = h[7]; h[7] = x;
          for (int ph = 0; ph < 3; ++ph) { float s = 0; for (int k = 0; k < 8; ++k) s += kTP[ph][k] * h[k]; m = std::max(m, std::fabs(s)); } }
        pk = std::max(pk, m);
      }
      float need = pk > ceil ? ceil / pk : 1.f;
      float g0 = 1.f / sm_.push(1.f / need);  // min over window of required gain
      // boxcar average over L samples
      bsum_ += g0 - box_[bpos_]; box_[bpos_] = g0; bpos_ = (bpos_ + 1) % (int)box_.size();
      float g = (float)(bsum_ / box_.size());
      gs_ = g < gs_ ? g : gs_ + (g - gs_) * (1.f - rc); float gf = std::min(g, gs_); minG = std::min(minG, gf);
      for (int c = 0; c < C; ++c) { dly_[c].push(a.ch[c][i]); a.ch[c][i] = dly_[c].tap(L - 1) * gf * og; }
    }
    feed_.put1(0, -lin2dB(minG));
  }
  int feedCount() const override { return 1; }
  const char* feedName(int) const override { return "gain_reduction_db"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, c); }
 private:
  float kTP[3][8];
  void initTP() { for (int ph = 0; ph < 3; ++ph) { float f = 0.25f * (ph == 0 ? 2 : ph == 1 ? 1 : 3), sum = 0; for (int k = 0; k < 8; ++k) { float x = k - 3 - f, sinc = std::fabs(x) < 1e-6f ? 1.f : std::sin(kPi * x) / (kPi * x); float u = (x + 4.f) / 8.f; float w = 0.35875f - 0.48829f * std::cos(2 * kPi * u) + 0.14128f * std::cos(4 * kPi * u) - 0.01168f * std::cos(6 * kPi * u); kTP[ph][k] = sinc * w; sum += kTP[ph][k]; } for (int k = 0; k < 8; ++k) kTP[ph][k] /= sum; } }
  DelayLine dly_[kMaxCh]; SlidingMax sm_; std::vector<float> box_; double bsum_ = 1; int bpos_ = 0, L_ = 0; float gs_ = 1; float hist_[kMaxCh][8]; Feed<1> feed_;
};
SONORA_REGISTER("sonora.limiter", Limiter, "Dynamics", "Limiter (True Peak)", false);

// ------------------------------------------------------------------ sonora.gate (gate / expander)
class Gate : public Base, public FeedSource {
 public:
  enum { THR, RANGE, ATT, HOLD, REL, RATIO, HYST, LPF, HPF, LOOK, EXT, MODE };
  Gate() {
    add("Threshold", "dB", -90, 0, -45); add("Range", "dB", 0, 90, 60); add("Attack", "ms", 0.05f, 100, 1); add("Hold", "ms", 0, 1000, 50);
    add("Release", "ms", 5, 3000, 150); add("Ratio", ":1", 1, 20, 4); add("Hysteresis", "dB", 0, 12, 3); add("SC LPF", "Hz", 500, 20000, 20000);
    add("SC HPF", "Hz", 20, 2000, 20); add("Lookahead", "ms", 0, 10, 0); add("External SC", "", 0, 1, 0, true, 2); add("Mode", "", 0, 1, 0, true, 2); // 0 gate 1 expander
  }
  void onPrepare() override { for (auto& d : dly_) d.init((int)(0.011 * sr_) + 8); reset(); }
  void reset() override { for (auto& d : dly_) d.clear(); open_ = false; hold_ = 0; gdb_ = 0; for (auto& b : f_) b.reset(); }
  int latencySamples() const override { return (int)(p(LOOK) * 0.001 * sr_); }
  void process(AudioBuf& a, const AudioBuf* sc, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (C < 1) return;
    f_[0].set(FT::Highpass, sr_, p(HPF), 0.707); f_[1].set(FT::Lowpass, sr_, p(LPF), 0.707);
    f_[2].c = f_[0].c; f_[3].c = f_[1].c;
    const int la = (int)(p(LOOK) * 0.001 * sr_); const bool ext = pb(EXT) && sc && sc->nch > 0;
    const float ac = std::exp(-1.f / (p(ATT) * 0.001f * (float)sr_)), rc = std::exp(-1.f / (p(REL) * 0.001f * (float)sr_));
    const int holdN = (int)(p(HOLD) * 0.001 * sr_); const bool expd = pi(MODE) == 1; float minG = 0;
    for (int i = 0; i < N; ++i) {
      float mx = 0; for (int c = 0; c < C; ++c) { float s = ext ? sc->ch[std::min(c, sc->nch - 1)][i] : a.ch[c][i]; s = f_[1].process(f_[0].process(s)); mx = std::max(mx, std::fabs(s)); }
      det_ = mx > det_ ? mx : det_ * 0.9995f;  // fast peak hold-ish detector
      float lv = lin2dB(det_), target;
      if (expd) target = expGR(lv, p(THR), p(RATIO), p(RANGE));
      else {
        if (lv > p(THR)) { open_ = true; hold_ = holdN; } else if (lv < p(THR) - p(HYST)) { if (hold_ > 0) --hold_; else open_ = false; }
        target = open_ ? 0.f : p(RANGE);
      }
      // attenuation in dB: moves toward target using attack when opening (target smaller), release when closing
      float c = target < gdb_ ? ac : rc; gdb_ = c * gdb_ + (1 - c) * target; minG = std::max(minG, gdb_);
      float g = dB2lin(-gdb_);
      for (int ch = 0; ch < C; ++ch) { float x = a.ch[ch][i]; if (la > 0) { dly_[ch].push(x); x = dly_[ch].tap(la - 1); } a.ch[ch][i] = x * g; }
    }
    feed_.put1(0, minG);
  }
  int feedCount() const override { return 1; }
  const char* feedName(int) const override { return "attenuation_db"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, c); }
 private:
  DelayLine dly_[kMaxCh]; Biquad f_[4]; bool open_ = false; int hold_ = 0; float gdb_ = 0, det_ = 0; Feed<1> feed_;
};
SONORA_REGISTER("sonora.gate", Gate, "Dynamics", "Gate / Expander", false);

// ------------------------------------------------------------------ sonora.deesser
class DeEsser : public Base, public FeedSource {
 public:
  enum { FREQ, Q, THR, RATIO, MODE, ATT, REL, LISTEN, MAXRED };
  DeEsser() { add("Frequency", "Hz", 2000, 12000, 6500); add("Q", "", 0.3f, 4, 1.2f); add("Threshold", "dB", -60, 0, -30); add("Ratio", ":1", 1, 20, 4);
    add("Mode", "", 0, 1, 1, true, 2); /*0 wideband 1 split*/ add("Attack", "ms", 0.05f, 20, 0.5f); add("Release", "ms", 5, 500, 40); add("Listen", "", 0, 1, 0, true, 2); add("Max Reduction", "dB", 0, 24, 12); }
  void reset() override { for (auto& b : bp_) b.reset(); ar_.v = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2);
    for (auto& b : bp_) b.set(FT::Bandpass, sr_, p(FREQ), p(Q));
    ar_.set(p(ATT), p(REL), sr_); float mgr = 0;
    for (int i = 0; i < N; ++i) {
      float bpv[2] = {0, 0}, mx = 0;
      for (int c = 0; c < C; ++c) { bpv[c] = bp_[c].process(a.ch[c][i]); mx = std::max(mx, std::fabs(bpv[c])); }
      float gr = std::min(ar_.tick(compGR(lin2dB(mx), p(THR), p(RATIO), 3.f)), p(MAXRED)); mgr = std::max(mgr, gr); float g = dB2lin(-gr);
      for (int c = 0; c < C; ++c) {
        float x = a.ch[c][i];
        if (pb(LISTEN)) a.ch[c][i] = bpv[c]; else if (pi(MODE) == 1) a.ch[c][i] = x - bpv[c] + bpv[c] * g; else a.ch[c][i] = x * g;
      }
    }
    feed_.put1(0, mgr);
  }
  int feedCount() const override { return 1; }
  const char* feedName(int) const override { return "gain_reduction_db"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, c); }
 private:
  Biquad bp_[2]; AR ar_; Feed<1> feed_;
};
SONORA_REGISTER("sonora.deesser", DeEsser, "Dynamics", "De-esser", false);

// ------------------------------------------------------------------ sonora.transient
class TransientShaper : public Base {
 public:
  TransientShaper() { add("Attack", "%", -100, 100, 0); add("Sustain", "%", -100, 100, 0); add("Output", "dB", -24, 24, 0); add("Speed", "ms", 5, 100, 30); }
  void onPrepare() override { reset(); }
  void reset() override { fast_ = slow_ = 0; g_ = 1; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (C < 1) return;
    const float att = p(0) * 0.01f, sus = p(1) * 0.01f, og = dB2lin(p(2));
    const float fa = 1.f - std::exp(-1.f / (0.001f * (float)sr_)), fr = 1.f - std::exp(-1.f / (0.02f * (float)sr_));
    const float sa = 1.f - std::exp(-1.f / (p(3) * 0.001f * (float)sr_)), sg = 1.f - std::exp(-1.f / (0.002f * (float)sr_));
    for (int i = 0; i < N; ++i) {
      float mx = 0; for (int c = 0; c < C; ++c) mx = std::max(mx, std::fabs(a.ch[c][i]));
      fast_ += (mx > fast_ ? fa : fr) * (mx - fast_); slow_ += sa * (mx - slow_);
      float d = lin2dB(fast_ + 1e-6f) - lin2dB(slow_ + 1e-6f);   // >0: attack portion, <0: decay portion
      float gdb = d > 0 ? att * std::min(d, 12.f) * 1.5f : sus * std::min(-d, 12.f) * 1.0f;
      g_ += sg * (dB2lin(clampf(gdb, -18.f, 18.f)) - g_);
      for (int c = 0; c < C; ++c) a.ch[c][i] *= g_ * og;
    }
  }
 private: float fast_ = 0, slow_ = 0, g_ = 1;
};
SONORA_REGISTER("sonora.transient", TransientShaper, "Dynamics", "Transient Shaper", false);

// ------------------------------------------------------------------ sonora.gainride (auto leveller)
class GainRider : public Base, public FeedSource {
 public:
  GainRider() { add("Target", "dBFS", -40, -3, -18); add("Range", "dB", 0, 24, 12); add("Speed", "ms", 50, 5000, 600); add("Gate", "dB", -90, -20, -60); add("Window", "ms", 10, 1000, 200); }
  void reset() override { ms_ = 0; g_ = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (C < 1) return;
    const float wa = 1.f - std::exp(-1.f / (p(4) * 0.001f * (float)sr_)), ga = 1.f - std::exp(-1.f / (p(2) * 0.001f * (float)sr_)); float lastG = 0;
    for (int i = 0; i < N; ++i) {
      float e = 0; for (int c = 0; c < C; ++c) e = std::max(e, a.ch[c][i] * a.ch[c][i]);
      ms_ += wa * (e - ms_); float lv = 10.f * std::log10(std::max(ms_, 1e-12f)) + 3.f;  // RMS dBFS (sine ref)
      float want = lv > p(3) ? clampf(p(0) - lv, -p(1), p(1)) : g_;   // hold gain under the gate threshold
      g_ += ga * (want - g_); float g = dB2lin(g_); lastG = g_;
      for (int c = 0; c < C; ++c) a.ch[c][i] *= g;
    }
    feed_.put1(0, lastG);
  }
  int feedCount() const override { return 1; }
  const char* feedName(int) const override { return "gain_db"; }
  int readFeed(int, float* o, int c) const override { return feed_.get(o, c); }
 private: float ms_ = 0, g_ = 0; Feed<1> feed_;
};
SONORA_REGISTER("sonora.gainride", GainRider, "Dynamics", "Gain Rider", false);

// ------------------------------------------------------------------ sonora.ducker (sidechain or tempo-synced pump)
class Ducker : public Base {
 public:
  Ducker() { add("Mode", "", 0, 1, 0, true, 2); add("Threshold", "dB", -60, 0, -30); add("Depth", "dB", 0, 60, 12); add("Attack", "ms", 0.1f, 100, 5);
    add("Hold", "ms", 0, 500, 30); add("Release", "ms", 5, 2000, 200); add("Rate", "beats", 0.25f, 4, 1); add("Curve", "", 0.2f, 4, 1.5f); }
  void reset() override { gdb_ = 0; hold_ = 0; det_ = 0; }
  void process(AudioBuf& a, const AudioBuf* sc, const MidiBuf&, MidiBuf&, const TransportInfo& t) override {
    DenormGuard dg; const int N = a.nframes, C = chans(a); if (C < 1) return;
    const float ac = std::exp(-1.f / (p(3) * 0.001f * (float)sr_)), rc = std::exp(-1.f / (p(5) * 0.001f * (float)sr_)); const int hN = (int)(p(4) * 0.001 * sr_);
    const double bpm = t.bpm > 1 ? t.bpm : 120.0; const double beatsPerSample = bpm / 60.0 / sr_;
    for (int i = 0; i < N; ++i) {
      float target;
      if (pi(0) == 0) {
        float mx = 0; if (sc && sc->nch > 0) for (int c = 0; c < sc->nch && c < kMaxCh; ++c) mx = std::max(mx, std::fabs(sc->ch[c][i]));
        det_ = mx > det_ ? mx : det_ * 0.999f;
        if (lin2dB(det_) > p(1)) { hold_ = hN; target = p(2); } else if (hold_ > 0) { --hold_; target = p(2); } else target = 0;
        float c = target > gdb_ ? ac : rc; gdb_ = c * gdb_ + (1 - c) * target;
      } else {
        double beat = t.playing ? t.ppq + i * beatsPerSample : (ph_ += beatsPerSample);
        double ph = std::fmod(beat / p(6), 1.0); if (ph < 0) ph += 1;
        gdb_ = p(2) * (float)std::pow(1.0 - ph, p(7));  // ducks at beat start, recovers over the period
      }
      float g = dB2lin(-gdb_); for (int c = 0; c < C; ++c) a.ch[c][i] *= g;
    }
  }
 private: float gdb_ = 0, det_ = 0; int hold_ = 0; double ph_ = 0;
};
SONORA_REGISTER("sonora.ducker", Ducker, "Dynamics", "Sidechain Ducker", false);
}}
