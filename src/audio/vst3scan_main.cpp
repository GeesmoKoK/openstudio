// tram_vst3scan <plugin.vst3>: line 1 = JSON array of the classes in the module, line 2 = "ok" once every class has been
// created and has processed one silent block. Whatever goes wrong in between is seen by the parent (PluginScanner).
#include <cstdio>
#include <nlohmann/json.hpp>
#include "plughost/vst3_plugin.h"

int main(int argc, char** argv) {
  if (argc != 2) { std::fprintf(stderr, "usage: tram_vst3scan <plugin.vst3>\n"); return 2; }
  std::string err;
  const auto found = pro::probeModule(argv[1], &err);
  nlohmann::json a = nlohmann::json::array();
  for (const auto& p : found) a.push_back({{"uid", p.uid}, {"name", p.name}, {"vendor", p.vendor}, {"category", p.category}, {"instrument", p.instrument}});
  // stdout belongs to us only on these lines; plugins may print, so the parent looks for the prefix
  std::printf("\nTRAMSCAN %s\n", a.dump(-1, ' ', true, nlohmann::json::error_handler_t::replace).c_str());
  std::fflush(stdout);
  if (found.empty()) { std::fprintf(stderr, "%s\n", err.empty() ? "no audio effect class" : err.c_str()); return 3; }
  for (const auto& p : found) {
    auto plug = pro::Vst3Plugin::load(p, 48000, 256, err);
    if (!plug) { std::fprintf(stderr, "%s: %s\n", p.name.c_str(), err.c_str()); return 4; }
    float l[256] = {}, r[256] = {};
    float* io[2] = {l, r};
    int nOut = 0;
    plug->process(io, 2, 256, nullptr, 0, nullptr, 0, nullptr, 0, nOut, {});
  }
  std::printf("\nTRAMSCAN ok\n");
  std::fflush(stdout);
  std::_Exit(0);  // do not judge a plugin by how it unloads
}
