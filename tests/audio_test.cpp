// Drivers, plugin scanner, VST3 processor, session glue. Silent: no sound device is opened unless TRAM_REAL_AUDIO=1
// (then with zeros as output). Editors are only opened with TRAM_EDITOR=1 (needs an X display).
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QThread>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include "audio/plugin_host.h"
#include "audio/jack_driver.h"
#include "audio/plugin_scanner.h"
#include "sonora/processor_registry.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
using namespace tram;

static thread_local bool gRt = false;
static std::atomic<int> gAllocs{0};
void* operator new(size_t n) { if (gRt) ++gAllocs; if (void* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { if (gRt && p) ++gAllocs; std::free(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }

static void spin(int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }
static bool scan(const QStringList& dirs) {
  auto& s = PluginScanner::instance();
  QEventLoop loop;
  QObject::connect(&s, &PluginScanner::finished, &loop, &QEventLoop::quit);
  QTimer::singleShot(50000, &loop, [&] { loop.exit(1); });
  s.scan(dirs);
  return loop.exec() == 0;
}

struct Block {  // stereo in place, mono sidechain
  float l[512], r[512], s[512];
  sonora::AudioBuf a{}, sc{};
  sonora::MidiEvent ev[16], oev[64];
  sonora::MidiBuf in{ev, 0, 16}, out{oev, 0, 64};
  Block(float x, float side) {
    for (int i = 0; i < 512; ++i) { l[i] = r[i] = x; s[i] = side; }
    a.ch[0] = l; a.ch[1] = r; a.nch = 2; a.nframes = 512;
    sc.ch[0] = s; sc.nch = 1; sc.nframes = 512;
  }
  void run(sonora::Processor& p, bool side = true) {
    gRt = true;
    p.process(a, side ? &sc : nullptr, in, out, {120, 4, 4, 0, 0, true, false, false});
    gRt = false;
  }
};
static std::vector<uint8_t> state(const sonora::Processor& p) { std::vector<uint8_t> b(p.saveState(nullptr, 0)); p.saveState(b.data(), b.size()); return b; }
static double render(sonora::Engine& e, int blocks) {
  std::vector<float> l(512), r(512);
  float* out[2] = {l.data(), r.data()};
  double peak = 0;
  for (int i = 0; i < blocks; ++i) { e.processBlock(nullptr, 0, out, 2, 512); for (float s : l) peak = std::max(peak, (double)std::fabs(s)); }
  return peak;
}

static int drivers() {
  auto d = sonora::DriverRegistry::create("rtaudio");
  CHECK(d);
  struct : sonora::AudioCallback { std::atomic<int> n{0}, stopped{0};
    void audioCallback(const float* const*, int, float* const* out, int nOut, int f) override { for (int c = 0; c < nOut; ++c) std::fill_n(out[c], f, 0.f); ++n; }
    void audioDeviceStopped() override { ++stopped; } } cb;
  sonora::AudioDeviceConfig cfg;
  cfg.outputId = "alsa:no such device";
  CHECK(!d->open(cfg, &cb) && !d->lastError().empty() && !d->isRunning() && !d->start());
  cfg.inputId = "pulse:x";
  CHECK(!d->open(cfg, &cb) && d->lastError().find("same audio system") != std::string::npos);
  sonora::Engine e;
  CHECK(!e.start(R"({"driver":"rtaudio","outputDeviceId":"alsa:no such device"})"));
  CHECK(json::parse(e.pollEvents())["state"]["error"].get<std::string>().find("not available") != std::string::npos);

  auto m = sonora::DriverRegistry::createMidi("rtmidi");
  CHECK(m && !m->openInput("in:nothing") && !m->openOutput("out:nothing"));
  std::string in, out;
  for (auto& p : m->listPorts()) if (p.name.find("Midi Through") != std::string::npos) (p.isInput ? in : out) = p.id;
  if (!in.empty() && !out.empty()) {  // ALSA's software loopback
    std::atomic<int> got{0};
    m->setInputCallback([&](const std::string& id, const uint8_t* b, size_t n, int64_t) { if (id == in && n == 3 && b[0] == 0xBF && b[1] == 119 && b[2] == 5) ++got; });
    CHECK(m->openInput(in));
    const uint8_t msg[] = {0xBF, 119, 5};
    CHECK(m->send(out, msg, 3, 0));
    spin(200);
    CHECK(got == 1);
    m->setInputCallback(nullptr);
    std::puts("midi loopback ok");
  }

  auto j = sonora::DriverRegistry::create("jack");  // PipeWire; without a server it says so
  cfg.inputId.clear(); cfg.outputId = "pipewire:no such card";
#ifdef __linux__
  CHECK(j && !j->open(cfg, &cb) && !j->lastError().empty() && !j->isRunning() && !j->start());
#else
  CHECK(!j);
#endif

  if (!qEnvironmentVariableIsSet("TRAM_REAL_AUDIO")) return 0;
  if (qEnvironmentVariable("TRAM_REAL_AUDIO").startsWith("pipewire")) d = std::move(j);  // "pipewire:" is its default card
  for (auto& i : d->listDevices()) std::printf("  %s in %d out %d\n", i.id.c_str(), i.inChannels, i.outChannels);
  const QString want = qEnvironmentVariable("TRAM_REAL_AUDIO");  // 1 or a device id
  sonora::AudioDeviceConfig real;
  if (want != "1" && want != "pipewire:") real.outputId = want.toStdString();
  real.inChannels = qEnvironmentVariableIntValue("TRAM_REAL_INPUTS");
  if (!d->open(real, &cb) || !d->start()) { std::fprintf(stderr, "real device: %s\n", d->lastError().c_str()); return 1; }
  bool listed = false;
  for (auto& i : d->listDevices()) listed |= i.id == real.outputId;
  CHECK(real.outputId.empty() || listed);  // still there while in use
  cb.n = 0;
  spin(qEnvironmentVariableIntValue("TRAM_REAL_MS") ? qEnvironmentVariableIntValue("TRAM_REAL_MS") : 1000);
  std::printf("real device: %d Hz, %d frames, in %d out %d, latency %d+%d, callbacks %d, xruns %u, running %d, stopped %d, '%s'\n", d->sampleRate(), d->bufferSize(),
              d->inputChannels(), d->outputChannels(), d->inputLatencyFrames(), d->outputLatencyFrames(), cb.n.load(), d->xrunCount(), d->isRunning(), cb.stopped.load(), d->lastError().c_str());
  CHECK(cb.n > 0);
  for (auto& t : tram::jack::targets()) std::printf("  to %s: %zu\n", t.name.c_str(), t.ports.size());
  if (const auto l = tram::jack::links(); d->name() == "jack") {
    CHECK(l.size() >= 2 && l[0].first == 0);
    CHECK(tram::jack::link(0, l[0].second, false) && tram::jack::links().size() == l.size() - 1);
    CHECK(tram::jack::link(0, l[0].second, true) && tram::jack::links() == l);
  }
  d->close();
  CHECK(!tram::jack::outputs());
  return 0;
}

static int hosting(const QString& tmp) {
  auto& sc = PluginScanner::instance();
  const QString cache = tmp + "/cache.json", plugs = QCoreApplication::applicationDirPath() + "/testplugs";
  sc.setCacheFile(cache);
  int probes = 0;
  QObject::connect(&sc, &PluginScanner::progress, [&] { ++probes; });
  CHECK(scan({plugs}));
  CHECK(probes == 2 && sc.plugins().size() == 1 && sc.plugins()[0].name == "Tram Test Gain");
  CHECK(sc.blocked().size() == 1 && sc.blocked().firstKey().contains("TramTestCrash") && sc.blocked().first().contains("crashed"));
  sc.setCacheFile(cache);  // as after a restart: nothing is probed again, the offender stays out
  CHECK(sc.plugins().size() == 1 && sc.blocked().size() == 1);
  CHECK(scan({plugs}) && probes == 2);
  sc.unblock(sc.blocked().firstKey());
  CHECK(scan({plugs}) && probes == 3 && sc.blocked().size() == 1);

  const std::string id = "vst3:" + sc.plugins()[0].uid;
  CHECK(sonora::ProcessorRegistry::find(id) && !sonora::ProcessorRegistry::find(id)->isInstrument);
  auto p = sonora::ProcessorRegistry::create(id);
  p->prepare(48000, 200);  // smaller than the blocks below: must be split
  CHECK(p->paramCount() == 1 && p->paramInfo(0).id == 7 && std::string(p->paramInfo(0).name) == "Gain" && p->latencySamples() == 64);
  p->setParam(7, 0.5f);
  { Block b(1.f, 0.25f); b.run(*p); CHECK(b.l[0] == 0.75f && b.r[511] == 0.75f); }
  { Block b(1.f, 0.25f); b.run(*p, false); CHECK(b.l[0] == 0.5f && b.l[511] == 0.5f); }
  CHECK(gAllocs == 0);
  p->setParam(7, 0.25f);  // never processed: the saved state must have it all the same
  const auto st = state(*p);
  auto q = sonora::ProcessorRegistry::create(id);
  q->prepare(48000, 512);
  CHECK(q->loadState(st.data(), st.size()) && q->getParam(7) == 0.25f && state(*q) == st);
  { Block b(1.f, 0); b.run(*q); CHECK(b.l[100] == 0.25f); }
  CHECK(!q->loadState(st.data(), 9) && state(*q).size() == 9);  // refused: kept as it came

  auto miss = sonora::ProcessorRegistry::create("vst3:00000000000000000000000000000000");
  miss->prepare(48000, 512);
  CHECK(miss->loadState(st.data(), st.size()) && state(*miss) == st && miss->paramCount() == 0);
  { Block b(0.3f, 1); b.run(*miss); CHECK(b.l[5] == 0.3f); }
  CHECK(!sonora::ProcessorRegistry::create("other:1"));

  // Through the engine: track B is silent and only hears the synth on A through the plugin's sidechain input.
  Doc d;
  EngineBridge br(&d);
  AppContext ctx(&d, &br);
  PluginHost host(&ctx);
  d.edit("setup", [&](json& j) {
    j["tracks"] = json::parse(R"([{"id":"A","name":"A","kind":"INSTRUMENT","volume":1.0,"output":{"kind":"NONE"},"fx":{"slots":[{"id":"s","pluginId":"sonora.synth"}]},
      "clips":[{"id":"c1","position":0.0,"length":64.0,"timeBase":"BEATS","takes":[{"id":"t1","source":{"kind":"MIDI","midi":{"id":"m1","lengthQn":64.0,
      "notes":[{"id":"n1","pitch":60,"velocity":110,"startQn":0.0,"lengthQn":60.0}]}}}]}]},
      {"id":"B","name":"B","kind":"AUDIO","volume":1.0,"fx":{"slots":[{"id":"g","sidechainSource":"A"}]}}])");
    j["tracks"][1]["fx"]["slots"][0]["pluginId"] = id;
  });
  br.flush();
  auto& e = br.engine();
  e.setOfflineMode(true);
  e.play();
  CHECK(render(e, 100) > 0.01);
  CHECK(e.latencySamples() == 64);

  // An edit in the plugin's window lands in the Doc without restarting the instance; undo brings the old state back.
  host.captureAll();
  auto slot = [&] { return d.p()["tracks"][1]["fx"]["slots"][0]; };
  const std::string before = slot().value("stateBase64", "");
  auto inst = std::dynamic_pointer_cast<Vst3Processor>(e.processor("B", "g"));
  CHECK(!before.empty() && inst);
  inst->setParam(7, 0.125f);
  host.captureAll();
  CHECK(slot().value("stateBase64", "") != before && e.processor("B", "g") == inst);
  d.undo();
  br.flush();
  CHECK(slot().value("stateBase64", "") == before && e.processor("B", "g") != inst && e.processor("B", "g")->getParam(7) == 1.f);

  // Not installed when the project is opened: nothing is lost, and it comes alive when a scan finds it.
  sc.setCacheFile(tmp + "/empty.json");
  d.edit("add", [&](json& j) { j["tracks"][1]["fx"]["slots"].push_back({{"id", "h"}, {"pluginId", id}, {"params", {{"7", 0.5}}}}); });
  host.captureAll();
  auto h = std::dynamic_pointer_cast<Vst3Processor>(e.processor("B", "h"));
  CHECK(h && !h->plugin() && !h->error().empty() && d.p()["tracks"][1]["fx"]["slots"][1]["params"]["7"] == 0.5);
  CHECK(scan({plugs}));
  h = std::dynamic_pointer_cast<Vst3Processor>(e.processor("B", "h"));
  CHECK(h && h->plugin() && h->getParam(7) == 0.5f);
  return 0;
}

static int dexed(const QString& tmp) {
  const QString dir = QDir::homePath() + "/.vst3";
  if (!QDir(dir + "/Dexed.vst3").exists()) { std::puts("Dexed not installed: skipped"); return 0; }
  auto& sc = PluginScanner::instance();
  sc.setCacheFile(tmp + "/dexed.json");
  CHECK(scan({dir}));
  std::string id;
  for (auto& p : sc.plugins()) if (p.name == "Dexed") { id = "vst3:" + p.uid; CHECK(p.instrument); }
  CHECK(!id.empty());
  Doc d;
  EngineBridge br(&d);
  AppContext ctx(&d, &br);
  PluginHost host(&ctx);
  QObject::connect(&host, &PluginHost::problem, [](const QString& m) { std::printf("problem: %s\n", qPrintable(m)); });
  d.edit("setup", [&](json& j) {
    j["tracks"] = json::parse(R"([{"id":"A","name":"Keys","kind":"INSTRUMENT","volume":1.0,"fx":{"slots":[{"id":"x"}]},
      "clips":[{"id":"c1","position":0.0,"length":16.0,"timeBase":"BEATS","takes":[{"id":"t1","source":{"kind":"MIDI","midi":{"id":"m1","lengthQn":16.0,
      "notes":[{"id":"n1","pitch":60,"velocity":110,"startQn":0.0,"lengthQn":8.0}]}}}]}]}])");
    j["tracks"][0]["fx"]["slots"][0]["pluginId"] = id;
  });
  br.flush();
  auto& e = br.engine();
  e.setOfflineMode(true);
  e.play();
  const double peak = render(e, 100);
  auto p = std::dynamic_pointer_cast<Vst3Processor>(e.processor("A", "x"));
  CHECK(p && p->plugin());
  std::printf("Dexed: peak %.3f, %d params, latency %d, '%s'\n", peak, p->paramCount(), p->latencySamples(), p->plugin()->layoutNote().c_str());
  CHECK(peak > 0.01 && peak < 4 && p->paramCount() > 100);

  { Block b(0, 0); b.in.n = 1; b.ev[0] = {10, 0x90, 64, 100, nullptr, 0}; gAllocs = 0; b.run(*p); std::printf("Dexed: allocations in process %d\n", gAllocs.load()); }

  int pid = -1;
  for (int i = 0; i < p->paramCount() && pid < 0; ++i) if (std::string(p->paramInfo(i).name) == "Cutoff") pid = p->paramInfo(i).id;
  if (pid < 0) pid = p->paramInfo(1).id;
  p->setParam(pid, 0.4f);
  render(e, 4);
  host.captureAll();
  const auto st = state(*p);
  auto q = sonora::ProcessorRegistry::create(id);
  q->prepare(48000, 512);
  CHECK(q->loadState(st.data(), st.size()));
  std::printf("Dexed: state %zu bytes, param %s = %.3f after reload\n", st.size(), p->paramInfo(0).name, q->getParam(pid));
  CHECK(std::fabs(q->getParam(pid) - 0.4f) < 0.02);

  // Offline render on a worker thread, as an export does.
  std::string res;
  const std::string wav = (tmp + "/dexed.wav").toStdString();
  QThread* t = QThread::create([&] { res = e.render(json{{"settings", {{"format", "WAV"}}}, {"startSeconds", 0}, {"endSeconds", 2}, {"outputPath", wav}}.dump()); });
  t->start();
  while (!t->isFinished()) spin(20);
  delete t;
  std::printf("Dexed: render %s\n", res.substr(0, 160).c_str());
  CHECK(!json::parse(res).contains("error") && QFileInfo(tmp + "/dexed.wav").size() > 100000);
  spin(50);

  if (qEnvironmentVariableIsSet("TRAM_EDITOR")) {
    CHECK(host.openEditor("A", "x"));
    auto* ed = host.editor("A", "x");
    std::printf("Dexed: editor %dx%d on %s, %s\n", ed->viewSize().width(), ed->viewSize().height(), qPrintable(QGuiApplication::platformName()), ed->widget() ? "QWidget" : "own X11 window");
    std::fflush(stdout);
    const json was = d.p();
    spin(qEnvironmentVariableIntValue("TRAM_EDITOR") > 1 ? qEnvironmentVariableIntValue("TRAM_EDITOR") : 1500);
    if (d.p() != was) std::printf("Dexed: moved by hand, now %.3f, undo step '%s'\n", p->getParam(pid), qPrintable(d.undoNames().last()));
    d.undo();  // replaces the instance under the open window: it must follow
    spin(600);
    auto* ed2 = host.editor("A", "x");
    CHECK(ed2 && ed2->processor() == e.processor("A", "x").get());
    ed2->close();
    spin(100);
    CHECK(!host.editor("A", "x") && host.openEditor("A", "x"));  // and open again
    spin(300);
    d.edit("remove", [](json& j) { j["tracks"].clear(); });
    spin(500);
    CHECK(!host.editor("A", "x"));
    std::puts("editor ok");
  }
  return 0;
}

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  QTemporaryDir tmp;
  if (int r = drivers()) return r;
  if (int r = hosting(tmp.path())) return r;
  if (int r = dexed(tmp.path())) return r;
  std::puts("audio ok");
}
