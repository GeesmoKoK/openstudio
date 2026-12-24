// sonora.eq8 : 8-band parametric EQ (IIR, optional linear-phase, M/S per band, dynamic bands, analyzer feed)
#include "spec.h"
#include <cstdio>
namespace sonora { namespace dsp {
namespace {
constexpr int NB = 8, PB = 11, G0 = 3;
enum { P_OUT = 0, P_LIN = 1, P_ANA = 2 };
const int kOrders[8] = {1, 2, 3, 4, 6, 8, 12, 16};
struct Band {
  Biquad f[2]; ButterCascade bc; float cf = -1, cg = -1, cq = -1; int ct = -1, cs = -1;
  EnvFollower env; Biquad det; float dynG = 0; int cnt = 0;
};
}
class EQ8 : public Base, public FeedSource {
 public:
  char names[NB][PB][24];
  EQ8() {
    add("Output Gain", "dB", -24, 24, 0); add("Linear Phase", "", 0, 1, 0, true, 2); add("Analyzer", "", 0, 1, 1, true, 2);
    static const float df[NB] = {60, 150, 400, 1000, 2500, 5000, 9000, 16000};
    static const int dt[NB] = {3, 1, 0, 0, 0, 0, 2, 4};
    const char* sn[PB] = {"Enable", "Type", "Freq", "Gain", "Q", "Slope", "Mode", "Dyn Mode", "Dyn Thresh", "Dyn Knee", "Dyn Speed"};
    for (int b = 0; b < NB; ++b) {
      for (int k = 0; k < PB; ++k) std::snprintf(names[b][k], 24, "B%d %s", b + 1, sn[k]);
      add(names[b][0], "", 0, 1, (b == 0 || b == 7) ? 0.f : 1.f, true, 2);
      add(names[b][1], "", 0, 7, (float)dt[b], true, 8);           // 0 bell 1 lowshelf 2 highshelf 3 HP 4 LP 5 notch 6 bandpass 7 allpass
      add(names[b][2], "Hz", 20, 20000, df[b]);
      add(names[b][3], "dB", -24, 24, 0);
      add(names[b][4], "", 0.1f, 18, 0.71f);
      add(names[b][5], "step", 0, 7, 3, true, 8);               // slope idx: 6,12,18,24,36,48,72,96 dB/oct
      add(names[b][6], "", 0, 4, 0, true, 5);                  // 0 stereo 1 mid 2 side 3 left 4 right
      add(names[b][7], "", 0, 2, 0, true, 3);                  // 0 off 1 compress(act above thr) 2 expand(act below thr)
      add(names[b][8], "dB", -60, 0, -24);
      add(names[b][9], "dB", 0.5f, 24, 6);
      add(names[b][10], "ms", 1, 500, 40);
    }
    spec_.init(1024);
  }
  void onPrepare() override {
    for (auto& b : bands_) { b.cf = -1; }
    for (int i = 0; i < 2; ++i) { fir_[i].init(kPart, kZero, 1); }
    firStale_ = true; ana_.assign(512, 0.f);
  }
  void reset() override { for (auto& b : bands_) { b.f[0].reset(); b.f[1].reset(); b.bc.reset(); b.det.reset(); b.env.env = 0; } for (auto& c : fir_) c.reset(); }
  int latencySamples() const override { return pb(P_LIN) ? kFir / 2 + kPart : 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes; if (a.nch < 1) return;
    const bool stereo = a.nch >= 2; float* L = a.ch[0]; float* R = stereo ? a.ch[1] : a.ch[0];
    const float og = dB2lin(p(P_OUT)); const bool lin = pb(P_LIN) && stereo;
    updateBands(lin);
    if (pb(P_ANA)) for (int i = 0; i < N; ++i) if (spec_.push(0.5f * (L[i] + R[i]))) { for (int k = 0; k < 512; ++k) feed_.put1(k, spec_.db[k]); }
    if (lin) {
      if (!lastLin_) { for (auto& c : fir_) c.reset(); lastLin_ = true; }
      for (int i = 0; i < N; ++i) {
        float m = 0.5f * (L[i] + R[i]), s = 0.5f * (L[i] - R[i]);
        m = fir_[0].tick(m); s = fir_[1].tick(s); L[i] = (m + s) * og; R[i] = (m - s) * og;
      }
      return;
    }
    lastLin_ = false;
    const int C = std::min(a.nch, 2);
    for (int i = 0; i < N; ++i) {
      float l = L[i], r = R[i];
      float dl = l, dr = r;
      for (int b = 0; b < NB; ++b) {
        if (!pb(G0 + b * PB)) continue;
        Band& B = bands_[b]; const int t = pi(G0 + b * PB + 1), mode = pi(G0 + b * PB + 6);
        if (pi(G0 + b * PB + 7) && (t == 0 || t == 1 || t == 2 || t == 5)) dynStep(b, dl, dr);
        auto run = [&](int ch, float x) { return (t == 3 || t == 4) ? B.bc.process(ch, x) : B.f[ch].process(x); };
        if (mode == 0) { l = run(0, l); if (C > 1) r = run(1, r); }
        else if (mode == 3) l = run(0, l);
        else if (mode == 4) { if (C > 1) r = run(1, r); }
        else { float m = 0.5f * (l + r), s = 0.5f * (l - r); if (mode == 1) m = run(0, m); else s = run(1, s); l = m + s; r = m - s; }
      }
      L[i] = l * og; if (stereo) R[i] = r * og;
    }
  }
  int feedCount() const override { return 2; }
  const char* feedName(int i) const override { return i == 0 ? "spectrum_db_512" : "response_db_256"; }
  int readFeed(int i, float* out, int cap) const override { return i == 0 ? feed_.get(out, cap) : resp_.get(out, cap); }
 private:
  static constexpr int kFir = 4096, kPart = 256;
  static inline const float kZero[1] = {0.f};
  void bandDesign(int b, Band& B, float f, float g, float q, int t, int sl, float dynGain) {
    (void)dynGain;
    switch (t) {
      case 0: B.f[0].set(FT::Peak, sr_, f, q, g); break;
      case 1: B.f[0].set(FT::LowShelf, sr_, f, q, g); break;
      case 2: B.f[0].set(FT::HighShelf, sr_, f, q, g); break;
      case 3: B.bc.design(true, sr_, f, kOrders[sl]); break;
      case 4: B.bc.design(false, sr_, f, kOrders[sl]); break;
      case 5: B.f[0].set(FT::Notch, sr_, f, q); break;
      case 6: B.f[0].set(FT::Bandpass, sr_, f, q); break;
      default: B.f[0].set(FT::Allpass, sr_, f, q); break;
    }
    B.f[1].c = B.f[0].c; (void)b;
  }
  void updateBands(bool lin) {
    bool changed = false;
    for (int b = 0; b < NB; ++b) {
      Band& B = bands_[b]; const int o = G0 + b * PB;
      float f = p(o + 2), g = p(o + 3), q = p(o + 4); int t = pi(o + 1), sl = pi(o + 5);
      if (f != B.cf || (g != B.cg && !(pi(o + 7))) || q != B.cq || t != B.ct || sl != B.cs) {
        // preserve filter state across retune (coefficients only) so there are no clicks
        bandDesign(b, B, f, pi(o + 7) ? 0.f : g, q, t, sl, 0); B.cf = f; B.cg = g; B.cq = q; B.ct = t; B.cs = sl; changed = true;
        if (pi(o + 7)) { B.dynG = 0; }
        float dw = 2 * kPi * clampf(f, 20, 20000) / (float)sr_; B.det.c = makeBiquad(FT::Bandpass, sr_, f, std::max(q, 0.5f)); (void)dw;
      }
      if (pi(o + 7)) { float sp = p(o + 10); B.env.set(sp * 0.25f, sp, sr_); }
    }
    if (changed || (lin && firStale_)) { publishResponse(); if (lin) designFir(); firStale_ = false; }
    if (lin && firHash_ != hashParams()) { designFir(); }
  }
  uint32_t hashParams() const { uint32_t h = 2166136261u; for (int i = 0; i < G0 + NB * PB; ++i) { float v = p(i); uint32_t u; std::memcpy(&u, &v, 4); h = (h ^ u) * 16777619u; } return h; }
  double bandMag(int b, double w) const {
    const Band& B = bands_[b]; int t = pi(G0 + b * PB + 1);
    return (t == 3 || t == 4) ? B.bc.mag(w) : B.f[0].mag(w);
  }
  void publishResponse() {
    float out[256];
    for (int k = 0; k < 256; ++k) {
      double fr = 20.0 * std::pow(1000.0, k / 255.0), w = 2 * kPiD * fr / sr_, m = 1;
      for (int b = 0; b < NB; ++b) if (pb(G0 + b * PB)) m *= bandMag(b, w);
      out[k] = lin2dB((float)m);
    }
    resp_.put(out, 256);
  }
  // linear-phase FIR design from magnitude; target 0=mid 1=side
  void designFir() {
    firHash_ = hashParams();
    auto& re = re_; auto& im = im_; auto& h = h_; auto& ft = ft_; re.resize(kFir); im.resize(kFir); h.resize(kFir);
    for (int tg = 0; tg < 2; ++tg) {
      for (int k = 0; k <= kFir / 2; ++k) {
        double w = 2 * kPiD * k / kFir, m = 1;
        for (int b = 0; b < NB; ++b) { if (!pb(G0 + b * PB)) continue; int mode = pi(G0 + b * PB + 6); if (mode == 0 || mode == 1 + tg) m *= bandMag(b, std::min(w, kPiD)); }
        re[k] = (float)m; im[k] = 0; if (k > 0 && k < kFir / 2) { re[kFir - k] = (float)m; im[kFir - k] = 0; }
      }
      ft.inverse(re.data(), im.data());  // real symmetric zero-phase
      for (int i = 0; i < kFir; ++i) { int src = (i - kFir / 2 + kFir) % kFir; double w = 0.42 - 0.5 * std::cos(2 * kPiD * i / (kFir - 1)) + 0.08 * std::cos(4 * kPiD * i / (kFir - 1)); h[i] = re[src] * (float)w; }
      fir_[tg].init(kPart, h.data(), kFir);
    }
  }
  // dynamic band: detector from band-passed input, adjusts gain every 16 samples
  void dynStep(int b, float l, float r) {
    Band& B = bands_[b]; const int o = G0 + b * PB;
    float d = B.env.process(B.det.process(0.5f * (l + r)));
    if ((++B.cnt & 15) == 0) {
      float lvl = lin2dB(d * 2.f), thr = p(o + 8), knee = p(o + 9), fr = clampf((lvl - thr) / knee + 0.5f, 0.f, 1.f);
      if (pi(o + 7) == 2) fr = 1.f - fr;
      float g = p(o + 3) * fr; int t = pi(o + 1);
      B.dynG = g; bandDesign(b, B, p(o + 2), g, p(o + 4), t, pi(o + 5), 0);
    }
  }
  Band bands_[NB];
  FFT ft_{kFir}; std::vector<float> re_, im_, h_;
  PartConvolver fir_[2]; bool lastLin_ = false, firStale_ = true; uint32_t firHash_ = 0;
  SpecAnalyzer spec_; Feed<512> feed_; Feed<256> resp_; std::vector<float> ana_;
};
SONORA_REGISTER("sonora.eq8", EQ8, "EQ", "Parametric EQ (8-band)", false);
}}
