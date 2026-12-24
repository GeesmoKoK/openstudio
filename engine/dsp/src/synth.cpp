// sonora.synth (wavetable/subtractive), sonora.fm (4-op), sonora.organ
#include "base.h"
#include "inst.h"
#include <cstdio>
#include <mutex>
namespace sonora { namespace dsp {
namespace {
// Band-limited wavetable bank: 8 frames x 11 mip levels x 2048
struct WTBank {
  static constexpr int N = 2048, F = 8, M = 11; std::vector<float> t[F][M];
  WTBank() {
    FFT fft(N); std::vector<float> re(N), im(N);
    for (int f = 0; f < F; ++f) { float norm = 1.f;
      for (int m = 0; m < M; ++m) { std::fill(re.begin(), re.end(), 0.f); std::fill(im.begin(), im.end(), 0.f); int H = std::max(1, 1024 >> m);
        for (int h = 1; h <= H && h < N / 2; ++h) { float a = amp(f, h); im[h] = -a * N * 0.5f; im[N - h] = a * N * 0.5f; }
        fft.inverse(re.data(), im.data()); t[f][m].assign(re.begin(), re.end());
        if (m == 0) { float pk = 1e-9f; for (float v : t[f][0]) pk = std::max(pk, std::fabs(v)); norm = 0.95f / pk; } for (float& v : t[f][m]) v *= norm; } }
  }
  static float amp(int f, int h) {
    switch (f) { case 0: return h == 1; case 1: return (h & 1) ? ((h & 2) ? -1.f : 1.f) / (float)(h * h) : 0.f; case 2: return 1.f / h; case 3: return (h & 1) ? 1.f / h : 0.f;
      case 4: return std::sin(kPi * h * 0.25f) / h; case 5: { static const float w[9] = {0, 1, .8f, .6f, .5f, 0, .3f, 0, .25f}; return h < 9 ? w[h] : 0.f; }
      case 6: return (1.f / h) * (1.f + 3.f * std::exp(-std::pow((h - 8.f) / 2.f, 2)) + 2.f * std::exp(-std::pow((h - 20.f) / 3.f, 2)));
      default: return std::sin((float)h * h * 0.37f) / std::sqrt((float)h); }
  }
  inline float read(float pos, int mip, float ph) const {
    int f0 = (int)pos; f0 = std::max(0, std::min(F - 1, f0)); int f1 = std::min(F - 1, f0 + 1); float fr = pos - f0; if (f0 == F - 1) fr = 0;
    float x = ph * N; int i = (int)x; float fi = x - i; int i1 = (i + 1) & (N - 1); i &= N - 1;
    const std::vector<float>& a = t[f0][mip]; const std::vector<float>& b = t[f1][mip];
    float va = a[i] + (a[i1] - a[i]) * fi, vb = b[i] + (b[i1] - b[i]) * fi; return va + (vb - va) * fr; }
};
const WTBank& bank() { static WTBank b; return b; }
inline int mipFor(float f, double sr) { int H = std::max(1, (int)(0.5 * sr / std::max(f, 1.f))); int m = 0; while ((1024 >> m) > H && m < 10) ++m; return m; }
}

// ------------------------------------------------------------------ sonora.synth
class Synth : public InstBase {
 public:
  static constexpr int NV = 16, MAXU = 7, NSL = 4;
  enum { O1W, O1OCT, O1SEMI, O1FINE, O1LVL, O2W, O2OCT, O2SEMI, O2FINE, O2LVL, SUB, NOISE, UNI, DET, SPREAD, FMODE, CUT, RES, FENV, KTRK, DRIVE, F24,
    AA, AD, AS, AR, FA, FD, FS, FR, L1R, L1S, L2R, L2S, GLIDE, MONO, BENDR, VOL, ARP, ARPM, ARPR, ARPO, ARPG, MOD0 };
  Synth() {
    add("Osc1 Wave", "", 0, 7, 2); add("Osc1 Octave", "oct", -3, 3, 0, true, 7); add("Osc1 Semi", "st", -12, 12, 0, true, 25); add("Osc1 Fine", "ct", -100, 100, 0); add("Osc1 Level", "", 0, 1, 0.8f);
    add("Osc2 Wave", "", 0, 7, 3); add("Osc2 Octave", "oct", -3, 3, 0, true, 7); add("Osc2 Semi", "st", -12, 12, 0, true, 25); add("Osc2 Fine", "ct", -100, 100, 7); add("Osc2 Level", "", 0, 1, 0.0f);
    add("Sub Level", "", 0, 1, 0); add("Noise Level", "", 0, 1, 0); add("Unison Voices", "", 1, 7, 1, true, 7); add("Unison Detune", "ct", 0, 100, 15); add("Unison Spread", "", 0, 1, 0.6f);
    add("Filter Mode", "", 0, 2, 0, true, 3); add("Cutoff", "Hz", 20, 20000, 8000); add("Resonance", "", 0.5f, 12, 0.8f); add("Filter Env Amt", "oct", -6, 6, 2); add("Key Track", "", 0, 1, 0.3f); add("Drive", "dB", 0, 24, 0); add("24dB", "", 0, 1, 1, true, 2);
    add("Amp Attack", "s", 0.001f, 5, 0.005f); add("Amp Decay", "s", 0.005f, 5, 0.3f); add("Amp Sustain", "", 0, 1, 0.7f); add("Amp Release", "s", 0.005f, 8, 0.25f);
    add("Flt Attack", "s", 0.001f, 5, 0.005f); add("Flt Decay", "s", 0.005f, 5, 0.4f); add("Flt Sustain", "", 0, 1, 0.3f); add("Flt Release", "s", 0.005f, 8, 0.3f);
    add("LFO1 Rate", "Hz", 0.05f, 30, 5); add("LFO1 Shape", "", 0, 3, 0, true, 4); add("LFO2 Rate", "Hz", 0.05f, 30, 0.5f); add("LFO2 Shape", "", 0, 3, 1, true, 4);
    add("Glide", "s", 0, 2, 0); add("Mono", "", 0, 1, 0, true, 2); add("Bend Range", "st", 0, 24, 2, true, 25); add("Volume", "dB", -36, 6, -6);
    add("Arp On", "", 0, 1, 0, true, 2); add("Arp Mode", "", 0, 4, 0, true, 5); /*up down updown random asplayed*/ add("Arp Rate", "", 1, 14, 5, true, 14); add("Arp Octaves", "", 1, 4, 1, true, 4); add("Arp Gate", "", 0.1f, 1, 0.6f);
    static const float da[NSL] = {0.f, 0.f, 0.f, 0.f}; for (int s = 0; s < NSL; ++s) { std::snprintf(nm_[s][0], 24, "Mod%d Source", s + 1); std::snprintf(nm_[s][1], 24, "Mod%d Dest", s + 1); std::snprintf(nm_[s][2], 24, "Mod%d Amount", s + 1);
      add(nm_[s][0], "", 0, 7, s == 0 ? 1.f : 0.f, true, 8); /*none lfo1 lfo2 fenv vel modwheel key ampenv*/ add(nm_[s][1], "", 0, 8, s == 0 ? 1.f : 0.f, true, 9); /*none pitch cutoff res amp osc1pos osc2pos pan detune*/ add(nm_[s][2], "", -1, 1, s == 0 ? 0.f : da[s]); }
    (void)bank();
  }
  void onPrepare() override { for (auto& v : v_) v = Voice(); lfoPh_[0] = lfoPh_[1] = 0; arpClock_ = 0; }
  void onResetInst() override { held_.clear(); arpIdx_ = 0; }
  int voicesActive() const { int n = 0; for (auto& v : v_) n += v.amp.active(); return n; }
 protected:
  struct Voice { bool gate = false; int note = 0; float vel = 0, freq = 440, cur = 60; uint32_t age = 0; float p1[MAXU] = {}, p2[MAXU] = {}, ps = 0; ADSR amp, fe; SVF f[2][2]; };
  void allOff() override { for (auto& v : v_) { v.amp.st = ADSR::Off; v.amp.v = 0; v.gate = false; } held_.clear(); arpOn_ = -1; }
  void noteOn(int note, int vel, int) override {
    trig(note, vel); }
  void noteOff(int note, int) override {
    relNote(note); }
  void relNote(int note) { for (auto& v : v_) if (v.gate && v.note == note) { v.gate = false; v.amp.off(); v.fe.off(); } }
  void trig(int note, int vel) {
    Voice* t = nullptr; bool mono = pb(MONO);
    if (mono) { for (auto& v : v_) if (v.amp.active()) { t = &v; break; } if (t) { t->note = note; t->freq = midi2hz((float)note); t->gate = true; t->vel = vel / 127.f; if (!t->amp.active() || t->amp.st == ADSR::Rel) { t->amp.on(); t->fe.on(); } return; } }
    for (auto& v : v_) if (!v.amp.active()) { t = &v; break; } if (!t) { uint32_t oldest = 0xffffffffu; for (auto& v : v_) if (v.age < oldest) { oldest = v.age; t = &v; } }
    Voice& v = *t; bool wasOff = !v.amp.active(); v.note = note; v.vel = vel / 127.f; v.freq = midi2hz((float)note); v.gate = true; v.age = ++ageC_; if (wasOff || !mono) v.cur = (float)note; if (pb(MONO) && wasOff) v.cur = (float)note;
    for (int u = 0; u < MAXU; ++u) { v.p1[u] = (float)((ageC_ * 0.6180339 * (u + 1)) - std::floor(ageC_ * 0.6180339 * (u + 1))); v.p2[u] = v.p1[u]; } v.ps = 0; v.amp.v = 0; v.fe.v = 0; v.amp.on(); v.fe.on(); for (auto& a : v.f) for (auto& b : a) b.reset(); }
  bool preMidi(const MidiBuf& mi, int N, const TransportInfo& t, const MidiEvent*& ev, int& n) override {
    if (!pb(ARP)) { if (arpOn_ >= 0) { relNote(arpOn_); arpOn_ = -1; } return false; }
    // run held notes through the arpeggiator; pass non-note events through
    out_.clear(); for (int i = 0; i < mi.n; ++i) { int st = mi.ev[i].status & 0xF0; if (st == 0x90 || st == 0x80) { MidiEvent e = mi.ev[i]; if (st == 0x90 && e.d2) { held_.erase(std::remove(held_.begin(), held_.end(), e.d1), held_.end()); held_.push_back(e.d1); } else { held_.erase(std::remove(held_.begin(), held_.end(), e.d1), held_.end()); } } else out_.push_back(mi.ev[i]); }
    const double bpm = t.bpm > 1 ? t.bpm : 120; const int step = std::max(1, (int)(syncBeats(pi(ARPR)) * 60.0 / bpm * sr_)); const int gateN = std::max(1, (int)(step * p(ARPG)));
    for (int i = 0; i < N; ++i) {
      if (arpClock_ == 0 && !held_.empty()) { if (arpOn_ >= 0) { out_.push_back({(uint32_t)i, 0x80, (uint8_t)arpOn_, 0, nullptr, 0}); arpOn_ = -1; }
        std::vector<int>& seq = seq_; seq.clear(); std::vector<int> s = held_; if (pi(ARPM) != 4) std::sort(s.begin(), s.end()); for (int o = 0; o < pi(ARPO); ++o) for (int k : s) seq.push_back(k + 12 * o);
        if (pi(ARPM) == 1) std::reverse(seq.begin(), seq.end()); else if (pi(ARPM) == 2 && seq.size() > 2) { for (int k = (int)seq.size() - 2; k >= 1; --k) seq.push_back(seq[k]); }
        int idx = pi(ARPM) == 3 ? (int)((rng_ = rng_ * 1664525u + 1013904223u) >> 8) % (int)seq.size() : (arpIdx_++ % (int)seq.size()); int note = seq[idx]; arpOn_ = note; out_.push_back({(uint32_t)i, 0x90, (uint8_t)note, 100, nullptr, 0}); }
      if (arpClock_ == gateN && arpOn_ >= 0) { out_.push_back({(uint32_t)i, 0x80, (uint8_t)arpOn_, 0, nullptr, 0}); arpOn_ = -1; }
      if (++arpClock_ >= step) arpClock_ = 0; }
    if (held_.empty() && arpOn_ >= 0) { out_.push_back({0, 0x80, (uint8_t)arpOn_, 0, nullptr, 0}); arpOn_ = -1; arpClock_ = 0; arpIdx_ = 0; }
    std::stable_sort(out_.begin(), out_.end(), [](const MidiEvent& a, const MidiEvent& b) { return a.frame < b.frame; }); ev = out_.data(); n = (int)out_.size(); return true; }
  float modSum(int dst, const Voice& v, float l1, float l2) const {
    float s = 0; for (int k = 0; k < NSL; ++k) { int o = MOD0 + k * 3; if (pi(o + 1) != dst || !pi(o)) continue; float src = 0; switch (pi(o)) { case 1: src = l1; break; case 2: src = l2; break; case 3: src = v.fe.v; break; case 4: src = v.vel; break; case 5: src = mod_; break; case 6: src = (v.note - 60) / 60.f; break; default: src = v.amp.v; } s += src * p(o + 2); }
    return s; }
  void render(AudioBuf& a, int from, int to) override {
    const int C = chans(a); if (C < 1) return; float* L = a.ch[0]; float* R = C > 1 ? a.ch[1] : a.ch[0]; const WTBank& wt = bank();
    const int U = pi(UNI); const float vol = dB2lin(p(VOL)), gl = pb(MONO) && p(GLIDE) > 0 ? 1.f - std::exp(-1.f / (p(GLIDE) * (float)sr_)) : 1.f, drv = dB2lin(p(DRIVE)), bendSt = bend_ * p(BENDR);
    for (auto& v : v_) { if (!v.amp.active()) continue; v.amp.set(p(AA), p(AD), p(AS), p(AR), sr_); v.fe.set(p(FA), p(FD), p(FS), p(FR), sr_); }
    for (int i = from; i < to; ++i) {
      float l1 = LFO::shape(pi(L1S), lfoPh_[0]), l2 = LFO::shape(pi(L2S), lfoPh_[1]); lfoPh_[0] += p(L1R) / (float)sr_; lfoPh_[1] += p(L2R) / (float)sr_; if (lfoPh_[0] >= 1) lfoPh_[0] -= 1; if (lfoPh_[1] >= 1) lfoPh_[1] -= 1;
      float oL = 0, oR = 0;
      for (auto& v : v_) { if (!v.amp.active()) continue;
        float ae = v.amp.tick(), fe = v.fe.tick(); v.cur += gl * ((float)v.note - v.cur); float note = v.cur + bendSt + modSum(1, v, l1, l2) * 12.f;
        float det = std::max(0.f, p(DET) + modSum(8, v, l1, l2) * 50.f);
        float b1 = note + p(O1OCT) * 12 + p(O1SEMI) + p(O1FINE) * 0.01f, b2 = note + p(O2OCT) * 12 + p(O2SEMI) + p(O2FINE) * 0.01f;
        float pos1 = clampf(p(O1W) + modSum(5, v, l1, l2) * 7.f, 0.f, 7.f), pos2 = clampf(p(O2W) + modSum(6, v, l1, l2) * 7.f, 0.f, 7.f); float sl = 0, sr2 = 0;
        for (int u = 0; u < U; ++u) { float off = U > 1 ? ((float)u / (U - 1) * 2.f - 1.f) : 0.f; float dc = off * det * 0.01f; float f1 = midi2hz(b1 + dc), f2 = midi2hz(b2 + dc);
          float s1 = p(O1LVL) > 0 ? wt.read(pos1, mipFor(f1, sr_), v.p1[u]) * p(O1LVL) : 0.f, s2 = p(O2LVL) > 0 ? wt.read(pos2, mipFor(f2, sr_), v.p2[u]) * p(O2LVL) : 0.f;
          v.p1[u] += f1 / (float)sr_; if (v.p1[u] >= 1) v.p1[u] -= 1; v.p2[u] += f2 / (float)sr_; if (v.p2[u] >= 1) v.p2[u] -= 1; float s = (s1 + s2) / std::sqrt((float)U);
          float pan = off * p(SPREAD); sl += s * (1.f - std::max(0.f, pan)); sr2 += s * (1.f + std::min(0.f, pan)); }
        if (p(SUB) > 0) { float f = midi2hz(note - 12); v.ps += f / (float)sr_; if (v.ps >= 1) v.ps -= 1; float s = std::sin(2 * kPi * v.ps) * p(SUB); sl += s; sr2 += s; }
        if (p(NOISE) > 0) { rng_ = rng_ * 1664525u + 1013904223u; float n = ((int32_t)rng_ / 2147483648.f) * p(NOISE); sl += n; sr2 += n; }
        float cut = p(CUT) * std::pow(2.f, p(FENV) * fe + modSum(2, v, l1, l2) * 5.f + (note - 60.f) / 12.f * p(KTRK)); cut = clampf(cut, 20.f, (float)sr_ * 0.45f); float q = clampf(p(RES) + modSum(3, v, l1, l2) * 6.f, 0.5f, 20.f);
        if ((i & 15) == 0 || v.age == ageC_) { for (int c = 0; c < 2; ++c) for (int s = 0; s < 2; ++s) v.f[c][s].set(sr_, cut, q); }
        if (drv > 1.001f) { sl = fastTanh(sl * drv); sr2 = fastTanh(sr2 * drv); }
        float ch[2] = {sl, sr2}; for (int c = 0; c < 2; ++c) { float lp, bp, hp; v.f[c][0].tick(ch[c], lp, bp, hp); float y = pi(FMODE) == 0 ? lp : pi(FMODE) == 1 ? bp * v.f[c][0].k : hp;
          if (pb(F24)) { float l2_, b2_, h2_; v.f[c][1].tick(y, l2_, b2_, h2_); y = pi(FMODE) == 0 ? l2_ : pi(FMODE) == 1 ? b2_ * v.f[c][1].k : h2_; } ch[c] = y; }
        float g = ae * (1.f + modSum(4, v, l1, l2)) * (0.4f + 0.6f * v.vel); float pn = modSum(7, v, l1, l2); oL += ch[0] * g * (1.f - std::max(0.f, pn)); oR += ch[1] * g * (1.f + std::min(0.f, pn)); }
      L[i] += oL * vol * 0.5f; if (C > 1) R[i] += oR * vol * 0.5f; }
  }
 private: char nm_[NSL][3][24]; Voice v_[NV]; float lfoPh_[2] = {}; uint32_t ageC_ = 0, rng_ = 1; std::vector<int> held_ = [] { std::vector<int> v; v.reserve(64); return v; }(), seq_ = [] { std::vector<int> v; v.reserve(512); return v; }(); std::vector<MidiEvent> out_ = [] { std::vector<MidiEvent> v; v.reserve(4096); return v; }(); int arpClock_ = 0, arpIdx_ = 0, arpOn_ = -1;
};
SONORA_REGISTER("sonora.synth", Synth, "Instrument", "Synth (Wavetable/Subtractive)", true);

// ------------------------------------------------------------------ sonora.fm  (4 operators, 8 algorithms)
class FMSynth : public InstBase {
 public:
  static constexpr int NV = 16;
  FMSynth() {
    add("Algorithm", "", 0, 7, 0, true, 8); add("Feedback", "", 0, 1, 0.2f); add("Volume", "dB", -36, 6, -8); add("Bend Range", "st", 0, 24, 2, true, 25); add("Vel Sens", "", 0, 1, 0.7f); add("LFO Rate", "Hz", 0.1f, 20, 5); add("LFO Pitch", "ct", 0, 100, 0); add("Pan Spread", "", 0, 1, 0.2f);
    static const float rat[4] = {1, 1, 2, 3}, lv[4] = {1, 0.6f, 0.5f, 0.4f}; for (int o = 0; o < 4; ++o) { const char* f[7] = {"Ratio", "Fine", "Level", "Attack", "Decay", "Sustain", "Release"}; for (int k = 0; k < 7; ++k) std::snprintf(nm_[o][k], 24, "Op%d %s", o + 1, f[k]);
      add(nm_[o][0], "x", 0.25f, 16, rat[o]); add(nm_[o][1], "ct", -50, 50, 0); add(nm_[o][2], "", 0, 1, lv[o]); add(nm_[o][3], "s", 0.001f, 4, 0.005f); add(nm_[o][4], "s", 0.01f, 6, o == 0 ? 1.f : 0.5f); add(nm_[o][5], "", 0, 1, o == 0 ? 0.6f : 0.3f); add(nm_[o][6], "s", 0.01f, 8, 0.3f); } }
 protected:
  struct Voice { int note = -1; float vel = 0, ph[4] = {}, fb = 0; ADSR e[4]; uint32_t age = 0; bool gate = false; };
  void allOff() override { for (auto& v : v_) { v.note = -1; v.gate = false; for (auto& e : v.e) { e.st = ADSR::Off; e.v = 0; } } }
  void noteOn(int note, int vel, int) override { Voice* t = nullptr; for (auto& v : v_) if (!anyActive(v)) { t = &v; break; } if (!t) { uint32_t o = ~0u; for (auto& v : v_) if (v.age < o) { o = v.age; t = &v; } }
    *t = Voice(); t->note = note; t->vel = vel / 127.f; t->gate = true; t->age = ++ageC_; for (auto& e : t->e) { e.on(); } }
  void noteOff(int note, int) override { for (auto& v : v_) if (v.gate && v.note == note) { v.gate = false; for (auto& e : v.e) e.off(); } }
  static bool anyActive(const Voice& v) { for (auto& e : v.e) if (e.active()) return true; return false; }
  void render(AudioBuf& a, int from, int to) override {
    static const uint8_t modm[8][4] = {{0b0010, 0b0100, 0b1000, 0}, {0b0110, 0b1100, 0, 0}, {0b1010, 0b0100, 0b1000, 0}, {0b0010, 0b1000, 0b1000, 0}, {0b1110, 0, 0, 0}, {0b1000, 0b1000, 0b1000, 0}, {0b0010, 0, 0, 0}, {0, 0, 0, 0}};
    static const uint8_t car[8] = {0b0001, 0b0001, 0b0001, 0b0101, 0b0001, 0b0111, 0b1101, 0b1111}; static const uint8_t mod2[8][4] = {{0,1,2,3},{0,1,2,3},{0,1,2,3},{0,1,2,3},{0,1,2,3},{0,1,2,3},{0,1,2,3},{0,1,2,3}}; (void)mod2;
    // modm[alg][op] = bitmask of ops that modulate `op`  (alg1: op1<-op2, op2<-op3|op4 ...); carriers = car[alg]
    const int C = chans(a); if (C < 1) return; const int alg = pi(0); const float vol = dB2lin(p(2)), bendSt = bend_ * p(3), fbk = p(1) * 2.f; const uint8_t* mm = modm[alg];
    for (auto& v : v_) { if (!anyActive(v)) continue; for (int o = 0; o < 4; ++o) { int b = 8 + o * 7; v.e[o].set(p(b + 3), p(b + 4), p(b + 5), p(b + 6), sr_); } }
    for (int i = from; i < to; ++i) {
      lfo_ += p(5) / (float)sr_; if (lfo_ >= 1) lfo_ -= 1; float lm = std::sin(2 * kPi * lfo_) * p(6) * 0.01f * (1.f + mod_ * 2.f);
      float oL = 0, oR = 0;
      for (auto& v : v_) { if (!anyActive(v)) continue; float f0 = midi2hz(v.note + bendSt + lm * 1.f), out[4] = {0, 0, 0, 0}, sig = 0;
        float env[4]; for (int o = 0; o < 4; ++o) env[o] = v.e[o].tick();
        for (int o = 3; o >= 0; --o) { int b = 8 + o * 7; float m = 0; for (int k = 0; k < 4; ++k) if (mm[o] & (1 << k)) m += out[k]; if (o == 0 && (alg == 4 || alg == 0)) m += v.fb * fbk;
          float f = f0 * p(b) * std::pow(2.f, p(b + 1) / 1200.f); float lvl = p(b + 2) * env[o] * (1.f - p(4) + p(4) * v.vel); float ph = v.ph[o]; float s = std::sin(2 * kPi * ph + m * 2.f * kPi * 0.5f) * lvl; v.ph[o] += f / (float)sr_; if (v.ph[o] >= 1) v.ph[o] -= 1; out[o] = s; if (o == 0) v.fb = s; if (car[alg] & (1 << o)) sig += s; }
        float pn = ((v.note % 12) / 11.f * 2.f - 1.f) * p(7); oL += sig * (1.f - std::max(0.f, pn)); oR += sig * (1.f + std::min(0.f, pn)); }
      a.ch[0][i] += oL * vol * 0.4f; if (C > 1) a.ch[1][i] += oR * vol * 0.4f; }
  }
 private: char nm_[4][7][24]; Voice v_[NV]; uint32_t ageC_ = 0; float lfo_ = 0;
};
SONORA_REGISTER("sonora.fm", FMSynth, "Instrument", "FM Synth (4-Op)", true);

// ------------------------------------------------------------------ sonora.organ (tonewheel-style)
class Organ : public InstBase {
 public:
  static constexpr int NV = 24;
  Organ() { static const char* db[9] = {"16'", "5 1/3'", "8'", "4'", "2 2/3'", "2'", "1 3/5'", "1 1/3'", "1'"}; static const float dv[9] = {8, 8, 8, 0, 0, 0, 0, 0, 0}; for (int i = 0; i < 9; ++i) { std::snprintf(nm_[i], 24, "Drawbar %s", db[i]); add(nm_[i], "", 0, 8, dv[i], true, 9); }
    add("Percussion", "", 0, 1, 0, true, 2); add("Perc Harmonic", "", 0, 1, 0, true, 2); /*0 2nd 1 3rd*/ add("Perc Decay", "", 0, 1, 0, true, 2); /*fast slow*/ add("Key Click", "", 0, 1, 0.3f); add("Vibrato Depth", "", 0, 1, 0.3f); add("Vibrato Rate", "Hz", 4, 9, 6.5f);
    add("Drive", "dB", 0, 24, 3); add("Volume", "dB", -36, 6, -6); add("Release", "s", 0.005f, 1, 0.03f); }
 protected:
  struct Voice { int note = -1; bool gate = false; float ph[9] = {}, env = 0, perc = 0, click = 0; uint32_t age = 0; };
  void allOff() override { for (auto& v : v_) { v.gate = false; v.note = -1; v.env = 0; } }
  void noteOn(int note, int, int) override { Voice* t = nullptr; for (auto& v : v_) if (v.note < 0) { t = &v; break; } if (!t) { uint32_t o = ~0u; for (auto& v : v_) if (v.age < o) { o = v.age; t = &v; } } *t = Voice(); t->note = note; t->gate = true; t->age = ++ageC_; t->perc = 1.f; t->click = 1.f; }
  void noteOff(int note, int) override { for (auto& v : v_) if (v.gate && v.note == note) v.gate = false; }
  void render(AudioBuf& a, int from, int to) override {
    static const float ratio[9] = {0.5f, 1.5f, 1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 8.f}; const int C = chans(a); const float vol = dB2lin(p(18)), drv = dB2lin(p(17)), rel = std::exp(-1.f / (p(19) * (float)sr_)), atk = 1.f / (0.004f * (float)sr_), pd = std::exp(-1.f / ((pb(11) ? 0.6f : 0.15f) * (float)sr_));
    float lev[9]; for (int k = 0; k < 9; ++k) lev[k] = std::pow(10.f, (p(k) - 8.f) * 3.f / 20.f) * (p(k) > 0.f ? 1.f : 0.f);
    for (int i = from; i < to; ++i) { vib_ += p(16) / (float)sr_; if (vib_ >= 1) vib_ -= 1; float vm = 1.f + std::sin(2 * kPi * vib_) * p(15) * 0.004f; float o = 0;
      for (auto& v : v_) { if (v.note < 0) continue; if (v.gate) v.env = std::min(1.f, v.env + atk); else { v.env *= rel; if (v.env < 1e-4f) { v.note = -1; continue; } } float f0 = midi2hz((float)v.note + bend_ * 2.f) * vm, s = 0;
        for (int k = 0; k < 9; ++k) { if (lev[k] > 0) s += std::sin(2 * kPi * v.ph[k]) * lev[k]; v.ph[k] += f0 * ratio[k] / (float)sr_; if (v.ph[k] >= 1) v.ph[k] -= std::floor(v.ph[k]); }
        if (pb(9)) { float h = std::sin(2 * kPi * v.ph[pb(10) ? 4 : 3] * (pb(10) ? 1.f : 1.f)); s += h * v.perc * 0.8f; v.perc *= pd; }
        if (p(14) > 0) { rng_ = rng_ * 1664525u + 1013904223u; s += ((int32_t)rng_ / 2147483648.f) * v.click * p(14) * 0.5f; v.click *= 0.995f; } o += s * v.env * 0.12f; }
      o = fastTanh(o * drv) / std::max(1.f, drv * 0.5f); o *= vol; for (int c = 0; c < C; ++c) a.ch[c][i] += o; }
  }
 private: char nm_[9][24]; Voice v_[NV]; uint32_t ageC_ = 0, rng_ = 5; float vib_ = 0;
};
SONORA_REGISTER("sonora.organ", Organ, "Instrument", "Organ (Drawbars)", true);
}}
