#include "harness.h"
#include <random>
using namespace sonora::dsp;

void test_registry() {
  auto& L = ProcessorRegistry::list(); std::printf("  %zu processors registered\n", L.size());
  CHECK(L.size() >= 40, "only %zu", L.size());
  std::mt19937 rng(1); std::uniform_real_distribution<float> U(-0.5f, 0.5f);
  for (auto& d : L) {
    auto p = ProcessorRegistry::create(d.id); CHECK(p != nullptr, "%s", d.id.c_str()); if (!p) continue;
    p->prepare(48000, 512);
    CHECK(p->paramCount() > 0, "%s has no params", d.id.c_str());
    CHECK(stateRoundtrip(d.id.c_str()), "state roundtrip %s", d.id.c_str());
    for (int i = 0; i < p->paramCount(); ++i) { auto pi = p->paramInfo(i); CHECK(pi.id == i && pi.min <= pi.def && pi.def <= pi.max && pi.name[0], "%s param %d meta", d.id.c_str(), i); }
    Buf b(2, 48000); for (auto& c : b.d) for (auto& x : c) x = U(rng);
    MidiEvent ev[4]; ev[0] = {0, 0x90, 60, 100, nullptr, 0}; ev[1] = {0, 0x90, 64, 100, nullptr, 0}; ev[2] = {0, 0x90, 67, 100, nullptr, 0}; MidiBuf mi{ev, 3, 4};
    if (d.isInstrument) for (auto& c : b.d) std::fill(c.begin(), c.end(), 0.f);
    Buf sc(2, 48000); for (auto& c : sc.d) for (auto& x : c) x = U(rng); AudioBuf sca = sc.view();
    MidiEvent none[1]; MidiBuf empty{none, 0, 0}; MidiEvent oe[64]; MidiBuf mo{oe, 0, 64}; TransportInfo t = tinfo();
    for (int off = 0; off < b.n; off += 512) { AudioBuf a = b.view(off, std::min(512, b.n - off)); mo.n = 0; p->process(a, &sca, (off == 0 && d.isInstrument) ? mi : empty, mo, t); }
    bool fin = true; double pk = 0; for (auto& c : b.d) for (float x : c) { if (!std::isfinite(x)) fin = false; pk = std::max(pk, (double)std::fabs(x)); }
    CHECK(fin, "%s produced NaN/inf", d.id.c_str()); CHECK(pk < 64.0, "%s peak %f", d.id.c_str(), pk);
    p->reset();
  }
}

void test_eq() {
  const double sr = 48000; const int N = 48000 * 2; (void)sr;
  { auto p = mk("sonora.eq8"); setp(*p, "B4 Gain", 12); setp(*p, "B4 Freq", 1000); setp(*p, "B4 Q", 2);
    Buf b(2, N); sine(b, 1000, 0.1f); runProc(*p, b); double g = db(rms(b.d[0], N / 2, N)) - db(0.1 / std::sqrt(2.0)); CHECK(std::fabs(g - 12) < 0.3, "bell gain %f", g);
    Buf c(2, N); sine(c, 100, 0.1f); auto p2 = mk("sonora.eq8"); setp(*p2, "B4 Gain", 12); setp(*p2, "B4 Freq", 1000); setp(*p2, "B4 Q", 2); runProc(*p2, c); double g2 = db(rms(c.d[0], N / 2, N)) - db(0.1 / std::sqrt(2.0)); CHECK(std::fabs(g2) < 0.3, "off-band %f", g2); }
  { auto p = mk("sonora.eq8"); setp(*p, "B1 Enable", 1); setp(*p, "B1 Type", 3); setp(*p, "B1 Freq", 1000); setp(*p, "B1 Slope", 7);
    Buf b(2, N); sine(b, 500, 0.5f); runProc(*p, b); double a = db(rms(b.d[0], N / 2, N)) - db(0.5 / std::sqrt(2.0)); CHECK(a < -80, "96dB/oct 1 octave below: %f dB", a);
    auto q = mk("sonora.eq8"); setp(*q, "B1 Enable", 1); setp(*q, "B1 Type", 3); setp(*q, "B1 Freq", 1000); setp(*q, "B1 Slope", 7); Buf c(2, N); sine(c, 4000, 0.5f); runProc(*q, c); double g = db(rms(c.d[0], N / 2, N)) - db(0.5 / std::sqrt(2.0)); CHECK(std::fabs(g) < 0.2, "passband %f", g); }
  { auto p = mk("sonora.eq8"); setp(*p, "B8 Enable", 1); setp(*p, "B8 Type", 4); setp(*p, "B8 Freq", 2000); setp(*p, "B8 Slope", 3);
    Buf b(2, N); sine(b, 4000, 0.5f); runProc(*p, b); double a = db(rms(b.d[0], N / 2, N)) - db(0.5 / std::sqrt(2.0)); CHECK(a < -22 && a > -26, "LP24 one octave above: %f dB", a); }
  { auto p = mk("sonora.eq8"); setp(*p, "B4 Gain", 12); setp(*p, "B4 Freq", 1000); setp(*p, "B4 Mode", 2); Buf b(2, N); sine(b, 1000, 0.1f); runProc(*p, b); double g = db(rms(b.d[0], N / 2, N)) - db(0.1 / std::sqrt(2.0)); CHECK(std::fabs(g) < 0.1, "mid untouched %f", g); }
  { auto p = mk("sonora.eq8"); setp(*p, "Linear Phase", 1); setp(*p, "B4 Gain", 6); setp(*p, "B4 Freq", 2000); int lat = p->latencySamples(); CHECK(lat > 2000, "lat %d", lat);
    Buf b(2, 16384); b.d[0][100] = 1; b.d[1][100] = 1; runProc(*p, b); int pk = 0; for (int i = 0; i < b.n; ++i) if (std::fabs(b.d[0][i]) > std::fabs(b.d[0][pk])) pk = i; CHECK(std::abs(pk - (100 + lat)) <= 2, "impulse peak at %d expected %d", pk, 100 + lat);
    Buf c(2, N); sine(c, 2000, 0.1f); auto q = mk("sonora.eq8"); setp(*q, "Linear Phase", 1); setp(*q, "B4 Gain", 6); setp(*q, "B4 Freq", 2000); setp(*q, "B4 Q", 1); runProc(*q, c); double g = db(rms(c.d[0], N / 2 + 4000, N)) - db(0.1 / std::sqrt(2.0)); CHECK(std::fabs(g - 6) < 0.5, "LP eq gain %f", g); }
  { auto mkd = [&]() { auto p = mk("sonora.eq8"); setp(*p, "B4 Gain", -12); setp(*p, "B4 Freq", 1000); setp(*p, "B4 Q", 1); setp(*p, "B4 Dyn Mode", 1); setp(*p, "B4 Dyn Thresh", -30); return p; };
    auto p = mkd(); Buf lo(2, N); sine(lo, 1000, 0.005f); runProc(*p, lo); double gl = db(rms(lo.d[0], N / 2, N)) - db(0.005 / std::sqrt(2.0));
    auto q = mkd(); Buf hi(2, N); sine(hi, 1000, 0.5f); runProc(*q, hi); double gh = db(rms(hi.d[0], N / 2, N)) - db(0.5 / std::sqrt(2.0));
    CHECK(gl > -1.5 && gh < -8, "dynamic eq quiet %f loud %f", gl, gh); }
  { auto p = mk("sonora.eq8"); Buf b(2, 8192); sine(b, 3000, 0.5f); runProc(*p, b); auto* f = dynamic_cast<FeedSource*>(p.get()); CHECK(f != nullptr, "feed"); if (f) { float s[512]; int n = f->readFeed(0, s, 512); int mx = 0; for (int i = 0; i < n; ++i) if (s[i] > s[mx]) mx = i; double hz = mx * 48000.0 / 1024; CHECK(std::fabs(hz - 3000) < 100, "analyzer peak at %f", hz); } }
}

void test_dynamics() {
  const int N = 48000 * 2;
  { auto p = mk("sonora.comp"); setp(*p, "Threshold", -20); setp(*p, "Ratio", 4); setp(*p, "Knee", 0); setp(*p, "Attack", 0.1f); setp(*p, "Release", 50);
    Buf b(2, N); sine(b, 1000, (float)std::pow(10, -8.0 / 20)); runProc(*p, b); double o = db(peak(b.d[0], N / 2, N)); CHECK(std::fabs(o - (-17)) < 0.4, "comp out (peak dB) %f", o);
    auto* f = dynamic_cast<FeedSource*>(p.get()); float gr; if (f) { f->readFeed(0, &gr, 1); CHECK(std::fabs(gr - 9) < 0.5, "gr feed %f", gr); }
    Buf c(2, N); sine(c, 1000, (float)(std::pow(10, -30.0 / 20) * std::sqrt(2.0))); auto q = mk("sonora.comp"); setp(*q, "Threshold", -20); setp(*q, "Knee", 0); runProc(*q, c); CHECK(std::fabs(db(rms(c.d[0], N / 2, N)) + 30) < 0.2, "below thr unity"); }
  { auto p = mk("sonora.comp"); setp(*p, "Threshold", -30); setp(*p, "Ratio", 100); setp(*p, "Knee", 0); setp(*p, "Attack", 20); setp(*p, "Release", 500);
    Buf b(2, 48000); sine(b, 1000, 0.5f); runProc(*p, b, 64); double early = db(peak(b.d[0], 0, 480)) - db(0.5), late = db(peak(b.d[0], 40000, 48000)) - db(0.5); CHECK(early > late + 3, "attack shaping early %f late %f", early, late); }
  { auto p = mk("sonora.comp"); setp(*p, "Lookahead", 5); CHECK(p->latencySamples() == 240, "lookahead latency %d", p->latencySamples()); }
  { auto p = mk("sonora.comp"); setp(*p, "Threshold", -30); setp(*p, "Ratio", 4); setp(*p, "Auto Makeup", 1); Buf b(2, N); sine(b, 1000, 0.1f); runProc(*p, b); CHECK(rms(b.d[0], N / 2, N) > 0.1 / std::sqrt(2.0) * 0.8, "auto makeup restores level"); }
  { auto p = mk("sonora.limiter"); setp(*p, "Ceiling", -3); setp(*p, "Input Gain", 12); Buf b(2, N); sine(b, 997, 0.9f); runProc(*p, b); int lat = p->latencySamples(); double pk = peak(b.d[0], 4800, N); CHECK(pk <= std::pow(10, -3.0 / 20) + 1e-3, "limiter peak %f dB", db(pk)); CHECK(lat > 0, "latency");
    CHECK(db(rms(b.d[0], N / 2, N)) > -9, "not over-squashed %f", db(rms(b.d[0], N / 2, N)));
    Buf c(2, N); for (int i = 0; i < N; i += 977) { c.d[0][i] = 3.f; c.d[1][i] = -3.f; } auto q = mk("sonora.limiter"); setp(*q, "Ceiling", -6); runProc(*q, c, 100); CHECK(peak(c.d[0], 0, N) <= std::pow(10, -6.0 / 20) + 1e-3 && peak(c.d[1], 0, N) <= std::pow(10, -6.0 / 20) + 1e-3, "transient overshoot %f", peak(c.d[0], 0, N)); }
  { auto p = mk("sonora.gate"); setp(*p, "Threshold", -30); setp(*p, "Range", 40); setp(*p, "Release", 20); setp(*p, "Hold", 0); Buf lo(2, N); sine(lo, 500, 0.01f); runProc(*p, lo); double g = db(rms(lo.d[0], N / 2, N)) - db(0.01 / std::sqrt(2.0)); CHECK(g < -30, "gate closed %f", g);
    auto q = mk("sonora.gate"); setp(*q, "Threshold", -30); Buf hi(2, N); sine(hi, 500, 0.3f); runProc(*q, hi); double g2 = db(rms(hi.d[0], N / 2, N)) - db(0.3 / std::sqrt(2.0)); CHECK(std::fabs(g2) < 0.3, "gate open %f", g2); }
  { auto p = mk("sonora.deesser"); setp(*p, "Threshold", -40); Buf b(2, N); sine(b, 6500, 0.3f); runProc(*p, b); double hi = db(rms(b.d[0], N / 2, N));
    auto q = mk("sonora.deesser"); setp(*q, "Threshold", -40); Buf c(2, N); sine(c, 300, 0.3f); runProc(*q, c); double lo = db(rms(c.d[0], N / 2, N)); CHECK(lo - hi > 4, "deess hi %f lo %f", hi, lo); }
  { auto p = mk("sonora.mbcomp"); for (int b = 1; b <= 4; ++b) { char n[32]; std::snprintf(n, 32, "Band%d Bypass", b); setp(*p, n, 1); } Buf b(2, N); sine(b, 700, 0.4f); runProc(*p, b); double g = db(rms(b.d[0], N / 2, N)) - db(0.4 / std::sqrt(2.0)); CHECK(std::fabs(g) < 0.05, "mb bypass flat %f", g);
    auto q = mk("sonora.mbcomp"); for (int b = 2; b <= 4; ++b) { char n[32]; std::snprintf(n, 32, "Band%d Bypass", b); setp(*q, n, 1); } setp(*q, "Band1 Thresh", -40); setp(*q, "Band1 Ratio", 10); Buf lowt(2, N); sine(lowt, 70, 0.4f); runProc(*q, lowt); double gl = db(rms(lowt.d[0], N / 2, N)) - db(0.4 / std::sqrt(2.0));
    auto r = mk("sonora.mbcomp"); for (int b = 2; b <= 4; ++b) { char n[32]; std::snprintf(n, 32, "Band%d Bypass", b); setp(*r, n, 1); } setp(*r, "Band1 Thresh", -40); setp(*r, "Band1 Ratio", 10); Buf hit(2, N); sine(hit, 8000, 0.4f); runProc(*r, hit); double gh = db(rms(hit.d[0], N / 2, N)) - db(0.4 / std::sqrt(2.0)); CHECK(gl < -8 && std::fabs(gh) < 0.5, "mb band isolation low %f high %f", gl, gh); }
  { auto mkB = [&](float att) { auto p = mk("sonora.transient"); setp(*p, "Attack", att); Buf b(2, 48000); for (int i = 0; i < 24000; ++i) { float e = std::exp(-i / 4000.f); b.d[0][i] = b.d[1][i] = 0.5f * e * std::sin(i * 0.3f); } runProc(*p, b); return rms(b.d[0], 0, 480); };
    double lo = mkB(-100), mid = mkB(0), hi = mkB(100); CHECK(hi > mid * 1.2 && lo < mid * 0.95, "transient attack %f %f %f", lo, mid, hi); }
  { auto p = mk("sonora.ducker"); setp(*p, "Threshold", -30); setp(*p, "Depth", 12); Buf b(2, N); sine(b, 200, 0.3f); Buf sc(2, N); sine(sc, 100, 0.5f); AudioBuf sca = sc.view(); runProc(*p, b, 512, &sca); double g = db(rms(b.d[0], N / 2, N)) - db(0.3 / std::sqrt(2.0)); CHECK(std::fabs(g + 12) < 1.0, "duck depth %f", g); }
  { auto p = mk("sonora.gainride"); setp(*p, "Target", -18); setp(*p, "Speed", 100); Buf b(2, 48000 * 4); sine(b, 440, 0.03f); runProc(*p, b); double r = db(rms(b.d[0], 48000 * 3, 48000 * 4)); CHECK(std::fabs(r + 21) < 4, "rider level %f", r); }
}
