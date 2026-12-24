// Host unit tests for sonora core. Usage: sonora_core_tests <group>  (see tests/CMakeLists.txt)
#include <unistd.h>  // mkdtemp on macOS
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "audio_file.h"
#include "dsp_util.h"
#include "json.hpp"
#include "meter.h"
#include "rt.h"
#include "sonora/audio_driver.h"
#include "sonora/engine_api.h"
#include "sonora/processor_registry.h"
#include "tempo_map.h"

using namespace sonora;
using json = nlohmann::json;

// ---------------- RT allocation hook ----------------
static std::atomic<int> g_rtAllocs{0};
void* operator new(size_t n) {
  if (rt::inRtContext()) g_rtAllocs.fetch_add(1);
  void* p = std::malloc(n ? n : 1);
  if (!p) throw std::bad_alloc();
  return p;
}
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept {
  if (p && rt::inRtContext()) g_rtAllocs.fetch_add(1);
  std::free(p);
}
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

static int g_fail = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_fail; } \
  } while (0)
#define NEAR(a, b, eps)                                                                                     \
  do {                                                                                                      \
    double _a = (a), _b = (b);                                                                              \
    if (!(std::fabs(_a - _b) <= (eps))) { std::printf("FAIL %s:%d  %s=%.9g vs %.9g (eps %g)\n", __FILE__, __LINE__, #a, _a, _b, (double)(eps)); ++g_fail; } \
  } while (0)

// ---------------- test processors ----------------
class TestDelay : public Processor {  // pure delay with reported latency (PDC test)
 public:
  int lat = 100;
  std::vector<float> buf[2];
  int pos = 0;
  void prepare(double, int) override { for (auto& b : buf) b.assign(lat, 0.f); pos = 0; }
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    for (int i = 0; i < a.nframes; ++i) {
      for (int c = 0; c < a.nch && c < 2; ++c) { float x = a.ch[c][i]; a.ch[c][i] = buf[c][pos]; buf[c][pos] = x; }
      pos = (pos + 1) % lat;
    }
  }
  int paramCount() const override { return 0; }
  ParamInfo paramInfo(int) const override { return {}; }
  void setParam(int, float) override {}
  float getParam(int) const override { return 0; }
  int latencySamples() const override { return lat; }
  size_t saveState(uint8_t*, size_t) const override { return 0; }
  bool loadState(const uint8_t*, size_t) override { return true; }
};
SONORA_REGISTER("test.delay100", TestDelay, "Test", "Delay 100", false);

class TestGain : public Processor {
 public:
  std::atomic<float> g{1.f};
  void prepare(double, int) override {}
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    float gg = g.load();
    for (int c = 0; c < a.nch; ++c) for (int i = 0; i < a.nframes; ++i) a.ch[c][i] *= gg;
  }
  int paramCount() const override { return 1; }
  ParamInfo paramInfo(int) const override { return {0, "gain", "", 0, 4, 1, false, 0}; }
  void setParam(int, float v) override { g.store(v); }
  float getParam(int) const override { return g.load(); }
  size_t saveState(uint8_t*, size_t) const override { return 0; }
  bool loadState(const uint8_t*, size_t) override { return true; }
};
SONORA_REGISTER("test.gain", TestGain, "Test", "Gain", false);

// instrument: outputs 1.0 while any note is held; records first note-on frame
static std::atomic<int64_t> g_firstNoteFrame{-1};
static std::atomic<int> g_firstNotePitch{-1};
class TestSynth : public Processor {
 public:
  int held = 0;
  int64_t t = 0;
  void prepare(double, int) override {}
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf& mi, MidiBuf&, const TransportInfo&) override {
    int e = 0;
    for (int i = 0; i < a.nframes; ++i) {
      while (e < mi.n && (int)mi.ev[e].frame == i) {
        auto& ev = mi.ev[e++];
        if ((ev.status & 0xF0) == 0x90 && ev.d2) { ++held; if (g_firstNoteFrame.load() < 0) { g_firstNotePitch.store(ev.d1); g_firstNoteFrame.store(t + i); } }
        else if ((ev.status & 0xF0) == 0x80 || (ev.status & 0xF0) == 0x90) held = held > 0 ? held - 1 : 0;
      }
      for (int c = 0; c < a.nch; ++c) a.ch[c][i] = held ? 1.f : 0.f;
    }
    t += a.nframes;
  }
  int paramCount() const override { return 0; }
  ParamInfo paramInfo(int) const override { return {}; }
  void setParam(int, float) override {}
  float getParam(int) const override { return 0; }
  size_t saveState(uint8_t*, size_t) const override { return 0; }
  bool loadState(const uint8_t*, size_t) override { return true; }
};
SONORA_REGISTER("test.synth", TestSynth, "Test", "Synth", true);

// ---------------- helpers ----------------
static std::string tmpDir() {
  static std::string d;
  if (d.empty()) {
    char tpl[] = "/tmp/sonora_test_XXXXXX";
    d = mkdtemp(tpl);
  }
  return d;
}

static std::string writeWav(const std::string& name, const std::vector<std::vector<float>>& ch, int sr = 48000, int bits = 32) {
  std::string p = tmpDir() + "/" + name;
  WriterSpec ws; ws.channels = (int)ch.size(); ws.sampleRate = sr; ws.bits = bits; ws.floatPcm = bits == 32;
  auto w = createAudioWriter(p, ws);
  std::vector<float> il(ch[0].size() * ch.size());
  for (size_t i = 0; i < ch[0].size(); ++i) for (size_t c = 0; c < ch.size(); ++c) il[i * ch.size() + c] = ch[c][i];
  w->write(il.data(), ch[0].size());
  w->close();
  return p;
}

static json audioClip(const std::string& id, const std::string& media, double pos, double len, json extra = json::object()) {
  json c = {{"id", id}, {"position", pos}, {"length", len},
            {"takes", json::array({{{"id", id + "t"}, {"source", {{"kind", "AUDIO"}, {"mediaId", media}}}}})}};
  if (extra.is_object()) c.merge_patch(extra);
  return c;
}

static json baseProject() {
  return {{"sampleRate", 48000}, {"tracks", json::array()}, {"pool", {{"sources", json::array()}}},
          {"master", {{"id", "master"}, {"kind", "MASTER"}, {"output", {{"kind", "HARDWARE"}, {"hw", {{"start", 0}, {"count", 2}}}}}}}};
}
static void addSource(json& p, const std::string& id, const std::string& path) { p["pool"]["sources"].push_back({{"id", id}, {"path", path}}); }

struct Run {
  Engine e;
  std::vector<std::vector<float>> out;  // captured output
  int nIn = 2;
  explicit Run(const json& proj, int block = 256, bool offline = true) {
    e.setOfflineMode(offline);
    e.prepare(48000, block, 2, 2);
    std::string err;
    if (!e.loadProjectJson(proj.dump(), &err)) { std::printf("load failed: %s\n", err.c_str()); ++g_fail; }
  }
  // process `frames` with optional input generator
  void go(int64_t frames, int block = 256, std::function<float(int64_t, int)> input = {}) {
    std::vector<float> ob(2 * block), ib(2 * block);
    float* op[2] = {ob.data(), ob.data() + block};
    const float* ip[2] = {ib.data(), ib.data() + block};
    if (out.empty()) out.assign(2, {});
    int64_t done = 0;
    while (done < frames) {
      int n = (int)std::min<int64_t>(block, frames - done);
      for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) ib[c * block + i] = input ? input((int64_t)out[0].size() + i, c) : 0.f;
      e.processBlock(ip, 2, op, 2, n);
      for (int c = 0; c < 2; ++c) out[c].insert(out[c].end(), op[c], op[c] + n);
      done += n;
    }
  }
};

static std::vector<float> dc(size_t n, float v) { return std::vector<float>(n, v); }

// ---------------- groups ----------------
static void testTempo() {
  TempoMap m;
  m.setConstant(120, 4, 4);
  NEAR(m.secondsAt(4), 2.0, 1e-12);
  NEAR(m.qnAt(3.0), 6.0, 1e-12);
  // linear ramp 120 -> 240 over 4 QN, then constant 240
  m.setPoints({{0, 120, TempoShape::Linear, 0}, {4, 240, TempoShape::Step, 0}}, {{0, 4, 4}});
  NEAR(m.secondsAt(4), 2.0 * std::log(2.0), 1e-9);
  NEAR(m.secondsAt(8), 2.0 * std::log(2.0) + 1.0, 1e-9);
  NEAR(m.bpmAtQn(2), 180, 1e-9);
  for (double q : {0.3, 1.7, 3.9, 5.5}) NEAR(m.qnAt(m.secondsAt(q)), q, 1e-9);
  // curve (tension) vs numeric integration
  m.setPoints({{0, 100, TempoShape::Curve, 1.0}, {8, 160, TempoShape::Step, 0}}, {{0, 4, 4}});
  double ref = 0, h = 8.0 / 200000;
  for (int i = 0; i < 200000; ++i) { double u = (i + 0.5) * h / 8; ref += h * 60.0 / (100 + 60 * std::pow(u, 2.0)); }
  NEAR(m.secondsAt(8), ref, 1e-5);
  for (double q : {0.5, 3.3, 7.9}) NEAR(m.qnAt(m.secondsAt(q)), q, 1e-6);
  // time signatures: 4/4 for bars 0-1, 3/4 from bar 2, 6/8 from bar 4
  m.setPoints({{0, 120, TempoShape::Step, 0}}, {{0, 4, 4}, {2, 3, 4}, {4, 6, 8}});
  NEAR(m.qnOfBar(2), 8, 1e-12);
  NEAR(m.qnOfBar(4), 14, 1e-12);
  NEAR(m.qnOfBar(5), 17, 1e-12);
  auto b = m.bbtAt(15.5);  // bar 4 (6/8), 1.5 qn in = beat 3 of eighths
  CHECK(b.bar == 4 && b.beat == 3);
}

static void testResampler() {
  const int n = 44100;
  std::vector<std::vector<float>> in(1, std::vector<float>(n));
  for (int i = 0; i < n; ++i) in[0][i] = (float)(0.5 * std::sin(2 * kPi * 1000 * i / 44100.0));
  auto out = Resampler::convert(in, 44100, 48000);
  NEAR((double)out[0].size(), 48000, 2);
  double sig = 0, err = 0;
  for (int i = 1000; i < 47000; ++i) {
    double ref = 0.5 * std::sin(2 * kPi * 1000 * i / 48000.0);
    sig += ref * ref; err += (out[0][i] - ref) * (out[0][i] - ref);
  }
  double snr = 10 * std::log10(sig / err);
  std::printf("resampler SNR %.1f dB\n", snr);
  CHECK(snr > 90);
  // import path (decode + SRC + write)
  std::string src = writeWav("r441.wav", in, 44100);
  std::string err2;
  double secs = 0;
  CHECK(importAudioFile(src, tmpDir() + "/r48.wav", 48000, 32, &err2, &secs));
  NEAR(secs, 1.0, 1e-3);
}

static void testMeter() {
  Meter m;
  m.prepare(48000);
  int n = 48000 * 5;
  std::vector<float> l(n), r(n);
  double A = std::pow(10.0, -23 / 20.0);
  for (int i = 0; i < n; ++i) l[i] = r[i] = (float)(A * std::sin(2 * kPi * 1000 * i / 48000.0));
  const float* ch[2] = {l.data(), r.data()};
  for (int i = 0; i < n; i += 480) m.process(ch, 2, 480), ch[0] = l.data() + i + 480, ch[1] = r.data() + i + 480;
  auto s = m.snapshot();
  std::printf("lufs M %.2f S %.2f I %.2f peak %.4f rms %.4f\n", s.lufsM, s.lufsS, s.lufsI, s.peak[0], s.rms[0]);
  NEAR(s.lufsM, -23.0, 0.1);
  NEAR(s.lufsS, -23.0, 0.1);
  NEAR(s.lufsI, -23.0, 0.1);
  NEAR(s.peak[0], A, 1e-4);
  NEAR(s.rms[0], A / std::sqrt(2.0), A * 0.01);
  // true peak: fs/4 sine at 45 degrees -> samples at 0.707 A, true peak A
  Meter t;
  t.prepare(48000);
  std::vector<float> x(48000);
  for (int i = 0; i < 48000; ++i) x[i] = (float)(0.5 * std::sin(kPi / 2 * i + kPi / 4));
  const float* xc[1] = {x.data()};
  t.process(xc, 1, 48000);
  auto ts = t.snapshot();
  std::printf("sample peak %.4f true peak %.4f\n", ts.peak[0], ts.truePeak[0]);
  NEAR(ts.peak[0], 0.3536, 1e-3);
  NEAR(ts.truePeak[0], 0.5, 0.02);
}

static void testFlac() {
  std::mt19937 rng(42);
  for (int bits : {16, 24}) {
    int nch = 2, n = 10000 + 333;
    std::vector<float> il(n * nch);
    double sc = std::ldexp(1.0, bits - 1);
    for (int i = 0; i < n; ++i)
      for (int c = 0; c < nch; ++c) {
        double v = 0.6 * std::sin(i * 0.01 * (c + 1)) + 0.05 * ((int)(rng() % 2001) - 1000) / 1000.0;
        il[i * nch + c] = (float)(std::round(v * sc) / sc);
      }
    std::string p = tmpDir() + "/t" + std::to_string(bits) + ".flac";
    WriterSpec ws; ws.format = FileFormat::Flac; ws.channels = nch; ws.sampleRate = 48000; ws.bits = bits;
    auto w = createAudioWriter(p, ws);
    w->write(il.data(), n);
    w->close();
    std::vector<std::vector<float>> back;
    int sr = 0;
    CHECK(readWholeFile(p, back, sr));
    CHECK(sr == 48000 && (int)back.size() == nch && (int)back[0].size() == n);
    int bad = 0;
    for (int i = 0; i < n && back.size() == 2 && (int)back[0].size() == n; ++i)
      for (int c = 0; c < nch; ++c) if (back[c][i] != il[i * nch + c]) ++bad;
    std::printf("flac %d-bit mismatches: %d\n", bits, bad);
    CHECK(bad == 0);
  }
}

static void testMixing() {
  int n = 48000;
  std::string mono = writeWav("dc_mono.wav", {dc(n, 0.5f)});
  std::string st = writeWav("dc_st.wav", {dc(n, 0.25f), dc(n, -0.25f)});
  json p = baseProject();
  addSource(p, "m", mono);
  addSource(p, "s", st);
  p["tracks"].push_back({{"id", "t1"}, {"kind", "AUDIO"}, {"channels", 1}, {"volume", 0.5}, {"pan", 0.0}, {"clips", json::array({audioClip("c1", "m", 0, 1)})}});
  p["tracks"].push_back({{"id", "t2"}, {"kind", "AUDIO"}, {"channels", 2}, {"volume", 1.0}, {"pan", 0.5}, {"panMode", "BALANCE"}, {"clips", json::array({audioClip("c2", "s", 0, 1)})}});
  {
    Run r(p);
    r.e.play();
    r.go(4096);
    // t1: 0.5 * 0.5 * cos(pi/4) both sides; t2 balance +0.5: L *0.5, R *1
    double m = 0.25 * std::sqrt(0.5);
    NEAR(r.out[0][2000], m + 0.25 * 0.5, 1e-5);
    NEAR(r.out[1][2000], m - 0.25, 1e-5);
  }
  // pan laws
  for (auto law : {std::make_pair("LINEAR_6DB", 0.5), std::make_pair("BALANCE_0DB", 1.0), std::make_pair("COMPROMISE_4_5DB", std::sqrt(0.5 * std::sqrt(0.5)))}) {
    json q = p;
    if (std::string(law.first) == "LINEAR_6DB") q["panLaw"] = law.first;  // first-class field
    else q["extra"]["panLaw"] = law.first;                                 // legacy location
    q["tracks"].erase(1);
    Run r(q);
    r.e.play();
    r.go(2048);
    NEAR(r.out[0][1000], 0.25 * law.second, 1e-5);
  }
  // mute, solo, solo-safe, bus + sends, VCA
  json q = p;
  q["tracks"][0]["solo"] = true;
  {
    Run r(q);
    r.e.play();
    r.go(2048);
    NEAR(r.out[1][1000], 0.25 * std::sqrt(0.5), 1e-5);  // t2 silenced by solo of t1
  }
  q["tracks"][1]["soloSafe"] = true;
  {
    Run r(q);
    r.e.play();
    r.go(2048);
    NEAR(r.out[1][1000], 0.25 * std::sqrt(0.5) - 0.25, 1e-5);
  }
  // routing: t1 -> bus (vol 0.5); t2 sends pre-fader 0.5 to bus; t2 muted; bus soloed => tracks feeding it audible
  json b = p;
  b["tracks"][0]["output"] = {{"kind", "TRACK"}, {"targetTrackId", "bus"}};
  b["tracks"][1]["mute"] = true;
  b["tracks"][1]["sends"] = json::array({{{"id", "s1"}, {"targetTrackId", "bus"}, {"level", 0.5}, {"point", "PRE_FADER"}}});
  b["tracks"].push_back({{"id", "bus"}, {"kind", "BUS"}, {"volume", 0.5}, {"solo", true}});
  {
    Run r(b);
    r.e.play();
    r.go(2048);
    double m = 0.25 * std::sqrt(0.5);
    // bus = 0.5 * (t1 + 0.5*t2_prefader)  (pre-fader send unaffected by t2 mute)
    NEAR(r.out[0][1000], 0.5 * (m + 0.5 * 0.25), 1e-5);
    NEAR(r.out[1][1000], 0.5 * (m - 0.5 * 0.25), 1e-5);
    // setParam fast path: send level -> 0
    r.e.setParam("t2/send:s1:level", 0.0);
    r.go(4096);
    NEAR(r.out[0].back(), 0.5 * m, 1e-4);
  }
  json v = p;
  v["tracks"].erase(1);
  v["tracks"][0]["vcaIds"] = json::array({"vca"});
  v["tracks"].push_back({{"id", "vca"}, {"kind", "VCA"}, {"volume", 0.5}});
  {
    Run r(v);
    r.e.play();
    r.go(2048);
    NEAR(r.out[0][1000], 0.5 * 0.25 * std::sqrt(0.5), 1e-5);
    r.e.setParam("vca/mute", 1);
    r.go(4096);
    NEAR(r.out[0].back(), 0.0, 1e-6);
  }
  // fx chain + wet/dry + bypass via setParam
  json f = p;
  f["tracks"].erase(1);
  f["tracks"][0]["fx"] = {{"slots", json::array({{{"id", "g"}, {"pluginId", "test.gain"}, {"params", {{"gain", 2.0}}}, {"wet", 0.5}}})}};
  {
    Run r(f);
    r.e.play();
    r.go(2048);
    NEAR(r.out[0][1000], 0.25 * std::sqrt(0.5) * 1.5, 1e-5);
    r.e.setParam("t1/fx:g:bypass", 1);
    r.go(2048);
    NEAR(r.out[0].back(), 0.25 * std::sqrt(0.5), 1e-5);
  }
}

static void testPdc() {
  int n = 48000;
  std::vector<float> imp(n, 0.f);
  imp[1000] = 1.f;
  std::string ip = writeWav("imp.wav", {imp, imp});
  json p = baseProject();
  addSource(p, "i", ip);
  p["tracks"].push_back({{"id", "a"}, {"clips", json::array({audioClip("ca", "i", 0, 1)})},
                         {"fx", {{"slots", json::array({{{"id", "d"}, {"pluginId", "test.delay100"}}})}}}});
  p["tracks"].push_back({{"id", "b"}, {"clips", json::array({audioClip("cb", "i", 0, 1)})}, {"output", {{"kind", "TRACK"}, {"targetTrackId", "bus"}}}});
  p["tracks"].push_back({{"id", "bus"}, {"kind", "BUS"}});
  Run r(p);
  CHECK(r.e.latencySamples() == 100);
  r.e.play();
  r.go(4096);
  int peakAt = -1;
  float mx = 0;
  int nonzero = 0;
  for (int i = 0; i < 4096; ++i) {
    if (std::fabs(r.out[0][i]) > 1e-6) ++nonzero;
    if (r.out[0][i] > mx) { mx = r.out[0][i]; peakAt = i; }
  }
  std::printf("pdc: peak %.3f at %d (nonzero samples %d)\n", mx, peakAt, nonzero);
  CHECK(peakAt == 1100);
  NEAR(mx, 2.0, 1e-5);
  CHECK(nonzero == 1);
}

static void testPreview() {
  json p = baseProject();
  Run r(p);
  const std::string f = writeWav("listen.wav", {dc(9600, 0.5f)});  // mono, 0.2 s
  json a = json::parse(r.e.command(json{{"op", "preview"}, {"path", f}}.dump()));
  CHECK(a["ok"] == true);
  NEAR(a["seconds"].get<double>(), 0.2, 0.01);
  r.go(14400);
  NEAR(r.out[0][4800], 0.5, 1e-4);  // heard without starting the transport, on both sides
  NEAR(r.out[1][4800], 0.5, 1e-4);
  NEAR(r.out[0][13000], 0, 1e-9);
  r.e.command(json{{"op", "preview"}, {"path", f}}.dump());
  r.go(2400);
  r.e.command(R"({"op":"preview","path":""})");
  const size_t at = r.out[0].size();
  r.go(4800);
  float jump = 0;
  for (size_t i = at; i < r.out[0].size(); ++i) jump = std::max(jump, std::fabs(r.out[0][i] - r.out[0][i - 1]));
  CHECK(jump < 0.01 && r.out[0].back() == 0);  // fades instead of clicking
  CHECK(json::parse(r.e.command(R"({"op":"preview","path":"/nowhere.wav"})"))["ok"] == false);
}

static void testFadeCurveAndPreRoll() {
  const int n = 48000;
  json p = baseProject();
  addSource(p, "o", writeWav("curve_one.wav", {dc(n, 1.f), dc(n, 1.f)}));
  p["tracks"].push_back({{"id", "t"}, {"clips", json::array({audioClip("c", "o", 0, 1.0, {{"fadeIn", {{"length", 0.5}, {"shape", "LINEAR"}, {"curve", 0.5}}}})})}});
  Run r(p);
  r.e.play();
  r.go(n);
  NEAR(r.out[0][12000], std::sqrt(0.5), 1e-3);  // halfway through the fade, bent up from 0.5
  NEAR(r.out[0][30000], 1.0, 1e-5);
  // two bars of pre-roll: playback starts at bar 3, the take at bar 5 (120 bpm, 2 s per bar)
  json q = baseProject();
  q["transport"] = {{"preRollBars", 2}};
  Run r2(q);
  r2.e.seekSeconds(8.0);
  r2.e.record(true);
  r2.e.play();
  r2.go(4800);
  NEAR(r2.e.positionSeconds(), 4.1, 0.03);
  Run r3(q);
  r3.e.seekSeconds(8.0);
  r3.e.play();  // plain playback is not moved
  r3.go(4800);
  NEAR(r3.e.positionSeconds(), 8.1, 0.03);
}

static void testBendAndLanes() {
  int n = 96000;
  std::vector<float> ramp(n), click(n, 0.f);
  for (int i = 0; i < n; ++i) ramp[i] = i / (float)n;
  for (int i = 0; i < 400; ++i) click[12000 + i] = 0.9f * std::exp(-i / 80.f) * std::sin(i * 0.4f);
  json p = baseProject();
  addSource(p, "r", writeWav("bend_ramp.wav", {ramp, ramp}));
  json c = audioClip("c", "r", 0, 1.0, {{"fadeOut", {{"length", 0.25}, {"shape", "LINEAR"}}}});
  c["takes"][0]["preservePitch"] = false;
  c["takes"][0]["stretchMarkers"] = json::array({{{"srcPos", 0.25}, {"dstPos", 0.5}}});
  p["tracks"].push_back({{"id", "t"}, {"clips", json::array({c})}});
  Run r(p);
  r.e.play();
  r.go(48000);
  NEAR(r.out[0][12000], 6000 / 96000.0, 1e-4);   // half speed up to the marker
  NEAR(r.out[0][24000], 12000 / 96000.0, 1e-4);  // marker lands where it was put
  NEAR(r.out[0][34000], 22000 / 96000.0, 1e-4);  // normal speed after it
  NEAR(r.out[0][42000], 30000 / 96000.0 * 0.5, 1e-4);  // the fade still belongs to the whole clip
  json q = baseProject();
  addSource(q, "k", writeWav("bend_click.wav", {click, click}));
  json k = audioClip("k", "k", 0, 1.0, {});
  k["takes"][0]["stretchMarkers"] = json::array({{{"srcPos", 0.25}, {"dstPos", 0.5}}});
  q["tracks"].push_back({{"id", "t"}, {"clips", json::array({k})}});
  Run r2(q);
  r2.e.play();
  r2.go(48000);
  int at = 0;
  for (int i = 0; i < 48000; ++i) if (std::fabs(r2.out[0][i]) > std::fabs(r2.out[0][at])) at = i;
  std::printf("bent click peak %.2f at %d\n", std::fabs(r2.out[0][at]), at);
  CHECK(std::fabs(r2.out[0][at]) > 0.3 && std::abs(at - 24000) < 1200);
  // a soloed layer is heard alone
  json l = baseProject();
  addSource(l, "o", writeWav("lane_one.wav", {dc(n, 1.f), dc(n, 1.f)}));
  json a = audioClip("a", "o", 0, 1.0, {{"gain", 0.5}}), b = audioClip("b", "o", 0, 1.0, {{"gain", 0.2}});
  b["lane"] = 0;
  l["tracks"].push_back({{"id", "t"}, {"clips", json::array({a, b})}, {"lanes", json::array({{{"id", "l0"}, {"solo", true}}})}});
  Run r3(l);
  r3.e.play();
  r3.go(4800);
  NEAR(r3.out[0][2400], 0.2, 1e-5);
}

static void testFadesClips() {
  int n = 48000;
  std::string p1 = writeWav("one.wav", {dc(n, 1.f), dc(n, 1.f)});
  std::vector<float> ramp(n);
  for (int i = 0; i < n; ++i) ramp[i] = i / (float)n;
  std::string p2 = writeWav("ramp.wav", {ramp, ramp});
  json p = baseProject();
  addSource(p, "o", p1);
  addSource(p, "r", p2);
  json c = audioClip("c", "o", 0.1, 0.5, {{"fadeIn", {{"length", 1000.0 / 48000}, {"shape", "LINEAR"}}}, {"fadeOut", {{"length", 2000.0 / 48000}, {"shape", "EQUAL_POWER"}}}, {"gain", 0.5}});
  p["tracks"].push_back({{"id", "t"}, {"clips", json::array({c})}});
  // reverse clip of the ramp + offset, on a second track routed nowhere else
  json rc = audioClip("rc", "r", 0, 0.5, {});
  rc["takes"][0]["reverse"] = true;
  rc["takes"][0]["startOffset"] = 0.25;
  p["tracks"].push_back({{"id", "rv"}, {"clips", json::array({rc})}, {"output", {{"kind", "HARDWARE"}, {"hw", {{"start", 2}, {"count", 2}}}}}});
  Run r(p);
  r.e.play();
  r.go(48000);
  int s = 4800;
  NEAR(r.out[0][s - 1], 0, 1e-7);
  NEAR(r.out[0][s], 0, 1e-6);
  NEAR(r.out[0][s + 500], 0.5 * 0.5, 1e-4);
  NEAR(r.out[0][s + 2000], 0.5, 1e-6);
  int e = s + 24000;
  NEAR(r.out[0][e - 1000], 0.5 * std::sin(0.5 * kPi / 2), 1e-3);
  NEAR(r.out[0][e + 10], 0, 1e-7);
  // second test: reverse + offset + playrate=2 (varispeed)
  json q = baseProject();
  addSource(q, "r", p2);
  rc["takes"][0]["playRate"] = 1.0;
  q["tracks"].push_back({{"id", "rv"}, {"clips", json::array({rc})}});
  Run r2(q);
  r2.e.play();
  r2.go(4800);
  // frame u plays source frame offset + (len-1-u) = 12000 + 23999 - u
  NEAR(r2.out[0][100], (12000 + 23999 - 100) / 48000.0, 1e-5);
  json q2 = baseProject();
  addSource(q2, "r", p2);
  json pc = audioClip("pc", "r", 0, 0.25, {});
  pc["takes"][0]["playRate"] = 2.0;
  pc["takes"][0]["preservePitch"] = false;
  q2["tracks"].push_back({{"id", "t"}, {"clips", json::array({pc})}});
  Run r3(q2);
  r3.e.play();
  r3.go(4800);
  NEAR(r3.out[0][1000], 2000 / 48000.0, 1e-5);
  // crossfade: two overlapping clips with auto fades sum to constant power
  json x = baseProject();
  addSource(x, "o", p1);
  json a = audioClip("a", "o", 0, 0.5, {{"fadeOut", {{"auto", true}}}});
  json bq = audioClip("b", "o", 0.4, 0.5, {{"fadeIn", {{"auto", true}}}});
  x["tracks"].push_back({{"id", "t"}, {"clips", json::array({a, bq})}});
  Run r4(x);
  r4.e.play();
  r4.go(48000);
  double mid = r4.out[0][(int)(0.45 * 48000)];
  NEAR(mid, 2 * std::sin(kPi / 4), 2e-3);  // equal-power fades at midpoint (coherent DC sums to 1.414)
}

static void testAutomation() {
  int n = 48000 * 2;
  std::string p1 = writeWav("one2.wav", {dc(n, 1.f), dc(n, 1.f)});
  json p = baseProject();
  addSource(p, "o", p1);
  json lane = {{"target", "volume"}, {"points", json::array({{{"time", 0.0}, {"value", 0.0}}, {{"time", 1.0}, {"value", 1.0}, {"shape", "SQUARE"}}, {{"time", 1.5}, {"value", 0.25}}})}};
  p["tracks"].push_back({{"id", "t"}, {"panMode", "BALANCE"}, {"clips", json::array({audioClip("c", "o", 0, 2)})}, {"automation", json::array({lane})}});
  Run r(p);
  r.e.play();
  r.go(48000 * 2);
  NEAR(r.out[0][12000], 0.25, 2e-3);  // smoother lag ~5 ms
  NEAR(r.out[0][24000], 0.5, 2e-3);
  NEAR(r.out[0][60000], 1.0, 1e-3);   // square hold after point at 1.0
  NEAR(r.out[0][80000], 0.25, 1e-3);
  // trim mode: envelope * user volume
  json q = p;
  q["tracks"][0]["automationMode"] = "TRIM";
  q["tracks"][0]["volume"] = 0.5;
  Run r2(q);
  r2.e.play();
  r2.go(30000);
  NEAR(r2.out[0][24000], 0.25, 2e-3);
  // off: the lane stays, the fader decides
  q["tracks"][0]["automationMode"] = "OFF";
  Run off(q);
  off.e.play();
  off.go(30000);
  NEAR(off.out[0][12000], 0.5, 1e-3);
  NEAR(off.out[0][24000], 0.5, 1e-3);
  // touch write -> AutomationWrite events
  json w = p;
  w["tracks"][0]["automationMode"] = "TOUCH";
  Run r3(w);
  r3.e.play();
  r3.go(4800);
  r3.e.command(R"({"op":"touch","trackId":"t","target":"volume","touching":true})");
  r3.e.setParam("t/volume", 0.8);
  r3.go(9600);
  NEAR(r3.out[0].back(), 0.8, 1e-3);
  json ev = json::parse(r3.e.pollEvents());
  bool found = false;
  for (auto& e : ev["events"]) if (e["type"] == "AutomationWrite" && e["target"] == "volume" && e["points"].size() > 2) found = true;
  CHECK(found);
  // any parameter can be written, with or without a lane; a latch survives the graph rebuilds its own recording causes
  for (const char* mode : {"TOUCH", "LATCH", "WRITE"}) {
    json z = p;
    z["tracks"][0]["automation"] = json::array();
    z["tracks"][0]["automationMode"] = mode;
    z["tracks"][0]["fx"] = {{"slots", json::array({{{"id", "f"}, {"pluginId", "test.gain"}, {"params", {{"gain", 1.0}}}}})}};
    z["tracks"][0]["sends"] = json::array({{{"id", "s"}, {"targetTrackId", "b"}, {"level", 0.5}}});
    z["tracks"].push_back({{"id", "b"}, {"kind", "AUX"}});
    Run w4(z);
    w4.e.play();
    w4.go(4800);
    auto written = [&] { std::map<std::string, int> m; json j = json::parse(w4.e.pollEvents()); for (auto& e : j["events"]) if (e["type"] == "AutomationWrite") m[e["target"].get<std::string>()] += (int)e["points"].size(); return m; };
    CHECK(written().empty());  // nothing handled, nothing written
    for (const char* tg : {"send:s:level", "fx:f:wet", "fx:f:gain", "volume"}) w4.e.command(json{{"op", "touch"}, {"trackId", "t"}, {"target", tg}}.dump());
    w4.go(9600);
    auto m = written();
    CHECK(m.size() == 4 && m["send:s:level"] > 2 && m["fx:f:wet"] > 2 && m["fx:f:gain"] > 2);
    for (const char* tg : {"send:s:level", "fx:f:wet", "fx:f:gain", "volume"}) w4.e.command(json{{"op", "touch"}, {"trackId", "t"}, {"target", tg}, {"touching", false}}.dump());
    std::string err;
    CHECK(w4.e.loadProjectJson(z.dump(), &err));
    w4.go(9600); written();
    w4.go(9600);
    CHECK(written().empty() == (std::string(mode) == "TOUCH"));
  }
}

static void testTransport() {
  int n = 48000 * 4;
  std::vector<float> ramp(n);
  for (int i = 0; i < n; ++i) ramp[i] = i / 48000.f;  // value = seconds
  std::string p1 = writeWav("sec.wav", {ramp, ramp});
  json p = baseProject();
  addSource(p, "s", p1);
  p["tracks"].push_back({{"id", "t"}, {"clips", json::array({audioClip("c", "s", 0, 4)})}});
  p["loop"] = {{"start", 1.0}, {"end", 1.5}, {"enabled", true}};
  Run r(p);
  r.e.seekSeconds(1.25);
  r.e.play();
  r.go(48000);  // 1 s: plays 1.25..1.5, wraps to 1.0 ...
  NEAR(r.out[0][0], 1.25, 1e-4);
  NEAR(r.out[0][12000 - 1], 1.5 - 1 / 48000.0, 1e-4);
  NEAR(r.out[0][12000], 1.0, 1e-4);
  NEAR(r.out[0][12000 + 24000], 1.0, 1e-4);
  // locate while rolling (offline: immediate)
  r.e.setLoop(0, 0, false);
  r.e.seekSeconds(3.0);
  r.go(512);
  NEAR(r.out[0].back(), 3.0 + 511 / 48000.0, 1e-4);
  json ev = json::parse(r.e.pollEvents());
  CHECK(ev["transport"]["playing"] == true);
  // varispeed 0.5
  r.e.setVarispeed(0.5);
  r.e.seekSeconds(2.0);
  r.go(4800);
  NEAR(r.out[0].back(), 2.0 + 4799 * 0.5 / 48000.0, 1e-4);
  // stop returns to play start
  r.e.stopTransport();
  r.go(256);
  NEAR(r.e.positionSeconds(), 1.25, 1e-6);
  {  // auto-stop at range end (ReaSet armed auto-stop), ignored when started < 50 ms before the end
    r.e.setVarispeed(1.0);
    r.e.command(R"({"op":"setStopAt","seconds":2.0,"enabled":true})");
    r.e.seekSeconds(1.5); r.e.play(); r.go(48000);
    CHECK(json::parse(r.e.pollEvents())["transport"]["playing"] == false);
    NEAR(r.e.positionSeconds(), 2.0, 1e-6);
    r.e.seekSeconds(1.99); r.e.play(); r.go(4800);
    CHECK(r.e.positionSeconds() > 2.05);
    r.e.command(R"({"op":"setStopAt","enabled":false})");
    r.e.pause(); r.go(256);
  }
  // metronome: clicks on each beat at 120 bpm (every 24000 samples); accent louder on bar start
  json m = baseProject();
  Run mr(m);
  mr.e.setMetronome(true, 0);
  mr.e.play();
  mr.go(48000 * 2 + 100);
  auto onset = [&](int at) { float mxv = 0; for (int i = at; i < at + 200; ++i) mxv = std::max(mxv, std::fabs(mr.out[0][i])); return mxv; };
  CHECK(onset(0) > 0.5f);         // accent (gain 1.0)
  CHECK(onset(24000) > 0.2f && onset(24000) < 0.55f);  // beat 2 (gain 0.5)
  CHECK(onset(12000) < 1e-6f);
  CHECK(onset(96000) > 0.5f);     // next bar accent
  // the settings of the metronome are heard
  auto clicks = [&](const json& tr) { json q = baseProject(); q["transport"] = tr; Run c(q); c.e.setMetronome(true, 0); c.e.play(); c.go(48000);
    auto top = [&](int at) { float x = 0; for (int i = at; i < at + 200; ++i) x = std::max(x, std::fabs(c.out[0][i])); return x; };
    return std::pair<float, float>(top(0), top(24000)); };
  { const auto [a0, b0] = clicks(json::object()); const auto [a1, b1] = clicks({{"clickGain", .25}, {"clickAccentGain", .5}});
    CHECK(std::fabs(a1 / a0 - .5f) < .02f && std::fabs(b1 / b0 - .5f) < .02f);
    CHECK(clicks({{"clickDuringRecordOnly", true}}).first == 0.f); }
  // pre-roll + count-in only apply when recording; MIDI clock smoke
  mr.e.command(R"({"op":"setMidiClock","enabled":true})");
  mr.go(4800);
}

static void testMidi() {
  json p = baseProject();
  json midi = {{"lengthQn", 4.0}, {"notes", json::array({{{"pitch", 60}, {"startQn", 1.0}, {"lengthQn", 0.5}}})}};
  json clip = {{"id", "mc"}, {"position", 0.5}, {"length", 2.0}, {"takes", json::array({{{"source", {{"kind", "MIDI"}, {"midi", midi}}}}})}};
  p["tracks"].push_back({{"id", "inst"}, {"kind", "INSTRUMENT"}, {"panMode", "BALANCE"}, {"clips", json::array({clip})},
                         {"fx", {{"slots", json::array({{{"id", "s"}, {"pluginId", "test.synth"}}})}}}});
  g_firstNoteFrame.store(-1);
  Run r(p, 256);
  r.e.play();
  r.go(48000 * 2, 256);
  // clip at 0.5 s; note at QN 1 into the clip -> 0.5 s + 0.5 s at 120 bpm = 48000 samples
  std::printf("midi first note frame %lld\n", (long long)g_firstNoteFrame.load());
  CHECK(g_firstNoteFrame.load() == 48000);
  NEAR(r.out[0][47999], 0, 1e-7);
  NEAR(r.out[0][48000], 1, 1e-6);
  NEAR(r.out[0][48000 + 12000 - 2], 1, 1e-6);
  NEAR(r.out[0][48000 + 12000 + 1], 0, 1e-6);
  CHECK(g_firstNotePitch.load() == 60);
  // take transposition: shifts notes, drops those that leave the MIDI range
  for (auto [semis, want] : {std::pair{-5.0, 55}, std::pair{70.0, -1}}) {
    json q = p;
    q["tracks"].back()["clips"][0]["takes"][0]["pitchSemis"] = semis;
    g_firstNoteFrame.store(-1); g_firstNotePitch.store(-1);
    Run tr(q, 256);
    tr.e.play();
    tr.go(48000 * 2, 256);
    CHECK(g_firstNotePitch.load() == want);
  }
  // transpose via extra + audition via sendMidi
  r.e.sendMidi("inst", 0x90, 64, 100);
  r.go(256, 256);
  NEAR(r.out[0].back(), 1, 1e-6);
}

static void testRecord() {
  json p = baseProject();
  std::string dir = tmpDir();
  p["tracks"].push_back({{"id", "rec"}, {"recArm", true}, {"input", {{"kind", "AUDIO_HW"}, {"hw", {{"start", 0}, {"count", 2}}}}}});
  p["punch"] = {{"start", 0.5}, {"end", 1.0}, {"enabled", true}};
  Run r(p, 256, false);
  r.e.command(json({{"op", "setRecordDir"}, {"dir", dir}}).dump());
  r.e.record(true);
  r.e.play();
  r.go(48000 * 2, 256, [](int64_t i, int c) { return (float)((i % 1000) / 1000.0) * (c ? -1.f : 1.f); });
  r.e.stopTransport();
  r.go(256);
  json stopped;
  for (int k = 0; k < 100 && stopped.is_null(); ++k) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    json ev = json::parse(r.e.pollEvents());
    for (auto& e : ev["events"]) if (e["type"] == "RecordStopped") stopped = e;
  }
  CHECK(!stopped.is_null());
  if (stopped.is_null()) return;
  std::printf("recorded %s frames %lld start %.4f\n", stopped["path"].get<std::string>().c_str(), (long long)stopped["frames"], stopped["startSeconds"].get<double>());
  CHECK(stopped["frames"] == 24000);
  NEAR(stopped["startSeconds"].get<double>(), 0.5, 1e-9);  // no driver latency in this test
  std::vector<std::vector<float>> got;
  int sr = 0;
  CHECK(readWholeFile(stopped["path"], got, sr));
  int bad = 0;
  int k0 = got.empty() ? 0 : (int)std::lround(got[0][0] * 1000);
  for (int i = 0; i < 24000 && got.size() == 2; ++i) {
    double want = ((k0 + i) % 1000) / 1000.0;  // input is a continuous saw: recorded take must be gap-free
    if (std::fabs(got[0][i] - want) > 1e-6 || std::fabs(got[1][i] + want) > 1e-6) ++bad;
  }
  CHECK(bad == 0);
}

static void testExport() {
  int n = 48000;
  std::vector<float> l(n), r(n);
  std::mt19937 rng(7);
  for (int i = 0; i < n; ++i) { l[i] = (float)((int)(rng() % 20001) - 10000) / 20000.f; r[i] = 0.3f * std::sin(i * 0.05f); }
  std::string src = writeWav("noise.wav", {l, r});
  json p = baseProject();
  addSource(p, "n", src);
  p["tracks"].push_back({{"id", "t"}, {"name", "Noise"}, {"panMode", "BALANCE"}, {"clips", json::array({audioClip("c", "n", 0, 1)})}});
  Engine e;
  e.prepare(48000, 512, 2, 2);
  CHECK(e.loadProjectJson(p.dump()));
  std::string out = tmpDir() + "/mix.wav";
  json req = {{"settings", {{"format", "WAV"}, {"bitDepth", 32}}}, {"startSeconds", 0.0}, {"endSeconds", 1.0}, {"outputPath", out}};
  json res = json::parse(e.render(req.dump()));
  std::printf("render: %s\n", res.dump().c_str());
  std::vector<std::vector<float>> got;
  int sr = 0;
  CHECK(readWholeFile(out, got, sr));
  int bad = 0;
  for (int i = 0; i < n && got.size() == 2 && (int)got[0].size() >= n; ++i) if (got[0][i] != l[i] || got[1][i] != r[i]) ++bad;
  std::printf("export float32 mismatches: %d (len %zu)\n", bad, got.empty() ? 0 : got[0].size());
  CHECK(bad == 0);
  // 24-bit FLAC, no dither -> exactly the rounded samples
  std::string outf = tmpDir() + "/mix.flac";
  req["settings"] = {{"format", "FLAC"}, {"bitDepth", 24}};
  req["outputPath"] = outf;
  e.render(req.dump());
  CHECK(readWholeFile(outf, got, sr));
  bad = 0;
  for (int i = 0; i < n && got.size() == 2; ++i) {
    float ql = (float)(std::clamp(std::round(l[i] * 8388608.0), -8388608.0, 8388607.0) / 8388608.0);
    if (got[0][i] != ql) ++bad;
  }
  CHECK(bad == 0);
  // stems + normalize + SRC 44.1k
  req["settings"] = {{"format", "WAV"}, {"bitDepth", 24}, {"source", "MASTER_AND_STEMS"}, {"normalize", true}, {"normalizeTargetLufs", -60.0}, {"sampleRate", 44100}, {"dither", true}};
  req["outputPath"] = tmpDir() + "/stems.wav";
  res = json::parse(e.render(req.dump()));
  CHECK(res["files"].size() == 2);
  NEAR(res["lufsIntegrated"].get<double>(), -60.0, 0.3);
  CHECK(readWholeFile(res["files"][1], got, sr));
  CHECK(sr == 44100);
  NEAR((double)got[0].size(), 44100, 2);
  // PDC-aligned render: latency plugin on track -> output still starts at 0
  json q = p;
  q["tracks"][0]["fx"] = {{"slots", json::array({{{"id", "d"}, {"pluginId", "test.delay100"}}})}};
  Engine e2;
  e2.prepare(48000, 512, 2, 2);
  e2.loadProjectJson(q.dump());
  req = {{"settings", {{"format", "WAV"}, {"bitDepth", 32}}}, {"startSeconds", 0.0}, {"endSeconds", 1.0}, {"outputPath", tmpDir() + "/pdc.wav"}};
  e2.render(req.dump());
  CHECK(readWholeFile(tmpDir() + "/pdc.wav", got, sr));
  bad = 0;
  for (int i = 0; i < n && got.size() == 2; ++i) if (got[0][i] != l[i]) ++bad;
  CHECK(bad == 0);
}

static void testRtSafety() {
  int n = 48000 * 3;
  std::string p1 = writeWav("rt.wav", {dc(n, 0.3f), dc(n, 0.3f)});
  json p = baseProject();
  addSource(p, "o", p1);
  json lane = {{"target", "volume"}, {"points", json::array({{{"time", 0.0}, {"value", 0.2}}, {{"time", 2.0}, {"value", 1.0}}})}};
  json midi = {{"lengthQn", 4.0}, {"notes", json::array({{{"pitch", 60}, {"startQn", 0.5}, {"lengthQn", 0.5}}})}};
  p["tracks"].push_back({{"id", "a"}, {"clips", json::array({audioClip("c", "o", 0, 3, {{"fadeIn", {{"length", 0.1}}}})})}, {"automation", json::array({lane})},
                         {"sends", json::array({{{"id", "s"}, {"targetTrackId", "bus"}, {"level", 0.5}}})},
                         {"fx", {{"slots", json::array({{{"id", "d"}, {"pluginId", "test.delay100"}}, {{"id", "g"}, {"pluginId", "test.gain"}, {"wet", 0.5}}})}}}});
  p["tracks"].push_back({{"id", "k"}, {"kind", "INSTRUMENT"}, {"recArm", true}, {"input", {{"kind", "MIDI_ALL"}}},
                         {"clips", json::array({{{"id", "mc"}, {"position", 0.0}, {"length", 3.0}, {"loopSource", true}, {"takes", json::array({{{"source", {{"kind", "MIDI"}, {"midi", midi}}}}})}}})},
                         {"fx", {{"slots", json::array({{{"id", "s"}, {"pluginId", "test.synth"}}})}}}});
  p["tracks"].push_back({{"id", "r"}, {"recArm", true}, {"input", {{"kind", "AUDIO_HW"}, {"hw", {{"start", 0}, {"count", 2}}}}}});
  p["tracks"].push_back({{"id", "bus"}, {"kind", "BUS"}, {"solo", true}, {"soloMode", "AFL"}});
  p["loop"] = {{"start", 0.5}, {"end", 2.5}, {"enabled", true}};
  p["transport"] = {{"extra", {{"preRecordSeconds", 0.5}}}};
  for (bool offline : {true, false}) {
    Run r(p, 256, offline);
    r.e.command(json({{"op", "setRecordDir"}, {"dir", tmpDir()}}).dump());
    r.e.setMetronome(true, 0);
    r.e.record(true);
    r.e.play();
    if (!offline) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    g_rtAllocs.store(0);
    for (int k = 0; k < 40; ++k) {
      r.go(4800, 256, [](int64_t i, int) { return (float)std::sin(i * 0.01); });
      r.e.sendMidi("k", 0x90, 62, 90);
      r.e.setParam("a/pan", (k % 10) / 10.0);
      if (k == 20) r.e.command(R"({"op":"setParam","path":"a/send:s:level","value":0.2})");
      if (k == 25) r.e.command(R"({"op":"updateTrack","track":{"id":"bus","kind":"BUS","volume":0.7}})");  // graph swap while running
      r.e.pollEvents();
      if (!offline) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    r.e.stopTransport();
    r.go(512);
    std::printf("rt allocations in process() (%s): %d\n", offline ? "offline" : "disk thread", g_rtAllocs.load());
    CHECK(g_rtAllocs.load() == 0);
  }
}

static void testCommands() {
  json p = baseProject();
  Engine e;
  e.setOfflineMode(true);
  e.prepare(48000, 256, 2, 2);
  CHECK(e.loadProjectJson(p.dump()));
  auto okk = [&](const json& c) { json r = json::parse(e.command(c.dump())); if (!r.value("ok", false)) std::printf("cmd failed: %s -> %s\n", c.dump().c_str(), r.dump().c_str()); return r.value("ok", false); };
  CHECK(okk({{"op", "addTrack"}, {"track", {{"id", "x"}, {"kind", "AUDIO"}}}, {"index", 0}}));
  CHECK(okk({{"op", "updateTrack"}, {"track", {{"id", "x"}, {"kind", "AUDIO"}, {"volume", 0.5}}}}));
  CHECK(okk({{"op", "setParam"}, {"path", "x/volume"}, {"value", 0.25}}));
  CHECK(okk({{"op", "addClip"}, {"trackId", "x"}, {"clip", {{"id", "c"}, {"position", 0}, {"length", 1}}}}));
  CHECK(okk({{"op", "moveClip"}, {"clipId", "c"}, {"position", 2.0}, {"trackId", nullptr}}));
  CHECK(okk({{"op", "setAutomationPoint"}, {"trackId", "x"}, {"target", "volume"}, {"point", {{"time", 1.0}, {"value", 0.5}}}}));
  CHECK(okk({{"op", "removeAutomationPoint"}, {"trackId", "x"}, {"target", "volume"}, {"time", 1.0}}));
  CHECK(okk({{"op", "setTempoMap"}, {"tempoMap", {{"tempi", json::array({{{"qn", 0}, {"bpm", 90}}})}}}}));
  CHECK(okk({{"op", "setPlugin"}, {"trackId", "x"}, {"plugin", {{"id", "f"}, {"pluginId", "test.gain"}}}}));
  CHECK(okk({{"op", "removeClip"}, {"clipId", "c"}}));
  CHECK(okk({{"op", "listProcessors"}}));
  {  // catalogue with ParamInfo (mixer generic editors)
    json lp = json::parse(e.command(json({{"op", "listProcessors"}, {"params", true}}).dump()));
    bool sawParams = false;
    for (auto& x : lp["processors"]) if (x.contains("params") && !x["params"].empty()) sawParams = true;
    CHECK(sawParams);
  }
  {  // Project.recording + root decide where takes go
    json q = p; q["root"] = "/tmp/sonora_root"; q["recording"] = {{"dir", "Takes"}, {"format", "FLAC"}};
    CHECK(e.loadProjectJson(q.dump()));
    CHECK(e.loadProjectJson(p.dump()));
  }
  {  // a session cannot record outside its own folder
    const std::string root = tmpDir() + "/safe", bad = tmpDir() + "/stolen";
    for (const std::string& dir : {bad, std::string("../stolen"), std::string("a/../../stolen"), std::string("Takes")}) {
      json q = baseProject();
      q["tracks"].push_back({{"id", "../x"}, {"recArm", true}, {"input", {{"kind", "AUDIO_HW"}, {"hw", {{"start", 0}, {"count", 2}}}}}});
      q["root"] = root; q["recording"] = {{"dir", dir}};
      Run r(q, 256, false);
      auto until = [&](const char* type) {
        for (int k = 0; k < 500; ++k) {
          r.go(256, 256, [](int64_t, int) { return .1f; });
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          const json got = json::parse(r.e.pollEvents());
          for (auto& x : got["events"]) if (x["type"] == type) return true;
        }
        return false;
      };
      r.e.record(true); r.e.play(); CHECK(until("RecordStarted")); r.e.stopTransport(); CHECK(until("RecordStopped"));
    }
    std::error_code none;
    int takes = 0; for (auto& f : std::filesystem::directory_iterator(root + "/Takes", none)) takes += f.is_regular_file();
    CHECK(takes == 1 && std::filesystem::is_directory(root + "/Media") && !std::filesystem::exists(bad));
  }
  CHECK(!okk({{"op", "nope"}}));
  // feedback loop rejected
  CHECK(okk({{"op", "addTrack"}, {"track", {{"id", "y"}, {"kind", "BUS"}, {"output", {{"kind", "TRACK"}, {"targetTrackId", "x"}}}}}, {"index", 1}}));
  json r = json::parse(e.command(json({{"op", "updateTrack"}, {"track", {{"id", "x"}, {"output", {{"kind", "TRACK"}, {"targetTrackId", "y"}}}}}}).dump()));
  CHECK(r["ok"] == false);
  CHECK(okk({{"op", "removeTrack"}, {"trackId", "y"}}));
  json ev = json::parse(e.pollEvents());
  CHECK(ev.contains("transport") && ev.contains("meters") && ev["meters"].contains("master"));
  // devices: null driver always present
  json devs = json::parse(e.listDevices());
  bool hasNull = false;
  for (auto& d : devs) hasNull |= d["id"] == "null";
  CHECK(hasNull);
  Engine live;
  CHECK(live.start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})"));
  live.loadProjectJson(p.dump());
  live.play();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  NEAR(live.positionSeconds(), 0.3, 0.15);
  live.stop();
}

// ---------------- engine review regressions ----------------
class TestNaN : public Processor {  // a broken plugin: NaN / Inf output
 public:
  void prepare(double, int) override {}
  void process(AudioBuf& a, const AudioBuf*, const MidiBuf&, MidiBuf&, const TransportInfo&) override {
    for (int c = 0; c < a.nch; ++c) for (int i = 0; i < a.nframes; ++i) a.ch[c][i] = (i & 1) ? NAN : INFINITY;
  }
  int paramCount() const override { return 0; }
  ParamInfo paramInfo(int) const override { return {}; }
  void setParam(int, float) override {}
  float getParam(int) const override { return 0; }
  size_t saveState(uint8_t*, size_t) const override { return 0; }
  bool loadState(const uint8_t*, size_t) override { return true; }
};
SONORA_REGISTER("test.nan", TestNaN, "Test", "NaN", false);

static std::vector<json> collect(Engine& e, const char* type, size_t want) {
  std::vector<json> all;
  for (int k = 0; k < 150 && all.size() < want; ++k) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    json ev = json::parse(e.pollEvents());
    for (auto& x : ev["events"]) if (x["type"] == type) all.push_back(x);
  }
  return all;
}

static void testReview() {
  const json hwIn = {{"kind", "AUDIO_HW"}, {"hw", {{"start", 0}, {"count", 2}}}};
  {  // loop record with the wrap exactly on a block boundary (2 s = 375 x 256): one take per pass
    json p = baseProject();
    p["tracks"].push_back({{"id", "rec"}, {"recArm", true}, {"input", hwIn}});
    p["loop"] = {{"start", 0.0}, {"end", 2.0}, {"enabled", true}};
    Run r(p, 256, true);
    r.e.command(json({{"op", "setRecordDir"}, {"dir", tmpDir()}}).dump());
    r.e.record(true);
    r.e.play();
    for (int k = 0; k < 5; ++k) { r.go(48000, 256, [](int64_t, int) { return 0.1f; }); std::this_thread::sleep_for(std::chrono::milliseconds(40)); }
    r.e.stopTransport();
    r.go(256);
    auto st = collect(r.e, "RecordStopped", 3);
    std::printf("loop record: %zu takes\n", st.size());
    CHECK(st.size() == 3);
    if (st.size() == 3) { CHECK(st[0]["frames"] == 96000); CHECK(st[1]["frames"] == 96000); CHECK(st[2]["frames"] == 48000); }
  }
  {  // an armed track that is not monitored shows its input and sends none of it on
    for (const char* mon : {"OFF", "AUTO"}) {
      json p = baseProject();
      p["tracks"].push_back({{"id", "rec"}, {"recArm", true}, {"monitor", mon}, {"input", hwIn}});
      Run r(p, 256, true);
      r.go(4800, 256, [](int64_t, int) { return .5f; });
      const json m = json::parse(r.e.pollEvents())["meters"];
      CHECK(std::fabs(m["rec"]["peak"][0].get<double>() - .5) < .01 && std::fabs(m["rec"]["peak"][1].get<double>() - .5) < .01);
      CHECK((std::string(mon) == "OFF") == (r.out[0].back() == 0.f));
      r.go(4800, 256, [](int64_t, int) { return 1.2f; });
      CHECK(json::parse(r.e.pollEvents())["meters"]["rec"]["clip"] == true);
      r.go(9600, 256, [](int64_t, int) { return .1f; });
      r.e.pollEvents();
      r.go(4800, 256, [](int64_t, int) { return .1f; });
      CHECK(json::parse(r.e.pollEvents())["meters"]["rec"]["clip"] == false);  // the mark can be cleared
    }
  }
  {  // round-trip latency is exact on a simulated loopback (was short by block-1 frames)
    Run r(baseProject(), 256, true);
    const int D = 1000, B = 256;
    r.e.measureRoundTripLatency();
    std::vector<float> hist, ob(2 * B), ib(2 * B);
    float* op[2] = {ob.data(), ob.data() + B};
    const float* ip[2] = {ib.data(), ib.data() + B};
    for (int b = 0; b < 40; ++b) {
      for (int i = 0; i < B; ++i) { int64_t idx = (int64_t)hist.size() + i - D; ib[i] = idx >= 0 && idx < (int64_t)hist.size() ? hist[idx] : 0.f; ib[B + i] = 0; }
      r.e.processBlock(ip, 2, op, 2, B);
      hist.insert(hist.end(), op[0], op[0] + B);
    }
    double ms = -2;
    json ev = json::parse(r.e.pollEvents());
    for (auto& x : ev["events"]) if (x["type"] == "LatencyMeasured") ms = x["roundTripMs"];
    std::printf("latency: true %.4f ms measured %.4f ms\n", D * 1000.0 / 48000, ms);
    NEAR(ms, D * 1000.0 / 48000, 1e-6);
  }
  {  // MIDI recording: a note in the very block recording starts is kept; loop passes get their own notes
    json p = baseProject();
    p["tracks"].push_back({{"id", "m"}, {"kind", "MIDI"}, {"recArm", true}, {"input", {{"kind", "MIDI_ALL"}}}});
    p["loop"] = {{"start", 0.0}, {"end", 1.0}, {"enabled", true}};
    Run r(p, 256, true);
    r.e.record(true);
    r.e.play();
    r.e.sendMidi("m", 0x90, 60, 100);  // processed in the same block as the RecStart
    r.go(24064);
    r.e.sendMidi("m", 0x80, 60, 0);
    r.go(33536);  // -> 1.2 s (pass 2, 0.2 s)
    r.e.sendMidi("m", 0x90, 62, 100);
    r.go(9728);
    r.e.sendMidi("m", 0x80, 62, 0);
    r.go(9728);
    r.e.stopTransport();
    r.go(256);
    auto st = collect(r.e, "MidiRecorded", 2);
    for (auto& s : st) std::printf("midi take %d notes %s\n", s["take"].get<int>(), s["notes"].dump().c_str());
    CHECK(st.size() == 2);
    if (st.size() == 2) {
      CHECK(st[0]["notes"].size() == 1 && st[0]["notes"][0]["pitch"] == 60);
      CHECK(st[1]["notes"].size() == 1 && st[1]["notes"][0]["pitch"] == 62);
    }
  }
  {  // latency compensation: INPUT gets PDC, OUTPUT gets none
    json p = baseProject();
    p["tracks"].push_back({{"id", "x"}, {"fx", {{"slots", json::array({{{"id", "d"}, {"pluginId", "test.delay100"}}})}}}});
    p["tracks"].push_back({{"id", "i"}, {"recArm", true}, {"input", hwIn}});
    p["tracks"].push_back({{"id", "o"}, {"recArm", true}, {"recMode", "OUTPUT"}, {"input", hwIn}});
    Run r(p, 256, true);
    r.e.command(json({{"op", "setRecordDir"}, {"dir", tmpDir()}}).dump());
    r.e.record(true);
    r.e.play();
    r.go(12800);
    r.e.stopTransport();
    r.go(256);
    std::map<std::string, int> comp;
    for (auto& s : collect(r.e, "RecordStopped", 2)) comp[s["trackId"]] = s["latencyCompensationFrames"];
    std::printf("record compensation: INPUT %d OUTPUT %d\n", comp.count("i") ? comp["i"] : -1, comp.count("o") ? comp["o"] : -1);
    CHECK(comp.count("i") && comp["i"] == 100);
    CHECK(comp.count("o") && comp["o"] == 0);
  }
  {  // NaN/Inf from a plugin never reaches meters or the driver
    json p = baseProject();
    p["tracks"].push_back({{"id", "n"}, {"fx", {{"slots", json::array({{{"id", "f"}, {"pluginId", "test.nan"}}})}}}});
    Run r(p, 256, true);
    r.go(2048);
    int bad = 0;
    for (auto& ch : r.out) for (float v : ch) bad += !std::isfinite(v);
    json ev = json::parse(r.e.pollEvents());
    CHECK(bad == 0);
    CHECK(ev["meters"]["n"]["peak"][0].is_number() && ev["meters"]["master"]["peak"][0].is_number());
  }
  {  // 80-channel callback, 4x maxBlock: split path stays within its 64-pointer arrays
    Run r(baseProject(), 256, true);
    const int C = 80, n = 1024;
    std::vector<float> ib((size_t)C * n, 0.25f), ob((size_t)C * n, 1.f);
    std::vector<const float*> ip(C);
    std::vector<float*> op(C);
    for (int c = 0; c < C; ++c) { ip[c] = ib.data() + (size_t)c * n; op[c] = ob.data() + (size_t)c * n; }
    r.e.processBlock(ip.data(), C, op.data(), C, n);
    CHECK(std::isfinite(op[0][n - 1]));
  }
  {  // malformed JSON field types are errors, not exceptions (JNI would std::terminate)
    Engine e;
    e.setOfflineMode(true);
    e.prepare(48000, 256, 2, 2);
    CHECK(json::parse(e.command(R"({"op":"updateTrack"})"))["ok"] == false);
    CHECK(json::parse(e.command(R"({"op":"setLoop","start":1,"end":2,"enabled":1})"))["ok"] == false);
    CHECK(!e.loadProjectJson(R"({"recording":{"dir":5}})"));
    CHECK(e.start(R"({"inputDeviceId":null,"outputDeviceId":null,"driver":"null"})"));
    e.stop();
  }
}

// Races between control, poll, MIDI/producer and audio threads (run under TSan/ASan for detection).
static void testConcurrency() {
  json p = baseProject();
  p["tracks"].push_back({{"id", "a"}, {"kind", "MIDI"}, {"recArm", true}, {"input", {{"kind", "MIDI_ALL"}}}});
  Engine e;
  e.prepare(48000, 256, 2, 2);
  CHECK(e.loadProjectJson(p.dump()));
  std::atomic<bool> stop{false};
  std::atomic<int64_t> blocks{0};
  std::thread audio([&] {
    std::vector<float> ob(512), ib(512, 0.f);
    float* op[2] = {ob.data(), ob.data() + 256};
    const float* ip[2] = {ib.data(), ib.data() + 256};
    while (!stop) { e.processBlock(ip, 2, op, 2, 256); ++blocks; }
  });
  std::thread poller([&] { while (!stop) e.pollEvents(); });
  auto producer = [&](int seed) {
    int k = seed;
    while (!stop) {
      e.sendMidi("a", 0x90, 60 + (k & 7), 100);
      if (k % 50 == 0) e.play(); else if (k % 50 == 25) e.pause();
      if (k % 10 == 0) e.seekSeconds(0.01 * (k % 7));
      ++k;
    }
  };
  std::thread p1(producer, 0), p2(producer, 13);
  std::thread ctl([&] {
    for (int k = 0; !stop; ++k) e.command(json({{"op", "updateTrack"}, {"track", {{"id", "a"}, {"kind", "MIDI"}, {"volume", (k % 10) / 10.0}}}}).dump());
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(800));
  stop = true;
  for (auto* t : {&audio, &poller, &p1, &p2, &ctl}) t->join();
  std::printf("concurrency: %lld blocks\n", (long long)blocks.load());
  CHECK(blocks > 0);
  // driver replaced by start()/stop() while another thread polls
  Engine live;
  live.loadProjectJson(p.dump());
  std::atomic<bool> st2{false};
  std::thread poll2([&] { while (!st2) live.pollEvents(); });
  for (int k = 0; k < 15; ++k) {
    CHECK(live.start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})"));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    live.stop();
  }
  st2 = true;
  poll2.join();
}

// ---------------- driver selection / start recovery ----------------
// Fakes registered in link order like Android (usb before oboe): "usb" always fails like a not-attached device,
// "oboe" runs a 5 ms callback thread and can be told to fail open.
static std::atomic<bool> g_oboeFail{false};
static std::atomic<float> g_oboePeak{0.f};
class FakeUsbDriver : public IAudioDriver {
 public:
  std::string name() const override { return "usb"; }
  std::vector<AudioDeviceInfo> listDevices() override { return {}; }
  bool open(const AudioDeviceConfig& c, AudioCallback*) override { err_ = "USB device not attached: " + c.outputId; return false; }
  bool start() override { return false; }
  void stop() override {}
  void close() override {}
  bool isRunning() const override { return false; }
  int sampleRate() const override { return 48000; }
  int bufferSize() const override { return 256; }
  int inputChannels() const override { return 0; }
  int outputChannels() const override { return 0; }
  std::string lastError() const override { return err_; }
  std::string err_;
};
class FakeOboeDriver : public IAudioDriver {
 public:
  ~FakeOboeDriver() override { stop(); }
  std::string name() const override { return "oboe"; }
  std::vector<AudioDeviceInfo> listDevices() override {
    AudioDeviceInfo d; d.id = "aaudio:2"; d.name = "Built-in speaker"; d.outChannels = 2; return {d};
  }
  bool open(const AudioDeviceConfig& c, AudioCallback* cb) override {
    if (g_oboeFail) { err_ = "cannot open output"; return false; }
    cb_ = cb; nIn_ = c.inChannels; return true;
  }
  bool start() override {
    if (run_) return true;
    run_ = true;
    th_ = std::thread([this] {
      std::vector<float> ib(2 * 256, 0.f), ob(2 * 256);
      const float* ip[2] = {ib.data(), ib.data() + 256};
      float* op[2] = {ob.data(), ob.data() + 256};
      while (run_) {
        cb_->audioCallback(ip, nIn_, op, 2, 256);
        float pk = g_oboePeak.load();
        for (float v : ob) pk = std::max(pk, std::fabs(v));
        g_oboePeak.store(pk);
        std::this_thread::sleep_for(std::chrono::microseconds(5333));
      }
    });
    return true;
  }
  void stop() override { run_ = false; if (th_.joinable()) th_.join(); }
  void close() override { stop(); }
  bool isRunning() const override { return run_; }
  int sampleRate() const override { return 48000; }
  int bufferSize() const override { return 256; }
  int inputChannels() const override { return std::min(nIn_, 2); }
  int outputChannels() const override { return 2; }
  std::string lastError() const override { return err_; }
  AudioCallback* cb_ = nullptr;
  int nIn_ = 0;
  std::atomic<bool> run_{false};
  std::thread th_;
  std::string err_;
};
SONORA_REGISTER_DRIVER("usb", FakeUsbDriver);
SONORA_REGISTER_DRIVER("oboe", FakeOboeDriver);

static json pollState(Engine& e, json* events = nullptr) {
  json j = json::parse(e.pollEvents());
  if (events) for (auto& x : j["events"]) events->push_back(x);
  return j;
}
static bool waitFor(std::function<bool()> f, int ms = 2000) {
  for (int i = 0; i < ms / 5; ++i) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
  return f();
}

static void testDrivers() {
  {  // no driver / device id: oboe, never usb (Xiaomi Pad 5: 'USB device not attached', silent play button)
    g_oboeFail = false;
    Engine e;
    CHECK(e.start(R"({"inputDeviceId":null,"outputDeviceId":null,"sampleRate":48000,"bufferFrames":256})"));
    json st = pollState(e)["state"];
    CHECK(st.value("driver", "") == "oboe");
    CHECK(st.value("running", false));
    CHECK(!st.contains("error"));
    CHECK(e.start(R"({"preferDirectUsb":true})"));  // direct USB wanted but no usb: id -> still oboe
    CHECK(pollState(e)["state"].value("driver", "") == "oboe");
    CHECK(e.start(R"({"outputDeviceId":"aaudio:2"})"));  // owner of the id
    CHECK(pollState(e)["state"].value("driver", "") == "oboe");
    CHECK(!e.start(R"({"outputDeviceId":"usb:1234:5678","preferDirectUsb":true})"));  // explicit direct USB
    st = pollState(e)["state"];
    CHECK(!st.value("running", true));
    CHECK(st.value("error", "").find("usb") != std::string::npos);
    e.stop();
  }
  {  // transport without a stream: clear error, no silent queueing; play retries the last config
    g_oboeFail = true;
    Engine e;
    json p = baseProject();
    CHECK(e.loadProjectJson(p.dump()));
    CHECK(!e.start("{}"));
    json ev = json::array();
    e.play();
    json st = pollState(e, &ev);
    bool noStream = false;
    for (auto& x : ev) noStream |= x.value("code", "") == "noStream";
    CHECK(noStream);
    CHECK(st["state"].value("error", "").find("audio stream not running") != std::string::npos);
    CHECK(!st["transport"].value("playing", true));
    g_oboeFail = false;  // device available again: play itself restarts the stream
    e.play();
    CHECK(waitFor([&] { json s = pollState(e); return s["state"].value("running", false) && s["transport"].value("playing", false); }));
    CHECK(!pollState(e)["state"].contains("error"));
    e.seekSeconds(0);
    e.stopTransport();
    e.stop();
  }
  {  // restart after a failed start recovers the disk thread: clip audio reaches the device
    int n = 48000;
    std::string w = writeWav("drv_dc.wav", {dc(n, 0.5f), dc(n, 0.5f)});
    json p = baseProject();
    addSource(p, "s", w);
    p["tracks"].push_back({{"id", "t"}, {"clips", json::array({audioClip("c", "s", 0, 1.0)})}});
    g_oboeFail = true;
    Engine e;
    CHECK(!e.start("{}"));
    e.setRouting("{}");  // rebuild() makes the engine prepared before any project load
    CHECK(e.loadProjectJson(p.dump()));
    g_oboeFail = false;
    CHECK(e.start("{}"));
    g_oboePeak = 0;
    e.play();
    CHECK(waitFor([&] { return g_oboePeak.load() > 0.4f; }));
    e.stop();
  }
  {  // host-driven engine (never start()ed): disk thread runs after rebuild-before-load, clip audible
    int n = 48000;
    std::string w = writeWav("drv_dc2.wav", {dc(n, 0.5f), dc(n, 0.5f)});
    json p = baseProject();
    addSource(p, "s", w);
    p["tracks"].push_back({{"id", "t"}, {"clips", json::array({audioClip("c", "s", 0, 1.0)})}});
    Engine e;
    e.setRouting("{}");
    CHECK(e.loadProjectJson(p.dump()));
    e.play();
    std::vector<float> ob(512), ib(512, 0.f);
    float* op[2] = {ob.data(), ob.data() + 256};
    const float* ip[2] = {ib.data(), ib.data() + 256};
    float pk = 0;
    for (int b = 0; b < 150 && pk < 0.4f; ++b) {
      e.processBlock(ip, 2, op, 2, 256);
      for (float v : ob) pk = std::max(pk, std::fabs(v));
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(pk > 0.4f);
  }
  {  // input level per hardware channel + test tone
    Engine e;
    e.setOfflineMode(true);
    e.prepare(48000, 256, 2, 2);
    CHECK(e.loadProjectJson(baseProject().dump()));
    std::vector<float> ob(512), ib(512, 0.f);
    for (int i = 0; i < 256; ++i) ib[256 + i] = 0.25f;  // input 2 only
    float* op[2] = {ob.data(), ob.data() + 256};
    const float* ip[2] = {ib.data(), ib.data() + 256};
    e.command(R"({"op":"testTone","enabled":true})");
    e.processBlock(ip, 2, op, 2, 256);
    json lv = json::parse(e.command(R"({"op":"inputLevels"})"));
    CHECK(lv["peaks"].size() == 2);
    NEAR(lv["peaks"][0].get<double>(), 0, 1e-9);
    NEAR(lv["peaks"][1].get<double>(), 0.25, 1e-6);
    NEAR(json::parse(e.command(R"({"op":"inputLevels"})"))["peaks"][1].get<double>(), 0, 1e-9);  // reset on read
    float pk = 0;
    for (float v : ob) pk = std::max(pk, std::fabs(v));
    CHECK(pk > 0.1f && pk < 0.13f);
    e.command(R"({"op":"testTone","enabled":false})");
    e.processBlock(ip, 2, op, 2, 256);
    pk = 0;
    for (float v : ob) pk = std::max(pk, std::fabs(v));
    NEAR(pk, 0, 1e-9);
  }
}

int main(int argc, char** argv) {
  std::map<std::string, std::function<void()>> groups = {
      {"tempo", testTempo}, {"resampler", testResampler}, {"meter", testMeter}, {"flac", testFlac}, {"mixing", testMixing},
      {"pdc", testPdc}, {"fades", testFadesClips}, {"bend", testBendAndLanes}, {"curve", testFadeCurveAndPreRoll}, {"preview", testPreview}, {"automation", testAutomation}, {"transport", testTransport}, {"midi", testMidi},
      {"record", testRecord}, {"export", testExport}, {"rtsafety", testRtSafety}, {"commands", testCommands},
      {"review", testReview}, {"concurrency", testConcurrency}, {"drivers", testDrivers}};
  std::string g = argc > 1 ? argv[1] : "all";
  for (auto& [name, fn] : groups)
    if (g == "all" || g == name) { std::printf("== %s\n", name.c_str()); fn(); }
  std::printf(g_fail ? "FAILED (%d)\n" : "OK\n", g_fail);
  return g_fail ? 1 : 0;
}
