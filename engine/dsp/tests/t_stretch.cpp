#include "harness.h"
#include "sonora/timestretch.h"
using namespace sonora::dsp;
// stretch whole buffer in blocks of 512 output frames
static Buf stretchAll(const char* id, const Buf& in, double ratio, double semis, int& consumed, bool formant = false) {
  auto ts = TimeStretcherRegistry::create(id); ts->prepare(48000, in.nch, 512); ts->setRatio(ratio, semis); ts->setFormantPreserve(formant);
  int totalOut = (int)(in.n * ratio); Buf out(in.nch, totalOut); long pos = 0; consumed = 0; std::vector<std::vector<float>> tmp(in.nch, std::vector<float>(1 << 16));
  for (int o = 0; o < totalOut; o += 512) { int n = std::min(512, totalOut - o); int need = ts->inputRequired(n); const float* ip[8]; for (int c = 0; c < in.nch; ++c) { for (int i = 0; i < need; ++i) tmp[c][i] = (pos + i < in.n) ? in.d[c][pos + i] : 0.f; ip[c] = tmp[c].data(); } float* op[8]; for (int c = 0; c < in.nch; ++c) op[c] = out.d[c].data() + o; ts->process(ip, need, op, n); pos += need; consumed += need; }
  return out;
}
static double yin(const std::vector<float>& v, int a, float fmin = 100, float fmax = 2000) { float c; return detectPitchYin(v.data() + a, 4096, 48000, &c, fmin, fmax); }
void test_stretch() {
  CHECK(TimeStretcherRegistry::entries().size() >= 3, "stretchers registered: %zu", TimeStretcherRegistry::entries().size());
  for (const char* id : {"sonora.phasevocoder", "sonora.wsola", "sonora.granular"}) {
    for (double R : {0.5, 1.0, 1.5, 2.0}) {
      Buf in(2, 48000 * 3); sine(in, 440, 0.5f); int used; Buf out = stretchAll(id, in, R, 0, used);
      CHECK(std::fabs((double)used / out.n - 1.0 / R) < 0.01, "%s R=%.1f consumed ratio %f", id, R, (double)used / out.n);
      double f = yin(out.d[0], (int)(out.n * 0.6)); CHECK(std::fabs(f - 440) < 6, "%s R=%.1f pitch preserved: %f", id, R, f);
      double lv = rms(out.d[0], (int)(out.n * 0.5), (int)(out.n * 0.8)); CHECK(lv > 0.25 && lv < 0.45, "%s R=%.1f level %f (expect .354)", id, R, lv); }
    // pitch shift independent of time
    Buf in(2, 48000 * 3); sine(in, 440, 0.5f); int used; Buf out = stretchAll(id, in, 1.0, 7, used); double f = yin(out.d[0], (int)(out.n * 0.6), 200, 2000), want = 440 * std::pow(2.0, 7 / 12.0); CHECK(std::fabs(f - want) < 8, "%s +7st: %f want %f", id, f, want);
    Buf o2 = stretchAll(id, in, 1.5, -12, used); f = yin(o2.d[0], (int)(o2.n * 0.6), 100, 2000); CHECK(std::fabs(f - 220) < 5 && std::fabs((double)used / o2.n - 1 / 1.5) < 0.01, "%s -12st @1.5x: %f used %f", id, f, (double)used / o2.n);
    // rhythmic material: click track, intervals scale with ratio
    Buf clk(2, 48000 * 4); for (int k = 0; k < 16; ++k) for (int i = 0; i < 300; ++i) { int p = k * 12000 + 6000 + i; if (p < clk.n) clk.d[0][p] = clk.d[1][p] = 0.8f * std::exp(-i / 40.f) * std::sin(i * 1.3f); }
    Buf co = stretchAll(id, clk, 2.0, 0, used); std::vector<float> env(co.n); float e = 0; for (int i = 0; i < co.n; ++i) { e += 0.01f * (std::fabs(co.d[0][i]) - e); env[i] = e; } float mx = *std::max_element(env.begin(), env.end()); std::vector<double> pk; for (int i = 1; i + 1 < co.n; ++i) if (env[i] > 0.3f * mx && env[i] >= env[i - 1] && env[i] > env[i + 1]) { double t = i / 48000.0; if (pk.empty() || t - pk.back() > 0.3) pk.push_back(t); else if (env[i] > env[(int)(pk.back() * 48000)]) pk.back() = t; }
    std::vector<double> iv; for (size_t i = 1; i < pk.size(); ++i) iv.push_back(pk[i] - pk[i - 1]); double med = 0; if (!iv.empty()) { std::sort(iv.begin(), iv.end()); med = iv[iv.size() / 2]; }
    CHECK(std::fabs(med - 0.5) < 0.04, "%s click interval after 2x stretch: %f (n=%zu)", id, med, iv.size()); }
  // formant preserve path runs and keeps pitch
  { Buf in(2, 48000 * 2); sine(in, 220, 0.4f); int used; Buf o = stretchAll("sonora.phasevocoder", in, 1.0, 5, used, true); double f = yin(o.d[0], 60000, 100, 1500); CHECK(std::fabs(f - 220 * std::pow(2.0, 5 / 12.0)) < 6, "formant-preserve pitch %f", f); }
  // transient preservation: PV stretched click keeps sharp attack (peak/RMS ratio of the click neighbourhood)
  { Buf clk(2, 48000 * 2); for (int i = 0; i < 400; ++i) clk.d[0][48000 + i] = clk.d[1][48000 + i] = 0.9f * std::exp(-i / 30.f) * ((i & 1) ? 1.f : -1.f); int used; Buf o = stretchAll("sonora.phasevocoder", clk, 1.5, 0, used); double pk = peak(o.d[0], 0, o.n); CHECK(pk > 0.35, "PV click peak survives stretch %f", pk); }
}
