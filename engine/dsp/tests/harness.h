#pragma once
#include "base.h"
#include "sonora/dsp_api.h"
#include <cstdio>
#include <functional>
#include <map>
#include <string>
using namespace sonora;
extern int g_fail; extern int g_pass;
#define CHECK(cond, ...) do { if (cond) { ++g_pass; } else { ++g_fail; std::printf("  FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
struct Buf {
  int nch, n; std::vector<std::vector<float>> d;
  Buf(int c, int frames) : nch(c), n(frames), d(c, std::vector<float>(frames, 0.f)) {}
  AudioBuf view(int off = 0, int len = -1) { AudioBuf a{}; a.nch = nch; a.nframes = len < 0 ? n - off : len; for (int c = 0; c < nch; ++c) a.ch[c] = d[c].data() + off; return a; }
};
inline std::unique_ptr<Processor> mk(const char* id, double sr = 48000, int blk = 512) {
  auto p = ProcessorRegistry::create(id); if (!p) { std::printf("  FAIL create %s\n", id); ++g_fail; return nullptr; } p->prepare(sr, blk); return p;
}
inline int pid(Processor& p, const char* name) { for (int i = 0; i < p.paramCount(); ++i) if (std::string(p.paramInfo(i).name) == name) return i; std::printf("  FAIL no param %s\n", name); ++g_fail; return 0; }
inline void setp(Processor& p, const char* name, float v) { p.setParam(pid(p, name), v); }
inline TransportInfo tinfo(double bpm = 120) { TransportInfo t{}; t.bpm = bpm; t.tsNum = 4; t.tsDen = 4; t.playing = true; return t; }
// run processor over whole buffer in blocks
inline void runProc(Processor& p, Buf& b, int blk = 512, const AudioBuf* sc = nullptr, const MidiBuf* mi = nullptr, double bpm = 120) {
  MidiEvent none[1]; MidiBuf empty{none, 0, 0}; MidiEvent oe[64]; MidiBuf mo{oe, 0, 64}; TransportInfo t = tinfo(bpm);
  for (int off = 0; off < b.n; off += blk) { int len = std::min(blk, b.n - off); AudioBuf a = b.view(off, len); mo.n = 0; t.ppq = (double)off / 48000 * bpm / 60; p.process(a, sc, mi ? *mi : empty, mo, t); }
}
inline void sine(Buf& b, float hz, float amp, double sr = 48000) { for (int c = 0; c < b.nch; ++c) for (int i = 0; i < b.n; ++i) b.d[c][i] = amp * std::sin(2 * M_PI * hz * i / sr); }
inline double rms(const std::vector<float>& v, int a, int b2) { double s = 0; for (int i = a; i < b2; ++i) s += (double)v[i] * v[i]; return std::sqrt(s / std::max(1, b2 - a)); }
inline double peak(const std::vector<float>& v, int a, int b2) { double s = 0; for (int i = a; i < b2; ++i) s = std::max(s, (double)std::fabs(v[i])); return s; }
inline double db(double x) { return 20 * std::log10(std::max(x, 1e-12)); }
// magnitude (dB) of a given frequency via single-bin DFT with Hann window over [a,b)
inline double binDb(const std::vector<float>& v, int a, int b2, double hz, double sr = 48000) {
  double re = 0, im = 0, wsum = 0; int n = b2 - a; for (int i = 0; i < n; ++i) { double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / n); double ph = 2 * M_PI * hz * (a + i) / sr; re += v[a + i] * w * std::cos(ph); im -= v[a + i] * w * std::sin(ph); wsum += w; }
  return db(2 * std::sqrt(re * re + im * im) / wsum);
}
inline double thd(const std::vector<float>& v, int a, int b2, double f0, double sr = 48000) {
  double f = std::pow(10, binDb(v, a, b2, f0, sr) / 20), h = 0; for (int k = 2; k <= 10 && f0 * k < sr * 0.45; ++k) { double m = std::pow(10, binDb(v, a, b2, f0 * k, sr) / 20); h += m * m; } return std::sqrt(h) / f;
}
bool stateRoundtrip(const char* id);
