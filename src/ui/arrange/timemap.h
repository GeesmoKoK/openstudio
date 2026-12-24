// Immutable tempo + signature map built once per document version (AppContext::qnToSec re-parses JSON on each call).
#pragma once
#include <vector>
#include "jx.h"

namespace tram {
class TimeMap {
 public:
  struct Sig { int bar, num, den; double qn; double barLen() const { return num * 4.0 / den; } double beatLen() const { return 4.0 / den; } };
  TimeMap() : TimeMap(json::object()) {}
  explicit TimeMap(const json& project);
  double sec(double qn) const;
  double qn(double sec) const;
  double bpm(double qn) const;
  const Sig& sig(double qn) const;
  int bar(double qn) const;        // 0-based
  double barQn(int bar) const;     // 0-based
  QString bars(double qn) const;   // "12.3.2.050" (bar.beat.sixteenth.hundredths)
  double parseBars(const QString& text, bool* ok = nullptr) const;
  double parse(const QString& text, bool* ok = nullptr) const;  // bars or, with a colon, clock time
  static QString clock(double sec);  // "01:02:03.456"
  static double parseClock(const QString& text, bool* ok = nullptr);
 private:
  struct Seg { double q0, b0, b1, len, t0; bool ramp; };
  static double segSec(const Seg& s, double dq);
  std::vector<Seg> segs_;
  std::vector<Sig> sigs_;
};
}  // namespace tram
