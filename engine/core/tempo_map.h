// Tempo map mirroring com.sonora.model.TempoMap: tempo points at QN with shape STEP | LINEAR (bpm linear in QN)
// | CURVE (bpm = b0 + (b1-b0) * u^(2^tension)) ramping to the next point; time signatures at 0-based bars.
// Immutable after setPoints() -> safe to read from the RT thread (curves use precomputed tables, no Simpson at RT).
#pragma once
#include <vector>

namespace sonora {

enum class TempoShape { Step, Linear, Curve };

struct TempoPoint { double qn = 0; double bpm = 120; TempoShape shape = TempoShape::Step; double tension = 0; };
struct TimeSigPoint { int bar = 0; int num = 4, den = 4; double qn = 0; };  // qn computed
struct BBT { int bar; int beat; double frac; };  // 0-based bar/beat, frac of beat [0,1)

class TempoMap {
 public:
  TempoMap() { setConstant(120, 4, 4); }
  void setConstant(double bpm, int num, int den);
  void setPoints(std::vector<TempoPoint> pts, std::vector<TimeSigPoint> sigs);

  double secondsAt(double qn) const;
  double qnAt(double seconds) const;
  double bpmAtQn(double qn) const;
  double bpmAtSeconds(double s) const { return bpmAtQn(qnAt(s)); }
  const TimeSigPoint& sigAtQn(double qn) const;
  BBT bbtAt(double qn) const;
  double qnOfBar(int bar) const;
  static double beatLen(const TimeSigPoint& s) { return 4.0 / s.den; }
  static double barLen(const TimeSigPoint& s) { return s.num * 4.0 / s.den; }

 private:
  struct Seg {
    double q0, q1, b0, b1, t0, t1, tension;
    TempoShape shape;
    bool ramp;
    std::vector<double> tab;  // CURVE: seconds at q0 + i*(q1-q0)/N
    double bpmAt(double dq) const;
    double secs(double dq) const;
    double dq(double ds) const;
  };
  std::vector<Seg> segs_;
  std::vector<TimeSigPoint> sigs_;
};

}  // namespace sonora
