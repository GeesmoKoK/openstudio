// Instrument base: MIDI dispatch, sustain pedal, pitch bend, mod wheel; sub-block rendering between events.
#pragma once
#include "dyn.h"
namespace sonora { namespace dsp {
class InstBase : public Base {
 public:
  void process(AudioBuf& a, const AudioBuf* sc, const MidiBuf& mi, MidiBuf& mo, const TransportInfo& t) override {
    DenormGuard dg; (void)sc; (void)mo; const int N = a.nframes; for (int c = 0; c < chans(a); ++c) std::fill(a.ch[c], a.ch[c] + N, 0.f);
    tr_ = t; beginBlock(); const MidiEvent* ev = mi.ev; int n = mi.n; if (preMidi(mi, N, t, ev, n)) {}
    int pos = 0;
    for (int i = 0; i < n; ++i) { int f = std::min<int>(ev[i].frame, N); if (f > pos) { render(a, pos, f); pos = f; } handle(ev[i]); }
    if (pos < N) render(a, pos, N);
  }
  void reset() override { allOff(); bend_ = 0; mod_ = 0; sustain_ = false; std::memset(sus_, 0, sizeof sus_); onResetInst(); }
 protected:
  virtual void beginBlock() {}
  virtual bool preMidi(const MidiBuf&, int, const TransportInfo&, const MidiEvent*&, int&) { return false; }
  virtual void render(AudioBuf& a, int from, int to) = 0;
  virtual void noteOn(int note, int vel, int ch) = 0; virtual void noteOff(int note, int ch) = 0; virtual void allOff() = 0; virtual void onResetInst() {}
  virtual void cc(int c, int v) { (void)c; (void)v; }
  float bend_ = 0 /* -1..1 */, mod_ = 0, after_ = 0; bool sustain_ = false; bool sus_[128] = {}; TransportInfo tr_{};
  void handle(const MidiEvent& e) {
    const int st = e.status & 0xF0, ch = e.status & 0xF;
    if (st == 0x90 && e.d2) { sus_[e.d1 & 127] = false; noteOn(e.d1, e.d2, ch); }
    else if (st == 0x80 || (st == 0x90 && !e.d2)) { if (sustain_) sus_[e.d1 & 127] = true; else noteOff(e.d1, ch); }
    else if (st == 0xE0) bend_ = (((e.d2 << 7) | e.d1) - 8192) / 8192.f;
    else if (st == 0xD0) after_ = e.d1 / 127.f;
    else if (st == 0xB0) {
      if (e.d1 == 64) { bool s = e.d2 >= 64; if (sustain_ && !s) for (int k = 0; k < 128; ++k) if (sus_[k]) { sus_[k] = false; noteOff(k, ch); } sustain_ = s; }
      else if (e.d1 == 1) mod_ = e.d2 / 127.f; else if (e.d1 == 120 || e.d1 == 123) { allOff(); std::memset(sus_, 0, sizeof sus_); } else cc(e.d1, e.d2);
    }
  }
};
struct ADSR {
  enum St { Off, Att, Dec, Sus, Rel } st = Off; float v = 0, a = 0.001f, d = 0.1f, s = 0.7f, r = 0.2f, sr = 48000;
  float ac = 0, dc = 0, rc = 0;
  void set(float aS, float dS, float sL, float rS, double srate) { s = sL; sr = (float)srate; ac = 1.f / std::max(1.f, aS * sr); dc = std::exp(-4.6f / std::max(1.f, dS * sr)); rc = std::exp(-4.6f / std::max(1.f, rS * sr)); }
  void on() { st = Att; } void off() { if (st != Off) st = Rel; }
  inline float tick() {
    switch (st) { case Att: v += ac; if (v >= 1.f) { v = 1.f; st = Dec; } break; case Dec: v = s + (v - s) * dc; if (std::fabs(v - s) < 1e-5f) { v = s; st = Sus; } break; case Sus: v = s; break;
      case Rel: v *= rc; if (v < 1e-5f) { v = 0; st = Off; } break; default: v = 0; }
    return v; }
  bool active() const { return st != Off; }
};
}}
