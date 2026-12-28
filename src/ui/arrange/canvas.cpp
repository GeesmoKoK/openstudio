// Timeline: painting and the mouse tools.
#include <utility>
#include <QMenu>
#include <QInputDialog>
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>
#include "ui/theme.h"
#include "view.h"

namespace tram::arrange {
using namespace theme;
namespace {
constexpr int kHead = 15;  // clip title band
using ops::fadeGain;
QColor mix(const QColor& a, const QColor& b, double t) { return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t), float(a.blueF() + (b.blueF() - a.blueF()) * t)); }
QColor trackColor(const json& t) { const quint32 c = jx::argb(t); return c ? QColor::fromRgb(c) : meter; }
bool plays(const json& t) { const std::string k = jx::s(t, "kind", "AUDIO"); return k == "AUDIO" || k == "INSTRUMENT" || k == "MIDI"; }
bool fits(const json& t, const json& c) { const std::string k = jx::s(t, "kind", "AUDIO"); return ops::isMidi(c) ? k == "INSTRUMENT" || k == "MIDI" : k == "AUDIO"; }
// Automation value <-> 0..1 height. Gains use a cube root so that unity sits near three quarters.
struct Scale {
  double lo, hi; bool gain;
  explicit Scale(const json& l) { const std::string t = jx::s(l, "target"); double a, b, d; ops::autoRange(t, &a, &b, &d); lo = jx::d(l, "min", a); hi = jx::d(l, "max", b); if (hi <= lo) { lo = a; hi = b; } gain = t == "volume" || t == "trim" || (t.rfind("send:", 0) == 0 && t.size() > 6 && t.substr(t.size() - 6) == ":level"); }
  double norm(double v) const { const double u = std::clamp((v - lo) / (hi - lo), 0.0, 1.0); return gain ? std::cbrt(u) : u; }
  double value(double n) const { n = std::clamp(n, 0.0, 1.0); return lo + (hi - lo) * (gain ? n * n * n : n); }
};
double yOf(const Row& r, int y0, double norm) { return r.y - y0 + 4 + (1 - norm) * (r.h - 9); }
double normAt(const Row& r, int y0, double y) { return std::clamp(1 - (y - (r.y - y0 + 4)) / (r.h - 9), 0.0, 1.0); }
QString db(double g) { return g <= 1e-5 ? QStringLiteral("-inf dB") : QString::number(20 * std::log10(g), 'f', 1) + " dB"; }
QString valueText(const std::string& target, double v) {
  if (target == "volume" || target == "trim" || target.find(":level") != std::string::npos) return db(v);
  if (target == "pan" || target == "panR") return std::abs(v) < .005 ? QStringLiteral("C") : (v < 0 ? "L" : "R") + QString::number(std::abs(v) * 100, 'f', 0);
  return QString::number(v, 'f', 3);
}
}  // namespace

Canvas::Canvas(ArrangeView* view) : QWidget(view), v(view), s(view->s) {
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setAcceptDrops(true);
  setAccessibleName(tr("Timeline"));
  s->ctx->timeAt[this] = [this](QPoint p) { return std::max(0.0, s->qAt(p.x())); };
  connect(this, &QObject::destroyed, s->ctx, [c = s->ctx, this] { c->timeAt.remove(this); });
  setAttribute(Qt::WA_OpaquePaintEvent);
  connect(s, &ArrangeState::viewChanged, this, qOverload<>(&QWidget::update));
  connect(s, &ArrangeState::flagsChanged, this, qOverload<>(&QWidget::update));
  connect(s->ctx, &AppContext::selectionChanged, this, qOverload<>(&QWidget::update));
  connect(s->ctx, &AppContext::toolChanged, this, [this] { splitX_ = -1; hover(now_, {}); update(); });
  connect(&s->peaks, &PeakCache::ready, this, qOverload<>(&QWidget::update));
  connect(s->ctx->doc, &Doc::amended, this, [this](const std::function<void(json&)>& fn) {  // automation written while dragging: the drag goes on from there
    if (mode_ == None) return;
    if (base_.is_object()) fn(base_);
    amended_ = true;
  });
  connect(s->ctx->doc, &Doc::changed, this, [this] {
    if (std::exchange(amended_, false)) { update(); return; }
    if (mode_ != None && !applying_) { mode_ = None; base_ = nullptr; s->ctx->doc->hold(false); }  // the document moved under the gesture (undo, a finished take)
    update();
  });
  connect(s, &ArrangeState::ticked, this, [this] {  // repaint only what the playhead uncovers
    const int x = int(s->x(s->posQn));
    if (!s->live.isEmpty()) update();
    else if (x != lastHead_) { update(lastHead_ - 3, 0, 7, height()); update(x - 3, 0, 7, height()); }
    lastHead_ = x;
    const int c = int(s->x(s->ctx->cursorQn));
    update(c - 2, 0, 5, height());
  });
}

// ---------------------------------------------------------------- painting
void Canvas::paintEvent(QPaintEvent* e) {
  shared_ = ops::sharedContent(s->p());
  QPainter g(this);
  const QRect ex = e->rect();
  g.fillRect(ex, bg);
  const json& p = s->p();
  const TimeMap& m = s->tm();
  const AppContext* c = s->ctx;
  int stripe = 0;
  for (const Row& r : v->rows) {
    if (r.kind == Row::Track) ++stripe;
    const QRect rr(0, r.y - s->y0, width(), r.h);
    if (!rr.intersects(ex)) continue;
    const bool sel = c->tracks.contains(QString::fromStdString(r.track));
    QColor k = r.kind == Row::Track ? (stripe % 2 ? QColor(0x24, 0x28, 0x26) : QColor(0x22, 0x25, 0x24)) : QColor(0x1c, 0x1f, 0x1e);
    if (sel) k = mix(k, panel, .7);
    g.fillRect(rr & ex, k);
    g.fillRect(QRect(0, rr.bottom(), width(), 1) & ex, line);
  }
  // grid: bars always, beats and the snap grid while there is room
  {
    const double qa = s->qAt(ex.left() - 1), qb = s->qAt(ex.right() + 1);
    int step = 1;
    while (m.sig(qa).barLen() * step * s->pxQn < 14) step *= 2;
    for (int b = std::max(0, m.bar(qa) / step * step); m.barQn(b) <= qb; b += step) {
      const double q0 = m.barQn(b), beat = m.sig(q0).beatLen(), q1 = m.barQn(b + 1);
      if (step == 1) {
        const double sub = c->gridQn > 0 && c->gridQn < beat ? c->gridQn : beat;
        if (sub * s->pxQn >= 9) { g.setPen(QColor(0x2a, 0x2e, 0x2c)); for (double q = q0 + sub; q < q1 - 1e-6; q += sub) g.drawLine(QPointF(s->x(q), ex.top()), QPointF(s->x(q), ex.bottom())); }
        if (beat * s->pxQn >= 7) { g.setPen(grid); for (double q = q0 + beat; q < q1 - 1e-6; q += beat) g.drawLine(QPointF(s->x(q), ex.top()), QPointF(s->x(q), ex.bottom())); }
      }
      g.setPen(QColor(0x45, 0x4b, 0x47));
      g.drawLine(QPointF(s->x(q0), ex.top()), QPointF(s->x(q0), ex.bottom()));
    }
  }
  if (const json& l = jx::at(p, "loop"); l.is_object() && jx::b(l, "enabled", true)) {
    const bool q = jx::s(l, "timeBase", "TIME") == "BEATS";
    const double a = s->x(q ? jx::d(l, "start") : m.qn(jx::d(l, "start"))), b = s->x(q ? jx::d(l, "end") : m.qn(jx::d(l, "end")));
    QColor k = play; k.setAlpha(14);
    g.fillRect(QRectF(a, 0, b - a, height()), k);
  }
  g.setRenderHint(QPainter::Antialiasing);
  for (const Row& r : v->rows) {
    const QRect rr(0, r.y - s->y0, width(), r.h);
    if (!rr.intersects(ex)) continue;
    const json* t = Doc::track(p, r.track);
    if (!t) continue;
    if (r.kind == Row::Auto) { drawAuto(g, *t, r, ex); continue; }
    if (r.kind == Row::Track && !plays(*t)) {  // folders and buses summarise what feeds them
      g.setPen(Qt::NoPen);
      if (jx::s(*t, "kind") == "FOLDER") {
        const bool shut = jx::s(*t, "folderCompact") == "COLLAPSED";
        const QStringList in = ops::sources(p, QString::fromStdString(r.track));
        if (shut) for (const ops::Passage& b : ops::passages(p, r.track, m)) {  // one block to take hold of
          const double a = s->x(b.a), e2 = s->x(b.b);
          if (e2 < ex.left() || a > ex.right()) continue;
          const bool on = std::all_of(b.clips.begin(), b.clips.end(), [&](const QString& id) { return c->clips.contains(id); });
          QColor k = trackColor(*t); k.setAlpha(on ? 90 : 45);
          g.setBrush(k); g.setPen(QPen(on ? text : trackColor(*t), 1));
          g.drawRoundedRect(QRectF(a, rr.top() + 1, std::max(1.0, e2 - a), r.h - 3).adjusted(.5, .5, -.5, -.5), radius, radius);
          g.setPen(Qt::NoPen);
        }
        const double band = shut && !in.isEmpty() ? (r.h - 9.0) / double(in.size()) : r.h * .4;  // a lane for each track
        for (const json& ch : jx::arr(p, "tracks")) {
          const int nth = int(in.indexOf(jx::q(ch, "id")));
          if (nth < 0) continue;
          QColor k = trackColor(ch); k.setAlpha(shut ? 200 : 110);
          for (const json& cl : jx::arr(ch, "clips")) {
            if (jx::i(cl, "lane", -1) >= 0) continue;
            const double a = s->x(ops::q0(cl, m)), b = s->x(ops::q1(cl, m));
            if (b >= ex.left() && a <= ex.right()) g.fillRect(QRectF(a, shut ? rr.top() + 4 + nth * band : rr.top() + r.h * .3, std::max(1.0, b - a), shut ? std::max(1.0, band - 1) : band), k);
          }
        }
      }
      continue;
    }
    g.save();
    g.setClipRect(rr & ex);
    const int lane = r.kind == Row::Layer ? r.index : -1;
    // selected events last, so an overlap shows the one being worked on
    for (int pass = 0; pass < 2; ++pass)
      for (const json& cl : jx::arr(*t, "clips")) {
        if (jx::i(cl, "lane", -1) != lane || c->clips.contains(jx::q(cl, "id")) != (pass == 1)) continue;
        const double a = s->x(ops::q0(cl, m)), b = s->x(ops::q1(cl, m));
        if (b < ex.left() - 1 || a > ex.right() + 1) continue;
        drawClip(g, *t, cl, QRectF(a, rr.top() + 1, std::max(2.0, b - a), r.h - 3), lane >= 0, ex);
      }
    if (lane < 0)
      if (auto it = s->live.constFind(QString::fromStdString(r.track)); it != s->live.cend()) {
        const double a = s->x(m.qn(it->startSec)), b = s->x(s->posQn);
        QColor k = rec; k.setAlpha(90);
        if (b > a) { g.fillRect(QRectF(a, rr.top() + 1, b - a, r.h - 3), k); g.setPen(rec); g.drawRect(QRectF(a, rr.top() + 1, b - a, r.h - 3)); }
      }
    g.restore();
  }
  if (s->range.valid()) {
    QColor k = text; k.setAlpha(38);
    for (const Row& r : v->rows) if (r.kind != Row::Layer && s->range.tracks.contains(QString::fromStdString(r.track))) g.fillRect(QRectF(s->x(s->range.a), r.y - s->y0, (s->range.b - s->range.a) * s->pxQn, r.h - 1), k);
    g.setPen(QPen(text, 1, Qt::DashLine));
    for (double q : {s->range.a, s->range.b}) g.drawLine(QPointF(s->x(q), 0), QPointF(s->x(q), height()));
  }
  if (mode_ == Comp && row_ >= 0) {
    const Row& r = v->rows[row_];
    QColor k = accent; k.setAlpha(80);
    g.fillRect(QRectF(QPointF(s->x(std::min(pressQ_, value_)), r.y - s->y0), QPointF(s->x(std::max(pressQ_, value_)), r.y - s->y0 + r.h - 1)), k);
  }
  if (mode_ == Rubber || mode_ == ZoomBox || mode_ == AutoBox) { QColor k = text; k.setAlpha(24); g.setPen(QPen(dim, 1)); g.setBrush(k); g.drawRect(QRectF(press_, now_).normalized()); g.setBrush(Qt::NoBrush); }
  if (mode_ == PaintClip && row_ >= 0) { const Row& r = v->rows[row_]; g.setPen(text); QColor k = accent; k.setAlpha(120); g.setBrush(k); g.drawRect(QRectF(s->x(pressQ_), r.y - s->y0 + 1, (value_ - pressQ_) * s->pxQn, r.h - 3)); g.setBrush(Qt::NoBrush); }
  if (splitX_ >= 0) { g.setPen(QPen(solo, 1)); g.drawLine(QPointF(splitX_, 0), QPointF(splitX_, height())); }
  if (dropX_ >= 0) {
    g.setPen(QPen(accent, 2));
    if (dropRow_ >= 0) g.drawRect(QRectF(1, v->rows[dropRow_].y - s->y0, width() - 2, v->rows[dropRow_].h - 1));
    g.drawLine(QPointF(dropX_, 0), QPointF(dropX_, height()));
  }
  g.setRenderHint(QPainter::Antialiasing, false);
  g.setPen(QPen(dim, 1, Qt::DotLine));
  g.drawLine(int(s->x(c->cursorQn)), ex.top(), int(s->x(c->cursorQn)), ex.bottom());
  g.setPen(QPen(s->recording ? rec : accent, 1));
  g.drawLine(int(s->x(s->posQn)), ex.top(), int(s->x(s->posQn)), ex.bottom());
  if (v->rows.empty()) {
    g.setPen(dim);
    g.drawText(rect(), Qt::AlignCenter, tr("Drop audio files, instruments or loops here,\nor press Ctrl+T for an audio track and Ctrl+Shift+T for an instrument track"));
  }
  if (!tip_.isEmpty() && mode_ != None) {
    const QFontMetrics fm(font());
    QRect b(now_.toPoint() + QPoint(14, 16), fm.size(0, tip_) + QSize(12, 6));
    b.moveRight(std::min(b.right(), width() - 4));
    b.moveBottom(std::min(b.bottom(), height() - 4));
    g.fillRect(b, line);
    g.setPen(text);
    g.drawText(b, Qt::AlignCenter, tip_);
  }
}

void Canvas::drawClip(QPainter& g, const json& t, const json& k, const QRectF& r, bool layer, const QRect& ex) {
  const bool sel = s->ctx->clips.contains(jx::q(k, "id")), muted = jx::b(k, "mute") || jx::b(t, "mute") || ops::isDisabled(t) || (!layer && ops::layerSolo(t));
  QColor base = jx::argb(k) ? QColor::fromRgb(jx::argb(k)) : trackColor(t);
  if (!layer && jx::at(jx::at(k, "extra"), "fromLayer").is_number()) base = base.lighter(100 + 12 * (1 + jx::i(k["extra"], "fromLayer") % 4));  // comp parts keep a tint of their layer
  if (muted) base = QColor::fromHsv(base.hue(), base.saturation() / 5, base.value() * 2 / 3);
  const QColor body = mix(base, bg, sel ? .38 : layer ? .72 : .58), ink = mix(base, text, .45);
  const double w = r.width();
  QPainterPath shape;  // one cut corner: our event outline
  const double cut = std::min(7.0, w / 3);
  shape.moveTo(r.left(), r.top());
  shape.lineTo(r.right() - cut, r.top());
  shape.lineTo(r.right(), r.top() + cut);
  shape.lineTo(r.right(), r.bottom());
  shape.lineTo(r.left(), r.bottom());
  shape.closeSubpath();
  g.fillPath(shape, body);
  const bool head = r.height() > 34;
  const QRectF in = head ? r.adjusted(0, kHead, 0, -1) : r.adjusted(0, 1, 0, -1);
  if (w > 3) {
    g.save();
    g.setClipRect(in & QRectF(ex), Qt::IntersectClip);
    if (ops::isMidi(k)) drawNotes(g, k, in, ink, ex); else drawWave(g, k, in, ink, ex);
    g.restore();
  }
  // fades
  const TimeMap& m = s->tm();
  const double q0 = ops::q0(k, m), q1 = ops::q1(k, m), len = ops::secLen(k, m), pxSec = len > 0 ? w / len : 0;
  for (int side = 0; side < 2; ++side) {
    const json& f = jx::at(k, side ? "fadeOut" : "fadeIn");
    double px = jx::d(f, "length") * pxSec;
    std::string sh = jx::s(f, "shape", "LINEAR");
    if (jx::b(f, "auto")) {  // the engine fades over the actual overlap
      px = 0; sh = "EQUAL_POWER";
      for (const json& o : jx::arr(t, "clips")) {
        if (&o == &k || jx::i(o, "lane", -1) != jx::i(k, "lane", -1) || ops::isMidi(o)) continue;
        const double a = ops::q0(o, m), b = ops::q1(o, m);
        if (!side && a < q0 && b > q0) px = std::max(px, (std::min(b, q1) - q0) * s->pxQn);
        if (side && a > q0 && a < q1) px = std::max(px, (q1 - a) * s->pxQn);
      }
    }
    if (px < 1) continue;
    QPainterPath f1;
    const double x0 = side ? r.right() : r.left(), dir = side ? -1 : 1;
    f1.moveTo(x0, in.bottom());
    const int n = std::clamp(int(px / 3), 2, 200);
    QPolygonF curve;
    for (int i = 0; i <= n; ++i) curve << QPointF(x0 + dir * px * i / n, in.bottom() - std::pow(fadeGain(sh, double(i) / n), std::exp2(-2 * jx::d(f, "curve"))) * in.height());
    for (const QPointF& pt : curve) f1.lineTo(pt);
    f1.lineTo(x0, in.top());
    f1.closeSubpath();
    QColor shade = bg; shade.setAlpha(150);
    g.fillPath(f1, shade);
    g.setPen(QPen(text, 1));
    g.drawPolyline(curve);
  }
  if (head) {
    QPainterPath band = shape & [&] { QPainterPath b; b.addRect(QRectF(r.left(), r.top(), w, kHead)); return b; }();
    g.fillPath(band, sel ? base.lighter(125) : base);
    if (w > 22) {
      QFont f = font(); f.setPointSizeF(f.pointSizeF() * .85);
      g.setFont(f);
      g.setPen(base.lightness() > 110 ? line : text);
      QString label = jx::q(k, "name");
      if (label.isEmpty()) label = jx::q(t, "name");
      if (jx::b(k, "locked")) label = QStringLiteral("[=] ") + label;
      if (const json* tk = ops::activeTake(k); tk && shared_.count(jx::s(jx::at(*tk, "source"), "midiId"))) label = QStringLiteral("\u221E ") + label;  // linked copies
      if (!jx::q(k, "groupId").isEmpty()) label = QStringLiteral("& ") + label;
      const double gn = jx::d(k, "gain", 1);
      if (std::abs(gn - 1) > 1e-3 && w > 110) label += "  " + db(gn);
      if (const json* tk = ops::activeTake(k); tk && w > 110) {
        if (std::abs(jx::d(*tk, "playRate", 1) - 1) > 1e-3) label += QStringLiteral("  x%1").arg(jx::d(*tk, "playRate", 1), 0, 'f', 2);
        if (jx::d(*tk, "pitchSemis") != 0) label += QStringLiteral("  %1 st").arg(jx::d(*tk, "pitchSemis"));
        if (jx::b(*tk, "reverse")) label += tr("  reversed");
      }
      const double lx = std::max(r.left(), double(0));  // keep the name in view while the start is scrolled out
      const QRectF tr(lx + 5, r.top(), r.right() - lx - 12, kHead);
      if (tr.width() > 14) g.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, g.fontMetrics().elidedText(label, Qt::ElideRight, int(tr.width())));
      g.setFont(font());
    }
  }
  if (const json* tk = ops::activeTake(k)) {  // bend markers
    for (const json& b : jx::arr(*tk, "stretchMarkers")) {
      const double x = r.left() + jx::d(b, "dstPos") * pxSec;
      if (x < r.left() || x > r.right()) continue;
      g.setPen(QPen(solo, 1));
      g.drawLine(QPointF(x, in.top()), QPointF(x, in.bottom()));
      g.setBrush(solo);
      g.drawPolygon(QPolygonF{{x - 4, in.top()}, {x + 4, in.top()}, {x, in.top() + 6}});
      g.setBrush(Qt::NoBrush);
    }
  }
  g.setPen(QPen(sel ? text : mix(base, bg, .25), sel ? 1.6 : 1));
  g.drawPath(shape);
  if (sel && w > 40 && head && !jx::b(k, "locked")) {  // handles: fade in, fade out, gain
    g.setPen(line);
    g.setBrush(text);
    const double fi = r.left() + std::min(w, jx::d(jx::at(k, "fadeIn"), "length") * pxSec), fo = r.right() - std::min(w, jx::d(jx::at(k, "fadeOut"), "length") * pxSec);
    g.drawPolygon(QPolygonF{{fi, in.top()}, {fi + 8, in.top()}, {fi, in.top() + 8}});
    g.drawPolygon(QPolygonF{{fo, in.top()}, {fo - 8, in.top()}, {fo, in.top() + 8}});
    for (bool out : {false, true}) if (const QPointF c = curveHandle(k, r, out); !c.isNull()) g.drawRect(QRectF(c.x() - 3, c.y() - 3, 6, 6));
    if (w > 70) g.drawPolygon(QPolygonF{{r.center().x() - 6, r.bottom()}, {r.center().x() + 6, r.bottom()}, {r.center().x(), r.bottom() - 6}});
    g.setBrush(Qt::NoBrush);
  }
}

void Canvas::drawWave(QPainter& g, const json& k, const QRectF& r, const QColor& ink, const QRect& ex) {
  if (ops::isPart(k)) {
    // ponytail: the events are worked out again on every paint; cache them per document version if large parts scroll badly.
    for (const json& e : ops::partEvents(k, s->tm())) {
      const QRectF b(QPointF(s->x(ops::q0(e, s->tm())), r.top()), QPointF(s->x(ops::q1(e, s->tm())), r.bottom()));
      if (b.right() < ex.left() || b.left() > ex.right()) continue;
      if (!jx::b(e, "mute")) drawWave(g, e, b, ink, ex);
      QColor edge = ink; edge.setAlpha(110);
      g.setPen(QPen(edge, 1, Qt::DashLine));
      g.drawLine(b.topLeft(), b.bottomLeft()); g.drawLine(b.topRight(), b.bottomRight());
    }
    return;
  }
  const json* t = ops::activeTake(k);
  const json* src = t ? s->source(jx::s(jx::at(*t, "source"), "mediaId")) : nullptr;
  if (!src) { g.setPen(mute); g.drawText(r.adjusted(6, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, tr("media missing")); return; }
  const Peaks* pk = s->peaks.get(s->absPath(jx::s(*src, "path")));
  g.setPen(ink);
  if (!pk) { g.drawLine(QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y())); return; }
  const double sr = jx::d(*src, "sampleRate") > 0 ? jx::d(*src, "sampleRate") : 48000;
  const TimeMap& m = s->tm();
  const double s0 = ops::secStart(k, m), len = ops::secLen(k, m), gain = jx::d(k, "gain", 1) * jx::d(*t, "gain", 1), total = double(pk->frames) / sr;
  const bool loop = jx::b(k, "loopSource");
  const int nch = std::min(2, pk->channels), x0 = int(std::max(r.left(), double(ex.left()))), x1 = int(std::min(r.right(), double(ex.right() + 1)));
  const double h = r.height() / nch;
  // Second at each pixel edge: exact per pixel, so tempo ramps bend the waveform as they should.
  auto at = [&](int x) { double u = ops::srcAt(*t, std::clamp(m.sec(s->qAt(x)) - s0, 0.0, len), len); return loop && total > 0 ? std::fmod(std::fmod(u, total) + total, total) : u; };
  QVector<QLineF> lines;
  lines.reserve((x1 - x0 + 2) * nch);
  double a = at(x0);
  for (int x = x0; x <= x1; ++x) {
    const double b = at(x + 1);
    for (int c = 0; c < nch; ++c) {
      const auto [lo, hi] = pk->range(c, std::min(a, b) * sr, std::abs(b - a) > total / 2 ? std::min(a, b) * sr + 1 : std::max(a, b) * sr);
      const double mid = r.top() + h * (c + .5), k2 = h * .48 * gain;
      const double y0 = std::max(r.top() + h * c, mid - hi * k2), y1 = std::min(r.top() + h * (c + 1), mid - lo * k2);
      lines << QLineF(x + .5, y0, x + .5, std::max(y1, y0 + .8));
    }
    a = b;
  }
  g.setRenderHint(QPainter::Antialiasing, false);
  g.drawLines(lines);
  g.setRenderHint(QPainter::Antialiasing);
  for (const json& e : jx::arr(k, "envelopes")) {
    if (jx::s(e, "target") != "clip:gain") continue;
    QPolygonF pl;
    for (int x = x0; x <= x1; x += 3) pl << QPointF(x, r.bottom() - std::clamp(ops::autoValue(e, m.sec(s->qAt(x)) - s0) / 2, 0.0, 1.0) * r.height());
    QColor pen = text;
    if (jx::b(e, "bypass")) pen.setAlpha(90);
    g.setPen(QPen(pen, 1, jx::b(e, "bypass") ? Qt::DashLine : Qt::SolidLine));
    g.drawPolyline(pl);
  }
}

void Canvas::drawNotes(QPainter& g, const json& k, const QRectF& r, const QColor& ink, const QRect& ex) {
  const json* t = ops::activeTake(k);
  if (!t) return;
  const json* mid = &jx::at(jx::at(*t, "source"), "midi");
  if (!mid->is_object()) for (const json& x : jx::arr(s->p(), "midiPool")) if (jx::s(x, "id") == jx::s(jx::at(*t, "source"), "midiId", "-")) mid = &x;
  const json& notes = jx::arr(*mid, "notes");
  if (notes.empty()) return;
  int lo = 127, hi = 0;
  for (const json& n : notes) { const int p = jx::i(n, "pitch", 60); lo = std::min(lo, p); hi = std::max(hi, p); }
  if (hi - lo < 11) { const int c = (hi + lo) / 2; lo = c - 6; hi = c + 6; }
  const double step = (r.height() - 4) / (hi - lo + 1), off = jx::d(*t, "startOffset"), srcLen = std::max(1e-3, jx::d(*mid, "lengthQn", 4));
  const double q0 = ops::q0(k, s->tm()), len = ops::q1(k, s->tm()) - q0;
  const bool loop = jx::b(k, "loopSource");
  const int reps = loop ? int(std::ceil((len + off) / srcLen)) + 1 : 1;
  for (int i = 0; i < reps; ++i) {
    const double base = q0 - off + i * srcLen;
    if (i && s->x(base) >= r.left() && s->x(base) <= r.right()) { g.setPen(QPen(ink, 1, Qt::DotLine)); g.drawLine(QPointF(s->x(base), r.top()), QPointF(s->x(base), r.bottom())); }
    if (s->x(base) > ex.right() || (loop && s->x(base + srcLen) < ex.left())) continue;
    for (const json& n : notes) {
      const double a = jx::d(n, "startQn"), x = s->x(base + a), w = std::max(1.5, jx::d(n, "lengthQn", .25) * s->pxQn - .6);
      if (x > ex.right() || x + w < ex.left() || base + a < q0 - 1e-6 || base + a >= q0 + len || (loop && a >= srcLen)) continue;
      QColor c = ink;
      c.setAlpha(jx::b(n, "muted") ? 60 : 110 + jx::i(n, "velocity", 100));
      g.fillRect(QRectF(x, r.bottom() - 2 - (jx::i(n, "pitch", 60) - lo + 1) * step, w, std::max(1.2, step - .5)), c);
    }
  }
}

void Canvas::drawAuto(QPainter& g, const json& t, const Row& r, const QRect& ex) {
  const json& a = jx::arr(t, "automation");
  if (r.index >= int(a.size())) return;
  const json& l = a[r.index];
  const Scale sc(l);
  const TimeMap& m = s->tm();
  const QColor k = trackColor(t);
  double lo, hi, def;
  ops::autoRange(jx::s(l, "target"), &lo, &hi, &def);
  g.setPen(QPen(grid, 1, Qt::DashLine));
  g.drawLine(QPointF(ex.left(), yOf(r, s->y0, sc.norm(def))), QPointF(ex.right(), yOf(r, s->y0, sc.norm(def))));
  const json& pts = jx::arr(l, "points");
  QPolygonF pl;
  const int x0 = std::max(0, ex.left() - 2), x1 = ex.right() + 2;
  const bool steps = std::any_of(pts.begin(), pts.end(), [](const json& p) { return jx::s(p, "shape") == "SQUARE"; });
  double prev = NAN;
  for (int x = x0; x <= x1; x += 2) {
    const double y = yOf(r, s->y0, sc.norm(ops::autoValue(l, ops::laneT(l, std::max(0.0, s->qAt(x)), m))));
    if (steps && !std::isnan(prev) && std::abs(y - prev) > 6) pl << QPointF(x, prev);  // keep steps square
    pl << QPointF(x, y);
    prev = y;
  }
  if (pl.isEmpty()) return;
  QPolygonF fill = pl;
  fill << QPointF(pl.last().x(), r.y - s->y0 + r.h - 1) << QPointF(pl.first().x(), r.y - s->y0 + r.h - 1);
  QColor f = k; f.setAlpha(pts.empty() ? 12 : 40);
  g.setPen(Qt::NoPen); g.setBrush(f); g.drawPolygon(fill); g.setBrush(Qt::NoBrush);
  g.setPen(QPen(pts.empty() ? dim : k.lighter(115), 1.4));
  g.drawPolyline(pl);
  for (const json& p : pts) {
    g.setBrush(s->points.has(r.track, r.index, jx::d(p, "time")) ? text : bg);
    const double x = s->x(ops::laneQ(l, jx::d(p, "time"), m)), y = yOf(r, s->y0, sc.norm(jx::d(p, "value")));
    if (x < ex.left() - 5 || x > ex.right() + 5) continue;
    g.drawPolygon(QPolygonF{{x - 3.5, y}, {x, y - 3.5}, {x + 3.5, y}, {x, y + 3.5}});
  }
  g.setBrush(Qt::NoBrush);
}

// ---------------------------------------------------------------- hit testing
// Middle of a fade, on the curve; null when the fade is too short to grab.
QPointF Canvas::curveHandle(const json& k, const QRectF& r, bool out) const {
  const json& f = jx::at(k, out ? "fadeOut" : "fadeIn");
  const double len = ops::secLen(k, s->tm()), px = len > 0 ? std::min(r.width(), jx::d(f, "length") * r.width() / len) : 0;
  if (px < 24 || jx::b(f, "auto")) return {};
  const double v = std::pow(fadeGain(jx::s(f, "shape", "LINEAR"), .5), std::exp2(-2 * jx::d(f, "curve")));
  const double top = r.top() + kHead, bottom = r.bottom() - 1;
  return {out ? r.right() - px / 2 : r.left() + px / 2, bottom - v * (bottom - top)};
}
Canvas::Hit Canvas::hit(QPointF pt) const {
  Hit h;
  h.row = v->rowAt(int(pt.y()) + s->y0);
  if (h.row < 0) return h;
  const Row& r = v->rows[h.row];
  if (r.kind == Row::Auto) return h;
  const json* t = Doc::track(s->p(), r.track);
  const TimeMap& m = s->tm();
  const double q = s->qAt(pt.x());
  if (t && r.kind == Row::Track && jx::s(*t, "kind") == "FOLDER" && jx::s(*t, "folderCompact") == "COLLAPSED") {
    for (const ops::Passage& b : ops::passages(s->p(), r.track, m)) {
      if (q < b.a || q > b.b) continue;
      const double x0 = s->x(b.a), x1 = s->x(b.b), edge = std::min(6.0, (x1 - x0) / 4);
      h.zone = pt.x() - x0 < edge ? EdgeL : x1 - pt.x() < edge ? EdgeR : Body;
      h.all = b.clips;
      for (const QString& id : b.clips) if (const json* k = ops::findClip(s->p(), id.toStdString()); k && std::abs(h.zone == EdgeR ? ops::q1(*k, m) - b.b : ops::q0(*k, m) - b.a) < 1e-6) h.clip = id;  // the one at that edge
      return h;
    }
    return h;
  }
  if (!t || !plays(*t)) return h;
  const json* best = nullptr;
  for (const json& k : jx::arr(*t, "clips")) {
    if (jx::i(k, "lane", -1) != (r.kind == Row::Layer ? r.index : -1) || q < ops::q0(k, m) || q > ops::q1(k, m)) continue;
    if (!best || s->ctx->clips.contains(jx::q(k, "id")) || (!s->ctx->clips.contains(jx::q(*best, "id")))) best = &k;  // selected wins, else the last drawn
  }
  if (!best) return h;
  h.clip = jx::q(*best, "id");
  h.zone = Body;
  const double x0 = s->x(ops::q0(*best, m)), x1 = s->x(ops::q1(*best, m)), top = r.y - s->y0 + 1, w = x1 - x0, bot = top + r.h - 3;
  if (jx::b(*best, "locked")) return h;
  const double sec = ops::secLen(*best, m), px = sec > 0 ? w / sec : 0;
  if (s->ctx->clips.contains(h.clip) && w > 40 && r.h > 37) {
    const double fi = x0 + std::min(w, jx::d(jx::at(*best, "fadeIn"), "length") * px), fo = x1 - std::min(w, jx::d(jx::at(*best, "fadeOut"), "length") * px);
    if (pt.y() >= top + kHead - 1 && pt.y() <= top + kHead + 10) {
      if (pt.x() >= fi - 1 && pt.x() <= fi + 9) { h.zone = HandleIn; return h; }
      if (pt.x() >= fo - 9 && pt.x() <= fo + 1) { h.zone = HandleOut; return h; }
    }
    for (bool out : {false, true}) if (const QPointF c = curveHandle(*best, {x0, double(top), w, double(r.h - 3)}, out); !c.isNull() && std::abs(pt.x() - c.x()) < 6 && std::abs(pt.y() - c.y()) < 6) { h.zone = out ? CurveOut : CurveIn; return h; }
    if (w > 70 && pt.y() > bot - 8 && std::abs(pt.x() - (x0 + x1) / 2) < 8) { h.zone = HandleGain; return h; }
  }
  const double edge = std::min(6.0, w / 4);
  if (pt.y() > bot - std::max(8.0, r.h / 5.0))
    for (const bool left : {true, false}) {
      if (std::abs(pt.x() - (left ? x0 : x1)) >= edge) continue;
      for (const json& k : jx::arr(*t, "clips"))
        if (&k != best && jx::i(k, "lane", -1) == jx::i(*best, "lane", -1) && !jx::b(k, "locked") && std::abs(left ? ops::q1(k, m) - ops::q0(*best, m) : ops::q0(k, m) - ops::q1(*best, m)) < 1e-4) {
          h.other = jx::q(k, "id");
          if (left) std::swap(h.clip, h.other);  // clip ends here, other begins here
          h.zone = Junction;
          return h;
        }
    }
  if (pt.x() - x0 < edge) h.zone = EdgeL;
  else if (x1 - pt.x() < edge) h.zone = EdgeR;
  return h;
}
int Canvas::autoPointAt(const Row& r, QPointF pt) const {
  const json* t = Doc::track(s->p(), r.track);
  if (!t || r.index >= int(jx::arr(*t, "automation").size())) return -1;
  const json& l = jx::arr(*t, "automation")[r.index];
  const Scale sc(l);
  const json& pts = jx::arr(l, "points");
  for (size_t i = 0; i < pts.size(); ++i)
    if (std::abs(s->x(ops::laneQ(l, jx::d(pts[i], "time"), s->tm())) - pt.x()) < 7 && std::abs(yOf(r, s->y0, sc.norm(jx::d(pts[i], "value"))) - pt.y()) < 7) return int(i);
  return -1;
}

// Ctrl borrows the second tool from the arrow; Alt gives the arrow back to the tools that do not use Alt themselves.
AppContext::Tool Canvas::toolFor(const Hit& h, QPointF at, Qt::KeyboardModifiers mods) const {
  const AppContext::Tool t = s->ctx->tool;
  const bool ctrl = mods & Qt::ControlModifier, alt = mods & Qt::AltModifier, layer = h.row >= 0 && v->rows[h.row].kind != Row::Track;
  if (t == AppContext::Arrow && ctrl && !alt && !layer) return s->ctx->secondTool;
  const bool main = h.row >= 0 && !layer, inRange = main && s->range.valid() && s->range.tracks.contains(QString::fromStdString(v->rows[h.row].track)) && s->qAt(at.x()) > s->range.a && s->qAt(at.x()) < s->range.b;
  if (t == AppContext::Arrow && s->ctx->smartArrow && !ctrl && main && (h.zone == Body || h.zone == Nothing)) {
    const Row& r = v->rows[h.row];
    if (inRange || (!alt && r.h >= 50 && at.y() + s->y0 < r.y + r.h / 2)) return AppContext::Range;
  }
  if (alt && !ctrl && (t == AppContext::Split || t == AppContext::Erase || t == AppContext::Mute || (t == AppContext::Range && !inRange))) return AppContext::Arrow;
  return t;
}
void Canvas::hover(QPointF p, Qt::KeyboardModifiers mods) {
  splitX_ = -1;
  Qt::CursorShape c = Qt::ArrowCursor;
  const Hit h = hit(p);
  const AppContext::Tool tool = toolFor(h, p, mods);
  switch (tool) {
    case AppContext::Arrow:
      if (h.row >= 0 && v->rows[h.row].kind == Row::Auto) c = Qt::CrossCursor;
      else if (h.row >= 0 && v->rows[h.row].kind == Row::Layer) c = Qt::IBeamCursor;
      else c = h.zone == Junction ? Qt::SplitHCursor : h.zone == EdgeL || h.zone == EdgeR ? Qt::SizeHorCursor : h.zone == HandleGain || h.zone == CurveIn || h.zone == CurveOut ? Qt::SizeVerCursor : h.zone == HandleIn || h.zone == HandleOut ? Qt::PointingHandCursor
             : h.zone == Body && (mods & Qt::ControlModifier) && (mods & Qt::AltModifier) ? Qt::SplitHCursor : Qt::ArrowCursor;
      break;
    case AppContext::Range: c = h.row >= 0 && v->rows[h.row].kind == Row::Auto && s->range.valid() && s->range.tracks.contains(QString::fromStdString(v->rows[h.row].track)) && s->qAt(p.x()) > s->range.a && s->qAt(p.x()) < s->range.b && p.y() + s->y0 < v->rows[h.row].y + v->rows[h.row].h / 2. ? Qt::SizeVerCursor : Qt::IBeamCursor; break;
    case AppContext::Split: c = Qt::SplitHCursor; if (!h.clip.isEmpty()) splitX_ = s->x(s->snap(s->qAt(p.x()))); break;
    case AppContext::Erase: c = Qt::ForbiddenCursor; break;
    case AppContext::Paint: c = Qt::CrossCursor; break;
    case AppContext::Mute: c = Qt::PointingHandCursor; break;
    case AppContext::Bend: c = Qt::SizeHorCursor; break;
    case AppContext::Listen: c = Qt::WhatsThisCursor; break;
  }
  setCursor(c);
  if (tool == AppContext::Split || shownTool_ == AppContext::Split) update();
  shownTool_ = tool;
}
void Canvas::leaveEvent(QEvent*) { if (splitX_ >= 0) { splitX_ = -1; update(); } }

// ---------------------------------------------------------------- gestures
void Canvas::apply(const QString& name, const std::function<void(json&)>& fn) {
  applying_ = true;
  s->ctx->doc->edit(name, [&](json& p) { p = base_; fn(p); }, "gesture");
  applying_ = false;
  moved_ = true;
}
void Canvas::addPoint(const Row& r, bool free) {
  const double q = free ? pressQ_ : s->snap(pressQ_);
  double at = 0;
  apply(tr("Add automation point"), [&](json& p) {
    json& l = Doc::track(p, r.track)->at("automation")[size_t(r.index)];
    at = ops::laneT(l, q, s->tm());
    ops::addPoint(l, at, Scale(l).value(normAt(r, s->y0, press_.y())));
    for (size_t i = 0; i < l["points"].size(); ++i) if (std::abs(jx::d(l["points"][i], "time") - at) < 1e-9) point_ = int(i);
  });
  base_ = s->p();
  s->points = {r.track, r.index, {at}};
}
void Canvas::pickPoints(const Row& r, const std::function<bool(double, double)>& in) {
  s->points = {r.track, r.index, {}};
  const json& l = Doc::track(s->p(), r.track)->at("automation")[size_t(r.index)];
  const Scale sc(l);
  for (const json& k : jx::arr(l, "points")) if (in(s->x(ops::laneQ(l, jx::d(k, "time"), s->tm())), yOf(r, s->y0, sc.norm(jx::d(k, "value"))))) s->points.times.insert(jx::d(k, "time"));
  update();
}
void Canvas::pointValue(const QString& typed) {
  const json* t = Doc::track(s->p(), s->points.track);
  if (!t || s->points.lane < 0 || s->points.lane >= int(jx::arr(*t, "automation").size())) return;
  const json& l = (*t)["automation"][size_t(s->points.lane)];
  const Scale sc(l);
  const std::string target = jx::s(l, "target");
  QString x = typed.trimmed().toUpper().replace(',', '.').remove("DB").remove('%').trimmed();
  const bool pan = target == "pan" || target == "panR", gain = target == "volume" || target == "trim" || target.find(":level") != std::string::npos;
  double sign = 1;
  if (pan) { if (x == "C") x = "0"; if (x.contains('L')) sign = -1; x.remove('L').remove('R'); }
  bool ok = false;
  double val = x.trimmed().toDouble(&ok);
  if (gain && x.startsWith("-INF")) { val = 0; ok = true; } else if (gain) val = std::pow(10, val / 20); else if (pan) val = sign * val / 100;
  if (!ok || !std::isfinite(val)) { emit s->message(tr("That is not a value for this parameter")); return; }
  val = std::clamp(val, sc.lo, sc.hi);
  s->ctx->doc->edit(tr("Automation value"), [&](json& p) { for (json& k : Doc::track(p, s->points.track)->at("automation")[size_t(s->points.lane)]["points"]) if (s->points.has(s->points.track, s->points.lane, jx::d(k, "time"))) k["value"] = val; });
}
void Canvas::finish(bool cancel) {
  if (cancel && moved_ && s->p() != base_) s->ctx->doc->cancel();
  s->ctx->doc->endMerge();
  s->ctx->doc->hold(false);
  fresh_.clear();
  mode_ = None;
  base_ = nullptr;
  moved_ = false;
  tip_.clear();
  stroke_.clear();
  sweep_.clear();
  update();
}

void Canvas::mousePressEvent(QMouseEvent* e) {
  setFocus();
  AppContext* c = s->ctx;
  if (mode_ != None) { finish(true); return; }
  press_ = now_ = e->position();
  pressQ_ = std::max(0.0, s->qAt(press_.x()));
  moved_ = false;
  borrowed_ = Qt::NoModifier;
  c->doc->endMerge();
  struct Hold { Canvas* k; ~Hold() { k->s->ctx->doc->hold(k->mode_ != None); } } hold{this};
  if (e->button() == Qt::MiddleButton) { mode_ = Pan; x0_ = s->x0; y0_ = s->y0; setCursor(Qt::ClosedHandCursor); return; }
  if (e->button() != Qt::LeftButton) return;
  const Hit h = hit(press_);
  row_ = h.row;
  auto mods = e->modifiers();
  base_ = s->p();
  const TimeMap& m = s->tm();
  const Row* r = h.row >= 0 ? &v->rows[h.row] : nullptr;
  const QString track = r ? QString::fromStdString(r->track) : QString();
  grabbed_ = h.clip;

  if (h.clip.isEmpty() && h.all.isEmpty() && (mods & (Qt::AltModifier | Qt::ShiftModifier | Qt::ControlModifier)) == (Qt::AltModifier | Qt::ShiftModifier)) { mode_ = ZoomBox; return; }  // on an event the same keys drag a copy
  if (r && r->kind == Row::Auto && c->tool != AppContext::Range && c->tool != AppContext::Listen) {
    point_ = autoPointAt(*r, press_);
    if (c->tool == AppContext::Erase) { mode_ = AutoErase; stroke_ = {{pressQ_, 0}}; autoApply(press_, mods); return; }
    if (c->tool == AppContext::Paint) { mode_ = AutoDraw; stroke_.clear(); autoApply(press_, mods); return; }
    if (point_ < 0 && (mods & Qt::AltModifier)) { mode_ = AutoTension; return; }
    const Row row = *r;
    const json l = Doc::track(s->p(), row.track)->at("automation")[size_t(row.index)];
    const json& pts = jx::arr(l, "points");
    s->clearRange(); s->globalId.clear(); c->select(c->tracks, {});
    if (point_ >= 0 && (mods & Qt::AltModifier)) { const double from = s->x(ops::laneQ(l, jx::d(pts[size_t(point_)], "time"), m)); pickPoints(row, [&](double x, double) { return x >= from - .01; }); return; }  // all from here on
    if (point_ < 0 && !pts.empty() && std::abs(yOf(row, s->y0, Scale(l).norm(ops::autoValue(l, ops::laneT(l, pressQ_, m)))) - press_.y()) > 7) { mode_ = AutoBox; return; }  // off the line: a box, or a click that adds a point
    mode_ = AutoPoint;
    if (point_ < 0) addPoint(row, mods & Qt::ShiftModifier);  // a click on the line adds a point and keeps hold of it
    else if (!s->points.has(row.track, row.index, jx::d(pts[size_t(point_)], "time"))) s->points = {row.track, row.index, {jx::d(pts[size_t(point_)], "time")}};
    picked_.clear();
    const json& now = jx::arr(Doc::track(std::as_const(base_), row.track)->at("automation")[size_t(row.index)], "points");
    for (size_t i = 0; i < now.size(); ++i) if (s->points.has(row.track, row.index, jx::d(now[i], "time"))) picked_.insert(int(i));
    update();
    return;
  }
  if (!s->points.times.empty()) { s->points = {}; update(); }

  const AppContext::Tool tool = toolFor(h, press_, mods);
  if (!h.all.isEmpty() && (tool == AppContext::Bend || tool == AppContext::Paint)) return;  // needs one event
  whole_ = h.all;
  borrowed_ = tool == AppContext::Arrow && c->tool != tool ? Qt::AltModifier : tool != c->tool ? Qt::ControlModifier : Qt::NoModifier;
  mods &= ~borrowed_;  // the key chose the tool, it does not also change what the tool does
  switch (tool) {
    case AppContext::Arrow: {
      if (r && r->kind == Row::Layer && mods & Qt::ShiftModifier) {  // listen to it: alone, and round the range or the layer
        const std::string on = r->track;
        const int lane = r->index;
        if (!jx::b(jx::arr(*Doc::track(s->p(), on), "lanes")[size_t(lane)], "solo")) c->doc->edit(tr("Solo layer"), [&](json& p) { ops::soloLayer(*Doc::track(p, on), lane); });
        double a = 1e18, b = 0;
        if (s->range.valid() && s->range.tracks.contains(track)) { a = s->range.a; b = s->range.b; }
        else for (const json& k : jx::arr(*Doc::track(s->p(), on), "clips")) if (jx::i(k, "lane", -1) == lane) { a = std::min(a, ops::q0(k, m)); b = std::max(b, ops::q1(k, m)); }
        if (b > a) c->doc->quiet([&](json& p) { p["loop"] = {{"start", a}, {"end", b}, {"enabled", true}, {"timeBase", "BEATS"}}; });
        return;
      }
      if (h.clip.isEmpty()) {
        if (r && r->kind == Row::Track) c->tracks = {track};
        s->clearRange();
        ids_ = mods & Qt::ShiftModifier ? c->clips : ops::Ids{};
        c->select(c->tracks, ids_);
        mode_ = Rubber;
        break;
      }
      if (r->kind == Row::Layer && !(mods & Qt::ControlModifier)) { mode_ = Comp; pressQ_ = value_ = s->snap(pressQ_); break; }  // sweep a layer to use it; Ctrl edits it
      s->clearRange();
      if (mods & Qt::ShiftModifier) {
        QSet<QString> k = c->clips;
        if (k.contains(h.clip)) k -= h.ids(); else k += h.ids();
        c->select({track}, k);
        if (!k.contains(h.clip)) return;
      } else if (!c->clips.contains(h.ids())) c->select({track}, h.ids());
      if (h.zone == Junction && !(mods & Qt::AltModifier)) { ids_ = {h.clip, h.other}; mode_ = Both; break; }
      ids_ = ops::expandGroups(s->p(), c->clips, m);
      if (!whole_.isEmpty() && h.zone != Body) {  // the edge of a block is that of the events that reach it
        const json* k = ops::findClip(s->p(), h.clip.toStdString());
        auto edge = [&](const json& e2) { return h.zone == EdgeL ? ops::q0(e2, m) : ops::q1(e2, m); };
        ids_.clear();
        for (const QString& id : whole_) if (const json* e2 = ops::findClip(s->p(), id.toStdString()); k && e2 && std::abs(edge(*e2) - edge(*k)) < 1e-6) ids_.insert(id);
      }
      const bool slip = (mods & Qt::ControlModifier) && (mods & Qt::AltModifier);
      mode_ = h.zone == EdgeL ? ResizeL : h.zone == EdgeR || h.zone == Junction ? (mods & Qt::AltModifier ? Stretch : ResizeR) : h.zone == HandleIn ? FadeIn : h.zone == HandleOut ? FadeOut
            : h.zone == CurveIn ? BendIn : h.zone == CurveOut ? BendOut : h.zone == HandleGain ? Gain : slip ? Slip : Move;
      break;
    }
    case AppContext::Range:
      if (s->range.valid() && r && s->range.tracks.contains(track) && pressQ_ > s->range.a && pressQ_ < s->range.b) { mode_ = r->kind == Row::Auto && press_.y() + s->y0 < r->y + r->h / 2. ? AutoTrim : RangeMove; rangeBase_ = s->range; break; }
      mode_ = RangeSel;
      pressQ_ = s->snap(pressQ_);
      c->select(c->tracks, {});
      s->clearRange();
      break;
    case AppContext::Split: {
      if (h.clip.isEmpty()) break;
      const ops::Ids ids = ops::expandGroups(s->p(), c->clips.contains(h.ids()) ? c->clips : h.ids(), m);
      const double q = mods & Qt::ShiftModifier ? pressQ_ : s->snap(pressQ_);
      ops::Ids right;
      c->doc->edit(tr("Split"), [&](json& p) { right = ops::splitAt(p, ids, q, TimeMap(p)); });
      if (!right.isEmpty()) c->select(c->tracks, right);
      break;
    }
    case AppContext::Erase: mode_ = EraseDrag; mouseMoveEvent(e); break;
    case AppContext::Mute: {
      mode_ = MuteDrag;
      const json* k = h.clip.isEmpty() ? nullptr : ops::findClip(s->p(), h.clip.toStdString());
      muteTo_ = !(k && jx::b(*k, "mute"));
      mouseMoveEvent(e);
      break;
    }
    case AppContext::Paint: {
      const json* t = r && r->kind == Row::Track ? Doc::track(s->p(), r->track) : nullptr;
      if (!t || !h.clip.isEmpty()) break;
      if (const std::string k = jx::s(*t, "kind"); k != "INSTRUMENT" && k != "MIDI") { emit s->message(tr("Paint parts on instrument tracks, or curves on automation lanes")); break; }
      mode_ = PaintClip;
      const double g = c->snap && c->gridQn > 0 ? c->gridQn : m.sig(pressQ_).beatLen();
      pressQ_ = std::floor(pressQ_ / g + 1e-6) * g;
      value_ = pressQ_ + g;
      break;
    }
    case AppContext::Bend: {
      const json* k = h.clip.isEmpty() ? nullptr : ops::findClip(s->p(), h.clip.toStdString());
      if (!k || ops::isMidi(*k)) break;
      if (ops::isPart(*k)) { emit s->message(tr("Dissolve the audio part to bend its events")); break; }
      const json& t = *ops::activeTake(*k);
      const double u = m.sec(pressQ_) - ops::secStart(*k, m), tol = 6 / s->pxQn * 60 / m.bpm(pressQ_);
      point_ = -1;
      const json& marks = jx::arr(t, "stretchMarkers");
      for (size_t i = 0; i < marks.size(); ++i) if (std::abs(jx::d(marks[i], "dstPos") - u) < tol) point_ = int(i);
      if (point_ >= 0 && (mods & Qt::AltModifier)) { c->doc->edit(tr("Remove bend marker"), [&](json& p) { json& a = jx::arr(*ops::activeTake(*Doc::clip(p, h.clip.toStdString())), "stretchMarkers"); a.erase(a.begin() + point_); }); break; }
      mode_ = Bend;
      if (point_ < 0) {
        const double src = ops::srcAt(t, u, ops::secLen(*k, m));
        apply(tr("Add bend marker"), [&](json& p) {
          json& a = jx::arr(*ops::activeTake(*Doc::clip(p, h.clip.toStdString())), "stretchMarkers");
          auto it = std::find_if(a.begin(), a.end(), [&](const json& x) { return jx::d(x, "dstPos") > u; });
          point_ = int(it - a.begin());
          a.insert(it, json{{"srcPos", src}, {"dstPos", u}});
        });
        base_ = s->p();
      }
      break;
    }
    case AppContext::Listen:
      if (!r) break;
      mode_ = Listen;
      c->engine->engine().setParam(r->track + "/solo", 1);
      c->engine->engine().seekSeconds(m.sec(pressQ_));
      c->engine->engine().play();
      break;
  }
}

void Canvas::mouseMoveEvent(QMouseEvent* e) {
  now_ = e->position();
  if (mode_ == None) { hover(now_, e->modifiers()); return; }
  const auto mods = e->modifiers() & ~borrowed_;
  AppContext* c = s->ctx;
  const TimeMap& m = s->tm();
  const double q = std::max(0.0, s->qAt(now_.x())), dq = (now_.x() - press_.x()) / s->pxQn;
  const bool far = (now_ - press_).manhattanLength() > 3;
  const bool free = mods & Qt::ShiftModifier;  // Shift suspends the snap
  auto snap = [&](double x) { return free ? std::max(0.0, x) : s->snap(x, ids_); };
  if ((mode_ == Move || mode_ == Slip || mode_ == Gain || mode_ == ResizeL || mode_ == ResizeR || mode_ == Stretch || mode_ == Both) && !far && !moved_) return;
  const json* grab = grabbed_.isEmpty() || !base_.is_object() ? nullptr : ops::findClip(base_, grabbed_.toStdString());

  if (mode_ == Move && c->folderAt) { const bool out = !rect().contains(now_.toPoint()) && !c->folderAt(e->globalPosition().toPoint()).isEmpty(); if (out) setCursor(Qt::DragCopyCursor); else if (cursor().shape() == Qt::DragCopyCursor) unsetCursor(); }
  switch (mode_) {
    case Pan: s->x0 = std::max(0.0, x0_ - (now_.x() - press_.x()) / s->pxQn); s->scrollTo(s->x0, y0_ - int(now_.y() - press_.y())); break;
    case Move: {
      if (!grab) break;
      const double o = ops::q0(*grab, m);
      double d = free ? dq : s->snapDelta(o, dq, ids_);
      if (!free && s->snapEnds && !s->relativeSnap) {  // the end that something catches, else the one nearer to a line of the grid
        bool front = false, back = false;
        s->snap(o + dq, ids_, &front);
        const double e = ops::q1(*grab, m), de = s->snap(e + dq, ids_, &back) - e;
        if (back != front ? back : std::abs(de - dq) < std::abs(d - dq)) d = de;
      }
      for (const QString& id : ids_) if (const json* k = ops::findClip(base_, id.toStdString())) d = std::max(d, -ops::q0(*k, m));
      if (!free && row_ >= 0 && v->rowAt(int(now_.y()) + s->y0) != row_ && std::abs(dq) * s->pxQn < 10) d = 0;  // straight to another track: at the same time
      // vertical: whole selection moves by the same number of playable tracks
      std::vector<std::string> order;
      for (const Row& r : v->rows) if (r.kind == Row::Track) if (const json* t = Doc::track(base_, r.track); t && plays(*t)) order.push_back(r.track);
      auto pos = [&](const std::string& id) { return int(std::find(order.begin(), order.end(), id) - order.begin()); };
      const int hr = v->rowAt(int(now_.y()) + s->y0);
      int dt = 0, lane = -2;
      // below the last track, or on the track this drag has just made there
      const bool below = whole_.isEmpty() && row_ >= 0 && (hr < 0 ? now_.y() + s->y0 >= v->totalH : !Doc::track(std::as_const(base_), v->rows[hr].track));
      if (whole_.isEmpty() && hr >= 0 && row_ >= 0 && !below) {  // the events of a folder keep their tracks
        const Row &to = v->rows[hr], &from = v->rows[row_];
        if (pos(to.track) < int(order.size()) && pos(from.track) < int(order.size())) dt = pos(to.track) - pos(from.track);
        if (to.kind != Row::Auto) { const int l = to.kind == Row::Layer ? to.index : -1; const int was = from.kind == Row::Layer ? from.index : -1; if (l != was || dt) lane = l; }
      }
      if (dt || lane != -2)
        for (const json& t : jx::arr(std::as_const(base_), "tracks")) for (const json& k : jx::arr(t, "clips")) {
          if (!ids_.contains(jx::q(k, "id"))) continue;
          const int i = pos(jx::s(t, "id")) + dt;
          const json* to = i >= 0 && i < int(order.size()) ? Doc::track(std::as_const(base_), order[i]) : nullptr;
          if (!to || !fits(*to, k) || (lane >= 0 && lane >= int(jx::arr(*to, "lanes").size()))) { dt = 0; lane = -2; }
        }
      const bool copy = mods & Qt::AltModifier;
      sweep_.clear();
      apply(copy ? tr("Copy events") : tr("Move events"), [&](json& p) {
        struct Item { std::string to; json clip; };
        ops::Copies from_;
        std::vector<Item> items;
        for (json& t : p["tracks"]) {
          if (!t.contains("clips")) continue;
          json keep = json::array();
          for (json& k : t["clips"]) {
            if (!ids_.contains(jx::q(k, "id")) || jx::b(k, "locked")) { keep.push_back(std::move(k)); continue; }
            json n = k;
            if (copy) { ops::separate(base_, n); n["id"] = newId("clp"); from_[jx::q(n, "id")] = jx::q(k, "id"); keep.push_back(std::move(k)); }
            ops::setStart(n, ops::q0(n, m) + d, m);
            if (lane != -2 || below) n["lane"] = below ? -1 : lane;
            sweep_.insert(jx::q(n, "id"));
            const std::string from = jx::s(t, "id");
            if (below) {
              json& f = fresh_[from];
              if (f.is_null()) {
                f = ops::newTrack(jx::s(t, "kind", "AUDIO").c_str(), jx::q(t, "name"), int(p["tracks"].size() + fresh_.size()) - 1);
                for (const char* key : {"input", "channels"}) if (t.contains(key)) f[key] = t[key];
                if (jx::at(t, "extra").contains("tempoMode")) f["extra"]["tempoMode"] = t["extra"]["tempoMode"];
                for (const json& x : jx::arr(jx::at(std::as_const(t), "fx"), "slots")) if (jx::s(x, "position") == "INPUT") { json own = x; own["id"] = newId("fx"); f["fx"]["slots"].push_back(std::move(own)); }  // the instrument comes along
              }
              items.push_back({jx::s(f, "id"), std::move(n)});
              continue;
            }
            items.push_back({dt ? order[pos(from) + dt] : from, std::move(n)});
          }
          t["clips"] = std::move(keep);
        }
        if (below) for (const auto& [from, f] : fresh_) p["tracks"].push_back(f);
        for (Item& i : items) jx::arr(*Doc::track(p, i.to), "clips").push_back(std::move(i.clip));
        ops::follow(base_, p, s->autoFollow, from_);
      });
      if (sweep_ != c->clips) c->select(c->tracks, sweep_);
      tip_ = m.bars(o + d);
      break;
    }
    case Both: {  // the end of one event and the start of the next, as one edge
      const json* next = nullptr;
      for (const QString& id : ids_) if (id != grabbed_) next = ops::findClip(base_, id.toStdString());
      if (!grab || !next) break;
      const double min = 1 / 64., lo = std::max(ops::q0(*grab, m) + min, ops::room(base_, *next, m).first), hi = std::min(ops::q1(*next, m) - min, ops::room(base_, *grab, m).second);
      if (hi < lo) break;
      const double x = std::clamp(snap(ops::q1(*grab, m) + dq), lo, hi);
      apply(tr("Resize events"), [&](json& p) {
        ops::forClips(p, ids_, [&](json&, json& k) { if (jx::q(k, "id") == grabbed_) ops::setBounds(k, ops::q0(k, m), x, m); else ops::setBounds(k, x, ops::q1(k, m), m); });
      });
      tip_ = m.bars(x);
      break;
    }
    case ResizeL: case ResizeR: case Stretch: {
      if (!grab) break;
      const double edge = mode_ == ResizeL ? ops::q0(*grab, m) : ops::q1(*grab, m), d = snap(edge + dq) - edge;
      apply(mode_ == Stretch ? tr("Stretch events") : tr("Resize events"), [&](json& p) {
        ops::Ids shifted;
        ops::forClips(p, ids_, [&](json& t, json& k) {
          if (jx::b(k, "locked")) return;
          const double a = ops::q0(k, m), b = ops::q1(k, m), min = 1 / 64.;
          if (mode_ == Stretch) { ops::separate(p, k); ops::stretch(k, std::max(a + min, b + d), m); return; }
          double na = a, nb = b;
          if (mode_ == ResizeL) na = std::clamp(a + d, 0.0, b - min); else nb = std::max(a + min, b + d);
          const auto [first, last] = ops::room(p, k, m);  // stay inside the recording
          na = std::max(na, first);
          nb = std::min(nb, last);
          ops::setBounds(k, na, nb, m);
          if (s->ripple && mode_ == ResizeR) ops::rippleShift(t, jx::i(k, "lane", -1), b, nb - b, m, ids_);
        });
        if (s->ripple && mode_ == ResizeR) ops::follow(base_, p, s->autoFollow);
      });
      const json* k = ops::findClip(s->p(), grabbed_.toStdString());
      if (k) tip_ = m.bars(mode_ == ResizeL ? ops::q0(*k, m) : ops::q1(*k, m)) + "   " + QString::number(ops::secLen(*k, m), 'f', 3) + " s";
      break;
    }
    case FadeIn: case FadeOut: {
      if (!grab) break;
      const double at = m.sec(q), a = ops::secStart(*grab, m), l = ops::secLen(*grab, m), len = std::clamp(mode_ == FadeIn ? at - a : a + l - at, 0.0, l);
      apply(mode_ == FadeIn ? tr("Fade in") : tr("Fade out"), [&](json& p) {
        ops::forClips(p, aimed(mods), [&](json&, json& k) {
          if (jx::b(k, "locked")) return;
          json& f = jx::obj(k, mode_ == FadeIn ? "fadeIn" : "fadeOut");
          f["length"] = std::min(len, ops::secLen(k, m)); f["auto"] = false;
        });
      });
      tip_ = QString::number(len * 1000, 'f', 0) + " ms";
      break;
    }
    case BendIn: case BendOut: {
      if (!grab || row_ < 0 || row_ >= int(v->rows.size())) break;
      const char* key = mode_ == BendIn ? "fadeIn" : "fadeOut";
      const Row& r = v->rows[row_];
      const double top = r.y - s->y0 + 1 + kHead, bottom = r.y - s->y0 + r.h - 3;
      const double half = std::log(fadeGain(jx::s(jx::at(*grab, key), "shape", "LINEAR"), .5));  // gain halfway without bending
      const double want = std::log(std::clamp((bottom - now_.y()) / (bottom - top), .001, .999));
      const double curve = std::clamp(-std::log2(want / half) / 2, -1.0, 1.0);
      apply(tr("Fade curve"), [&](json& p) { ops::forClips(p, aimed(mods), [&](json&, json& k) { if (!jx::b(k, "locked") && jx::d(jx::at(k, key), "length") > 0) jx::obj(k, key)["curve"] = curve; }); });
      tip_ = tr("curve %1 %").arg(curve * 100, 0, 'f', 0);
      break;
    }
    case Gain: {
      if (!grab) break;
      const double ddb = (press_.y() - now_.y()) * (free ? .02 : .15), f = std::pow(10, ddb / 20);
      apply(tr("Event gain"), [&](json& p) { ops::forClips(p, aimed(mods), [&](json&, json& k) { if (!jx::b(k, "locked")) k["gain"] = std::clamp(jx::d(k, "gain", 1) * f, 0.0, 16.0); }); });
      tip_ = db(std::clamp(jx::d(*grab, "gain", 1) * f, 0.0, 16.0));
      break;
    }
    case Slip:
      apply(tr("Slip content"), [&](json& p) { ops::forClips(p, ids_, [&](json&, json& k) { if (!jx::b(k, "locked")) ops::slip(k, free ? dq : s->snapDelta(ops::q0(k, m), dq), m); }); });
      tip_ = tr("slip %1 qn").arg(dq, 0, 'f', 2);
      break;
    case ZoomBox: update(); break;
    case Rubber: {
      if (!far) break;
      const QRectF box = QRectF(press_, now_).normalized();
      ops::Ids k = ids_;
      for (const Row& r : v->rows) {
        if (r.kind == Row::Auto || r.y - s->y0 > box.bottom() || r.y + r.h - s->y0 < box.top()) continue;
        const json* t = Doc::track(s->p(), r.track);
        if (t && jx::s(*t, "kind") == "FOLDER" && jx::s(*t, "folderCompact") == "COLLAPSED") for (const ops::Passage& b : ops::passages(s->p(), r.track, m)) if (s->x(b.b) > box.left() && s->x(b.a) < box.right()) k += b.clips;
        if (t) for (const json& cl : jx::arr(*t, "clips"))
          if (jx::i(cl, "lane", -1) == (r.kind == Row::Layer ? r.index : -1) && s->x(ops::q1(cl, m)) > box.left() && s->x(ops::q0(cl, m)) < box.right()) k.insert(jx::q(cl, "id"));
      }
      if (k != c->clips) c->select(c->tracks, k);
      update();
      break;
    }
    case RangeSel: {
      const int hr = std::clamp(v->rowAt(int(std::max(0.0, now_.y())) + s->y0) < 0 ? int(v->rows.size()) - 1 : v->rowAt(int(std::max(0.0, now_.y())) + s->y0), 0, std::max(0, int(v->rows.size()) - 1));
      if (row_ < 0 || v->rows.empty()) break;
      QSet<QString> t;
      for (int i = std::min(row_, hr); i <= std::max(row_, hr); ++i) {
        const QString id = QString::fromStdString(v->rows[i].track);
        t.insert(id);
        if (const json* k = Doc::track(s->p(), v->rows[i].track); k && jx::s(*k, "folderCompact") == "COLLAPSED") for (const QString& in : ops::sources(s->p(), id)) t.insert(in);
      }
      s->setRange(pressQ_, snap(q), t);
      tip_ = m.bars(s->range.a) + " - " + m.bars(s->range.b);
      break;
    }
    case RangeMove: {
      if (!far && !moved_) break;
      const auto g = rangeBase_;
      const double d = std::max(-g.a, free ? dq : s->snapDelta(g.a, dq));
      const bool copy = mods & Qt::AltModifier;
      apply(copy ? tr("Copy range") : tr("Move range"), [&](json& p) {
        ops::moveRange(p, g.tracks, g.a, g.b, d, copy, s->autoFollow, m);
      });
      s->setRange(g.a + d, g.b + d, g.tracks);
      tip_ = m.bars(g.a + d);
      break;
    }
    case EraseDrag: case MuteDrag: {
      const Hit h = hit(now_);
      if (h.clip.isEmpty() || sweep_.contains(h.clip)) break;
      sweep_ += ops::expandGroups(base_, h.ids(), m);
      if (mode_ == EraseDrag) apply(tr("Erase events"), [&](json& p) { ops::removeClips(p, sweep_, s->ripple, m); if (s->ripple) ops::follow(base_, p, s->autoFollow); });
      else apply(tr("Mute events"), [&](json& p) { ops::forClips(p, sweep_, [&](json&, json& k) { k["mute"] = muteTo_; }); });
      break;
    }
    case PaintClip: {
      const double g = c->snap && c->gridQn > 0 ? c->gridQn : 1 / 16.;
      value_ = std::max(pressQ_ + g, std::ceil(q / g - 1e-6) * g);
      update();
      break;
    }
    case Comp: value_ = snap(q); tip_ = m.bars(std::min(pressQ_, value_)) + " - " + m.bars(std::max(pressQ_, value_)); update(); break;
    case Bend: {
      if (!grab) break;
      apply(tr("Bend audio"), [&](json& p) {
        json& k = *Doc::clip(p, grabbed_.toStdString());
        json& t = *ops::activeTake(k);
        json& a = jx::arr(t, "stretchMarkers");
        if (point_ < 0 || point_ >= int(a.size())) return;
        const double lo = point_ ? jx::d(a[point_ - 1], "dstPos") + .01 : .01, hi = point_ + 1 < int(a.size()) ? jx::d(a[point_ + 1], "dstPos") - .01 : ops::secLen(k, m);
        a[point_]["dstPos"] = std::clamp(m.sec(snap(q)) - ops::secStart(k, m), lo, std::max(lo, hi));
      });
      break;
    }
    case AutoTrim: {
      if (!far && !moved_) break;
      const Row on = v->rows[size_t(row_)];
      const double up = (press_.y() - now_.y()) / (on.h - 9) * (free ? .1 : 1);
      apply(tr("Raise or lower automation"), [&](json& p) {
        json& l = Doc::track(p, on.track)->at("automation")[size_t(on.index)];
        const Scale sc(l);
        ops::shiftAuto(l, ops::laneT(l, s->range.a, m), ops::laneT(l, s->range.b, m), [&](double x) { return sc.value(std::clamp(sc.norm(x) + up, 0.0, 1.0)); });
      });
      if (const json& l = Doc::track(s->p(), on.track)->at("automation")[size_t(on.index)]; true) tip_ = valueText(jx::s(l, "target"), ops::autoValue(l, ops::laneT(l, pressQ_, m)));
      break;
    }
    case AutoPoint: case AutoTension: case AutoDraw: case AutoErase: autoApply(now_, mods); break;
    default: break;
  }
}

void Canvas::autoApply(QPointF at, Qt::KeyboardModifiers mods) {
  if (row_ < 0 || row_ >= int(v->rows.size())) return;
  const Row r = v->rows[row_];
  const TimeMap& m = s->tm();
  const bool free = mods & Qt::ShiftModifier;
  const double q = std::max(0.0, s->qAt(at.x())), n = normAt(r, s->y0, at.y());
  auto lane = [&](json& p) -> json& { return Doc::track(p, r.track)->at("automation")[r.index]; };
  const json& bl = Doc::track(std::as_const(base_), r.track)->at("automation")[r.index];
  const Scale sc(bl);
  const double val = sc.value(n);
  tip_ = valueText(jx::s(bl, "target"), val);
  if (mode_ == AutoPoint) {
    if (at == press_ && !moved_) return;
    if (point_ < 0 || point_ >= int(jx::arr(bl, "points").size())) return;
    apply(tr("Move automation point"), [&](json& p) {
      json& pts = lane(p)["points"];
      double dt = std::abs(at.x() - press_.x()) > 2 || moved_ ? ops::laneT(bl, free ? q : s->snap(q), m) - jx::d(pts[size_t(point_)], "time") : 0, dn = n - sc.norm(jx::d(pts[size_t(point_)], "value"));
      if (free) {  // finely: a tenth of the way of the mouse, from where the point is
        dt = ops::laneT(bl, std::max(0.0, ops::laneQ(bl, jx::d(pts[size_t(point_)], "time"), m) + (q - pressQ_) * .1), m) - jx::d(pts[size_t(point_)], "time");
        dn = (press_.y() - at.y()) / (r.h - 9) * .1;
      }
      if (mods & Qt::ControlModifier) (std::abs(at.x() - press_.x()) > std::abs(at.y() - press_.y()) ? dn : dt) = 0;  // along one axis
      double least = -1e18, most = 1e18, up = 1, down = 1;  // they keep their shape, and stay between their neighbours
      for (const int i : picked_) {
        if (i >= int(pts.size())) return;
        const double t = jx::d(pts[size_t(i)], "time"), h = sc.norm(jx::d(pts[size_t(i)], "value"));
        if (!picked_.count(i - 1)) least = std::max(least, (i > 0 ? jx::d(pts[size_t(i - 1)], "time") + 1e-4 : 0) - t);
        if (!picked_.count(i + 1) && i + 1 < int(pts.size())) most = std::min(most, jx::d(pts[size_t(i + 1)], "time") - 1e-4 - t);
        up = std::min(up, 1 - h); down = std::min(down, h);
      }
      dt = std::max(least, std::min(dt, most)); dn = std::clamp(dn, -down, up);
      s->points.times.clear();
      for (const int i : picked_) {
        json& k = pts[size_t(i)];
        k["time"] = jx::d(k, "time") + dt;
        if (std::abs(dn) > 1e-9) k["value"] = sc.value(sc.norm(jx::d(k, "value")) + dn);
        s->points.times.insert(jx::d(k, "time"));
      }
      tip_ = valueText(jx::s(bl, "target"), jx::d(pts[size_t(point_)], "value"));
    });
  } else if (mode_ == AutoTension) {
    const json& pts = jx::arr(bl, "points");
    int seg = -1;
    for (size_t i = 0; i + 1 < pts.size(); ++i) if (ops::laneQ(bl, jx::d(pts[i], "time"), m) <= pressQ_ && ops::laneQ(bl, jx::d(pts[i + 1], "time"), m) > pressQ_) seg = int(i);
    if (seg < 0) return;
    const double dir = jx::d(pts[seg + 1], "value") >= jx::d(pts[seg], "value") ? 1 : -1;
    const double ten = std::clamp(jx::d(pts[seg], "tension") + dir * (press_.y() - at.y()) / 40, -1.0, 1.0);
    apply(tr("Curve segment"), [&](json& p) { json& k = lane(p)["points"][seg]; k["shape"] = "BEZIER"; k["tension"] = ten; });
    tip_ = tr("curve %1").arg(ten, 0, 'f', 2);
  } else if (mode_ == AutoErase) {
    stroke_.push_back({q, 0});
    double a = 1e18, b = 0;
    for (auto& k : stroke_) { a = std::min(a, k.first); b = std::max(b, k.first); }
    const double pad = 5 / s->pxQn;
    apply(tr("Erase automation"), [&](json& p) { json& l = lane(p); ops::eraseAuto(l, ops::laneT(l, std::max(0.0, a - pad), m), ops::laneT(l, b + pad, m)); });
  } else if (mode_ == AutoDraw) {
    if (stroke_.empty()) stroke_.push_back({free || s->shape == ArrangeState::Free ? q : s->snap(q), val});
    if (s->shape == ArrangeState::Free) {
      if (std::abs(stroke_.back().first - q) * s->pxQn >= 3 || stroke_.size() == 1) stroke_.push_back({q, val}); else stroke_.back() = {q, val};
      apply(tr("Draw automation"), [&](json& p) {
        json& l = lane(p);
        double a = 1e18, b = 0;
        for (auto& k : stroke_) { a = std::min(a, k.first); b = std::max(b, k.first); }
        ops::eraseAuto(l, ops::laneT(l, a, m), ops::laneT(l, b, m) + 1e-6);
        for (auto& k : stroke_) ops::addPoint(l, ops::laneT(l, k.first, m), k.second);
      });
      return;
    }
    double a = stroke_[0].first, b = free ? q : s->snap(q), va = stroke_[0].second, vb = val;
    if (b < a) { std::swap(a, b); std::swap(va, vb); }
    if (b - a < 1e-6) return;
    const double per = s->ctx->gridQn > 0 ? std::max(s->ctx->gridQn, 1 / 32.) : 1;
    apply(tr("Draw automation"), [&](json& p) {
      json& l = lane(p);
      ops::eraseAuto(l, ops::laneT(l, a, m), ops::laneT(l, b, m) + 1e-6);
      auto put = [&](double x, double y, const char* sh = "LINEAR") { ops::addPoint(l, ops::laneT(l, std::min(x, b), m), sc.value(y), sh); };
      const double na = sc.norm(va), nb = sc.norm(vb);
      switch (s->shape) {
        case ArrangeState::Line: put(a, na); put(b, nb); break;
        case ArrangeState::Curve: put(a, na, "SLOW"); put(b, nb); break;
        case ArrangeState::Sine: for (double x = a; x <= b + 1e-9; x += per / 12) put(x, (na + nb) / 2 + (na - nb) / 2 * std::cos((x - a) / per * 2 * M_PI)); break;
        case ArrangeState::Triangle: for (double x = a; x <= b + 1e-9; x += per / 2) put(x, int(std::lround((x - a) / (per / 2))) % 2 ? nb : na); break;
        case ArrangeState::Saw: for (double x = a; x < b - 1e-9; x += per) { put(x, na); put(std::min(b, x + per) - per * .002, nb); } break;
        case ArrangeState::Square: for (double x = a; x < b - 1e-9; x += per / 2) put(x, int(std::lround((x - a) / (per / 2))) % 2 ? nb : na, "SQUARE"); break;
        default: break;
      }
    });
  }
}

void Canvas::mouseReleaseEvent(QMouseEvent* e) {
  now_ = e->position();
  AppContext* c = s->ctx;
  const TimeMap& m = s->tm();
  if (mode_ == Move && c->folderAt && !rect().contains(now_.toPoint())) if (const QString dir = c->folderAt(e->globalPosition().toPoint()); !dir.isEmpty()) {  // dropped on a folder of the browser: files, and the events stay where they were
    const ops::Ids what = whole_.isEmpty() ? c->clips : whole_;
    finish(true);
    hover(now_, e->modifiers());
    s->exportEvents(what, dir);
    return;
  }
  switch (mode_) {
    case None: return;
    case Move: case ResizeL: case ResizeR: case Stretch: case Both:
      if (moved_) {
        const ops::Ids k = mode_ == Move ? sweep_ : ids_;
        applying_ = true;
        c->doc->edit(mode_ == Move ? tr("Move events") : tr("Resize events"), [&](json& p) { ops::resolveOverlaps(p, k, s->autoCrossfade, m); }, "gesture");
        applying_ = false;
      } else if (mode_ == Move && !(e->modifiers() & Qt::ShiftModifier) && c->clips.size() > 1) c->select(c->tracks, !whole_.isEmpty() ? whole_ : ops::Ids{grabbed_});  // plain click narrows the selection
      break;
    case ZoomBox: {
      const QRectF box = QRectF(press_, now_).normalized();
      if (box.width() < 6) break;
      const double a = s->qAt(box.left()), b = s->qAt(box.right());
      const int last = int(v->rows.size()) - 1, i = v->rowAt(int(std::max(0.0, box.top())) + s->y0), j = v->rowAt(int(box.bottom()) + s->y0) < 0 ? last : v->rowAt(int(box.bottom()) + s->y0);
      if (i >= 0 && i <= j) {  // the tracks it covers fill the height
        const Row top = v->rows[size_t(i)];
        s->zoomTracks(double(height()) / std::max(1, v->rows[size_t(j)].y + v->rows[size_t(j)].h - top.y), 0);
        c->doc->endMerge("height");
        for (const Row& r : v->rows) if (r.kind == top.kind && r.track == top.track && r.index == top.index) { s->scrollTo(s->x0, r.y); break; }
      }
      v->zoomTo(a, b);
      break;
    }
    case Rubber:
      if (moved_ || (now_ - press_).manhattanLength() > 3) break;
      if (const Row* r = row_ >= 0 && row_ < int(v->rows.size()) ? &v->rows[row_] : nullptr; r && r->kind == Row::Layer && !(e->modifiers() & Qt::ShiftModifier) && jx::b(jx::arr(*Doc::track(s->p(), r->track), "lanes")[size_t(r->index)], "solo")) {  // heard alone: a click plays from there
        s->setCursor(pressQ_);
        if (!s->playing) c->run("transport.play");
      } else s->setCursor(s->snap(pressQ_));
      break;
    case AutoBox: {
      const Row r = v->rows[row_];
      if ((now_ - press_).manhattanLength() <= 3) { addPoint(r, e->modifiers() & Qt::ShiftModifier); break; }
      const QRectF box = QRectF(press_, now_).normalized();
      pickPoints(r, [&](double x, double y) { return box.contains(x, y); });
      break;
    }
    case RangeSel: if (!s->range.valid()) s->setCursor(pressQ_); break;
    case PaintClip: {
      const std::string t = v->rows[row_].track;
      json k = ops::newMidiClip(pressQ_, value_ - pressQ_, jx::s(*Doc::track(s->p(), t), "name"));
      const QString id = jx::q(k, "id");
      mode_ = None;
      c->doc->edit(tr("Paint part"), [&](json& p) { jx::arr(*Doc::track(p, t), "clips").push_back(k); });
      c->select({QString::fromStdString(t)}, {id});
      break;
    }
    case Comp: {
      const Row r = v->rows[row_];
      mode_ = None;
      double a = std::min(pressQ_, value_), b = std::max(pressQ_, value_);
      if (b - a < 1e-6) {  // a click takes the whole event
        const json* k = ops::findClip(s->p(), grabbed_.toStdString());
        if (!k) break;
        if (jx::b(jx::arr(*Doc::track(s->p(), r.track), "lanes")[size_t(r.index)], "solo")) { s->setCursor(s->qAt(press_.x())); if (!s->playing) c->run("transport.play"); break; }  // heard alone: a click plays from there
        a = ops::q0(*k, m); b = ops::q1(*k, m);
      }
      c->doc->edit(tr("Comp"), [&](json& p) { ops::compFromLayer(*Doc::track(p, r.track), r.index, a, b, m); });
      break;
    }
    case Listen: {
      const std::string t = v->rows[row_].track;
      const json* k = Doc::track(s->p(), t);
      c->engine->engine().stopTransport();
      c->engine->engine().setParam(t + "/solo", k && jx::b(*k, "solo") ? 1 : 0);
      break;
    }
    default: break;
  }
  const bool went = mode_ == Move && moved_;
  finish(false);
  if (went) s->cursorToEvents();
  hover(now_, e->modifiers());
}

bool Canvas::onName(const Hit& h, QPointF at) const {
  if (h.clip.isEmpty() || !h.all.isEmpty()) return false;
  const QRectF r = v->clipRect(h.clip);
  const json* t = nullptr;
  const json* k = ops::findClip(s->p(), h.clip.toStdString(), &t);
  if (!k || r.width() <= 22 || r.height() < 2 * kHead || at.y() > r.top() + kHead) return false;
  QFont f = font(); f.setPointSizeF(f.pointSizeF() * .85);
  const QString name = jx::q(*k, "name").isEmpty() ? jx::q(*t, "name") : jx::q(*k, "name");
  const double from = std::max(r.left(), 0.) + 5;
  return at.x() >= from && at.x() <= std::min(from + QFontMetricsF(f).horizontalAdvance(name) + 4, r.right() - 7);
}
void Canvas::rename(const QString& clip) {
  const QRectF r = v->clipRect(clip);
  const json* k = ops::findClip(s->p(), clip.toStdString());
  if (!k || r.isEmpty()) return;
  auto* ed = new NameBox(jx::q(*k, "name"), this);
  ed->setObjectName("renameEvent");
  ed->setAccessibleName(tr("Name of the event"));
  ed->setGeometry(int(std::max(r.left(), 0.)), int(r.top()), int(std::clamp(r.width(), 120., 260.)), 21);
  ed->selectAll();
  ed->show();
  ed->setFocus();
  connect(ed, &QLineEdit::editingFinished, this, [this, ed, id = clip.toStdString()] {
    if (!ed->isEnabled()) return;
    ed->setEnabled(false);  // editingFinished fires again when the box closes
    if (ed->text().trimmed() != ed->was) s->ctx->doc->edit(tr("Rename event"), [&](json& p) { if (json* k = Doc::clip(p, id)) (*k)["name"] = ed->text().trimmed().toStdString(); });
    ed->deleteLater();
    setFocus();
  });
}
void Canvas::mouseDoubleClickEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  if (mode_ != None) finish(false);
  const Hit h = hit(e->position());
  if (h.row < 0) return;
  const Row r = v->rows[h.row];
  const std::string track = r.track;
  if (r.kind == Row::Auto) {
    if (const int i = autoPointAt(r, e->position()); i >= 0) s->ctx->doc->edit(tr("Delete automation point"), [&](json& p) { json& a = Doc::track(p, track)->at("automation")[r.index]["points"]; a.erase(a.begin() + i); });
    return;
  }
  if ((s->ctx->tool == AppContext::Arrow || s->ctx->tool == AppContext::Range) && !(e->modifiers() & ~Qt::KeypadModifier) && onName(h, e->position())) { rename(h.clip); return; }
  if (!h.clip.isEmpty() && (s->ctx->tool == AppContext::Arrow || s->ctx->tool == AppContext::Range) && toolFor(h, e->position(), e->modifiers()) == AppContext::Range) {  // upper half: cut here, or at both ends of the range
    if (!s->range.valid()) s->setCursor(s->snap(s->qAt(e->position().x())));
    if (!s->range.valid()) s->ctx->select({QString::fromStdString(track)}, h.ids());
    s->ctx->run("event.split");
    return;
  }
  if (!h.all.isEmpty()) return;
  if (!h.clip.isEmpty()) { emit s->ctx->openEditor(h.clip); return; }
  const json* t = Doc::track(s->p(), track);
  if (s->ctx->tool != AppContext::Arrow || r.kind != Row::Track || !t || (jx::s(*t, "kind") != "INSTRUMENT" && jx::s(*t, "kind") != "MIDI")) return;
  const TimeMap& m = s->tm();
  const int bar = m.bar(s->qAt(e->position().x()));
  json k = ops::newMidiClip(m.barQn(bar), m.barQn(bar + 1) - m.barQn(bar), jx::s(*t, "name"));
  const QString id = jx::q(k, "id");
  s->ctx->doc->edit(tr("Create part"), [&](json& p) { jx::arr(*Doc::track(p, track), "clips").push_back(k); });
  s->ctx->select({QString::fromStdString(track)}, {id});
}

void Canvas::contextMenuEvent(QContextMenuEvent* e) {
  if (mode_ != None) return;
  const Hit h = hit(e->pos());
  if (const int i = h.row >= 0 && v->rows[h.row].kind == Row::Auto ? autoPointAt(v->rows[h.row], e->pos()) : -1; i >= 0) {
    const Row r = v->rows[h.row];
    const json& l = Doc::track(s->p(), r.track)->at("automation")[size_t(r.index)];
    const json& k = l["points"][size_t(i)];
    if (!s->points.has(r.track, r.index, jx::d(k, "time"))) { s->points = {r.track, r.index, {jx::d(k, "time")}}; update(); }
    s->clearRange(); s->globalId.clear(); s->ctx->select(s->ctx->tracks, {});
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName("pointMenu");
    menu->addAction(tr("Value..."), this, [this, was = valueText(jx::s(l, "target"), jx::d(k, "value"))] {
      auto* ask = new QInputDialog(this);
      ask->setAttribute(Qt::WA_DeleteOnClose);
      ask->setObjectName("pointValue");
      ask->setWindowTitle(tr("Automation point"));
      ask->setLabelText(tr("Value"));
      ask->setTextValue(was);
      connect(ask, &QInputDialog::textValueSelected, this, [this](const QString& x) { pointValue(x); });
      ask->open();
    });
    menu->addAction(s->points.times.size() > 1 ? tr("Delete %1 points").arg(s->points.times.size()) : tr("Delete"), this, [this] { s->ctx->run("edit.delete"); });
    menu->popup(e->globalPos());
    return;
  }
  if (!h.clip.isEmpty()) {
    if (!s->ctx->clips.contains(h.ids())) s->ctx->select({QString::fromStdString(v->rows[h.row].track)}, h.ids());
    v->menu({"tool.*", "-", "event.edit", "event.rename", "event.color", "event.colorReset", "-", "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.duplicateInsert", "edit.duplicateShared", "edit.separateShared", "edit.repeat", "edit.delete", "-", "event.split", "event.splitGrid", "event.glue", "event.dissolve", "event.bounce", "-", "event.quantize", "event.quantizeHalf", "event.restoreTiming", "-",
             "event.nextTake", "event.previousTake", "-", "event.crossfade", "event.clearFades", "event.normalize", "event.gainReset", "event.reverse", "event.transposeUp", "event.transposeDown", "chords.extract", "event.tempoTrack", "event.loopSource", "-", "event.mute", "event.lock", "event.group", "event.ungroup"}, e->globalPos());
    return;
  }
  v->menu({"tool.arrow", "tool.range", "tool.split", "tool.erase", "tool.paint", "tool.mute", "tool.bend", "tool.listen", "arrow.smart", "-", "edit.paste", "edit.pasteOriginal", "edit.selectAll", "-", "track.addMany", "track.addAudio", "track.addInstrument", "track.addFolder", "-", "transport.loopSelection", "section.fromSelection", "marker.add", "time.insert", "time.delete", "-", "track.showAutomation", "track.showLayers"}, e->globalPos());
}

void Canvas::wheelEvent(QWheelEvent* e) {
  QPoint d = e->pixelDelta().isNull() ? e->angleDelta() / 2 : e->pixelDelta();
  const auto mods = e->modifiers();
  if (mods == Qt::AltModifier) {  // through the takes of the event under the pointer; Alt may turn the wheel sideways
    wheel_ += e->angleDelta().y() ? e->angleDelta().y() : e->angleDelta().x();
    const Hit h = hit(e->position().toPoint());
    const int n = wheel_ / 120;
    wheel_ %= 120;
    if (n && mode_ == None && !h.clip.isEmpty() && v->rows[h.row].kind == Row::Track) { s->ctx->select({QString::fromStdString(v->rows[h.row].track)}, {h.clip}); s->ctx->run(n > 0 ? "event.previousTake" : "event.nextTake"); }
    e->accept();
    return;
  }
  if (mods & Qt::ControlModifier && mods & Qt::ShiftModifier) s->zoom(std::pow(1.003, d.y() ? d.y() : d.x()), e->position().x());
  else if (mods & Qt::ControlModifier) { if (d.y()) s->zoomTracks(std::pow(1.003, d.y()), e->position().y()); }
  else if (mods & Qt::ShiftModifier) s->scrollTo(s->x0 - (d.y() ? d.y() : d.x()) / s->pxQn, s->y0);
  else if (d.x() || d.y()) s->scrollTo(s->x0 - d.x() / s->pxQn, std::min(s->y0 - d.y(), std::max(0, v->totalH + 80 - height())));
  e->accept();
}
bool Canvas::event(QEvent* e) {
  if (e->type() == QEvent::KeyPress)  // here and not as a shortcut, so that Tab still walks through the controls elsewhere
    if (auto* k = static_cast<QKeyEvent*>(e); mode_ == None && (k->key() == Qt::Key_Tab || k->key() == Qt::Key_Backtab) && !(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
      s->ctx->run(k->key() == Qt::Key_Tab && !(k->modifiers() & Qt::ShiftModifier) ? "cursor.nextTransient" : "range.nextTransient");
      return true;
    }
  return QWidget::event(e);
}
void Canvas::keyPressEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Escape && mode_ != None) { const bool l = mode_ == Listen; if (l) s->ctx->engine->engine().stopTransport(); finish(true); return; }
  if (mode_ == None) hover(now_, e->modifiers() | (e->key() == Qt::Key_Control ? Qt::ControlModifier : e->key() == Qt::Key_Alt ? Qt::AltModifier : Qt::NoModifier));
  QWidget::keyPressEvent(e);
}
void Canvas::keyReleaseEvent(QKeyEvent* e) {
  if (mode_ == None) hover(now_, e->modifiers() & ~(e->key() == Qt::Key_Control ? Qt::ControlModifier : e->key() == Qt::Key_Alt ? Qt::AltModifier : Qt::NoModifier));
  QWidget::keyReleaseEvent(e);
}

// ---------------------------------------------------------------- drops
void Canvas::dragEnterEvent(QDragEnterEvent* e) { if (v->acceptsDrop(e->mimeData())) e->acceptProposedAction(); }
void Canvas::dragMoveEvent(QDragMoveEvent* e) { dropX_ = s->x(s->snap(s->qAt(e->position().x()))); dropRow_ = v->rowAt(int(e->position().y()) + s->y0); if (e->modifiers() & Qt::AltModifier && !hit(e->position().toPoint()).clip.isEmpty()) emit s->message(e->modifiers() & Qt::ControlModifier ? tr("Replace the audio of every event that uses this file") : tr("Replace the audio of this event (Ctrl: of all that use the same file)")); update(); e->acceptProposedAction(); }
void Canvas::dragLeaveEvent(QDragLeaveEvent*) { dropX_ = -1; update(); }
void Canvas::dropEvent(QDropEvent* e) {
  dropX_ = -1;
  const int r = v->rowAt(int(e->position().y()) + s->y0);
  v->dropData(e->mimeData(), r >= 0 ? v->rows[r].track : std::string(), s->snap(s->qAt(e->position().x())), hit(e->position().toPoint()).clip, e->modifiers());
  e->acceptProposedAction();
  update();
}
}  // namespace tram::arrange
