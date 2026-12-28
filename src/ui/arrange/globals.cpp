// Ruler, global tracks and the overview strip.
#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <cmath>
#include <set>
#include "ui/editors/midi_ops.h"
#include "ui/theme.h"
#include "view.h"

namespace tram::arrange {
using namespace theme;
namespace {
const char* kNotes[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
int pitchClass(const QString& t) {
  static const int base[] = {9, 11, 0, 2, 4, 5, 7};
  if (t.isEmpty()) return -1;
  const int i = t[0].toUpper().unicode() - 'A';
  if (i < 0 || i > 6) return -1;
  return (base[i] + (t.contains('#') ? 1 : 0) - (t.size() > 1 && t.mid(1).contains('b') ? 1 : 0) + 12) % 12;
}
bool beatBase(const json& o, const char* def) { return jx::s(o, "timeBase", def) == "BEATS"; }
double toQ(const json& o, const char* k, const TimeMap& m, const char* def) { return beatBase(o, def) ? jx::d(o, k) : m.qn(jx::d(o, k)); }
void fromQ(json& o, const char* k, double q, const TimeMap& m, const char* def) { o[k] = beatBase(o, def) ? q : m.sec(q); }
json* byId(json& a, const QString& id) { for (json& x : a) if (jx::q(x, "id") == id) return &x; return nullptr; }
constexpr double kLoBpm = 40, kHiBpm = 240;
}  // namespace

GlobalLanes::GlobalLanes(ArrangeView* view, bool heads) : QWidget(view), v(view), s(view->s), heads_(heads) {
  setMouseTracking(true);
  setAccessibleName(heads ? tr("Global track names") : tr("Ruler and global tracks"));
  connect(s, &ArrangeState::flagsChanged, this, [this] { relayout(); update(); });
  connect(s, &ArrangeState::viewChanged, this, qOverload<>(&QWidget::update));
  connect(s->ctx->doc, &Doc::changed, this, qOverload<>(&QWidget::update));
  connect(s, &ArrangeState::ticked, this, qOverload<>(&QWidget::update));
  relayout();
}
QStringList GlobalLanes::keys() const {
  QStringList l;
  for (const char* k : {"markers", "arranger", "chords", "key", "tempo", "signature", "lyrics"}) if (s->globals.value(k)) l << k;
  return l;
}
int GlobalLanes::laneY(const QString& key) const { int y = kRuler; for (const QString& k : keys()) { if (k == key) break; y += laneH(k); } return y; }
void GlobalLanes::relayout() { int h = kRuler; for (const QString& k : keys()) h += laneH(k); setFixedHeight(h); }
QString GlobalLanes::keyAt(int y) const { int t = kRuler; for (const QString& k : keys()) { if (y >= t && y < t + laneH(k)) return k; t += laneH(k); } return {}; }

std::vector<GlobalLanes::Item> GlobalLanes::items(const QString& key) const {
  std::vector<Item> r;
  const json& p = s->p();
  const TimeMap& m = s->tm();
  auto color = [](const json& o, const QColor& d) { return jx::argb(o) ? QColor::fromRgb(jx::argb(o)) : d; };
  if (key == "markers") for (const json& e : jx::arr(p, "markers")) { const double q = toQ(e, "position", m, "TIME"); r.push_back({jx::q(e, "id"), jx::b(e, "stop") ? jx::q(e, "name") + QStringLiteral(" \u25a0") : jx::q(e, "name"), q, q, color(e, solo)}); }
  if (key == "arranger") {
    static const QColor wheel[] = {{0x8a, 0x7f, 0xb5}, {0x7f, 0xa8, 0x6f}, {0xc9, 0x8b, 0x5a}, {0x6a, 0x9f, 0xb0}, {0xb0, 0x70, 0x8f}};
    int i = 0;
    for (const json& e : jx::arr(p, "regions")) if (const std::string k = jx::s(e, "kind", "RANGE"); k == "SECTION" || k == "RANGE") r.push_back({jx::q(e, "id"), jx::q(e, "name"), toQ(e, "start", m, "TIME"), toQ(e, "end", m, "TIME"), color(e, wheel[i++ % 5])});
  }
  if (key == "chords") for (const json& e : jx::arr(p, "chords")) { const double q = toQ(e, "position", m, "BEATS"); r.push_back({jx::q(e, "id"), jx::q(e, "text"), q, q, meter}); }
  if (key == "lyrics") for (const json& e : jx::arr(jx::at(p, "extra"), "lyrics")) { const double q = jx::d(e, "position"); r.push_back({jx::q(e, "id"), jx::q(e, "text"), q, q, dim}); }
  int i = 0;
  if (key == "key") for (const json& e : jx::arr(p, "keyEvents")) { const double q = toQ(e, "position", m, "BEATS"); r.push_back({QString::number(i++), QString(kNotes[((jx::i(e, "root") % 12) + 12) % 12]) + ' ' + jx::q(e, "scale", "major"), q, q, mute}); }
  if (key == "tempo") for (const json& e : jx::arr(jx::at(p, "tempoMap"), "tempi")) { const double q = i ? jx::d(e, "qn") : 0, b = jx::d(e, "bpm", 120); r.push_back({QString::number(i++), QString::number(b, 'f', b == std::floor(b) ? 0 : 2), q, q, accent, b}); }
  if (key == "signature") for (const json& e : jx::arr(jx::at(p, "tempoMap"), "timeSigs")) { const double q = m.barQn(jx::i(e, "bar")); r.push_back({QString::number(i++), QStringLiteral("%1/%2").arg(jx::i(e, "num", 4)).arg(jx::i(e, "den", 4)), q, q, text}); }
  if (key == "chords" || key == "key" || key == "signature" || key == "lyrics" || key == "tempo") {  // each lasts until the next
    std::stable_sort(r.begin(), r.end(), [](auto& a, auto& b) { return a.a < b.a; });
    for (size_t k = 0; k < r.size(); ++k) r[k].b = k + 1 < r.size() ? r[k + 1].a : 1e9;
  }
  return r;
}

void GlobalLanes::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.fillRect(rect(), panel);
  const TimeMap& m = s->tm();
  if (heads_) {
    static const QHash<QString, QString> names{{"markers", tr("Markers")}, {"arranger", tr("Arranger")}, {"chords", tr("Chords")}, {"key", tr("Key")}, {"tempo", tr("Tempo")}, {"signature", tr("Signature")}, {"lyrics", tr("Lyrics")}};
    g.setPen(dim);
    g.drawText(QRect(8, 0, width() - 40, kRuler), Qt::AlignVCenter, s->ruler == ArrangeState::Seconds ? tr("Seconds") : s->ruler == ArrangeState::Frames ? tr("Time code, %1 fps").arg(s->fps) : s->ruler == ArrangeState::Samples ? tr("Samples") : tr("Bars"));
    for (const QString& k : keys()) {
      const int y = laneY(k);
      g.setPen(line); g.drawLine(0, y, width(), y);
      g.setPen(text); g.drawText(QRect(8, y, width() - 40, laneH(k)), Qt::AlignVCenter, names[k]);
      g.setPen(dim); g.drawText(QRect(width() - 26, y, 18, laneH(k)), Qt::AlignCenter, "+");
    }
    g.fillRect(width() - 1, 0, 1, height(), line);
    return;
  }
  const double qa = std::max(0.0, s->x0), qb = s->qAt(width());
  // ruler
  g.fillRect(0, 0, width(), kRuler, QColor(0x25, 0x29, 0x27));
  QFont small = font(); small.setPointSizeF(small.pointSizeF() * .85); g.setFont(small);
  if (s->ruler) {
    const bool secs = s->ruler == ArrangeState::Seconds;
    std::vector<double> steps{.1, .5, 1., 5., 10., 30., 60., 300., 600.};
    if (s->ruler == ArrangeState::Frames) { steps.erase(steps.begin(), steps.begin() + 2); steps.insert(steps.begin(), {1. / s->fps, 2. / s->fps, 5. / s->fps, 10. / s->fps}); }
    if (s->ruler == ArrangeState::Samples) { steps.clear(); for (double k = 1 / jx::d(s->p(), "sampleRate", 48000); k < 1000; k *= 10) for (double n : {1., 2., 5.}) steps.push_back(k * n); }
    double step = .1;
    const double pxSec = s->pxQn * m.bpm(qa) / 60, wide = secs ? 74 : g.fontMetrics().horizontalAdvance(QStringLiteral("00:00:00:00")) + 12;
    for (double k : steps) { step = k; if (k * pxSec > wide) break; }
    for (qint64 i = qint64(m.sec(qa) / step); double(i) * step < m.sec(qb); ++i) {
      const double t = double(i) * step, x = s->x(m.qn(t));
      g.setPen(dim); g.drawLine(QPointF(x, kRuler - 12), QPointF(x, kRuler));
      g.setPen(text); g.drawText(QPointF(x + 4, kRuler - 6), !secs ? s->clock(t) : step < 1 ? TimeMap::clock(t).mid(3, 7) : TimeMap::clock(t).mid(t >= 3600 ? 0 : 3, t >= 3600 ? 8 : 5));
    }
  } else {
    int step = 1;
    while (m.sig(qa).barLen() * step * s->pxQn < 38) step *= 2;
    for (int b = std::max(0, m.bar(qa) / step * step); m.barQn(b) < qb; b += step) {
      const double q = m.barQn(b), x = s->x(q);
      g.setPen(dim); g.drawLine(QPointF(x, kRuler - 14), QPointF(x, kRuler));
      g.setPen(text); g.drawText(QPointF(x + 4, kRuler - 6), QString::number(b + 1));
      const double beat = m.sig(q).beatLen();
      if (step == 1 && beat * s->pxQn > 9)
        for (int i = 1; i < m.sig(q).num; ++i) {
          const double bx = s->x(q + i * beat);
          g.setPen(raised.lighter(140)); g.drawLine(QPointF(bx, kRuler - 7), QPointF(bx, kRuler));
          if (beat * s->pxQn > 46) { g.setPen(dim); g.drawText(QPointF(bx + 3, kRuler - 6), QStringLiteral("%1.%2").arg(b + 1).arg(i + 1)); }
        }
    }
  }
  auto span = [&](const char* key, const QColor& c, int y, int h) {
    const json& l = jx::at(s->p(), key);
    if (!l.is_object()) return;
    const bool on = jx::b(l, "enabled", true);
    const double a = s->x(toQ(l, "start", m, "TIME")), b = s->x(toQ(l, "end", m, "TIME"));
    QColor k = c; k.setAlpha(on ? 210 : 70);
    g.fillRect(QRectF(a, y, b - a, h), k);
    g.setPen(Qt::NoPen); g.setBrush(on ? c : dim);
    g.drawPolygon(QPolygonF{{a, double(y)}, {a + 7, double(y)}, {a, double(y + h + 5)}});
    g.drawPolygon(QPolygonF{{b, double(y)}, {b - 7, double(y)}, {b, double(y + h + 5)}});
    g.setBrush(Qt::NoBrush);
  };
  g.setRenderHint(QPainter::Antialiasing);
  span("loop", play, 1, 7);
  span("punch", rec, 11, 3);
  // lanes
  for (const QString& k : keys()) {
    const int y = laneY(k), h = laneH(k);
    g.fillRect(0, y, width(), h, QColor(0x21, 0x25, 0x23));
    g.setPen(line); g.drawLine(0, y, width(), y);
    const auto it = items(k);
    if (k == "tempo") {
      double lo = kLoBpm, hi = kHiBpm;
      for (const Item& i : it) { lo = std::min(lo, i.value - 10); hi = std::max(hi, i.value + 10); }
      auto ty = [&](double bpm) { return y + h - 4 - (bpm - lo) / (hi - lo) * (h - 10); };
      QPolygonF pl;
      for (int x = 0; x <= width(); x += 2) { const double q = std::max(0.0, s->qAt(x)), yy = ty(m.bpm(q)); if (!pl.isEmpty() && std::abs(pl.last().y() - yy) > 3) pl << QPointF(x, pl.last().y()); pl << QPointF(x, yy); }
      g.setPen(QPen(accent, 1.4)); g.drawPolyline(pl);
      for (const Item& i : it) {
        const double x = s->x(i.a), yy = ty(i.value);
        if (x < -60 || x > width()) continue;
        g.setBrush(s->globalKind == k && s->globalId == i.id ? text : accent); g.setPen(line);
        g.drawPolygon(QPolygonF{{x - 4, yy}, {x, yy - 4}, {x + 4, yy}, {x, yy + 4}});
        g.setBrush(Qt::NoBrush);
        g.setPen(text); g.drawText(QPointF(x + 7, std::clamp(yy + 4, y + 11.0, y + h - 3.0)), i.label);
      }
      continue;
    }
    for (const Item& i : it) {
      const double a = s->x(i.a), b = std::min(s->x(i.b), width() + 20.0);
      const bool sel = s->globalKind == k && s->globalId == i.id;
      if (k == "markers") {
        if (a < -200 || a > width()) continue;
        const double w = g.fontMetrics().horizontalAdvance(i.label) + 14;
        g.setPen(Qt::NoPen); g.setBrush(sel ? text : i.color);
        g.drawPolygon(QPolygonF{{a, y + 3.0}, {a + w, y + 3.0}, {a + w - 5, y + h / 2.0}, {a + w, y + h - 3.0}, {a, y + h - 3.0}});
        g.setBrush(Qt::NoBrush);
        g.setPen(line); g.drawText(QRectF(a + 5, y, w, h), Qt::AlignVCenter, i.label);
        continue;
      }
      if (b < 0 || a > width()) continue;
      QColor c = i.color; c.setAlpha(k == "arranger" ? 220 : 70);
      const QRectF box(a, y + 2, std::max(3.0, b - a - 1), h - 4);
      g.fillRect(box, c);
      g.setPen(sel ? QPen(text, 1.5) : QPen(i.color, 1));
      if (sel) g.drawRect(box); else g.drawLine(box.topLeft(), box.bottomLeft());
      g.setPen(k == "arranger" ? line : text);
      g.drawText(QRectF(std::max(0.0, a) + 5, y, b - std::max(0.0, a) - 8, h), Qt::AlignVCenter, i.label);
    }
  }
  g.setRenderHint(QPainter::Antialiasing, false);
  if (drop_ >= 0 && (mode_ == Section || mode_ == FitBar)) {
    const QString k = mode_ == Section ? "arranger" : "tempo";
    const int y = laneY(k), x = int(s->x(drop_));
    g.setPen(QPen(text, 2)); g.drawLine(x, y, x, y + laneH(k));
    if (mode_ == Section) { const QString t = copy_ ? tr("Copy here") : tr("Move here"); const QRect at(x + 3, y + 2, g.fontMetrics().horizontalAdvance(t) + 10, laneH(k) - 4); g.fillRect(at, bg); g.drawText(at, Qt::AlignCenter, t); }
    else { g.setPen(QPen(text, 1, Qt::DotLine)); g.drawLine(int(s->x(a_)), y, int(s->x(a_)), y + laneH(k)); g.drawText(QRect(x + 6, y, 120, laneH(k)), Qt::AlignVCenter, tr("Bar %1 falls here").arg(m.bar(a_ + 1e-6) + 1)); }
  }
  g.setPen(QPen(dim, 1, Qt::DotLine)); g.drawLine(int(s->x(s->ctx->cursorQn)), kRuler - 14, int(s->x(s->ctx->cursorQn)), height());
  const double px = int(s->x(s->posQn)) + .5;
  g.setRenderHint(QPainter::Antialiasing);
  g.setPen(Qt::NoPen); g.setBrush(s->recording ? rec : accent);
  g.drawPolygon(QPolygonF{{px - 6, kRuler - 13.0}, {px + 6, kRuler - 13.0}, {px + 6, kRuler - 7.0}, {px, kRuler - 1.0}, {px - 6, kRuler - 7.0}});
  g.setPen(QPen(s->recording ? rec : accent, 1)); g.drawLine(QPointF(px, kRuler - 2), QPointF(px, height()));
}

const GlobalLanes::Item* GlobalLanes::itemAt(const std::vector<Item>& l, const QString& key, double x) const {
  const QFontMetrics fm(font());
  for (auto i = l.rbegin(); i != l.rend(); ++i) {
    const double a = s->x(i->a);
    if (key == "markers" ? x >= a - 3 && x <= a + fm.horizontalAdvance(i->label) + 12 : key == "tempo" ? std::abs(x - a) < 7 || (x > a && x < a + 40) : x >= a && x < s->x(i->b)) return &*i;
  }
  return nullptr;
}

void GlobalLanes::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  const double x = e->position().x(), q = std::max(0.0, s->qAt(x));
  pressQ_ = q; pressY_ = int(e->position().y());
  s->ctx->doc->endMerge();
  if (heads_) {
    if (const QString k = keyAt(pressY_); !k.isEmpty() && x > width() - 30) create(k, s->ctx->cursorQn);
    else if (pressY_ < kRuler) s->ctx->run("view.ruler.next");
    return;
  }
  if (pressY_ < kRuler) {
    if (pressY_ < 14) {  // upper band: loop range
      const json& l = jx::at(s->p(), "loop");
      mode_ = LoopNew;
      if (l.is_object()) {
        a_ = toQ(l, "start", s->tm(), "TIME"); b_ = toQ(l, "end", s->tm(), "TIME");
        if (std::abs(s->x(a_) - x) < 8) mode_ = LoopA; else if (std::abs(s->x(b_) - x) < 8) mode_ = LoopB;
      }
      return;
    }
    mode_ = Seek;
    s->setCursor(e->modifiers() & Qt::ShiftModifier ? q : s->snap(q));
    return;
  }
  key_ = keyAt(pressY_);
  drop_ = -1;
  if (key_ == "tempo" && e->modifiers() & Qt::ControlModifier) {  // the nearest bar line goes to where that bar is played
    const TimeMap& m = s->tm();
    const int bar = m.bar(q);
    a_ = q - m.barQn(bar) < m.barQn(bar + 1) - q ? m.barQn(bar) : m.barQn(bar + 1);
    if (a_ > 0) mode_ = FitBar;
    return;
  }
  const auto l = items(key_);
  const Item* i = itemAt(l, key_, x);
  s->globalKind = key_;
  s->globalId = i ? i->id : QString();
  if (i) {
    id_ = i->id; a_ = i->a; b_ = i->b; val_ = i->value;
    mode_ = key_ == "arranger" && std::abs(s->x(i->a) - x) < 6 ? ItemA : key_ == "arranger" && std::abs(s->x(i->b) - x) < 6 ? ItemB : key_ == "arranger" && (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) != (Qt::ControlModifier | Qt::AltModifier) ? Section : ItemMove;
    s->ctx->select(s->ctx->tracks, {});
    s->range = {};
  }
  emit s->flagsChanged();
}

// Where a section goes in, in the time of now: between two others when it is dropped on one, else where it starts.
double GlobalLanes::sectionDrop(double q, double start) const {
  const auto l = items("arranger");
  auto edge = [&](double x, double* to) {
    for (const Item& i : l) if ((copy_ || i.id != id_) && x > i.a + 1e-6 && x < i.b - 1e-6) { *to = x < (i.a + i.b) / 2 ? i.a : i.b; return true; }
    return false;
  };
  double at = start;
  if (edge(q, &at)) return at;
  if (!copy_ && start > a_) at = start + b_ - a_;
  edge(at, &at);
  return at;
}

void GlobalLanes::move(const QString& key, const QString& id, double a, double b, double value) {
  const TimeMap m = s->tm();
  s->ctx->doc->edit(tr("Edit %1").arg(key), [&](json& p) {
    const int i = id.toInt();
    if (key == "markers") { if (json* o = byId(jx::arr(p, "markers"), id)) fromQ(*o, "position", a, m, "TIME"); }
    else if (key == "arranger") { if (json* o = byId(jx::arr(p, "regions"), id)) { fromQ(*o, "start", a, m, "TIME"); fromQ(*o, "end", b, m, "TIME"); } }
    else if (key == "chords") { if (json* o = byId(jx::arr(p, "chords"), id)) fromQ(*o, "position", a, m, "BEATS"); }
    else if (key == "lyrics") { if (json* o = byId(jx::arr(jx::obj(p, "extra"), "lyrics"), id)) (*o)["position"] = a; }
    else if (key == "key") { json& l = jx::arr(p, "keyEvents"); if (i < int(l.size())) fromQ(l[i], "position", a, m, "BEATS"); }
    else if (key == "tempo") ops::editTempo(p, [&](json& t) {
      json& l = jx::arr(t, "tempi");
      if (i >= int(l.size())) return;
      if (i > 0) l[i]["qn"] = std::clamp(a, jx::d(l[i - 1], "qn") + .01, i + 1 < int(l.size()) ? jx::d(l[i + 1], "qn") - .01 : 1e9);
      l[i]["bpm"] = std::clamp(value, 10.0, 999.0);
    });
    else if (key == "signature" && i > 0) {
      json& l = jx::arr(jx::obj(p, "tempoMap"), "timeSigs");
      if (i < int(l.size())) l[i]["bar"] = std::clamp(m.bar(a + 1e-6), jx::i(l[i - 1], "bar") + 1, i + 1 < int(l.size()) ? jx::i(l[i + 1], "bar") - 1 : 1 << 24);
    }
  }, "global");
}

void GlobalLanes::mouseMoveEvent(QMouseEvent* e) {
  const double x = e->position().x(), q = std::max(0.0, s->qAt(x));
  const bool free = e->modifiers() & Qt::ShiftModifier;
  auto snap = [&](double k) { return free ? std::max(0.0, k) : s->snap(k); };
  if (mode_ == Idle || heads_) return;
  if ((mode_ == Seek || mode_ == LoopNew) && std::abs(e->position().y() - pressY_) > 5 && std::abs(e->position().y() - pressY_) > std::abs(q - pressQ_) * s->pxQn) { mode_ = Zoom; zoomY_ = e->position().y(); pressX_ = s->x(pressQ_); }
  if (mode_ == Seek) { s->setCursor(snap(q)); return; }
  if (mode_ == Zoom) { s->zoom(std::pow(1.012, e->position().y() - zoomY_), pressX_); zoomY_ = e->position().y(); return; }  // down = closer
  if (std::abs(q - pressQ_) * s->pxQn < 3 && std::abs(e->position().y() - pressY_) < 3) return;
  if (mode_ <= LoopB) {
    double a = mode_ == LoopNew ? snap(pressQ_) : mode_ == LoopA ? snap(q) : a_, b = mode_ == LoopA ? b_ : snap(q);
    if (b < a) std::swap(a, b);
    if (b - a > 1e-3) s->ctx->doc->edit(tr("Loop range"), [&](json& p) { p["loop"] = {{"start", a}, {"end", b}, {"enabled", true}, {"timeBase", "BEATS"}}; }, "loop");
    return;
  }
  const double d = q - pressQ_;
  if (mode_ == FitBar) { drop_ = q; update(); return; }
  if (mode_ == Section) { copy_ = e->modifiers() & Qt::AltModifier; drop_ = sectionDrop(q, snap(a_ + d)); update(); return; }
  if (mode_ == ItemMove) {
    const double a = snap(a_ + d);
    move(key_, id_, a, a + b_ - a_, key_ == "tempo" ? std::round(val_ + (pressY_ - e->position().y()) * (free ? .1 : 1)) : 0);
  } else move(key_, id_, mode_ == ItemA ? std::min(snap(a_ + d), b_ - .25) : a_, mode_ == ItemB ? std::max(snap(b_ + d), a_ + .25) : b_, 0);
}
void GlobalLanes::mouseReleaseEvent(QMouseEvent*) {
  if (mode_ == ItemMove && key_ == "markers" && s->ctx->cursorFollows && !s->playing) for (const Item& i : items(key_)) if (i.id == id_) s->setCursor(i.a);
  if (drop_ >= 0 && mode_ == FitBar) {
    bool ok = false;
    const double sec = s->tm().sec(drop_);
    json p = s->p();
    if ((ok = ops::fitBar(p, a_, sec))) s->ctx->doc->edit(tr("Fit the tempo"), [&](json& now) { now = std::move(p); });
    else emit s->message(tr("The tempo would have to be under 10 or over 999"));
  }
  if (drop_ >= 0 && mode_ == Section) {
    const double at = !copy_ && drop_ > a_ + 1e-6 ? drop_ - (b_ - a_) : drop_;
    if (copy_ || std::abs(at - a_) > 1e-6) s->ctx->doc->edit(copy_ ? tr("Copy section") : tr("Move section"), [&](json& p) { ops::moveSection(p, id_.toStdString(), at, copy_); });
  }
  drop_ = -1;
  mode_ = Idle; s->ctx->doc->endMerge(); update(); }
void GlobalLanes::mouseDoubleClickEvent(QMouseEvent* e) {
  mode_ = Idle;
  if (heads_) return;
  const QString k = keyAt(int(e->position().y()));
  if (k.isEmpty()) { if (e->position().y() < 14) s->ctx->run("transport.loop"); return; }
  const auto l = items(k);
  if (const Item* i = itemAt(l, k, e->position().x()); i && !((k == "chords" || k == "key" || k == "lyrics" || k == "signature" || k == "tempo") && s->x(i->a) < e->position().x() - 60)) editItem(k, i->id);
  else create(k, s->snap(s->qAt(e->position().x())));
}
void GlobalLanes::wheelEvent(QWheelEvent* e) {
  if (e->modifiers() & Qt::ControlModifier || !heads_) s->zoom(std::pow(1.0015, e->angleDelta().y()), heads_ ? 0 : e->position().x());
  e->accept();
}

void GlobalLanes::create(const QString& key, double q) {
  Doc* d = s->ctx->doc;
  const TimeMap& m = s->tm();
  const int bar = m.bar(q);
  QString id;
  if (key == "markers") {
    json e = {{"id", newId("mrk")}, {"name", "Marker " + std::to_string(jx::arr(s->p(), "markers").size() + 1)}, {"position", q}, {"timeBase", "BEATS"}};
    id = jx::q(e, "id");
    d->edit(tr("Add marker"), [&](json& p) { jx::arr(p, "markers").push_back(e); });
  } else if (key == "arranger") {
    json e = {{"id", newId("reg")}, {"name", "Section " + std::to_string(jx::arr(s->p(), "regions").size() + 1)}, {"start", m.barQn(bar)}, {"end", m.barQn(bar + 8)}, {"timeBase", "BEATS"}, {"kind", "SECTION"}};
    id = jx::q(e, "id");
    d->edit(tr("Add section"), [&](json& p) { jx::arr(p, "regions").push_back(e); });
  } else if (key == "tempo") {
    d->edit(tr("Add tempo change"), [&](json& p) { ops::editTempo(p, [&](json& t) { jx::arr(t, "tempi").push_back({{"qn", q}, {"bpm", m.bpm(q)}}); }); });
    id = QString::number(jx::arr(jx::at(s->p(), "tempoMap"), "tempi").size() - 1);
  } else {  // chords, key, signature, lyrics need their value first
    const QHash<QString, std::pair<QString, QString>> ask{{"chords", {tr("Chord"), "Cmaj7"}}, {"key", {tr("Key (for example: F# minor)"), "C major"}}, {"signature", {tr("Time signature from this bar"), "3/4"}}, {"lyrics", {tr("Lyric"), ""}}};
    bool ok;
    const QString t = QInputDialog::getText(this, tr("Add"), ask[key].first, QLineEdit::Normal, ask[key].second, &ok).trimmed();
    if (!ok || t.isEmpty()) return;
    s->setGlobalText(key, "", key == "signature" ? m.barQn(bar) : q, t);
    return;
  }
  s->globalKind = key; s->globalId = id;
  emit s->flagsChanged();
}
void GlobalLanes::editItem(const QString& key, const QString& id) {
  for (const Item& i : items(key)) {
    if (i.id != id) continue;
    bool ok;
    if (key == "tempo") {
      const double b = QInputDialog::getDouble(this, tr("Tempo"), tr("Beats per minute"), i.value, 10, 999, 2, &ok);
      if (ok) { move(key, id, i.a, i.b, b); s->ctx->doc->endMerge(); }
      return;
    }
    const QString t = QInputDialog::getText(this, tr("Edit"), tr("Text"), QLineEdit::Normal, i.label, &ok).trimmed();
    if (ok && !t.isEmpty()) s->setGlobalText(key, id, i.a, t);
    return;
  }
}
void GlobalLanes::contextMenuEvent(QContextMenuEvent* e) {
  const QString k = keyAt(e->pos().y());
  if (k.isEmpty() || heads_) { v->menu({"view.ruler.bars", "view.ruler.seconds", "view.ruler.frames", "view.ruler.samples", "-", "transport.loop", "transport.loopSelection", "-", "view.global.markers", "view.global.arranger", "view.global.chords", "view.global.key", "view.global.tempo", "view.global.signature", "view.global.lyrics"}, e->globalPos()); return; }
  const auto l = items(k);
  const Item* i = itemAt(l, k, e->pos().x());
  const double q = s->snap(s->qAt(e->pos().x()));
  if (i) { s->globalKind = k; s->globalId = i->id; emit s->flagsChanged(); }
  QMenu m(this);
  m.addAction(tr("Add here"), this, [&] { create(k, q); });
  if (i) {
    m.addAction(tr("Edit..."), this, [&] { editItem(k, i->id); });
    m.addAction(tr("Delete"), this, [&] { s->clearRange(); s->ctx->select(s->ctx->tracks, {}); s->ctx->run("edit.delete"); });
    if (k == "tempo") {
      const int n = i->id.toInt();
      const bool ramp = jx::s(jx::arr(jx::at(s->p(), "tempoMap"), "tempi")[n], "shape", "STEP") != "STEP";
      QAction* a = m.addAction(tr("Glide to the next tempo"), this, [&] { s->ctx->doc->edit(tr("Tempo glide"), [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"][n]["shape"] = ramp ? "STEP" : "LINEAR"; }); }); });
      a->setCheckable(true); a->setChecked(ramp);
    }
    if (k == "markers") {
      m.addSeparator();
      bool stops = false;
      for (const json& k2 : jx::arr(s->p(), "markers")) if (jx::q(k2, "id") == i->id) stops = jx::b(k2, "stop");
      QAction* a = m.addAction(tr("Stop playback here"), this, [this] { s->ctx->run("marker.stop"); });
      a->setCheckable(true); a->setChecked(stops);
      m.addAction(tr("Go to this marker"), this, [&] { s->setCursor(i->a); });
      m.addAction(tr("List of markers..."), this, [this] { s->ctx->run("marker.list"); });
      m.addAction(tr("Sections from the markers"), this, [this] { s->ctx->run("section.fromMarkers"); });
    }
    if (k == "arranger") {
      m.addSeparator();
      for (const char* id : {"section.color", "section.colorReset", "section.duplicate", "section.moveToCursor", "section.delete"}) m.addAction(s->ctx->commands[id].title, this, [this, id] { s->ctx->run(id); });
      m.addAction(tr("Select its content"), this, [&] { QSet<QString> all; for (const json& t : jx::arr(s->p(), "tracks")) all.insert(jx::q(t, "id")); s->setRange(i->a, i->b, all); });
    }
  }
  m.exec(e->globalPos());
}

}  // namespace tram::arrange

namespace tram {
using namespace arrange;
static void chordText(json& e, const QString& t) {
  e["text"] = t.toStdString();
  static const QRegularExpression re("^([A-Ga-g][#b]?)([^/]*)(?:/([A-Ga-g][#b]?))?$");
  const auto x = re.match(t);
  if (!x.hasMatch()) return;
  e["root"] = pitchClass(x.captured(1));
  e["quality"] = x.captured(2).trimmed().toStdString();
  if (!x.captured(3).isEmpty()) e["bass"] = pitchClass(x.captured(3)); else e.erase("bass");
}
void ArrangeState::extractChords() {
  const TimeMap m = tm_;
  struct Note { double a, b; int pitch; };
  std::vector<Note> notes;
  std::vector<std::pair<double, double>> parts;
  auto inPart = [&](double x, double y) { return std::any_of(parts.begin(), parts.end(), [&](const auto& k) { return y > k.first + 5e-6 && x < k.second - 5e-6; }); };
  double lo = 1e18, hi = 0;
  for (const json& t : jx::arr(p(), "tracks")) for (const json& c : jx::arr(t, "clips")) {
    if (!ctx->clips.contains(jx::q(c, "id")) || !ops::isMidi(c) || jx::b(c, "mute")) continue;
    const double a = ops::q0(c, m);
    parts.push_back({a, ops::q1(c, m)});
    lo = std::min(lo, a); hi = std::max(hi, ops::q1(c, m));
    for (const json& n : ops::heardNotes(c, m)) if (!jx::b(n, "muted")) notes.push_back({a + jx::d(n, "startQn"), a + jx::d(n, "startQn") + jx::d(n, "lengthQn"), jx::i(n, "pitch")});
  }
  if (notes.empty()) { emit message(tr("Select the instrument parts with the chords")); return; }
  auto name = [&](double a, double b) {  // of what starts in a stretch, a little early at most, or lasts for half of it
    std::vector<int> l; std::set<int> kinds;
    for (const Note& n : notes) if ((n.a >= a - .12 && n.a < b - .12) || (n.a < a && std::min(n.b, b) - a >= (b - a) / 2)) { l.push_back(n.pitch); kinds.insert(n.pitch % 12); }
    return kinds.size() > 2 ? ed::chordName(l) : QString();
  };
  std::vector<std::pair<double, QString>> found;
  bool gap = false;  // between two parts the chord may have been another
  auto put = [&](double q, const QString& t) { if (!t.isEmpty() && (gap || found.empty() || found.back().second != t)) { found.push_back({q, t}); gap = false; } };
  for (int bar = m.bar(lo + 1e-6); m.barQn(bar) < hi - 1e-6; ++bar) {
    const double from = m.barQn(bar), a = std::max(lo, from), b = std::min(hi, m.barQn(bar + 1)), beat = m.sig(from + 1e-3).beatLen();
    bool any = false;
    if (!inPart(a, b)) { gap = true; continue; }
    for (double x = from; x < b - 1e-6; x += beat) if (x + beat > a + 1e-6) if (const QString t = name(std::max(a, x), std::min(b, x + beat)); !t.isEmpty()) { put(std::max(a, x), t); any = true; }
    if (!any) put(a, name(a, b));  // broken chords: all the notes of the bar
  }
  if (found.empty()) { emit message(tr("No chords were recognised in these notes")); return; }
  ctx->doc->edit(tr("Extract chords"), [&](json& p) {
    json& l = jx::arr(p, "chords");
    json keep = json::array();
    for (json& e : l) if (const double q = toQ(e, "position", m, "BEATS"); !inPart(q, q + 1e-5)) keep.push_back(std::move(e));
    for (const auto& [q, t] : found) { json e = {{"id", newId("chd")}, {"position", q}, {"timeBase", "BEATS"}}; chordText(e, t); keep.push_back(std::move(e)); }
    std::stable_sort(keep.begin(), keep.end(), [&](const json& x, const json& y) { return toQ(x, "position", m, "BEATS") < toQ(y, "position", m, "BEATS"); });
    l = std::move(keep);
  });
  globals["chords"] = true;
  emit flagsChanged();
  emit message(tr("%1 chords on the chord track").arg(found.size()));
}
QString ArrangeState::keyText(double q, int* index) const {
  QString t;
  if (index) *index = -1;
  int i = 0;
  for (const json& e : jx::arr(p(), "keyEvents")) {
    if (toQ(e, "position", tm_, "BEATS") <= q + 1e-9) { t = QString(arrange::kNotes[((jx::i(e, "root") % 12) + 12) % 12]) + ' ' + jx::q(e, "scale", "major"); if (index) *index = i; }
    ++i;
  }
  return t;
}
void ArrangeState::setGlobalText(const QString& key, const QString& id, double q, const QString& t) {
  const TimeMap m = tm_;
  if (key == "signature") {
    const QStringList f = t.split('/');
    const int num = f.value(0).toInt(), den = f.value(1).toInt();
    if (num < 1 || num > 64 || den < 1 || den > 64 || (den & (den - 1))) { emit message(tr("Not a time signature: %1").arg(t)); return; }
    ctx->doc->edit(tr("Time signature"), [&](json& p) { ops::setSignature(p, m.bar(q + 1e-6), num, den); });
    return;
  }
  if (key == "key") {
    const int root = pitchClass(t);
    if (root < 0) { emit message(tr("Not a key: %1").arg(t)); return; }
    const QString scale = t.contains("min", Qt::CaseInsensitive) || QRegularExpression("^[A-G][#b]?m$").match(t).hasMatch() ? "minor" : t.section(' ', 1).trimmed().isEmpty() ? "major" : t.section(' ', 1).trimmed().toLower();
    ctx->doc->edit(tr("Key"), [&](json& p) {
      json& l = jx::arr(p, "keyEvents");
      json e = {{"position", q}, {"timeBase", "BEATS"}, {"root", root}, {"scale", scale.toStdString()}};
      if (!id.isEmpty() && id.toInt() < int(l.size())) l[id.toInt()] = e; else l.push_back(e);
      std::stable_sort(l.begin(), l.end(), [&](const json& a, const json& b) { return toQ(a, "position", m, "BEATS") < toQ(b, "position", m, "BEATS"); });
    });
    return;
  }
  ctx->doc->edit(tr("Edit %1").arg(key), [&](json& p) {
    json& l = key == "markers" ? jx::arr(p, "markers") : key == "arranger" ? jx::arr(p, "regions") : key == "chords" ? jx::arr(p, "chords") : jx::arr(jx::obj(p, "extra"), "lyrics");
    json* e = id.isEmpty() ? nullptr : byId(l, id);
    if (!e) { l.push_back({{"id", newId(key == "chords" ? "chd" : "lyr")}, {"position", q}, {"timeBase", "BEATS"}}); e = &l.back(); }
    if (key == "markers" || key == "arranger") { (*e)["name"] = t.toStdString(); return; }
    if (key == "chords") chordText(*e, t); else (*e)["text"] = t.toStdString();
  });
}

}  // namespace tram

namespace tram::arrange {
// ---------------------------------------------------------------- overview
Overview::Overview(ArrangeView* view) : QWidget(view), v(view), s(view->s) {
  setFixedHeight(32);
  setMouseTracking(true);
  setAccessibleName(tr("Session overview"));
  connect(s, &ArrangeState::ticked, this, qOverload<>(&QWidget::update));
}
double Overview::span() const { return std::max({64.0, projectEnd(s->p(), s->tm()) * 1.05, s->x0 + v->canvas->width() / s->pxQn}); }
void Overview::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.fillRect(rect(), line);
  const double k = width() / span();
  const json& tracks = jx::arr(s->p(), "tracks");
  const double h = std::min(5.0, double(height() - 6) / std::max<size_t>(1, tracks.size()));
  double y = 3;
  for (const json& t : tracks) {
    const QColor c = jx::argb(t) ? QColor::fromRgb(jx::argb(t)) : meter;
    for (const json& cl : jx::arr(t, "clips")) if (jx::i(cl, "lane", -1) < 0) { const double a = ops::q0(cl, s->tm()) * k; g.fillRect(QRectF(a, y, std::max(1.0, ops::q1(cl, s->tm()) * k - a), std::max(1.0, h - 1)), c); }
    y += h;
  }
  const QRectF w(s->x0 * k, 0, v->canvas->width() / s->pxQn * k, height());
  QColor f = text; f.setAlpha(28);
  g.fillRect(w, f);
  g.setPen(dim); g.drawRect(w.adjusted(0, 0, -1, -1));
  g.setPen(accent); g.drawLine(QPointF(s->posQn * k, 0), QPointF(s->posQn * k, height()));
}
void Overview::mousePressEvent(QMouseEvent* e) {
  const double k = width() / span(), a = s->x0 * k, b = a + v->canvas->width() / s->pxQn * k, x = e->position().x();
  mode_ = std::abs(x - a) < 5 ? 2 : std::abs(x - b) < 5 ? 3 : 1;
  if (mode_ == 1 && (x < a || x > b)) s->scrollTo(x / k - (b - a) / k / 2, s->y0);
  grab_ = x / k - s->x0;
}
void Overview::mouseMoveEvent(QMouseEvent* e) {
  const double k = width() / span(), q = e->position().x() / k, vis = v->canvas->width() / s->pxQn;
  if (!(e->buttons() & Qt::LeftButton)) { const double a = s->x0 * k, b = a + vis * k; setCursor(std::abs(e->position().x() - a) < 5 || std::abs(e->position().x() - b) < 5 ? Qt::SizeHorCursor : Qt::PointingHandCursor); return; }
  if (mode_ == 1) s->scrollTo(q - grab_, s->y0);
  else {
    const double a = mode_ == 2 ? std::max(0.0, q) : s->x0, b = mode_ == 2 ? s->x0 + vis : q;
    if (b - a > .25) { s->pxQn = std::clamp(v->canvas->width() / (b - a), .05, 4000.0); s->scrollTo(a, s->y0); }
  }
}
void Overview::mouseDoubleClickEvent(QMouseEvent*) { v->zoomToFit(); }
}  // namespace tram::arrange
