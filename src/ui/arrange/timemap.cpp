#include "timemap.h"
#include <QStringList>
#include <algorithm>
#include <cmath>

namespace tram {
double TimeMap::segSec(const Seg& s, double dq) {
  if (!s.ramp) return dq * 60 / s.b0;
  const double k = (s.b1 - s.b0) / s.len;
  return 60 / k * std::log((s.b0 + k * dq) / s.b0);
}

TimeMap::TimeMap(const json& p) {
  const json& m = jx::at(p, "tempoMap");
  const json& t = jx::arr(m, "tempi");
  double sec = 0;
  for (size_t i = 0; i < t.size(); ++i) {
    const bool last = i + 1 == t.size();
    Seg s;
    s.q0 = i ? jx::d(t[i], "qn") : 0;
    s.b0 = std::max(1.0, jx::d(t[i], "bpm", 120));
    s.b1 = last ? s.b0 : std::max(1.0, jx::d(t[i + 1], "bpm", 120));
    s.len = last ? INFINITY : std::max(0.0, jx::d(t[i + 1], "qn") - s.q0);
    s.ramp = !last && s.len > 0 && jx::s(t[i], "shape", "STEP") != "STEP" && std::abs(s.b1 - s.b0) > 1e-9;
    s.t0 = sec;
    if (!last) sec += segSec(s, s.len);
    segs_.push_back(s);
  }
  if (segs_.empty()) segs_.push_back({0, 120, 120, INFINITY, 0, false});
  for (const json& s : jx::arr(m, "timeSigs"))
    sigs_.push_back({std::max(0, jx::i(s, "bar")), std::clamp(jx::i(s, "num", 4), 1, 64), std::clamp(jx::i(s, "den", 4), 1, 64), 0});
  std::sort(sigs_.begin(), sigs_.end(), [](auto& a, auto& b) { return a.bar < b.bar; });
  if (sigs_.empty() || sigs_[0].bar > 0) sigs_.insert(sigs_.begin(), Sig{0, 4, 4, 0});
  for (size_t i = 1; i < sigs_.size(); ++i) sigs_[i].qn = sigs_[i - 1].qn + (sigs_[i].bar - sigs_[i - 1].bar) * sigs_[i - 1].barLen();
}

double TimeMap::sec(double qn) const {
  auto it = std::upper_bound(segs_.begin(), segs_.end(), qn, [](double q, const Seg& s) { return q < s.q0; });
  const Seg& s = it == segs_.begin() ? segs_.front() : *(it - 1);
  return s.t0 + segSec(s, qn - s.q0);
}
double TimeMap::qn(double sec) const {
  auto it = std::upper_bound(segs_.begin(), segs_.end(), sec, [](double t, const Seg& s) { return t < s.t0; });
  const Seg& s = it == segs_.begin() ? segs_.front() : *(it - 1);
  const double t = sec - s.t0;
  if (!s.ramp) return s.q0 + t * s.b0 / 60;
  const double k = (s.b1 - s.b0) / s.len;
  return s.q0 + s.b0 / k * (std::exp(t * k / 60) - 1);
}
double TimeMap::bpm(double qn) const {
  auto it = std::upper_bound(segs_.begin(), segs_.end(), qn, [](double q, const Seg& s) { return q < s.q0; });
  const Seg& s = it == segs_.begin() ? segs_.front() : *(it - 1);
  return s.ramp ? s.b0 + (s.b1 - s.b0) * std::clamp((qn - s.q0) / s.len, 0.0, 1.0) : s.b0;
}
const TimeMap::Sig& TimeMap::sig(double qn) const {
  size_t i = sigs_.size() - 1;
  while (i > 0 && sigs_[i].qn > qn + 1e-9) --i;
  return sigs_[i];
}
int TimeMap::bar(double qn) const { const Sig& s = sig(qn); return s.bar + int(std::floor((qn - s.qn) / s.barLen() + 1e-9)); }
double TimeMap::barQn(int bar) const {
  size_t i = sigs_.size() - 1;
  while (i > 0 && sigs_[i].bar > bar) --i;
  return sigs_[i].qn + (bar - sigs_[i].bar) * sigs_[i].barLen();
}
QString TimeMap::bars(double qn) const {
  const Sig& s = sig(qn);
  const int b = bar(qn);
  double r = std::max(0.0, qn - barQn(b)) + 1e-7;
  const int beat = int(r / s.beatLen());
  r -= beat * s.beatLen();
  const int six = int(r / 0.25);
  r -= six * 0.25;
  return QStringLiteral("%1.%2.%3.%4").arg(b >= 0 ? b + 1 : b).arg(beat + 1).arg(six + 1).arg(int(r / 0.25 * 100), 2, 10, QChar('0'));
}
double TimeMap::parse(const QString& t, bool* ok) const { return t.contains(':') ? qn(parseClock(t, ok)) : parseBars(t, ok); }
double TimeMap::parseBars(const QString& text, bool* ok) const {
  const QStringList f = text.trimmed().split('.');
  bool good = !f.isEmpty();
  double v[4] = {1, 1, 1, 0};
  for (int i = 0; i < std::min<int>(4, f.size()) && good; ++i) v[i] = f[i].toDouble(&good);
  if (ok) *ok = good && f.size() <= 4 && v[0] >= 1;
  if (!good || v[0] < 1) return 0;
  const double q = barQn(int(v[0]) - 1);
  return q + (v[1] - 1) * sig(q).beatLen() + (v[2] - 1) * 0.25 + v[3] * 0.0025;
}
QString TimeMap::clock(double sec) {
  const qint64 ms = qRound64(std::abs(sec) * 1000);
  return QStringLiteral("%1%2:%3:%4.%5").arg(sec < 0 && ms ? "-" : "").arg(ms / 3600000, 2, 10, QChar('0'))
      .arg(ms / 60000 % 60, 2, 10, QChar('0')).arg(ms / 1000 % 60, 2, 10, QChar('0')).arg(ms % 1000, 3, 10, QChar('0'));
}
double TimeMap::parseClock(const QString& text, bool* ok) {
  double v = 0;
  bool good = !text.trimmed().isEmpty();
  for (const QString& f : text.trimmed().split(':')) { bool g; v = v * 60 + f.toDouble(&g); good = good && g; }
  if (ok) *ok = good;
  return good ? v : 0;
}
}  // namespace tram
