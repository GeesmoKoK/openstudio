#include "harness.h"
int g_fail = 0, g_pass = 0;
void test_registry(); void test_eq(); void test_dynamics(); void test_distortion(); void test_modulation(); void test_timefx(); void test_stretch(); void test_synth(); void test_sampler(); void test_analysis(); void test_misc();
bool stateRoundtrip(const char* id) {
  auto a = mk(id); auto b = mk(id); if (!a || !b) return false;
  for (int i = 0; i < a->paramCount(); ++i) { ParamInfo pi = a->paramInfo(i); float v = pi.min + (pi.max - pi.min) * (0.3f + 0.1f * (i % 5)); if (pi.stepped) v = std::round(v); a->setParam(i, v); }
  size_t n = a->saveState(nullptr, 0); std::vector<uint8_t> buf(n); size_t w = a->saveState(buf.data(), buf.size()); if (w != n || n == 0) return false;
  if (!b->loadState(buf.data(), n)) return false;
  for (int i = 0; i < a->paramCount(); ++i) if (std::fabs(a->getParam(i) - b->getParam(i)) > 1e-6f) { std::printf("  state mismatch %s param %d\n", id, i); return false; }
  return true;
}
int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "docs") { for (auto& d : ProcessorRegistry::list()) { auto p = ProcessorRegistry::create(d.id); p->prepare(48000, 512); std::printf("### `%s` - %s (%s%s)\n\n| id | param | unit | min | max | default |\n|---|---|---|---|---|---|\n", d.id.c_str(), d.displayName.c_str(), d.category.c_str(), d.isInstrument ? ", instrument" : ""); for (int i = 0; i < p->paramCount(); ++i) { auto q = p->paramInfo(i); std::printf("| %d | %s | %s | %g | %g | %g%s |\n", i, q.name, q.unit, q.min, q.max, q.def, q.stepped ? " (stepped)" : ""); } std::printf("\n"); } return 0; }
  std::string g = argc > 1 ? argv[1] : "all"; std::map<std::string, void (*)()> t = {{"registry", test_registry}, {"eq", test_eq}, {"dynamics", test_dynamics}, {"distortion", test_distortion}, {"modulation", test_modulation}, {"timefx", test_timefx}, {"stretch", test_stretch}, {"synth", test_synth}, {"sampler", test_sampler}, {"analysis", test_analysis}, {"misc", test_misc}};
  for (auto& kv : t) if (g == "all" || g == kv.first) { std::printf("[%s]\n", kv.first.c_str()); kv.second(); }
  std::printf("pass=%d fail=%d\n", g_pass, g_fail); return g_fail ? 1 : 0;
}
