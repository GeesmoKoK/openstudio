#include <QCoreApplication>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include "core/engine_bridge.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
using namespace tram;

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  Doc d;
  EngineBridge b(&d);
  const std::string id = newId("trk");
  d.edit("Add track", [&](json& p) {
    json t = json::parse(R"({"name":"Keys","kind":"INSTRUMENT","volume":1.0,
      "fx":{"slots":[{"id":"fx1","pluginId":"sonora.synth"}]},
      "clips":[{"id":"c1","position":0.0,"length":4.0,"timeBase":"BEATS","takes":[{"id":"t1","source":{"kind":"MIDI",
        "midi":{"id":"m1","lengthQn":4.0,"notes":[{"id":"n1","pitch":60,"velocity":110,"startQn":0.0,"lengthQn":3.0}]}}}]}]})");
    t["id"] = id;
    p["tracks"].push_back(t);
  });
  for (double v : {0.9, 0.8, 0.7}) d.edit("Volume", [&](json& p) { (*Doc::track(p, id))["volume"] = v; }, "vol");
  CHECK(d.undoNames().size() == 2);
  d.undo();
  CHECK((*Doc::track(d.p(), id))["volume"] == 1.0);
  d.redo();
  CHECK((*Doc::track(d.p(), id))["volume"] == 0.7);
  const json before = d.p();
  try { d.edit("Bad", [](json& p) { p["tracks"].clear(); throw std::runtime_error("x"); }); } catch (const std::exception&) {}
  CHECK(d.p() == before);
  b.flush();
  // the instrument must be audible through track and master
  auto& e = b.engine();
  e.setOfflineMode(true);
  e.play();
  std::vector<float> l(512), r(512);
  float* out[2] = {l.data(), r.data()};
  double peak = 0;
  for (int i = 0; i < 200; ++i) { e.processBlock(nullptr, 0, out, 2, 512); for (float s : l) peak = std::max(peak, double(std::fabs(s))); }
  std::printf("peak %.3f\n", peak);
  CHECK(peak > 0.01 && peak < 4);
  d.markSaved();
  CHECK(!d.dirty());
  std::puts("core ok");
}
