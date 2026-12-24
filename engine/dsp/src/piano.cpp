// sonora.piano : waveguide (Karplus-Strong + dispersion) piano and modal electric piano
#include "base.h"
#include "inst.h"
namespace sonora { namespace dsp {
class PianoModel : public InstBase {
 public:
  static constexpr int NV = 24, NS = 3;
  enum { TYPE, DECAY, BRIGHT, HARD, DETUNE, REL, WIDTH, BODY, TREM_R, TREM_D, BARK, VOL, BENDR };
  PianoModel() { add("Type", "", 0, 1, 0, true, 2); add("Decay", "s", 0.5f, 20, 7); add("Brightness", "", 0, 1, 0.55f); add("Hardness", "", 0, 1, 0.5f); add("Detune", "ct", 0, 10, 1.5f); add("Release", "s", 0.02f, 3, 0.25f); add("Width", "", 0, 1, 0.5f); add("Body", "", 0, 1, 0.4f);
    add("Tremolo Rate", "Hz", 0.5f, 10, 5); add("Tremolo Depth", "", 0, 1, 0); add("Bark", "", 0, 1, 0.3f); add("Volume", "dB", -36, 6, -4); add("Bend Range", "st", 0, 24, 2, true, 25); }
  void onPrepare() override { for (auto& v : v_) { for (auto& d : v.dl) d.init((int)(sr_ / 20.0) + 16); v.on = false; } for (int c = 0; c < 2; ++c) { body_[c][0].reset(); body_[c][1].reset(); } }
 protected:
  struct Voice { bool on = false, gate = false; int note = 0; float vel = 0, freq = 0; uint32_t age = 0; DelayLine dl[NS]; float lp[NS] = {}, ap[NS][2] = {}, g = 0.99f, a = 0.5f, relG = 1.f, apc = 0; int ns = 1, len = 100; float dly[NS] = {}; double ph[4] = {}; float env[4] = {}, dc[4] = {}, amp[4] = {}; float pan = 0; float t = 0; float lastOut = 0; };
  void allOff() override { for (auto& v : v_) v.on = false; }
  void noteOn(int note, int vel, int) override {
    Voice* t = nullptr; for (auto& v : v_) if (!v.on) { t = &v; break; } if (!t) { uint32_t o = ~0u; for (auto& v : v_) if (v.age < o) { o = v.age; t = &v; } } Voice& v = *t; DelayLine keep[NS]; for (int i = 0; i < NS; ++i) std::swap(keep[i], v.dl[i]);
    v = Voice(); for (int i = 0; i < NS; ++i) std::swap(keep[i], v.dl[i]); v.on = true; v.gate = true; v.note = note; v.vel = vel / 127.f; v.freq = midi2hz((float)note); v.age = ++age_; v.pan = ((note - 60) / 40.f) * p(WIDTH);
    if (pi(TYPE) == 0) {
      v.ns = note < 40 ? 1 : (note < 65 ? 2 : 3); const float T60 = p(DECAY) * std::pow(2.f, -(note - 60) / 30.f); v.g = std::pow(10.f, -3.f / (T60 * v.freq)); v.a = clampf(0.25f + p(BRIGHT) * 0.6f + (v.vel - 0.5f) * p(HARD) * 0.4f, 0.15f, 0.97f); v.apc = clampf(0.0004f * std::pow(v.freq / 100.f, 1.6f), 0.f, 0.45f);
      for (int s = 0; s < v.ns; ++s) { float f = v.freq * std::pow(2.f, ((s - (v.ns - 1) * 0.5f) * p(DETUNE)) / 1200.f); float L = (float)sr_ / f - 1.5f; int Li = std::max(4, (int)L); v.dly[s] = std::max(2.f, L); v.len = Li; v.dl[s].clear();
        // hammer excitation: shaped noise, harder hit -> brighter
        float st = 0, k = clampf(0.15f + v.vel * 0.7f * (0.4f + p(HARD)), 0.1f, 0.95f); for (int i = 0; i < Li; ++i) { rng_ = rng_ * 1664525u + 1013904223u; float n = (int32_t)rng_ / 2147483648.f; st += k * (n - st); float w = std::sin(kPi * (i + 0.5f) / Li); v.dl[s].push(st * w * v.vel * 2.2f); } }
    } else { // EP modal
      static const float ratio[4] = {1.f, 2.f, 5.97f, 9.2f}, amp[4] = {1.f, 0.35f, 0.18f, 0.08f}, dec[4] = {1.f, 0.5f, 0.12f, 0.06f}; const float T = p(DECAY) * 0.5f * std::pow(2.f, -(note - 60) / 24.f);
      for (int k = 0; k < 4; ++k) { v.ph[k] = 0; v.amp[k] = amp[k] * (k >= 2 ? v.vel * v.vel * (0.5f + p(BARK) * 2.f) : 1.f); v.dc[k] = std::exp(-1.f / (std::max(0.02f, T * dec[k]) * (float)sr_)); v.env[k] = 1.f; (void)ratio; } }
  }
  void noteOff(int note, int) override { for (auto& v : v_) if (v.on && v.gate && v.note == note) { v.gate = false; } }
  void render(AudioBuf& a, int from, int to) override {
    const int C = chans(a); if (!C) return; const float vol = dB2lin(p(VOL)), bendR = std::pow(2.f, bend_ * p(BENDR) / 12.f), rg = std::exp(-1.f / (p(REL) * (float)sr_ * 0.25f)); const bool ep = pi(TYPE) == 1;
    static const float ratio[4] = {1.f, 2.f, 5.97f, 9.2f}; const float tr = p(TREM_D);
    if (p(BODY) > 0) { for (int c = 0; c < 2; ++c) { body_[c][0].set(sr_, 110.f, 6.f); body_[c][1].set(sr_, 280.f, 5.f); } }
    for (auto& v : v_) { if (!v.on) continue;
      for (int i = from; i < to; ++i) {
        float y = 0;
        if (!ep) { float damp = v.gate && !sustain_ ? 1.f : (v.gate ? 1.f : rg);  if (!v.gate) v.relG *= rg; float rgn = v.relG;
          for (int s = 0; s < v.ns; ++s) { float o = v.dl[s].read(std::max(2.f, v.dly[s] / bendR)); // loop filter (brightness) + dispersion allpass + loss
            v.lp[s] += v.a * (o - v.lp[s]); float x = v.lp[s]; float c = v.apc; float yy = -c * x + v.ap[s][0]; v.ap[s][0] = x + c * yy; x = yy; yy = -c * x + v.ap[s][1]; v.ap[s][1] = x + c * yy; x = yy;
            v.dl[s].push(undenorm(x * v.g * (v.gate ? 1.f : rg))); y += o; }
          y = y / std::sqrt((float)v.ns) * rgn; if (v.relG < 1e-4f) { v.on = false; break; } }
        else { float rgE = v.gate ? 1.f : rg; if (!v.gate) v.relG *= rg; for (int k = 0; k < 4; ++k) { y += std::sin(2 * kPi * (float)v.ph[k]) * v.amp[k] * v.env[k]; v.ph[k] += v.freq * ratio[k] * bendR / sr_; if (v.ph[k] >= 1) v.ph[k] -= 1; v.env[k] *= v.dc[k]; }
          float drive = 1.f + p(BARK) * v.vel * 3.f; y = fastTanh(y * drive * 0.8f + 0.12f * y * y) * v.relG * 0.8f; if (v.relG < 1e-3f || v.env[0] < 1e-4f) { v.on = false; break; } }
        float gl = (1.f - std::max(0.f, v.pan)), gr = (1.f + std::min(0.f, v.pan)); float tm = ep && tr > 0 ? 1.f - tr * (0.5f + 0.5f * std::sin(2 * kPi * tph_)) : 1.f;
        a.ch[0][i] += y * gl * vol * 0.5f * tm; if (C > 1) a.ch[1][i] += y * gr * vol * 0.5f * (ep && tr > 0 ? 1.f - tr * (0.5f + 0.5f * std::sin(2 * kPi * tph_ + kPi)) : 1.f); } }
    for (int i = from; i < to; ++i) { tph_ += p(TREM_R) / (float)sr_; if (tph_ >= 1) tph_ -= 1; }
    if (p(BODY) > 0) for (int i = from; i < to; ++i) for (int c = 0; c < std::min(C, 2); ++c) { float lp, bp, hp, l2, b2, h2; body_[c][0].tick(a.ch[c][i], lp, bp, hp); body_[c][1].tick(a.ch[c][i], l2, b2, h2); a.ch[c][i] += (bp + b2) * 0.35f * p(BODY); }
  }
 private: Voice v_[NV]; uint32_t age_ = 0, rng_ = 9; float tph_ = 0; SVF body_[2][2];
};
SONORA_REGISTER("sonora.piano", PianoModel, "Instrument", "Piano / Electric Piano (Physical Model)", true);
}}
