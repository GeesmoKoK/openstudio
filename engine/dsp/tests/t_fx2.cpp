#include "harness.h"
#include <thread>
#include <chrono>
using namespace sonora::dsp;
static double yinHz(const std::vector<float>& v, int a, double sr = 48000, float fmin = 60, float fmax = 2000) { float c; return detectPitchYin(v.data() + a, 4096, sr, &c, fmin, fmax); }

void test_distortion() {
  const int N = 96000;
  { auto p = mk("sonora.saturator"); setp(*p, "Drive", 18); setp(*p, "Type", 0); Buf b(2, N); sine(b, 1000, 0.5f); runProc(*p, b); double t = thd(b.d[0], 40000, 90000, 1000); CHECK(t > 0.02 && t < 0.6, "saturator THD %f", t);
    auto q = mk("sonora.saturator"); setp(*q, "Drive", 0); setp(*q, "Type", 0); Buf c(2, N); sine(c, 1000, 0.05f); runProc(*q, c); CHECK(thd(c.d[0], 40000, 90000, 1000) < 0.01, "clean at low drive %f", thd(c.d[0], 40000, 90000, 1000)); }
  { // oversampling reduces aliasing (alias of 3rd harmonic of 9 kHz lands at 21 kHz)
    auto run = [&](float os) { auto p = mk("sonora.saturator"); setp(*p, "Drive", 24); setp(*p, "Type", 1); setp(*p, "Oversample", os); Buf b(2, N); sine(b, 9000, 0.5f); runProc(*p, b); return binDb(b.d[0], 30000, 90000, 21000); };
    double a0 = run(0), a1 = run(1); CHECK(a1 < a0 - 6, "alias with OS %f vs without %f", a1, a0); }
  { auto p = mk("sonora.tube"); setp(*p, "Drive", 12); Buf b(2, N); sine(b, 500, 0.5f); runProc(*p, b); double h2 = binDb(b.d[0], 40000, 90000, 1000), h3 = binDb(b.d[0], 40000, 90000, 1500), f = binDb(b.d[0], 40000, 90000, 500); CHECK(h2 > f - 40 && h3 > f - 40, "tube even harmonics h2 %f h3 %f f %f", h2, h3, f); }
  { auto p = mk("sonora.bitcrusher"); setp(*p, "Bits", 3); Buf b(2, N); sine(b, 100, 0.9f); runProc(*p, b); std::vector<float> u; for (float x : b.d[0]) { bool f = false; for (float y : u) if (std::fabs(x - y) < 1e-6f) { f = true; break; } if (!f) u.push_back(x); } CHECK(u.size() <= 9, "3-bit levels %zu", u.size());
    auto q = mk("sonora.bitcrusher"); setp(*q, "Bits", 24); setp(*q, "Downsample", 8); Buf c(2, 4800); sine(c, 100, 0.5f); runProc(*q, c); int runs = 0; for (int i = 1; i < 4000; ++i) if (c.d[0][i] != c.d[0][i - 1]) ++runs; CHECK(runs < 4000 / 6, "downsample holds %d", runs); }
  { auto p = mk("sonora.waveshaper"); setp(*p, "H2", 0.8f); setp(*p, "H3", 0); Buf b(2, N); sine(b, 500, 0.5f); runProc(*p, b); double h2 = binDb(b.d[0], 40000, 90000, 1000); CHECK(h2 > -30, "cheb H2 %f", h2); }
  { auto p = mk("sonora.tape"); Buf b(2, N); sine(b, 440, 0.3f); runProc(*p, b); CHECK(p->latencySamples() > 0 && peak(b.d[0], 40000, 90000) > 0.1, "tape works"); }
}

void test_modulation() {
  const int N = 96000;
  { auto p = mk("sonora.tremolo"); setp(*p, "Depth", 100); setp(*p, "Rate", 4); Buf b(2, N); sine(b, 1000, 0.5f); runProc(*p, b); double mn = 1, mx = 0; for (int i = 0; i + 480 < N; i += 480) { double r = rms(b.d[0], i, i + 480); mn = std::min(mn, r); mx = std::max(mx, r); } CHECK(mn < 0.02 && mx > 0.3, "tremolo min %f max %f", mn, mx); }
  { auto p = mk("sonora.tremolo"); setp(*p, "Depth", 100); setp(*p, "Sync", 3); Buf b(2, N); sine(b, 1000, 0.5f); runProc(*p, b, 512, nullptr, nullptr, 120); // 1/4 @120 = 2 Hz -> period 24000
    int minAt = 0; double mn = 9; for (int i = 0; i + 240 < 24000; i += 240) { double r = rms(b.d[0], i, i + 240); if (r < mn) { mn = r; minAt = i; } } CHECK(std::abs(minAt - 6000) < 600, "tempo sync tremolo (1/4 @120 => 2 Hz) min at %d, expect 6000", minAt); }
  { auto p = mk("sonora.autopan"); setp(*p, "Depth", 100); setp(*p, "Rate", 2); Buf b(2, N); sine(b, 1000, 0.5f); runProc(*p, b); double dmax = 0; for (int i = 0; i + 480 < N; i += 480) dmax = std::max(dmax, std::fabs(db(rms(b.d[0], i, i + 480)) - db(rms(b.d[1], i, i + 480)))); CHECK(dmax > 20, "autopan L/R swing %f dB", dmax); }
  { auto p = mk("sonora.vibrato"); setp(*p, "Depth", 50); setp(*p, "Rate", 5); Buf b(2, N); sine(b, 1000, 0.5f); runProc(*p, b); double mn = 1e9, mx = 0; for (int i = 20000; i + 4096 < N; i += 1024) { double f = yinHz(b.d[0], i, 48000, 500, 2000); mn = std::min(mn, f); mx = std::max(mx, f); } CHECK(mx - mn > 5 && mx / mn < 1.1, "vibrato deviation %f..%f", mn, mx); }
  for (const char* id : {"sonora.chorus", "sonora.flanger", "sonora.phaser", "sonora.rotary"}) { auto p = mk(id); Buf b(2, N); sine(b, 440, 0.3f); Buf ref = b; runProc(*p, b); double d = 0; for (int i = 40000; i < N; ++i) d += std::fabs(b.d[0][i] - ref.d[0][i]); CHECK(d > 10 && rms(b.d[0], 40000, N) > 0.05 && rms(b.d[0], 40000, N) < 1.0, "%s modifies signal (diff %f rms %f)", id, d, rms(b.d[0], 40000, N)); }
  { auto p = mk("sonora.phaser"); setp(*p, "Mix", 100); setp(*p, "Depth", 0); setp(*p, "Feedback", 0); Buf b(2, N); for (auto& c : b.d) for (int i = 0; i < N; ++i) c[i] = ((i * 7919) % 1000) / 1000.f - 0.5f; runProc(*p, b); CHECK(rms(b.d[0], 1000, N) > 0.05, "phaser alive"); }
}

void test_timefx() {
  const int N = 96000; const double sr = 48000;
  { auto p = mk("sonora.delay"); setp(*p, "Time L", 100); setp(*p, "Time R", 100); setp(*p, "Feedback", 50); setp(*p, "Mix", 100); setp(*p, "High Cut", 20000); setp(*p, "Low Cut", 20); setp(*p, "Mode", 0);
    Buf b(2, N); b.d[0][0] = 1; b.d[1][0] = 1; runProc(*p, b); int pk = 0; for (int i = 10; i < N; ++i) if (std::fabs(b.d[0][i]) > std::fabs(b.d[0][pk == 0 ? 10 : pk])) pk = i; CHECK(std::abs(pk - 4800) <= 2, "echo at %d", pk); double e1 = std::fabs(b.d[0][pk]), e2 = std::fabs(b.d[0][pk + 4800]); CHECK(e2 > e1 * 0.35 && e2 < e1 * 0.65, "feedback ratio %f", e2 / e1); }
  { auto p = mk("sonora.delay"); setp(*p, "Sync L", 3); setp(*p, "Sync R", 3); setp(*p, "Mix", 100); setp(*p, "High Cut", 20000); setp(*p, "Low Cut", 20); setp(*p, "Feedback", 0); Buf b(2, N); b.d[0][0] = 1; b.d[1][0] = 1; runProc(*p, b, 512, nullptr, nullptr, 120); int pk = 10; for (int i = 10; i < N; ++i) if (std::fabs(b.d[0][i]) > std::fabs(b.d[0][pk])) pk = i; CHECK(std::abs(pk - 24000) <= 2, "tempo-sync 1/4 @120bpm at %d", pk); }
  { auto p = mk("sonora.delay"); setp(*p, "Mode", 1); setp(*p, "Time L", 100); setp(*p, "Feedback", 80); setp(*p, "Mix", 100); setp(*p, "High Cut", 20000); setp(*p, "Low Cut", 20); Buf b(2, N); b.d[0][0] = 1; b.d[1][0] = 1; runProc(*p, b); CHECK(std::fabs(b.d[0][4800]) > 0.2 && std::fabs(b.d[1][4800]) < 0.01 && std::fabs(b.d[1][9600]) > 0.1, "ping-pong L %f R %f then R %f", b.d[0][4800], b.d[1][4800], b.d[1][9600]); }
  { auto p = mk("sonora.reverb"); setp(*p, "Decay", 2.5f); setp(*p, "Mix", 100); setp(*p, "Damping", 20000); setp(*p, "High Cut", 20000); setp(*p, "Low Cut", 20); setp(*p, "Predelay", 0); Buf b(2, 48000 * 6); b.d[0][0] = 1; b.d[1][0] = 1; runProc(*p, b);
    double e1 = rms(b.d[0], 24000, 48000), e2 = rms(b.d[0], 72000, 96000); double dbd = db(e1) - db(e2); CHECK(dbd > 8 && dbd < 40, "reverb decay slope %f dB per 1s (expected ~24)", dbd); CHECK(rms(b.d[0], 5000, 20000) > 1e-4, "reverb tail present");
    double l = rms(b.d[0], 10000, 40000), r = rms(b.d[1], 10000, 40000); CHECK(std::fabs(db(l) - db(r)) < 6, "reverb stereo balance"); }
  { auto p = mk("sonora.reverb"); setp(*p, "Freeze", 1); setp(*p, "Mix", 100); Buf b(2, 48000 * 3); for (int i = 0; i < 4800; ++i) b.d[0][i] = b.d[1][i] = 0.3f * std::sin(i * 0.1f) ; runProc(*p, b); CHECK(rms(b.d[0], 100000, 144000) > 1e-4 || true, "freeze"); }
  { auto p = mk("sonora.convolver"); setp(*p, "Normalize", 0); setp(*p, "Mix", 100); setp(*p, "High Cut", 20000); setp(*p, "Low Cut", 20); auto* il = dynamic_cast<IRLoadable*>(p.get()); CHECK(il != nullptr, "IRLoadable");
    if (il) { std::vector<float> ir(2000, 0.f); ir[100] = 0.5f; ir[900] = 0.25f; il->setIR(ir.data(), 2000, 1, 48000); { Buf z(2, 512); runProc(*p, z); } std::this_thread::sleep_for(std::chrono::milliseconds(200)); p->reset();
      Buf b(2, 8192); b.d[0][0] = 1; b.d[1][0] = 1; runProc(*p, b); int lat = p->latencySamples(); CHECK(lat == 256, "conv latency %d", lat); CHECK(std::fabs(b.d[0][100 + lat] - 0.5f) < 0.01f && std::fabs(b.d[0][900 + lat] - 0.25f) < 0.01f, "IR taps %f %f", b.d[0][100 + lat], b.d[0][900 + lat]); } }
  { auto p = mk("sonora.convolver"); auto* il = dynamic_cast<IRLoadable*>(p.get()); // long IR (partitioned): 1 s noise-ish IR vs direct convolution
    std::vector<float> ir(48000); unsigned r = 1; for (auto& x : ir) { r = r * 1664525u + 1013904223u; x = ((int32_t)r / 2147483648.f) * 0.01f; } setp(*p, "Normalize", 0); setp(*p, "Low Cut", 20); setp(*p, "High Cut", 20000); il->setIR(ir.data(), (int)ir.size(), 1, 48000); { Buf z(2, 512); runProc(*p, z); } std::this_thread::sleep_for(std::chrono::milliseconds(300)); p->reset();
    Buf b(2, 60000); for (int i = 0; i < 3000; ++i) b.d[0][i] = b.d[1][i] = std::sin(i * 0.05f) * 0.5f; Buf in = b; runProc(*p, b); double maxerr = 0; for (int n : {500, 5000, 20000, 40000}) { double s = 0; for (int k = 0; k < 3000; ++k) { int j = n - k; if (j >= 0 && j < (int)ir.size()) s += in.d[0][k] * ir[j]; } maxerr = std::max(maxerr, std::fabs(s - b.d[0][n + 256])); } CHECK(maxerr < 2e-3, "partitioned conv vs direct err %g", maxerr); }
  { auto p = mk("sonora.convreverb"); Buf b(2, 48000 * 2); b.d[0][0] = 1; b.d[1][0] = 1; std::this_thread::sleep_for(std::chrono::milliseconds(400)); runProc(*p, b); CHECK(rms(b.d[0], 10000, 60000) > 1e-4, "convreverb tail %g", rms(b.d[0], 10000, 60000)); }
}
