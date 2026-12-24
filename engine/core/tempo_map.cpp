#include "tempo_map.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace sonora {

static constexpr int kCurveN = 2048;
static constexpr double kInf = std::numeric_limits<double>::infinity();

double TempoMap::Seg::bpmAt(double dq) const {
  if (!ramp) return b0;
  double u = std::clamp(dq / (q1 - q0), 0.0, 1.0);
  if (shape == TempoShape::Linear || tension == 0) return b0 + (b1 - b0) * u;
  return b0 + (b1 - b0) * std::pow(u, std::pow(2.0, tension));
}

double TempoMap::Seg::secs(double dq) const {
  if (!ramp) return dq * 60.0 / b0;
  if (shape == TempoShape::Linear || tension == 0) {
    double k = (b1 - b0) / (q1 - q0);
    return 60.0 / k * std::log((b0 + k * dq) / b0);
  }
  double L = q1 - q0, x = std::clamp(dq / L, 0.0, 1.0) * kCurveN;
  int i = std::min((int)x, kCurveN - 1);
  double base = tab[i] + (tab[i + 1] - tab[i]) * (x - i);
  if (dq > L) base += (dq - L) * 60.0 / b1;
  return base;
}

double TempoMap::Seg::dq(double ds) const {
  if (!ramp) return ds * b0 / 60.0;
  if (shape == TempoShape::Linear || tension == 0) {
    double k = (b1 - b0) / (q1 - q0);
    return (b0 * std::exp(k * ds / 60.0) - b0) / k;
  }
  double L = q1 - q0;
  if (ds >= tab.back()) return L + (ds - tab.back()) * b1 / 60.0;
  size_t i = std::upper_bound(tab.begin(), tab.end(), ds) - tab.begin();
  if (i == 0) return 0;
  double f = (ds - tab[i - 1]) / (tab[i] - tab[i - 1]);
  return (i - 1 + f) * L / kCurveN;
}

void TempoMap::setConstant(double bpm, int num, int den) {
  setPoints({TempoPoint{0, bpm, TempoShape::Step, 0}}, {TimeSigPoint{0, num, den, 0}});
}

void TempoMap::setPoints(std::vector<TempoPoint> pts, std::vector<TimeSigPoint> sigs) {
  if (pts.empty()) pts.push_back({0, 120, TempoShape::Step, 0});
  std::sort(pts.begin(), pts.end(), [](auto& a, auto& b) { return a.qn < b.qn; });
  if (pts[0].qn > 0) { auto p = pts[0]; p.qn = 0; p.shape = TempoShape::Step; pts.insert(pts.begin(), p); }
  segs_.clear();
  double t = 0;
  for (size_t i = 0; i < pts.size(); ++i) {
    Seg s;
    const auto& p = pts[i];
    bool last = i + 1 >= pts.size();
    s.q0 = p.qn; s.q1 = last ? kInf : pts[i + 1].qn;
    s.b0 = std::max(1e-3, p.bpm); s.b1 = std::max(1e-3, last ? p.bpm : pts[i + 1].bpm);
    s.shape = p.shape; s.tension = p.tension; s.t0 = t;
    s.ramp = s.shape != TempoShape::Step && !last && std::fabs(s.b1 - s.b0) > 1e-9;
    if (s.ramp && s.shape == TempoShape::Curve && s.tension != 0) {
      // integrate 60/bpm over the segment (trapezoid on a fine grid, 8 sub-steps per table cell)
      double L = s.q1 - s.q0, h = L / (kCurveN * 8.0), acc = 0;
      s.tab.assign(kCurveN + 1, 0.0);
      for (int k = 0; k < kCurveN * 8; ++k) {
        acc += 0.5 * h * (60.0 / s.bpmAt(k * h) + 60.0 / s.bpmAt((k + 1) * h));
        if ((k + 1) % 8 == 0) s.tab[(k + 1) / 8] = acc;
      }
    }
    s.t1 = last ? kInf : t + s.secs(s.q1 - s.q0);
    t = s.t1;
    segs_.push_back(std::move(s));
  }

  if (sigs.empty()) sigs.push_back({0, 4, 4, 0});
  std::sort(sigs.begin(), sigs.end(), [](auto& a, auto& b) { return a.bar < b.bar; });
  if (sigs[0].bar > 0) sigs.insert(sigs.begin(), TimeSigPoint{0, sigs[0].num, sigs[0].den, 0});
  sigs[0].qn = 0;
  for (size_t i = 1; i < sigs.size(); ++i) sigs[i].qn = sigs[i - 1].qn + (sigs[i].bar - sigs[i - 1].bar) * barLen(sigs[i - 1]);
  sigs_ = std::move(sigs);
}

double TempoMap::secondsAt(double qn) const {
  if (qn <= 0) return qn * 60.0 / segs_[0].b0;
  size_t lo = 0, hi = segs_.size();
  while (hi - lo > 1) { size_t m = (lo + hi) / 2; if (segs_[m].q0 <= qn) lo = m; else hi = m; }
  return segs_[lo].t0 + segs_[lo].secs(qn - segs_[lo].q0);
}

double TempoMap::qnAt(double s) const {
  if (s <= 0) return s * segs_[0].b0 / 60.0;
  size_t lo = 0, hi = segs_.size();
  while (hi - lo > 1) { size_t m = (lo + hi) / 2; if (segs_[m].t0 <= s) lo = m; else hi = m; }
  return segs_[lo].q0 + segs_[lo].dq(s - segs_[lo].t0);
}

double TempoMap::bpmAtQn(double qn) const {
  qn = std::max(0.0, qn);
  size_t lo = 0;
  for (size_t i = 1; i < segs_.size() && segs_[i].q0 <= qn; ++i) lo = i;
  return segs_[lo].bpmAt(qn - segs_[lo].q0);
}

const TimeSigPoint& TempoMap::sigAtQn(double qn) const {
  size_t lo = 0;
  for (size_t i = 1; i < sigs_.size(); ++i) if (sigs_[i].qn <= qn + 1e-9) lo = i;
  return sigs_[lo];
}

BBT TempoMap::bbtAt(double qn) const {
  const auto& s = sigAtQn(qn);
  double rel = qn - s.qn, bl = beatLen(s);
  int bars = (int)std::floor(rel / barLen(s) + 1e-9);
  double inBar = rel - bars * barLen(s);
  int bt = (int)std::floor(inBar / bl + 1e-9);
  double fr = std::max(0.0, inBar / bl - bt);
  return {s.bar + bars, bt, fr};
}

double TempoMap::qnOfBar(int bar) const {
  size_t lo = 0;
  for (size_t i = 1; i < sigs_.size(); ++i) if (sigs_[i].bar <= bar) lo = i;
  return sigs_[lo].qn + (bar - sigs_[lo].bar) * barLen(sigs_[lo]);
}

}  // namespace sonora
