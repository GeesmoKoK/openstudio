// Pitch shifter, Harmonizer, Auto-tune (YIN + scale snap), Vocoder
#include "dyn.h"
#include "sonora/dsp_api.h"
#include "sonora/timestretch.h"
namespace sonora { namespace dsp {
std::unique_ptr<TimeStretcher> makePhaseVocoder(); std::unique_ptr<TimeStretcher> makeWsola();
namespace {
// Block-based pitch shifter core wrapping a TimeStretcher at ratio 1.
struct PitchCore {
  std::unique_ptr<TimeStretcher> ts[2]; int nch = 2, q = 1; std::vector<float> in[2], out[2];
  void prepare(double sr, int n, int maxBlock) { nch = n; for (int i = 0; i < 2; ++i) { ts[i] = i ? makePhaseVocoder() : makeWsola(); ts[i]->prepare(sr, nch, maxBlock); ts[i]->setRatio(1.0, 0.0); } for (int c = 0; c < 2; ++c) { in[c].assign(maxBlock, 0.f); out[c].assign(maxBlock, 0.f); } }
  int latency(int quality) const { return ts[quality]->latencySamples(); }
  void reset() { for (auto& t : ts) if (t) t->reset(); }
  // x[c] in place
  void run(float** x, int n, double semis, int quality, bool formant) {
    if (quality != q) { q = quality; ts[q]->reset(); }
    ts[q]->setRatio(1.0, semis); ts[q]->setFormantPreserve(formant);
    const float* ip[2]; float* op[2]; for (int c = 0; c < nch; ++c) { std::memcpy(in[c].data(), x[c], n * 4); ip[c] = in[c].data(); op[c] = out[c].data(); }
    int need = ts[q]->inputRequired(n); // equals n for R=1
    (void)need; ts[q]->process(ip, n, op, n);
    for (int c = 0; c < nch; ++c) std::memcpy(x[c], out[c].data(), n * 4);
  }
};
}
class PitchShifter : public Base {
 public:
  PitchShifter() { add("Semitones", "st", -24, 24, 0); add("Cents", "ct", -100, 100, 0); add("Formant Preserve", "", 0, 1, 0, true, 2); add("Quality", "", 0, 1, 1, true, 2); /*0 low-latency WSOLA 1 phase vocoder*/ add("Mix", "%", 0, 100, 100); }
  void onPrepare() override { core_.prepare(sr_, 2, maxBlock_); for (auto& d : dry_) d.init((int)(0.3 * sr_)); }
  void reset() override { core_.reset(); for (auto& d : dry_) d.clear(); }
  int latencySamples() const override { return core_.ts[0] ? core_.latency(pi(3)) : 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes; const int C = std::min(a.nch, 2); if (!C) return; if (C != core_.nch) { /* mono: run channel 0 only */ }
    float* ch[2] = {a.ch[0], a.ch[C - 1]}; float tmp[2][4096]; const float mix = p(4) * 0.01f; const int lat = latencySamples();
    for (int off = 0; off < N; off += std::min(4096, maxBlock_)) { int n = std::min(std::min(4096, maxBlock_), N - off); float* pp[2] = {tmp[0], tmp[1]}; for (int c = 0; c < 2; ++c) std::memcpy(tmp[c], ch[c] + off, n * 4);
      for (int i = 0; i < n; ++i) { dry_[0].push(tmp[0][i]); dry_[1].push(tmp[1][i]); }
      core_.run(pp, n, p(0) + p(1) * 0.01, pi(3), pb(2));
      for (int i = 0; i < n; ++i) { float d0 = dry_[0].tap(n - 1 - i + lat), d1 = dry_[1].tap(n - 1 - i + lat); ch[0][off + i] = d0 * (1 - mix) + tmp[0][i] * mix; if (C > 1) ch[1][off + i] = d1 * (1 - mix) + tmp[1][i] * mix; } }
  }
 private: PitchCore core_; DelayLine dry_[2];
};
SONORA_REGISTER("sonora.pitch", PitchShifter, "Pitch", "Pitch Shifter", false);

class Harmonizer : public Base {
 public:
  static constexpr int V = 4;
  Harmonizer() { add("Dry Level", "dB", -60, 6, 0); add("Quality", "", 0, 1, 1, true, 2); add("Formant Preserve", "", 0, 1, 1, true, 2);
    static const float ds[V] = {4, 7, -5, 12}; for (int v = 0; v < V; ++v) { std::snprintf(nm_[v][0], 24, "V%d Enable", v + 1); std::snprintf(nm_[v][1], 24, "V%d Semitones", v + 1); std::snprintf(nm_[v][2], 24, "V%d Cents", v + 1); std::snprintf(nm_[v][3], 24, "V%d Level", v + 1); std::snprintf(nm_[v][4], 24, "V%d Pan", v + 1);
      add(nm_[v][0], "", 0, 1, v < 2 ? 1.f : 0.f, true, 2); add(nm_[v][1], "st", -24, 24, ds[v]); add(nm_[v][2], "ct", -100, 100, 0); add(nm_[v][3], "dB", -60, 6, -6); add(nm_[v][4], "", -1, 1, v % 2 ? 0.6f : -0.6f); } }
  void onPrepare() override { for (auto& c : core_) c.prepare(sr_, 1, maxBlock_); for (auto& d : dry_) d.init((int)(0.3 * sr_)); }
  void reset() override { for (auto& c : core_) c.reset(); for (auto& d : dry_) d.clear(); }
  int latencySamples() const override { return core_[0].ts[0] ? core_[0].latency(pi(1)) : 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return; const int lat = latencySamples(); float mono[4096], v[4096], oL[4096], oR[4096];
    for (int off = 0; off < N; off += std::min(4096, maxBlock_)) { int n = std::min(std::min(4096, maxBlock_), N - off);
      for (int i = 0; i < n; ++i) { mono[i] = C > 1 ? 0.5f * (a.ch[0][off + i] + a.ch[1][off + i]) : a.ch[0][off + i]; dry_[0].push(a.ch[0][off + i]); dry_[1].push(a.ch[C - 1][off + i]); oL[i] = oR[i] = 0; }
      for (int k = 0; k < V; ++k) { int b = 3 + k * 5; if (!pb(b)) continue; float* pv[1] = {v}; std::memcpy(v, mono, n * 4); core_[k].run(pv, n, p(b + 1) + p(b + 2) * 0.01, pi(1), pb(2)); float g = dB2lin(p(b + 3)), pan = p(b + 4), gl = std::cos((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f, gr = std::sin((pan * 0.5f + 0.5f) * kPi * 0.5f) * 1.4142f; for (int i = 0; i < n; ++i) { oL[i] += v[i] * g * gl * 0.7f; oR[i] += v[i] * g * gr * 0.7f; } }
      float dg2 = dB2lin(p(0)); for (int i = 0; i < n; ++i) { a.ch[0][off + i] = dry_[0].tap(n - 1 - i + lat) * dg2 + oL[i]; if (C > 1) a.ch[1][off + i] = dry_[1].tap(n - 1 - i + lat) * dg2 + oR[i]; } }
  }
 private: char nm_[V][5][24]; PitchCore core_[V]; DelayLine dry_[2];
};
SONORA_REGISTER("sonora.harmonizer", Harmonizer, "Pitch", "Harmonizer", false);

// ------------------------------------------------------------------ Auto-tune
class AutoTune : public Base, public FeedSource {
 public:
  enum { KEY, SCALE, SPEED, AMOUNT, FORMANT, FMIN, FMAX, A4, QUALITY, MIX, HOLD, NOTE0 };
  AutoTune() { add("Key", "", 0, 11, 0, true, 12); add("Scale", "", 0, 9, 0, true, 10); /*0 chromatic 1 major 2 minor 3 harm.minor 4 pent.maj 5 pent.min 6 dorian 7 mixolydian 8 blues 9 custom*/ add("Retune Speed", "ms", 0, 500, 40); add("Amount", "%", 0, 100, 100); add("Formant Preserve", "", 0, 1, 1, true, 2);
    add("Min Freq", "Hz", 50, 400, 80); add("Max Freq", "Hz", 300, 2000, 1000); add("Reference A4", "Hz", 415, 466, 440); add("Quality", "", 0, 1, 0, true, 2); add("Mix", "%", 0, 100, 100); add("Hold", "ct", 0, 100, 20);
    static const char* nn[12] = {"Note C", "Note C#", "Note D", "Note D#", "Note E", "Note F", "Note F#", "Note G", "Note G#", "Note A", "Note A#", "Note B"}; for (int i = 0; i < 12; ++i) add(nn[i], "", 0, 1, 1, true, 2); }
  void onPrepare() override { core_.prepare(sr_, 1, maxBlock_); dec_ = std::max(1, (int)std::lround(sr_ / 12000.0)); dsr_ = sr_ / dec_; for (auto& d : dry_) d.init((int)(0.3 * sr_)); reset(); }
  void reset() override { core_.reset(); for (auto& d : dry_) d.clear(); std::memset(ring_, 0, sizeof ring_); shift_ = 0; wp_ = 0; cnt_ = 0; acc_ = 0; dc_ = 0; lp_ = 0; lastNote_ = -1; }
  int latencySamples() const override { return core_.ts[0] ? core_.latency(pi(QUALITY)) : 0; }
  static bool inScale(int scale, int deg, const AutoTune* self) {
    static const int sc[9][12] = {{1,1,1,1,1,1,1,1,1,1,1,1},{1,0,1,0,1,1,0,1,0,1,0,1},{1,0,1,1,0,1,0,1,1,0,1,0},{1,0,1,1,0,1,0,1,1,0,0,1},{1,0,1,0,1,0,0,1,0,1,0,0},{1,0,0,1,0,1,0,1,0,0,1,0},{1,0,1,1,0,1,0,1,0,1,1,0},{1,0,1,0,1,1,0,1,0,1,1,0},{1,0,0,1,0,1,1,1,0,0,1,0}};
    return scale < 9 ? sc[scale][deg] != 0 : self->p(NOTE0 + deg) > 0.5f; }
  float snap(float m) const { // m = fractional midi; returns target midi
    int key = pi(KEY), sc = pi(SCALE); int base = (int)std::floor(m + 0.5f); float best = 1e9f, bt = base;
    for (int d = -3; d <= 3; ++d) { int n = base + d; int deg = ((n - key) % 12 + 12) % 12; if (!inScale(sc, deg, this)) continue; float e = std::fabs(m - n); if (e < best) { best = e; bt = (float)n; } }
    return bt; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return; const int lat = latencySamples(); float mono[4096], v[4096];
    for (int off = 0; off < N; off += std::min(4096, maxBlock_)) { int n = std::min(std::min(4096, maxBlock_), N - off);
      for (int i = 0; i < n; ++i) { float x = C > 1 ? 0.5f * (a.ch[0][off + i] + a.ch[1][off + i]) : a.ch[0][off + i]; mono[i] = x; dry_[0].push(a.ch[0][off + i]); dry_[1].push(a.ch[C - 1][off + i]); detectFeed(x); }
      // smooth shift toward target once per block
      float blockMs = n * 1000.f / (float)sr_, tau = std::max(p(SPEED), 0.1f), k = 1.f - std::exp(-blockMs / tau); if (p(SPEED) < 1.f) k = 1.f; shift_ += k * (target_ * p(AMOUNT) * 0.01f - shift_);
      float* pv[1] = {v}; std::memcpy(v, mono, n * 4); core_.run(pv, n, shift_, pi(QUALITY), pb(FORMANT)); float mix = p(MIX) * 0.01f;
      for (int i = 0; i < n; ++i) { a.ch[0][off + i] = dry_[0].tap(n - 1 - i + lat) * (1 - mix) + v[i] * mix; if (C > 1) a.ch[1][off + i] = dry_[1].tap(n - 1 - i + lat) * (1 - mix) + v[i] * mix; } }
    float fv[3] = {f0_, target_, shift_}; fd_.put(fv, 3);
  }
  int feedCount() const override { return 1; } const char* feedName(int) const override { return "detected_hz,correction_semitones_target,correction_semitones_applied"; } int readFeed(int, float* o, int c) const override { return fd_.get(o, std::min(c, 3)); }
 private:
  void detectFeed(float x) { // decimate (boxcar+lp) into a 1024 ring, analyse every 256 decimated... hop ~ 20 ms
    lp_ += 0.5f * (x - lp_); acc_ += lp_; if (++dcnt_ < dec_) return; dcnt_ = 0; ring_[wp_ & 2047] = acc_ / dec_; acc_ = 0; ++wp_; if (++cnt_ < 128) return; cnt_ = 0;
    float w[1024]; for (int i = 0; i < 1024; ++i) w[i] = ring_[(wp_ - 1024 + i) & 2047]; double e = 0; for (float f : w) e += f * f; float conf = 0, f = 0; if (e / 1024 > 2.5e-5) f = detectPitchYin(w, 1024, dsr_, &conf, p(FMIN), std::min(p(FMAX), (float)dsr_ / 4));
    if (f > 0 && conf > 0.6f) { f0_ = f; float m = 69.f + 12.f * std::log2(f / p(A4)); float t = snap(m); if (lastNote_ >= 0 && std::fabs(m - lastNote_) * 100.f < p(HOLD) + 50.f && std::fabs(lastNote_ - m) < 0.75f) t = lastNote_; lastNote_ = t; target_ = t - m; } else { f0_ = 0; target_ = 0; lastNote_ = -1; } }
  PitchCore core_; DelayLine dry_[2]; float ring_[2048] = {}, shift_ = 0, target_ = 0, f0_ = 0, lastNote_ = -1, acc_ = 0, dc_ = 0, lp_ = 0; long wp_ = 0; int cnt_ = 0, dec_ = 4, dcnt_ = 0; double dsr_ = 12000; Feed<3> fd_;
};
SONORA_REGISTER("sonora.autotune", AutoTune, "Pitch", "Pitch Corrector", false);

// ------------------------------------------------------------------ Vocoder
class Vocoder : public Base {
 public:
  static constexpr int MB = 32;
  Vocoder() { add("Bands", "", 8, 32, 16, true, 25); add("Low Freq", "Hz", 60, 400, 100); add("High Freq", "Hz", 3000, 14000, 9000); add("Bandwidth", "", 0.5f, 4, 1.5f); add("Formant Shift", "st", -12, 12, 0); add("Attack", "ms", 0.5f, 50, 3); add("Release", "ms", 2, 300, 30);
    add("Carrier", "", 0, 2, 0, true, 3); /*0 internal saw 1 external (sidechain) 2 noise*/ add("Pitch", "st", 24, 84, 48); add("Sibilance", "dB", -60, 0, -24); add("Dry", "dB", -60, 6, -60); add("Wet", "dB", -24, 12, 0); add("Detune", "ct", 0, 50, 8); }
  void reset() override { for (auto& s : an_) for (auto& x : s) { x[0].reset(); x[1].reset(); } for (auto& s : sy_) for (auto& x : s) { x[0].reset(); x[1].reset(); } for (auto& e : env_) e = 0; std::memset(ph_, 0, sizeof ph_); nn_ = -1; held_ = 0; hp_.reset(); }
  void process(AudioBuf& a, const AudioBuf* sc, const MidiBuf& mi, MidiBuf&, const TransportInfo&) override {
    DenormGuard dg; const int N = a.nframes, C = std::min(chans(a), 2); if (!C) return; const int nb = pi(0); const bool ext = pi(7) == 1 && sc && sc->nch > 0, noise = pi(7) == 2;
    const float ac = std::exp(-1.f / (p(5) * 0.001f * (float)sr_)), rc = std::exp(-1.f / (p(6) * 0.001f * (float)sr_)), fs = std::pow(2.f, p(4) / 12.f), q = 1.f / (p(3) * 0.35f + 0.2f) * 2.f, wet = dB2lin(p(11)), dry = dB2lin(p(10)), sib = dB2lin(p(9));
    for (int b = 0; b < nb; ++b) { float f = p(1) * std::pow(p(2) / p(1), (float)b / std::max(1, nb - 1)), fq = q * std::sqrt((float)nb / 16.f) * 2.f; for (int s = 0; s < 2; ++s) { an_[b][0][s].set(sr_, f, fq); sy_[b][0][s].set(sr_, clampf(f * fs, 40.f, (float)sr_ * 0.45f), fq); } }
    hp_.set(sr_, 6000.f, 0.7f); int ev = 0;
    for (int i = 0; i < N; ++i) {
      while (ev < mi.n && mi.ev[ev].frame <= (uint32_t)i) { auto& e = mi.ev[ev++]; int st = e.status & 0xF0; if (st == 0x90 && e.d2) { nn_ = e.d1; held_++; } else if (st == 0x80 || (st == 0x90 && !e.d2)) { if (held_ > 0) --held_; if (!held_) nn_ = -1; } }
      float m = C > 1 ? 0.5f * (a.ch[0][i] + a.ch[1][i]) : a.ch[0][i]; float car = 0;
      if (ext) car = sc->nch > 1 ? 0.5f * (sc->ch[0][i] + sc->ch[1][i]) : sc->ch[0][i]; else if (noise) { rng_ = rng_ * 1664525u + 1013904223u; car = ((int32_t)rng_) / 2147483648.f; }
      else { float f0 = midi2hz(nn_ >= 0 ? (float)nn_ : p(8)); for (int k = 0; k < 3; ++k) { float f = f0 * std::pow(2.f, (k - 1) * p(12) / 1200.f); ph_[k] += f / (float)sr_; if (ph_[k] >= 1) ph_[k] -= 1; car += (2 * ph_[k] - 1) * 0.33f; } if (nn_ < 0 && false) car = 0; }
      float out = 0;
      for (int b = 0; b < nb; ++b) { float lp, bp, hp, l2, b2, h2; an_[b][0][0].tick(m, lp, bp, hp); an_[b][0][1].tick(bp, l2, b2, h2); float e = std::fabs(b2 * 2.f); env_[b] = e > env_[b] ? ac * (env_[b] - e) + e : rc * (env_[b] - e) + e;
        sy_[b][0][0].tick(car, lp, bp, hp); sy_[b][0][1].tick(bp, l2, b2, h2); out += b2 * env_[b] * 2.f; }
      float l, bp, hp; hp_.tick(m, l, bp, hp); rng_ = rng_ * 1664525u + 1013904223u; float sb = hp * std::fabs(((int32_t)rng_) / 2147483648.f) * sib * 2.f;
      float y = (out * 0.5f + sb) * wet; for (int c = 0; c < C; ++c) a.ch[c][i] = y + a.ch[c][i] * dry;
    }
  }
 private: SVF an_[MB][1][2], sy_[MB][1][2]; float env_[MB] = {}, ph_[3] = {}; SVF hp_; int nn_ = -1, held_ = 0; uint32_t rng_ = 99;
};
SONORA_REGISTER("sonora.vocoder", Vocoder, "Pitch", "Vocoder", false);
}}
