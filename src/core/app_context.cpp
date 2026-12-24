#include "app_context.h"
#include <cmath>

namespace tram {
namespace {
struct Seg { double q0, q1, b0, b1; bool ramp; };
std::vector<Seg> segs(const json& p) {
  std::vector<Seg> v;
  if (p.contains("tempoMap") && p["tempoMap"].contains("tempi")) {
    const auto& t = p["tempoMap"]["tempi"];
    for (size_t i = 0; i < t.size(); ++i) {
      const bool last = i + 1 == t.size();
      const double b0 = t[i].value("bpm", 120.0), b1 = last ? b0 : t[i + 1].value("bpm", 120.0);
      v.push_back({i ? t[i].value("qn", 0.0) : 0.0, last ? INFINITY : t[i + 1].value("qn", 0.0), b0, b1,
                   !last && t[i].value("shape", "STEP") != "STEP" && std::abs(b1 - b0) > 1e-9});
    }
  }
  if (v.empty()) v.push_back({0, INFINITY, 120, 120, false});
  return v;
}
// ponytail: CURVE tempo segments are treated as LINEAR here; port Sonora's Simpson integral if drift is visible.
double secs(const Seg& s, double dq) {
  if (!s.ramp) return dq * 60 / s.b0;
  const double k = (s.b1 - s.b0) / (s.q1 - s.q0);
  return 60 / k * std::log((s.b0 + k * dq) / s.b0);
}
}  // namespace

double AppContext::qnToSec(double qn) const {
  double t = 0;
  for (const Seg& s : segs(doc->p())) {
    if (qn <= s.q1) return t + secs(s, qn - s.q0);
    t += secs(s, s.q1 - s.q0);
  }
  return t;
}
double AppContext::secToQn(double sec) const {
  for (const Seg& s : segs(doc->p())) {
    const double len = std::isfinite(s.q1) ? secs(s, s.q1 - s.q0) : INFINITY;
    if (sec <= len) {
      if (!s.ramp) return s.q0 + sec * s.b0 / 60;
      const double k = (s.b1 - s.b0) / (s.q1 - s.q0);
      return s.q0 + s.b0 / k * (std::exp(sec * k / 60) - 1);
    }
    sec -= len;
  }
  return 0;
}
}  // namespace tram
