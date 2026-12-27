// Note grid with controller lanes. The drum view is the same surface with named rows and one-shot markers.
#include "ui/arrange/ops.h"
#include <QToolTip>
#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollBar>
#include <QWheelEvent>
#include "session.h"
#include "ui/mixer/plugin_editor.h"

namespace tram::ed {
using namespace tram::ui;
void Session::growTo(json& project, double qn) const {
  json* c = Doc::clip(project, clip);
  json* m = midiOf(project, clip);
  if (!c || !m || jv(*c, "loopSource", false)) return;
  const double start = clipStartQn(ctx, *c);
  if (qn <= start + clipLengthQn(ctx, *c) + 1e-9) return;
  const Bar b = bars(p(), qn - 1e-6, qn).back();
  const double end = b.qn + b.len;
  (*c)["length"] = js(*c, "timeBase", "TIME") == "BEATS" ? end - start : ctx->qnToSec(end) - ctx->qnToSec(start);
  (*m)["lengthQn"] = std::max(jv(*m, "lengthQn", 4.0), end - origin());
}
Quantize Session::quantizeSettings() const {
  Quantize q;
  q.grid = grid();
  if (const json* m = source()) {
    const json& s = jo(*m, "quantize");
    q.strength = jv(s, "strength", 1.0); q.swing = jv(s, "swing", 0.0); q.range = jv(s, "rangeQn", 0.0); q.ends = jv(s, "quantizeEnd", false);
    const std::string g = js(s, "grooveId");
    for (const auto& x : ja(p(), "grooves")) if (!g.empty() && js(x, "id") == g) q.groove = x;
    if (q.groove.is_null()) if (const json* own = ops::groove(p())) q.groove = *own;
  }
  return q;
}

namespace {
constexpr int kRuler = 22, kLane = 74, kBar = 9;

class NoteView : public View {
 public:
  NoteView(Session* s, bool drums, QWidget* p) : View(s, p), drums_(drums) {
    setObjectName(drums ? "drumView" : "noteView");
    setMinimumSize(300, 160);
    setAccessibleName(drums ? "Drum editor" : "Note editor");
    h_ = new QScrollBar(Qt::Horizontal, this); v_ = new QScrollBar(Qt::Vertical, this);
    connect(h_, &QScrollBar::valueChanged, this, [this](int x) { if (!busy_) { x0_ = x / 16.0; update(); } });
    connect(v_, &QScrollBar::valueChanged, this, [this](int y) { if (!busy_) { y0_ = y; update(); } });
    rowH_ = drums ? 20 : 13;
    s->ctx->timeAt[this] = [this](QPoint p) { return p.x() < keys() || p.x() > width() - kBar ? -1.0 : std::max(0.0, qnAt(p.x())); };
    connect(this, &QObject::destroyed, s->ctx, [c = s->ctx, this] { c->timeAt.remove(this); });
  }
  void sync() override { rebuildRows(); ranges(); update(); }
  void opened() override {
    rebuildRows();
    const json* c = s_->clipJson();
    if (!c) return;
    const double a = clipStartQn(s_->ctx, *c), l = std::max(1.0, clipLengthQn(s_->ctx, *c));
    ppq_ = std::clamp((width() - keys() - 20) / std::min(l, 32.0), 12.0, 200.0);
    x0_ = std::max(0.0, a - 4 / ppq_);
    int lo = 127, hi = 0;
    if (const json* m = s_->source()) for (const auto& n : ja(*m, "notes")) { lo = std::min(lo, jv(n, "pitch", 60)); hi = std::max(hi, jv(n, "pitch", 60)); }
    if (lo > hi) lo = hi = 60;
    ranges();
    y0_ = std::clamp(int((rowOf((lo + hi) / 2) + .5) * rowH_ - gridH() / 2), 0, v_->maximum());
    ranges();
    update();
  }
  void zoom(double f) override { const double mid = qnAt(keys() + (width() - keys()) / 2.0); ppq_ = std::clamp(ppq_ * f, 4.0, 900.0); x0_ = std::max(0.0, mid - (width() - keys()) / 2.0 / ppq_); ranges(); update(); }

  // geometry, also used by the tests through the scene helpers below
  double xOf(double qn) const { return keys() + (qn - x0_) * ppq_; }
  double qnAt(double x) const { return x0_ + (x - keys()) / ppq_; }
  double yOf(int pitch) const { return kRuler + rowOf(pitch) * rowH_ - y0_; }
  QPointF pointAt(double qn, int pitch) const override { return {xOf(qn), yOf(pitch) + rowH_ / 2}; }
  QRectF laneArea(int i) const override { return laneRect(i); }

 protected:
  int keys() const { return drums_ ? 118 : 56; }
  std::vector<int> lanes() const {
    std::vector<int> v{-1};
    if (const json* m = s_->source()) for (const auto& l : ja(*m, "lanes")) if (jv(l, "visible", true) && jv(l, "controller", 0) >= 0) v.push_back(jv(l, "controller", 0));
    return v;
  }
  double lanesTop() const { return std::max(kRuler + 60.0, height() - kBar - double(lanes().size()) * kLane); }
  double gridH() const { return lanesTop() - kRuler; }
  int laneAt(double y) const { const int i = int((y - lanesTop()) / kLane); return y >= lanesTop() && i < int(lanes().size()) ? i : -1; }
  QRectF laneRect(int i) const { return {double(keys()), lanesTop() + i * kLane + 3, double(width() - keys() - kBar), kLane - 6.0}; }

  struct Row { int pitch; QString name; bool mute = false; };
  const json* map() const {
    const json* t = s_->track();
    if (t) for (const auto& m : ja(s_->p(), "drumMaps")) if (js(m, "id") == js(*t, "drumMapId")) return &m;
    return nullptr;
  }
  void rebuildRows() {
    rows_.clear();
    if (!drums_) {
      std::set<int> used;
      if (s_->fold) for (const auto& id : s_->parts) if (const json* m = midiOf(s_->p(), id)) for (const auto& n : ja(*m, "notes")) used.insert(jv(n, "pitch", 60));
      for (int p = 127; p >= 0; --p) if (used.empty() || used.count(p)) rows_.push_back({p, {}});
    } else {
      std::set<int> have;
      static const json gm = drumMap("gm");
      const json* m = map();
      for (const auto& e : ja(m ? *m : gm, "entries")) { const int n = jv(e, "note", 36); if (have.insert(n).second) rows_.push_back({n, jq(e, "name"), jv(e, "mute", false)}); }
      if (const json* src = s_->source()) for (const auto& n : ja(*src, "notes")) if (const int p = jv(n, "pitch", 60); have.insert(p).second) rows_.push_back({p, noteName(p)});  // never hide a note
    }
    index_.assign(128, -1);
    for (int i = 0; i < int(rows_.size()); ++i) if (rows_[i].pitch >= 0 && rows_[i].pitch < 128) index_[rows_[i].pitch] = i;
  }
  int rowOf(int pitch) const { return pitch >= 0 && pitch < int(index_.size()) ? index_[pitch] : -1; }
  int pitchAt(double y) const { if (rows_.empty()) return 60; return rows_[std::clamp(int((y - kRuler + y0_) / rowH_), 0, int(rows_.size()) - 1)].pitch; }
  void ranges() {
    busy_ = true;
    double end = 16;
    for (const auto& id : s_->parts) if (const json* c = findClip(s_->p(), id)) end = std::max(end, clipStartQn(s_->ctx, *c) + clipLengthQn(s_->ctx, *c));
    const double vis = (width() - keys()) / ppq_;
    h_->setRange(0, int(std::max(0.0, end + vis * .7 - vis) * 16)); h_->setPageStep(int(vis * 16)); h_->setValue(int(x0_ * 16));
    v_->setRange(0, std::max(0, int(rows_.size() * rowH_ - gridH()))); v_->setPageStep(int(gridH()));
    y0_ = std::clamp(y0_, 0, v_->maximum()); v_->setValue(y0_);
    busy_ = false;
  }
  void resizeEvent(QResizeEvent*) override { h_->setGeometry(keys(), height() - kBar, width() - keys() - kBar, kBar); v_->setGeometry(width() - kBar, kRuler, kBar, int(gridH())); ranges(); }

  // ---------------------------------------------------------------- painting
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.fillRect(rect(), theme::bg);
    const json* src = s_->source();
    const json* clip = s_->clipJson();
    if (!src || !clip) { g.setPen(theme::dim); g.drawText(rect(), Qt::AlignCenter, "Open an event with notes to edit it here"); return; }
    v_->setGeometry(width() - kBar, kRuler, kBar, int(gridH()));
    const double right = width() - kBar, q0 = qnAt(keys()), q1 = qnAt(right), bottom = lanesTop();
    const double cs = clipStartQn(s_->ctx, *clip), ce = cs + clipLengthQn(s_->ctx, *clip);
    const json& sc = s_->scale();
    const bool hl = !drums_ && jv(sc, "highlight", false);
    const int root = jv(sc, "root", 0);
    const std::string sn = js(sc, "name", "major");

    // rows
    g.setClipRect(QRectF(0, kRuler, right, gridH()));
    QFont f = font(); f.setPixelSize(9); g.setFont(f);
    for (int i = std::max(0, int(y0_ / rowH_)); i < int(rows_.size()); ++i) {
      const double y = kRuler + i * rowH_ - y0_;
      if (y > bottom) break;
      const int p = rows_[i].pitch;
      const bool black = QString("010100101010")[p % 12] == '1';
      QColor c = drums_ ? (i & 1 ? theme::bg : theme::panel.darker(108)) : hl ? (inScale(p, root, sn) ? theme::panel : theme::bg.darker(115)) : black ? theme::bg.darker(108) : theme::panel.darker(105);
      if (hl && (p - root) % 12 == 0) { c = theme::accent; c.setAlpha(38); g.fillRect(QRectF(keys(), y, right, rowH_), theme::panel); }
      g.fillRect(QRectF(keys(), y, right - keys(), rowH_ - (rowH_ > 8 ? 1 : 0)), c);
    }
    // time grid
    g.setClipRect(QRectF(keys(), 0, right - keys(), height() - kBar));
    double step = s_->grid();
    while (step * ppq_ < 7) step *= 2;
    for (const Bar& b : bars(s_->p(), q0, q1)) {
      for (double q = b.qn; q < b.qn + b.len - 1e-6; q += step) {
        const double off = std::fmod(q - b.qn + 1e-6, 4.0 / b.den);
        const bool beat = off < 2e-6;
        g.setPen(QPen(q == b.qn ? theme::dim.darker(150) : beat ? theme::raised : theme::grid.darker(110), 1));
        g.drawLine(QPointF(xOf(q), q == b.qn ? 4 : kRuler), QPointF(xOf(q), height()));
      }
      g.setPen(theme::dim); g.drawText(QPointF(xOf(b.qn) + 4, 14), QString::number(b.index + 1));
    }
    // outside the clip
    QColor shade = theme::line; shade.setAlpha(120);
    if (xOf(cs) > keys()) g.fillRect(QRectF(keys(), kRuler, xOf(cs) - keys(), height()), shade);
    if (xOf(ce) < right) g.fillRect(QRectF(xOf(ce), kRuler, right - xOf(ce), height()), shade);
    g.fillRect(QRectF(xOf(cs), kRuler - 4, (ce - cs) * ppq_, 3), colorOf(*s_->track()));

    // other parts first, dimmed, then the one being edited
    g.setClipRect(QRectF(keys(), kRuler, right - keys(), gridH()));
    g.setRenderHint(QPainter::Antialiasing);
    for (const auto& id : s_->parts) if (id != s_->clip) notes(g, id, true);
    notes(g, s_->clip, false);
    if (drag_ == Band) { g.setPen(QPen(theme::solo, 1, Qt::DashLine)); QColor c = theme::solo; c.setAlpha(30); g.setBrush(c); g.drawRect(QRectF(press_, now_).normalized()); }
    lanesPaint(g, *src, q0, q1);
    // cursors
    g.setClipRect(QRectF(keys(), 0, right - keys(), height() - kBar));
    if (s_->step) { QColor c = theme::accent; c.setAlpha(70); g.fillRect(QRectF(xOf(s_->stepQn), kRuler, std::max(2.0, s_->entryLen() * ppq_), gridH()), c); }
    g.setPen(QPen(theme::play, 1.5)); g.drawLine(QPointF(xOf(s_->playQn), 0), QPointF(xOf(s_->playQn), height()));
    keysPaint(g);
  }
  void notes(QPainter& g, const std::string& id, bool ghost) {
    const json *t = nullptr, *c = findClip(s_->p(), id, &t), *m = midiOf(s_->p(), id);
    if (!c || !m) return;
    const double o = s_->originOf(id), len = std::max(1e-3, jv(*m, "lengthQn", 4.0)), ce = clipStartQn(s_->ctx, *c) + clipLengthQn(s_->ctx, *c);
    const QColor base = colorOf(*t);
    const json& ns = ja(*m, "notes");
    const int passes = jv(*c, "loopSource", false) ? std::min(64, int(std::ceil((ce - o) / len))) : 1;
    for (int pass = passes - 1; pass >= 0; --pass)
      for (size_t i = 0; i < ns.size(); ++i) {
        const json& n = ns[i];
        const int p = jv(n, "pitch", 60), row = rowOf(p);
        const double q = o + pass * len + jv(n, "startQn", 0.0), l = jv(n, "lengthQn", .25);
        if (row < 0 || (pass && (q >= ce || jv(n, "startQn", 0.0) >= len))) continue;
        const double x = xOf(q), y = yOf(p), w = std::max(3.0, l * ppq_ - 1);
        if (x > width() || (x + w < keys() && !drums_)) continue;
        const bool sel = !ghost && !pass && s_->sel.count(noteId(n, i)), mute = jv(n, "muted", false);
        const double v = jv(n, "velocity", 100) / 127.0;
        QColor col = QColor::fromHslF(base.hslHueF() < 0 ? 0 : base.hslHueF(), std::min(1.0, base.hslSaturationF() * (.6 + .7 * v)), .28 + .32 * v);
        if (ghost || pass) col.setAlpha(80);
        if (mute) col = theme::raised;
        g.setPen(QPen(sel ? theme::text : ghost || pass ? QColor(0, 0, 0, 0) : theme::line, sel ? 1.8 : 1));
        g.setBrush(col);
        if (drums_) {  // a wedge pointing at the hit time, taller when louder
          const double hh = (rowH_ - 3) * (.45 + .55 * v), cy = y + rowH_ / 2;
          g.drawPolygon(QPolygonF({{x, cy - hh / 2}, {x + 11, cy}, {x, cy + hh / 2}}));
        } else {
          g.drawRoundedRect(QRectF(x + .5, y + .5, w, rowH_ - 2), 2, 2);
          if (!ghost && !pass) {
            QColor bar = theme::line; bar.setAlpha(120);
            g.fillRect(QRectF(x + 2, y + rowH_ - 4, (w - 4) * v, 1.5), bar);
            if (rowH_ >= 12 && w > 26) { g.setPen(v > .55 ? theme::line : theme::text); g.drawText(QRectF(x + 4, y, w, rowH_ - 1), Qt::AlignVCenter, noteName(p)); }
          }
        }
      }
  }
  void keysPaint(QPainter& g) {
    g.setClipRect(QRectF(0, kRuler, keys(), gridH()));
    g.setRenderHint(QPainter::Antialiasing, false);
    for (int i = std::max(0, int(y0_ / rowH_)); i < int(rows_.size()); ++i) {
      const double y = kRuler + i * rowH_ - y0_;
      if (y > lanesTop()) break;
      const int p = rows_[i].pitch;
      if (drums_) {
        g.fillRect(QRectF(0, y, keys() - 1, rowH_ - 1), theme::raised);
        g.fillRect(QRectF(0, y, 4, rowH_ - 1), rows_[i].mute ? theme::mute : theme::meter);
        g.setPen(rows_[i].mute ? theme::dim : theme::text);
        g.drawText(QRectF(8, y, keys() - 36, rowH_ - 1), Qt::AlignVCenter, g.fontMetrics().elidedText(rows_[i].name, Qt::ElideRight, keys() - 40));
        g.setPen(theme::dim); g.drawText(QRectF(0, y, keys() - 6, rowH_ - 1), Qt::AlignVCenter | Qt::AlignRight, noteName(p));
      } else {
        const bool black = QString("010100101010")[p % 12] == '1';
        g.fillRect(QRectF(0, y, keys() - 1, rowH_ - 1), black ? theme::raised.darker(130) : theme::text.darker(115));
        if (black) g.fillRect(QRectF(keys() * .62, y, keys() * .38, rowH_ - 1), theme::text.darker(135));
        if (p == hot_) g.fillRect(QRectF(0, y, keys() - 1, rowH_ - 1), theme::accent);
        if (p % 12 == 0 || rowH_ >= 16 || s_->fold) { g.setPen(black && !s_->fold ? theme::dim : theme::line); g.drawText(QRectF(4, y, keys() - 8, rowH_), Qt::AlignVCenter, noteName(p)); }
      }
    }
    g.setClipping(false);
    g.fillRect(QRectF(0, 0, keys(), kRuler), theme::panel);
  }
  void lanesPaint(QPainter& g, const json& m, double q0, double q1) {
    const auto ls = lanes();
    for (int i = 0; i < int(ls.size()); ++i) {
      const QRectF r = laneRect(i);
      g.setClipping(false);
      g.fillRect(QRectF(0, r.y() - 3, width(), 3), theme::line);
      g.fillRect(QRectF(0, r.y(), keys(), r.height()), theme::panel);
      g.setPen(theme::text);
      g.drawText(QRectF(6, r.y() + 2, keys() - 8, 26), Qt::TextWordWrap, laneName(ls[i]));
      if (i > 0) { g.setPen(theme::dim); g.drawText(QRectF(6, r.bottom() - 16, keys() - 10, 14), Qt::AlignLeft, "Remove"); }
      g.setClipRect(r);
      g.setRenderHint(QPainter::Antialiasing);
      auto Y = [&](double v) { return r.bottom() - 3 - (v - laneMin(ls[i])) / (laneMax(ls[i]) - laneMin(ls[i])) * (r.height() - 6); };
      if (ls[i] < 0) {
        const json& ns = ja(m, "notes");
        const double o = s_->origin();
        for (size_t k = 0; k < ns.size(); ++k) {
          const double x = xOf(o + jv(ns[k], "startQn", 0.0)), y = r.bottom() - 3 - jv(ns[k], "velocity", 100) / 127.0 * (r.height() - 8);
          const bool sel = s_->sel.count(noteId(ns[k], k));
          const QColor c = sel ? theme::solo : theme::accent;
          g.setPen(QPen(c, 2)); g.drawLine(QPointF(x, r.bottom()), QPointF(x, y));
          g.setPen(Qt::NoPen); g.setBrush(c); g.drawPolygon(QPolygonF({{x, y - 4}, {x + 4, y}, {x, y + 4}, {x - 4, y}}));
        }
      } else {
        g.setPen(QPen(theme::grid, 1)); g.drawLine(QPointF(r.x(), Y(ls[i] == 128 ? 0 : 64)), QPointF(r.right(), Y(ls[i] == 128 ? 0 : 64)));
        const auto v = lane(m, ls[i]);
        const double o = s_->origin(), zero = Y(ls[i] == 128 ? 0 : 0);
        QColor c = theme::meter; c.setAlpha(90);
        for (size_t k = 0; k < v.size(); ++k) {
          const double a = xOf(o + v[k].qn), b = k + 1 < v.size() ? xOf(o + v[k + 1].qn) : r.right(), y = Y(v[k].value);
          g.fillRect(QRectF(a, std::min(y, zero), b - a, std::fabs(zero - y)), c);
          g.setPen(QPen(theme::meter, 1.6)); g.drawLine(QPointF(a, y), QPointF(b, y));
          if (k + 1 < v.size()) g.drawLine(QPointF(b, y), QPointF(b, Y(v[k + 1].value)));
        }
      }
      if (drag_ == Ramp && lane_ == i) { g.setPen(QPen(theme::solo, 1.5, Qt::DashLine)); g.drawLine(press_, now_); }
    }
    g.setClipping(false);
    (void)q0; (void)q1;
  }

  // ---------------------------------------------------------------- mouse
  bool past(double qn) const { const json* c = s_->clipJson(); return c && jv(*c, "loopSource", false) && qn >= clipStartQn(s_->ctx, *c) + clipLengthQn(s_->ctx, *c) - 1e-9; }  // after the last repeat
  QPointF home(QPointF p) const { return past(qnAt(p.x())) ? p : QPointF(p.x() - s_->turnAt(qnAt(p.x()) - s_->origin()) * ppq_, p.y()); }  // the same place in the first pass of a looped part, where the notes are
  struct Hit { std::string id; int edge = 0; };  // edge -1 left, 0 body, 1 right
  Hit hit(QPointF p, const std::string& clip) const {
    const json* m = midiOf(s_->p(), clip);
    if (!m) return {};
    const double o = s_->originOf(clip);
    const json& ns = ja(*m, "notes");
    for (size_t i = ns.size(); i-- > 0;) {
      const double x = xOf(o + jv(ns[i], "startQn", 0.0)), y = yOf(jv(ns[i], "pitch", 60)), w = drums_ ? 12 : std::max(5.0, jv(ns[i], "lengthQn", .25) * ppq_);
      if (rowOf(jv(ns[i], "pitch", 60)) < 0 || !QRectF(x, y, w, rowH_).contains(p)) continue;
      const double e = std::min(6.0, w / 4);
      return {noteId(ns[i], i), drums_ ? 0 : p.x() < x + e ? -1 : p.x() > x + w - e ? 1 : 0};
    }
    return {};
  }
  int laneValue(int i, double y) const { const QRectF r = laneRect(i); const int c = lanes()[i]; const double u = std::clamp((r.bottom() - 3 - y) / (r.height() - 6), 0.0, 1.0); return c < 0 ? std::clamp(int(std::lround(u * 127)), 1, 127) : int(std::lround(laneMin(c) + u * (laneMax(c) - laneMin(c)))); }
  json base_;
  json noteBy(const std::string& id) const { const json& n = ja(base_, "notes"); for (size_t i = 0; i < n.size(); ++i) if (noteId(n[i], i) == id) return n[i]; return {}; }

  void mousePressEvent(QMouseEvent* e) override {
    const QPointF p = e->position();
    const json* src = s_->source();
    if (!src) return;
    s_->ctx->doc->endMerge();  // what went before is a step of its own, and Escape leaves it alone
    press_ = now_ = p;
    drag_ = None;
    base_ = *src;
    ensureIds(base_);
    const bool free = e->modifiers() & Qt::ShiftModifier, ctrl = e->modifiers() & Qt::ControlModifier;
    if (p.y() < kRuler) { drag_ = Ruler; zoomY_ = p.y(); zoomQn_ = qnAt(p.x()); s_->stepQn = std::max(0.0, s_->snap(qnAt(p.x()), free)); s_->ctx->cursorQn = s_->stepQn; s_->ctx->engine->command({{"op", "seek"}, {"qn", s_->stepQn}}); s_->playQn = s_->stepQn; s_->changed(); return; }
    if (const int l = laneAt(p.y()); l >= 0) { lanePress(l, e); return; }
    if (p.x() < keys()) {
      if (e->button() == Qt::RightButton && drums_) { rowMenu(pitchAt(p.y()), e->globalPosition().toPoint()); return; }
      sound(pitchAt(p.y()), s_->velocity);
      return;
    }
    const Hit h = hit(p, s_->clip);
    const bool right = e->button() == Qt::RightButton;
    if (right && s_->tool != Session::Draw) { if (h.id.empty()) return; if (!s_->sel.count(h.id)) s_->sel = {h.id}; s_->changed(); noteMenu(e->globalPosition().toPoint()); return; }
    if (right || s_->tool == Session::Erase) { drag_ = Erasing; if (!h.id.empty()) erase(h.id); return; }
    if (h.id.empty() && s_->tool == Session::Select) {
      for (const auto& o : s_->parts) if (o != s_->clip && !hit(p, o).id.empty()) { const Hit gh = hit(p, o); s_->activate(o); s_->sel = {gh.id}; s_->changed(); return; }
      if (!ctrl) s_->sel.clear();
      before_ = s_->sel;
      drag_ = Band;
      s_->changed();
      return;
    }
    if (h.id.empty()) { if (s_->tool == Session::Draw || s_->tool == Session::Line) insert(p, free); return; }
    if (s_->tool == Session::Split) { const double at = s_->snap(qnAt(p.x()), free) - s_->origin(); const Sel t = s_->sel.count(h.id) ? s_->sel : Sel{h.id}; s_->edit("Split notes", [&](json& m) { splitNotes(m, t, at); }); return; }
    if (s_->tool == Session::Mute) { s_->edit("Mute notes", [&](json& m) { toggleMute(m, {h.id}); }); return; }
    if (ctrl && e->modifiers() & Qt::AltModifier) { if (!s_->sel.count(h.id)) s_->sel = {h.id}; grab_ = h.id; drag_ = NoteVelocity; s_->changed(); return; }
    if (ctrl) { if (!s_->sel.erase(h.id)) s_->sel.insert(h.id); } else if (!s_->sel.count(h.id)) s_->sel = {h.id};
    grab_ = h.id;
    const json n = noteBy(h.id);
    sound(jv(n, "pitch", 60), jv(n, "velocity", 100));
    drag_ = h.edge < 0 ? Left : h.edge > 0 ? Right : e->modifiers() & Qt::AltModifier ? Copy : Move;
    s_->changed();
  }
  double turn_ = 0;  // the pass a note is being drawn in, from the first
  void insert(QPointF p, bool free) {
    if (past(qnAt(p.x()))) { emit s_->ctx->message("The looped part ends before this place"); return; }
    if (!hit(home(p), s_->clip).id.empty()) return;  // the repeat of a note: it is there already
    const double o = s_->origin(), q = std::max(o, s_->snapDown(qnAt(p.x()), free));
    const int pitch = drums_ ? pitchAt(p.y()) : s_->fitPitch(pitchAt(p.y()));
    turn_ = s_->turnAt(q - o);
    const double at = q - o - turn_;
    std::vector<std::string> ids;
    s_->ctx->doc->edit("Draw note", [&](json& j) {
      json* m = midiOf(j, s_->clip);
      ensureIds(*m);
      if (s_->chord >= 0 && !drums_) ids = addChord(*m, pitch, chords()[s_->chord], s_->inversion, at, s_->entryLen(), s_->velocity);
      else ids = {addNote(*m, pitch, at, s_->entryLen(), s_->velocity)};
      s_->growTo(j, q + s_->entryLen());
    }, "note.draw");
    s_->sel = Sel(ids.begin(), ids.end());
    base_ = *s_->source();
    grab_ = ids.empty() ? "" : ids[0];
    sound(pitch, s_->velocity);
    drag_ = drums_ ? Hits : Right;
    key_ = "note.draw";
    s_->changed();
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    const QPointF p = e->position();
    if (drag_ == Ruler && (e->buttons() & Qt::LeftButton)) {
      if (std::fabs(p.y() - zoomY_) < 1 || (std::fabs(p.y() - press_.y()) <= 5 && zoomY_ == press_.y())) return;
      const double x = xOf(zoomQn_);
      ppq_ = std::clamp(ppq_ * std::pow(1.012, p.y() - zoomY_), 4.0, 900.0);
      x0_ = std::max(0.0, zoomQn_ - (x - keys()) / ppq_);
      zoomY_ = p.y();
      ranges(); update();
      return;
    }
    if (!(e->buttons() & (Qt::LeftButton | Qt::RightButton))) {
      hot_ = p.x() > 0 && p.y() > kRuler && p.y() < lanesTop() ? pitchAt(p.y()) : -1;
      const Hit h = laneAt(p.y()) < 0 && p.x() > keys() ? hit(p, s_->clip) : Hit{};
      setCursor(!h.id.empty() && h.edge ? Qt::SizeHorCursor : s_->tool == Session::Draw || s_->tool == Session::Line ? Qt::CrossCursor : Qt::ArrowCursor);
      update(QRect(0, 0, keys(), height()));
      return;
    }
    const QPointF prev = now_;
    now_ = p;
    const bool free = e->modifiers() & Qt::ShiftModifier;
    const double dq = (p.x() - press_.x()) / ppq_;
    switch (drag_) {
      case Erasing: if (const Hit h = hit(p, s_->clip); !h.id.empty()) erase(h.id); break;
      case Band: {
        const QRectF r = QRectF(press_, p).normalized();
        s_->sel = before_;
        const json& ns = ja(base_, "notes");
        for (size_t i = 0; i < ns.size(); ++i) if (r.intersects(QRectF(xOf(s_->origin() + jv(ns[i], "startQn", 0.0)), yOf(jv(ns[i], "pitch", 60)), std::max(4.0, jv(ns[i], "lengthQn", .25) * ppq_), rowH_))) s_->sel.insert(noteId(ns[i], i));
        s_->changed();
        break;
      }
      case NoteVelocity: {
        const int by = int(std::lround(press_.y() - p.y()));
        if (!by && !moved_) return;
        moved_ = true;
        s_->ctx->doc->edit("Note velocity", [&](json& j) { json* m = midiOf(j, s_->clip); *m = base_; for (auto& n : arr(*m, "notes")) if (s_->sel.count(js(n, "id"))) n["velocity"] = std::clamp(jv(n, "velocity", 100) + by, 1, 127); }, "note.velocity." + QString::fromStdString(s_->clip));
        QToolTip::showText(e->globalPosition().toPoint(), tr("Velocity %1").arg(std::clamp(jv(noteBy(grab_), "velocity", 100) + by, 1, 127)), this);
        break;
      }
      case Copy: case Move: {
        if (!moved_ && (p - press_).manhattanLength() < 4) return;
        moved_ = true;
        const json g = noteBy(grab_);
        const double o = s_->origin(), t0 = o + jv(g, "startQn", 0.0), d = s_->snap(t0 + dq, free) - t0;
        const int p0 = jv(g, "pitch", 60), rowD = rowOf(pitchAt(p.y())) - rowOf(p0), target = s_->fitPitch(pitchAt(p.y()));
        double lo = 0; int hiP = 0, loP = 127;
        for (const auto& id : s_->sel) { const json n = noteBy(id); lo = std::max(lo, -(jv(n, "startQn", 0.0) + d)); hiP = std::max(hiP, jv(n, "pitch", 60)); loP = std::min(loP, jv(n, "pitch", 60)); }
        const int dp = std::clamp(target - p0, -loP, 127 - hiP);
        const bool copy = drag_ == Copy;
        s_->ctx->doc->edit(copy ? "Copy notes" : "Move notes", [&](json& j) {
          json* m = midiOf(j, s_->clip);
          *m = base_;
          double end = 0;
          for (auto& n : arr(*m, "notes")) if (s_->sel.count(js(n, "id"))) {
            if (copy) { json c = n; c["id"] = js(n, "id") + "~"; copies_.push_back(c); }
            n["startQn"] = jv(n, "startQn", 0.0) + d + lo;
            if (drums_) n["pitch"] = rows_[std::clamp(rowOf(jv(n, "pitch", 60)) + rowD, 0, int(rows_.size()) - 1)].pitch;
            else n["pitch"] = s_->fitPitch(jv(n, "pitch", 60) + dp);
            end = std::max(end, o + jv(n, "startQn", 0.0) + jv(n, "lengthQn", .25));
          }
          for (auto& c : copies_) { c["id"] = newId("nt"); (*m)["notes"].push_back(c); }  // originals stay behind, the grabbed notes travel
          copies_.clear();
          s_->growTo(j, end);
        }, "note.move." + QString::fromStdString(s_->clip));
        if (target != lastPitch_) sound(target, jv(g, "velocity", 100));
        break;
      }
      case Left: case Right: {
        const json g = noteBy(grab_);
        const double o = s_->origin(), a = o + jv(g, "startQn", 0.0), b = a + jv(g, "lengthQn", .25);
        const bool drawing = !key_.isEmpty();
        const double at = drag_ == Left ? s_->snap(a + dq, free) - a : drawing ? std::max(a + s_->entryLen(), s_->snapDown(qnAt(p.x()), free) - turn_ + s_->grid()) - b : s_->snap(b + dq, free) - b;
        s_->ctx->doc->edit(drawing ? "Draw note" : "Resize notes", [&](json& j) {
          json* m = midiOf(j, s_->clip);
          *m = base_;
          double end = 0;
          const double least = free ? 1.0 / 64 : std::min(s_->grid(), .25) / 4;
          for (auto& n : arr(*m, "notes")) if (s_->sel.count(js(n, "id"))) {
            const double st = jv(n, "startQn", 0.0), l = jv(n, "lengthQn", .25);
            if (drag_ == Left) { const double ns = std::clamp(st + at, 0.0, st + l - least); n["startQn"] = ns; n["lengthQn"] = st + l - ns; }
            else n["lengthQn"] = std::max(least, l + at);
            end = std::max(end, o + jv(n, "startQn", 0.0) + jv(n, "lengthQn", .25));
          }
          s_->growTo(j, end);
        }, drawing ? key_ : "note.resize." + QString::fromStdString(s_->clip));
        break;
      }
      case Hits: {  // a hit on every step up to the pointer, on the row where it began
        const json first = noteBy(grab_);
        const double o = s_->origin(), g = s_->grid(), a = jv(first, "startQn", 0.0);
        const double from = a < 1e-6 && s_->ctx->snap ? s_->snapDown(o + a) - o : a;  // a first hit held at the start of the part is off the grid; the others are not
        const int pitch = jv(first, "pitch", 60), n = int(std::floor((std::max(o, qnAt(p.x()) - turn_) - o - from) / g + 1e-6));
        s_->ctx->doc->edit("Draw note", [&](json& j) {
          json* m = midiOf(j, s_->clip);
          *m = base_;
          s_->sel = {grab_};
          double end = 0;
          for (int k = std::min(n, 0); k <= std::max(n, 0); ++k) {
            const double q = from + k * g;
            if (q < -1e-6 || s_->turnAt(q) > 0 || std::any_of((*m)["notes"].begin(), (*m)["notes"].end(), [&](const json& x) { return jv(x, "pitch", -1) == pitch && std::fabs(jv(x, "startQn", 0.0) - q) < g / 2 - 1e-6; })) continue;
            s_->sel.insert(addNote(*m, pitch, q, s_->entryLen(), s_->velocity));
            end = std::max(end, o + q + s_->entryLen());
          }
          if (end > 0) s_->growTo(j, end);
        }, key_);
        s_->changed();
        break;
      }
      case Velocity: laneVelocity(prev, p); break;
      case Paint: { const int c = lanes()[lane_]; const double o = s_->origin(); s_->edit("Draw " + laneName(c), [&](json& m) { drawLane(m, c, {qnAt(prev.x()) - o, laneValue(lane_, prev.y())}, {qnAt(p.x()) - o, laneValue(lane_, p.y())}, laneStep()); }, "note.lane"); break; }
      case Wipe: { const int c = lanes()[lane_]; const double o = s_->origin(), a = qnAt(std::min(prev.x(), p.x())) - o, b = qnAt(std::max(prev.x(), p.x())) - o; s_->edit("Erase " + laneName(c), [&](json& m) { eraseLane(m, c, a, b); }, "note.lane"); break; }
      case Ramp: update(); break;
      case None: break;
    }
  }
  void mouseReleaseEvent(QMouseEvent* e) override {
    if (drag_ == Ramp) {
      const int c = lanes()[lane_];
      const double o = s_->origin(), a = qnAt(press_.x()) - o, b = qnAt(e->position().x()) - o;
      const int va = laneValue(lane_, press_.y()), vb = laneValue(lane_, e->position().y());
      if (c >= 0) s_->edit("Line in " + laneName(c), [&](json& m) { drawLane(m, c, {a, va}, {b, vb}, laneStep()); });
      else s_->edit("Velocity ramp", [&](json& m) { for (auto& n : arr(m, "notes")) { const double t = jv(n, "startQn", 0.0); if (t < std::min(a, b) - 1e-6 || t > std::max(a, b) + 1e-6 || (!s_->sel.empty() && !s_->sel.count(js(n, "id")))) continue; n["velocity"] = std::clamp(int(std::lround(va + (vb - va) * (b == a ? 1 : (t - a) / (b - a)))), 1, 127); } });
    }
    if (moved_ && (drag_ == Move || drag_ == Copy)) s_->toNotes();
    drag_ = None;
    moved_ = false;
    key_.clear();
    if (lastPitch_ >= 0) { s_->preview(lastPitch_, 0, false); lastPitch_ = -1; }
    s_->ctx->doc->endMerge();
    update();
  }
  void keyPressEvent(QKeyEvent* e) override {
    if (e->key() != Qt::Key_Escape || drag_ == None) { View::keyPressEvent(e); return; }
    if (drag_ == Band) s_->sel = before_;
    drag_ = None;  // the rest of the drag does nothing
    moved_ = false;
    key_.clear();
    if (lastPitch_ >= 0) { s_->preview(lastPitch_, 0, false); lastPitch_ = -1; }
    if (s_->ctx->doc->inGesture()) s_->ctx->doc->cancel();
    s_->changed();
    update();
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override {
    const QPointF p = e->position();
    if (e->button() == Qt::LeftButton && s_->tool == Session::Select && p.x() > keys() && p.y() > kRuler && p.y() < lanesTop() && s_->source() && hit(home(p), s_->clip).id.empty()) { press_ = p; insert(p, e->modifiers() & Qt::ShiftModifier); }
    else if (const std::string id = e->button() == Qt::LeftButton && s_->tool == Session::Select && p.x() > keys() && p.y() > kRuler && p.y() < lanesTop() && s_->source() && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) ? hit(home(p), s_->clip).id : ""; !id.empty()) {
      drag_ = None;
      s_->sel.erase(id);
      s_->edit("Delete notes", [&](json& m) { removeNotes(m, {id}); });
      s_->changed();
    } else mousePressEvent(e);
  }
  void leaveEvent(QEvent*) override { hot_ = -1; update(); }
  void wheelEvent(QWheelEvent* e) override {
    const QPoint d = e->angleDelta();
    const bool ruler = e->position().y() < kRuler;  // as in the arrangement: Ctrl changes the height, the ruler and Ctrl+Shift the width
    if ((e->modifiers() & Qt::ControlModifier || ruler) && (d.y() || d.x())) {
      const double f = d.y() + d.x() > 0 ? 1.2 : 1 / 1.2;
      if (!ruler && !(e->modifiers() & Qt::ShiftModifier)) { const double r = (e->position().y() - kRuler + y0_) / rowH_; rowH_ = std::clamp(rowH_ * f, 5.0, 40.0); y0_ = std::max(0, int(r * rowH_ - e->position().y() + kRuler)); }
      else { const double q = qnAt(e->position().x()); ppq_ = std::clamp(ppq_ * f, 4.0, 900.0); x0_ = std::max(0.0, q - (e->position().x() - keys()) / ppq_); }
    } else if (e->modifiers() & Qt::ShiftModifier || d.x()) x0_ = std::max(0.0, x0_ - (d.x() ? d.x() : d.y()) / ppq_ / 2);
    else y0_ -= d.y() / 3;
    ranges();
    update();
    e->accept();
  }

  void lanePress(int l, QMouseEvent* e) {
    lane_ = l;
    const int c = lanes()[l];
    const QPointF p = e->position();
    if (p.x() < keys()) {
      if (c >= 0 && p.y() > laneRect(l).bottom() - 18) { s_->edit("Remove lane", [&](json& m) { json& a = arr(m, "lanes"); a.erase(std::remove_if(a.begin(), a.end(), [&](const json& x) { return jv(x, "controller", 0) == c; }), a.end()); }); return; }
      laneMenu(c, e->globalPosition().toPoint());
      return;
    }
    if (s_->tool == Session::Line) { drag_ = Ramp; return; }
    if (c < 0) { drag_ = Velocity; laneVelocity(p, p); return; }
    if (e->button() == Qt::RightButton || s_->tool == Session::Erase) { drag_ = Wipe; const double q = qnAt(p.x()) - s_->origin(); s_->edit("Erase " + laneName(c), [&](json& m) { eraseLane(m, c, q - laneStep() / 2, q + laneStep() / 2); }, "note.lane"); return; }
    drag_ = Paint;
    const LanePoint a{qnAt(p.x()) - s_->origin(), laneValue(l, p.y())};
    s_->edit("Draw " + laneName(c), [&](json& m) { drawLane(m, c, a, a, laneStep()); }, "note.lane");
  }
  double laneStep() const { return std::min(s_->grid(), .25) / 2; }
  void laneVelocity(QPointF a, QPointF b) {
    if (a.x() > b.x()) std::swap(a, b);
    const double o = s_->origin();
    s_->edit("Velocity", [&](json& m) {
      const json& ns = ja(m, "notes");
      bool onSel = false;
      auto near = [&](const json& n) { const double x = xOf(o + jv(n, "startQn", 0.0)); return x >= a.x() - 5 && x <= b.x() + 5; };
      for (size_t i = 0; i < ns.size(); ++i) onSel |= near(ns[i]) && s_->sel.count(noteId(ns[i], i));
      for (auto& n : arr(m, "notes")) if (near(n) && (!onSel || s_->sel.count(js(n, "id")))) {  // selected notes win when several start together
        const double x = xOf(o + jv(n, "startQn", 0.0)), u = b.x() > a.x() ? std::clamp((x - a.x()) / (b.x() - a.x()), 0.0, 1.0) : 1;
        n["velocity"] = laneValue(lane_, a.y() + (b.y() - a.y()) * u);
      }
    }, "note.velocity");
  }
  void laneMenu(int current, QPoint at) {
    auto* m = new QMenu(this); m->setAttribute(Qt::WA_DeleteOnClose);
    auto add = [&](QMenu* to, int c) { connect(to->addAction(laneName(c)), &QAction::triggered, this, [this, c, current] { s_->edit("Show " + laneName(c), [&](json& x) { json& a = arr(x, "lanes"); for (auto& l : a) if (jv(l, "controller", 0) == c) { l["visible"] = true; return; } if (current >= 0) for (auto& l : a) if (jv(l, "controller", 0) == current) { l["controller"] = c; return; } a.push_back({{"controller", c}, {"height", 60.0}, {"visible", true}}); }); }); };
    for (int c : {1, 11, 64, 74, 7, 10, 128, 129}) add(m, c);
    QMenu* all = m->addMenu("All controllers");
    for (int b = 0; b < 128; b += 16) { QMenu* s0 = all->addMenu(QString("%1 to %2").arg(b).arg(b + 15)); for (int c = b; c < b + 16; ++c) add(s0, c); }
    m->popup(at);
  }
  void noteMenu(QPoint at) {
    auto* m = new QMenu(this); m->setAttribute(Qt::WA_DeleteOnClose);
    for (const char* id : {"editor.quantize", "editor.legato", "editor.join", "editor.duplicate", "editor.mute", "editor.transpose.octaveUp", "editor.transpose.octaveDown", "editor.delete"}) {
      const Command c = s_->ctx->commands.value(id);
      auto* a = m->addAction(c.title); a->setShortcut(c.key);
      connect(a, &QAction::triggered, this, [this, i = QString(id)] { s_->ctx->run(i); });
    }
    m->popup(at);
  }

  // ---------------------------------------------------------------- drum map
  void editMap(const QString& name, const std::function<void(json& map, json& project)>& fn) {
    const std::string tid = js(*s_->track(), "id");
    s_->ctx->doc->edit(name, [&](json& j) {
      json* t = Doc::track(j, tid);
      json& maps = arr(j, "drumMaps");
      std::string id = js(*t, "drumMapId");
      if (std::none_of(maps.begin(), maps.end(), [&](const json& m) { return js(m, "id") == id; })) { json m = drumMap("gm"); id = js(m, "id"); maps.push_back(m); (*t)["drumMapId"] = id; }
      for (size_t i = 0; i < maps.size(); ++i) if (js(maps[i], "id") == id) { fn(maps[i], j); return; }
    });
  }
  void rowMenu(int pitch, QPoint at) {
    auto* m = new QMenu(this); m->setAttribute(Qt::WA_DeleteOnClose);
    auto entry = [](json& map, int p) -> json& { for (auto& e : arr(map, "entries")) if (jv(e, "note", -1) == p) return e; map["entries"].push_back({{"note", p}, {"name", s(noteName(p))}, {"outNote", p}}); return map["entries"].back(); };
    connect(m->addAction("Rename..."), &QAction::triggered, this, [this, pitch, entry] {
      auto* d = new QInputDialog(this); d->setAttribute(Qt::WA_DeleteOnClose); d->setLabelText("Name of " + noteName(pitch)); d->setTextValue(rows_[std::max(0, rowOf(pitch))].name);
      connect(d, &QInputDialog::textValueSelected, this, [this, pitch, entry](const QString& n) { editMap("Rename drum", [&](json& map, json&) { entry(map, pitch)["name"] = s(n); }); });
      d->open();
    });
    connect(m->addAction("Mute row"), &QAction::triggered, this, [this, pitch, entry] {
      const std::string tid = js(*s_->track(), "id");
      // the engine has no per-note mute, so the notes themselves carry it; notes muted by hand keep their state
      editMap("Mute drum", [&](json& map, json& j) {
        json& e = entry(map, pitch);
        const bool on = !jv(e, "mute", false);
        e["mute"] = on;
        for (auto& c : arr(*Doc::track(j, tid), "clips")) if (json* src = midiOf(j, js(c, "id"))) for (auto& n : arr(*src, "notes")) {
          if (jv(n, "pitch", -1) != pitch) continue;
          if (on && !jv(n, "muted", false)) { n["muted"] = true; obj(n, "extra")["rowMuted"] = true; }
          else if (!on && jv(jo(n, "extra"), "rowMuted", false)) { n["muted"] = false; n["extra"].erase("rowMuted"); }
        }
      });
    });
    auto shift = [this, pitch](int d) { editMap("Reorder drums", [&](json& map, json&) { json& e = arr(map, "entries"); for (int i = 0; i < int(e.size()); ++i) if (jv(e[i], "note", -1) == pitch) { const int t = i + d; if (t >= 0 && t < int(e.size())) std::swap(e[i], e[t]); return; } }); };
    connect(m->addAction("Move row up"), &QAction::triggered, this, [shift] { shift(-1); });
    connect(m->addAction("Move row down"), &QAction::triggered, this, [shift] { shift(1); });
    connect(m->addAction("Remove row"), &QAction::triggered, this, [this, pitch] { editMap("Remove drum row", [&](json& map, json&) { json& e = arr(map, "entries"); e.erase(std::remove_if(e.begin(), e.end(), [&](const json& x) { return jv(x, "note", -1) == pitch; }), e.end()); }); });
    QMenu* add = m->addMenu("Add row");
    for (int o = 1; o < 8; ++o) { QMenu* so = add->addMenu(QString("Octave %1").arg(o)); for (int k = 0; k < 12; ++k) { const int n = (o + 1) * 12 + k; if (rowOf(n) < 0) connect(so->addAction(noteName(n)), &QAction::triggered, this, [this, n, entry] { editMap("Add drum row", [&](json& map, json&) { entry(map, n); }); }); } }
    m->addSeparator();
    QMenu* maps = m->addMenu("Drum map");
    for (const char* k : {"gm", "pads"}) { const json pre = drumMap(k); connect(maps->addAction("New from " + jq(pre, "name")), &QAction::triggered, this, [this, pre] { const std::string tid = js(*s_->track(), "id"); s_->ctx->doc->edit("Drum map", [&](json& j) { arr(j, "drumMaps").push_back(pre); (*Doc::track(j, tid))["drumMapId"] = pre["id"]; }); }); }
    for (const auto& x : ja(s_->p(), "drumMaps")) connect(maps->addAction(jq(x, "name").replace("&", "&&")), &QAction::triggered, this, [this, id = js(x, "id")] { const std::string tid = js(*s_->track(), "id"); s_->ctx->doc->edit("Drum map", [&](json& j) { (*Doc::track(j, tid))["drumMapId"] = id; }); });
    maps->addSeparator();
    const json kept = presetLibrary("drum maps");
    for (const auto& x : kept) if (!ja(x, "entries").empty()) connect(maps->addAction("Stored: " + jq(x, "name").replace("&", "&&")), &QAction::triggered, this, [this, x] {
      const std::string tid = js(*s_->track(), "id");
      s_->ctx->doc->edit("Drum map", [&](json& j) {
        json k = x;
        json& all = arr(j, "drumMaps");
        const auto same = std::find_if(all.begin(), all.end(), [&](json y) { y.erase("id"); for (auto& e : arr(y, "entries")) e.erase("mute"); return y == x; });  // the song has it already; muted rows are the song's own
        if (same != all.end()) k = *same; else { k["id"] = newId("drm"); all.push_back(k); }
        (*Doc::track(j, tid))["drumMapId"] = k["id"];
      });
    });
    connect(maps->addAction("Store map..."), &QAction::triggered, this, [this] {
      auto* d = new QInputDialog(this); d->setAttribute(Qt::WA_DeleteOnClose); d->setLabelText("Name, for use in other songs. One with the same name is replaced"); d->setTextValue(map() ? jq(*map(), "name") : QString("General MIDI"));
      connect(d, &QInputDialog::textValueSelected, this, [this](const QString& n) {
        if (n.trimmed().isEmpty()) return;
        json k = map() ? *map() : drumMap("gm"), l = presetLibrary("drum maps");
        k["name"] = s(n.trimmed()); k.erase("id");
        for (auto& e : arr(k, "entries")) e.erase("mute");  // that belongs to the song
        l.erase(std::remove_if(l.begin(), l.end(), [&](const json& x) { return js(x, "name") == js(k, "name"); }), l.end());
        l.push_back(k);
        if (QString e; !storePresetLibrary("drum maps", l, &e)) emit s_->ctx->message("The map could not be stored: " + e);
      });
      d->open();
    });
    if (!kept.empty()) { QMenu* del = maps->addMenu("Delete stored map"); for (const auto& x : kept) connect(del->addAction(jq(x, "name").replace("&", "&&")), &QAction::triggered, this, [name = js(x, "name")] { json l = presetLibrary("drum maps"); l.erase(std::remove_if(l.begin(), l.end(), [&](const json& y) { return js(y, "name") == name; }), l.end()); storePresetLibrary("drum maps", l, nullptr); }); }
    m->popup(at);
  }
  void erase(const std::string& id) { s_->edit("Erase notes", [&](json& m) { removeNotes(m, {id}); }, "note.erase"); s_->sel.erase(id); }
  void sound(int p, int v) { if (lastPitch_ >= 0) s_->preview(lastPitch_, 0, false); lastPitch_ = p; s_->preview(p, v, true); }

 private:
  enum Drag { None, Band, Move, Copy, Left, Right, Erasing, Velocity, NoteVelocity, Paint, Wipe, Ramp, Ruler, Hits };
  double zoomY_ = 0, zoomQn_ = 0;
  bool drums_, busy_ = false, moved_ = false;
  double ppq_ = 60, x0_ = 0, rowH_;
  int y0_ = 0, hot_ = -1, lane_ = 0, lastPitch_ = -1;
  std::vector<Row> rows_;
  std::vector<int> index_;
  Drag drag_ = None;
  QPointF press_, now_;
  std::string grab_;
  QString key_;
  Sel before_;
  std::vector<json> copies_;
  QScrollBar *h_, *v_;
};
}  // namespace
View* createNoteView(Session* s, bool drums, QWidget* p) { return new NoteView(s, drums, p); }
}  // namespace tram::ed
