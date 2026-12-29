#include "pattern.h"

#include <QMenu>
#include <QMouseEvent>
#include <random>
#include "session.h"

namespace tram::ed {
using namespace tram::ui;
const json& patternOf(const json& m) { return jo(jo(m, "extra"), "pattern"); }
bool hasPattern(const json& m) { return !ja(patternOf(m), "variations").empty(); }
json newPattern(int steps, double stepQn, const std::vector<std::pair<int, std::string>>& rows) {
  json r = json::array();
  for (auto& [p, n] : rows) r.push_back({{"pitch", p}, {"name", n}, {"mute", false}, {"cells", std::vector<json>(size_t(steps), nullptr)}});
  return {{"steps", steps}, {"stepQn", stepQn}, {"swing", 0.0}, {"seed", 1}, {"active", 0}, {"chain", {0}}, {"variations", json::array({{{"name", "A"}, {"rows", r}}})}};
}
const json& activeVariation(const json& p) { const json& v = ja(p, "variations"); return v[std::clamp(jv(p, "active", 0), 0, int(v.size()) - 1)]; }
json& activeVariation(json& p) { return const_cast<json&>(activeVariation(std::as_const(p))); }
json patternFromNotes(const json& m, double step) {
  std::map<int, std::vector<const json*>, std::greater<>> by;
  double end = 0;
  for (const auto& n : ja(m, "notes")) { by[jv(n, "pitch", 60)].push_back(&n); end = std::max(end, jv(n, "startQn", 0.0) + step); }
  int steps = 16;
  while (steps * step < end - 1e-6 && steps < 128) steps *= 2;
  std::vector<std::pair<int, std::string>> rows;
  for (auto& [p, l] : by) rows.push_back({p, s(noteName(p))});
  if (rows.empty()) for (int p : {42, 38, 36}) rows.push_back({p, s(noteName(p))});
  json pat = newPattern(steps, step, rows);
  for (auto& r : activeVariation(pat)["rows"]) for (const json* n : by[r["pitch"]]) {
    const int k = int(std::lround(jv(*n, "startQn", 0.0) / step));
    if (k < steps) r["cells"][size_t(k)] = {{"vel", jv(*n, "velocity", 100)}, {"prob", 100}, {"rep", 1}, {"len", std::clamp(jv(*n, "lengthQn", step) / step, .1, 16.0)}};
  }
  return pat;
}
json expandPattern(const json& p, double length) {
  json out = json::array();
  const json &vars = ja(p, "variations"), &chain = ja(p, "chain");
  if (vars.empty()) return out;
  const int steps = std::max(1, jv(p, "steps", 16)), seed = jv(p, "seed", 1);
  const double step = std::max(1.0 / 64, jv(p, "stepQn", .25)), L = steps * step, swing = jv(p, "swing", 0.0);
  const int passes = int(std::ceil(length / L - 1e-9));
  for (int pass = 0; pass < passes; ++pass) {
    const int vi = chain.empty() ? jv(p, "active", 0) : chain[size_t(pass) % chain.size()].get<int>();
    const json& rows = ja(vars[size_t(std::clamp(vi, 0, int(vars.size()) - 1))], "rows");
    for (size_t r = 0; r < rows.size(); ++r) {
      if (jv(rows[r], "mute", false)) continue;
      const json& cells = ja(rows[r], "cells");
      for (int k = 0; k < std::min(steps, int(cells.size())); ++k) {
        const json& c = cells[size_t(k)];
        if (!c.is_object()) continue;
        std::seed_seq sq{seed, pass, int(r), k};
        std::mt19937 rng(sq);
        if (int(rng() % 100) >= jv(c, "prob", 100)) continue;
        const int rep = std::clamp(jv(c, "rep", 1), 1, 8);
        const double at = pass * L + k * step + (k & 1 ? swing * step / 3 : 0), len = jv(c, "len", 1.0) * step;
        for (int i = 0; i < rep; ++i) {
          const double t = at + i * step / rep;
          if (t >= length - 1e-9) break;
          // stable ids: the same hit keeps its id across expansions
          out.push_back({{"id", "pt" + std::to_string(pass) + "_" + std::to_string(r) + "_" + std::to_string(k) + "_" + std::to_string(i)}, {"pitch", jv(rows[r], "pitch", 60)}, {"velocity", std::clamp(jv(c, "vel", 100), 1, 127)}, {"startQn", t}, {"lengthQn", rep > 1 ? step / rep * .9 : len}});
        }
      }
    }
  }
  return out;
}
void applyPattern(json& m, double length) { m["notes"] = expandPattern(patternOf(m), length); m["lengthQn"] = std::max(length, 1e-3); }

namespace {
class PatternView : public View {
 public:
  PatternView(Session* s, QWidget* p) : View(s, p) { setObjectName("patternView"); setMinimumSize(300, 160); setAccessibleName(QObject::tr("Pattern editor")); }
  void opened() override { row_ = 0; top_ = 0; update(); }
  QPointF pointAt(double step, int row) const override { return {kHead + (step + .5) * cw(), kTop + (row - top_ + .5) * kH}; }
  QRectF laneArea(int) const override { return prop(); }

 protected:
  static constexpr int kHead = 130, kTop = 30, kH = 24, kProp = 92;
  const json* pat() const { const json* m = s_->source(); return m && hasPattern(*m) ? &patternOf(*m) : nullptr; }
  int steps() const { return pat() ? std::max(1, jv(*pat(), "steps", 16)) : 16; }
  double cw() const { return std::max(10.0, (width() - kHead - 8.0) / steps()); }
  const json& rows() const { return ja(activeVariation(*pat()), "rows"); }
  QRectF prop() const { return {double(kHead), double(height() - kProp + 6), cw() * steps(), kProp - 12.0}; }
  static constexpr const char* kProps[4] = {"vel", "prob", "rep", "len"};
  static constexpr const char* kNames[4] = {"Velocity", "Chance", "Repeats", "Length"};
  static double propMax(int i) { return i == 0 ? 127 : i == 1 ? 100 : i == 2 ? 8 : 4; }
  static double propDef(int i) { return i < 2 ? 100 : 1; }

  void editPattern(const QString& name, const std::function<void(json&)>& fn, const QString& key = {}) {
    const json* c = s_->clipJson();
    const double len = clipLengthQn(s_->ctx, *c) + jv(*activeTake(*c), "startOffset", 0.0);
    s_->edit(name, [&](json& m) { fn(m["extra"]["pattern"]); applyPattern(m, len); }, key);
  }
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.fillRect(rect(), theme::bg);
    if (!pat()) { g.setPen(theme::dim); g.drawText(rect(), Qt::AlignCenter, s_->source() ? QObject::tr("No pattern in this event yet.\nUse New pattern, or From notes to turn its notes into steps.") : QObject::tr("Open an event with notes to program a pattern")); return; }
    const json& p = *pat();
    // variation tabs; the chain says which one plays on each pass
    double x = 6;
    const json& vars = ja(p, "variations");
    tabs_.clear();
    for (size_t i = 0; i < vars.size(); ++i) {
      const QRectF r(x, 5, 26, 20);
      const bool on = int(i) == jv(p, "active", 0);
      g.setPen(Qt::NoPen); g.setBrush(on ? theme::accent : theme::raised); g.drawRoundedRect(r, 3, 3);
      g.setPen(on ? theme::line : theme::text); g.drawText(r, Qt::AlignCenter, jq(vars[i], "name"));
      tabs_.push_back(r); x += 30;
    }
    const json* c = s_->clipJson();
    const double L = steps() * jv(p, "stepQn", .25), clipL = clipLengthQn(s_->ctx, *c);
    QStringList ch; for (const auto& i : ja(p, "chain")) ch << jq(vars[size_t(std::clamp(i.get<int>(), 0, int(vars.size()) - 1))], "name");
    g.setPen(theme::dim); g.drawText(QRectF(std::max(x + 8, double(kHead)), 5, width(), 20), Qt::AlignVCenter, QObject::tr("Plays %1    %2 passes in this event").arg(ch.join(" > ")).arg(std::ceil(clipL / L - 1e-9)));

    const QColor col = colorOf(*s_->track());
    const double w = cw();
    const int perBeat = std::max(1, int(std::lround(1 / jv(p, "stepQn", .25))));
    const double pos = std::fmod(s_->playQn - s_->origin(), L);
    const int now = s_->playQn > s_->origin() && s_->playQn < s_->origin() + clipL ? int(pos / jv(p, "stepQn", .25)) : -1;
    g.save();
    g.setClipRect(QRectF(0, kTop, width(), height() - kTop - kProp));
    for (int i = top_; i < int(rows().size()); ++i) {
      const json& r = rows()[size_t(i)];
      const double y = kTop + (i - top_) * kH;
      g.setPen(Qt::NoPen); g.setBrush(i == row_ ? theme::raised.lighter(118) : theme::panel); g.drawRoundedRect(QRectF(4, y + 1, kHead - 10, kH - 2), 3, 3);
      const bool mute = jv(r, "mute", false);
      g.setBrush(mute ? theme::mute : theme::meter); g.drawEllipse(QPointF(14, y + kH / 2.0), 4, 4);
      g.setPen(mute ? theme::dim : theme::text);
      g.drawText(QRectF(24, y, kHead - 34, kH), Qt::AlignVCenter, g.fontMetrics().elidedText(jq(r, "name"), Qt::ElideRight, kHead - 36));
      const json& cells = ja(r, "cells");
      for (int k = 0; k < steps(); ++k) {
        const QRectF b(kHead + k * w + 1.5, y + 2, w - 3, kH - 4);
        g.setPen(Qt::NoPen);
        g.setBrush(k == now ? theme::raised.lighter(140) : (k / perBeat) & 1 ? theme::panel : theme::raised.darker(112));
        g.drawRoundedRect(b, 3, 3);
        const json& cell = k < int(cells.size()) ? cells[size_t(k)] : json();
        if (!cell.is_object()) continue;
        const double v = jv(cell, "vel", 100) / 127.0, pr = jv(cell, "prob", 100) / 100.0;
        const int rep = std::max(1, jv(cell, "rep", 1));
        QColor cc = mute ? theme::dim : col; cc.setAlphaF(float(.35 + .65 * pr));
        // filled from the bottom by velocity, sliced by repeats, notched corner when it may not play
        const double h = b.height() * (.3 + .7 * v), sw = b.width() / rep;
        for (int n = 0; n < rep; ++n) { QRectF q(b.x() + n * sw, b.bottom() - h, sw - (rep > 1 ? 1.5 : 0), h); g.setBrush(cc); g.drawRoundedRect(q, 2, 2); }
        if (pr < 1) { g.setBrush(theme::bg); g.drawPolygon(QPolygonF({b.topRight(), b.topRight() - QPointF(7, 0), b.topRight() + QPointF(0, 7)})); }
      }
    }
    g.restore();
    // property bars of the chosen row
    const QRectF pr = prop();
    g.fillRect(QRectF(0, height() - kProp, width(), kProp), theme::panel);
    for (int i = 0; i < 4; ++i) { g.setPen(i == prop_ ? theme::accent : theme::dim); g.drawText(QRectF(10, pr.y() + i * 19, kHead - 16, 18), Qt::AlignVCenter, tl(kNames[i])); }
    if (row_ < int(rows().size())) {
      const json& cells = ja(rows()[size_t(row_)], "cells");
      for (int k = 0; k < steps(); ++k) {
        const QRectF b(kHead + k * w + 1.5, pr.y(), w - 3, pr.height());
        g.setPen(Qt::NoPen); g.setBrush(theme::bg); g.drawRect(b);
        const json& cell = k < int(cells.size()) ? cells[size_t(k)] : json();
        if (!cell.is_object()) continue;
        const double v = jv(cell, kProps[prop_], propDef(prop_)), h = b.height() * std::min(1.0, v / propMax(prop_));
        g.setBrush(theme::accent); g.drawRect(QRectF(b.x(), b.bottom() - h, b.width(), h));
        if (w > 22) { g.setPen(theme::text); g.drawText(b, Qt::AlignTop | Qt::AlignHCenter, prop_ == 3 ? QString::number(v, 'g', 2) : QString::number(int(v))); }
      }
    }
  }
  int stepAt(double x) const { const int k = int((x - kHead) / cw()); return x >= kHead && k < steps() ? k : -1; }
  int rowAt(double y) const { const int r = int((y - kTop) / kH) + top_; return y >= kTop && y < height() - kProp && r < int(rows().size()) ? r : -1; }
  void setCell(int r, int k, bool on) {
    editPattern(on ? "Add step" : "Remove step", [&](json& p) {
      json& c = activeVariation(p)["rows"][size_t(r)]["cells"];
      while (int(c.size()) <= k) c.push_back(nullptr);
      if (!on) c[size_t(k)] = nullptr;
      else if (!c[size_t(k)].is_object()) c[size_t(k)] = {{"vel", s_->velocity}, {"prob", 100}, {"rep", 1}, {"len", 1.0}};
    }, "pattern.paint");
  }
  void setProp(QPointF pt) {
    const int k = stepAt(pt.x());
    const QRectF pr = prop();
    if (k < 0 || row_ >= int(rows().size())) return;
    double v = std::clamp((pr.bottom() - pt.y()) / pr.height(), 0.0, 1.0) * propMax(prop_);
    v = prop_ == 3 ? std::max(.1, std::round(v * 10) / 10) : std::max(prop_ == 1 ? 0.0 : 1.0, std::round(v));
    editPattern(QString("Step ") + QString(kNames[prop_]).toLower(), [&](json& p) { json& c = activeVariation(p)["rows"][size_t(row_)]["cells"]; if (k < int(c.size()) && c[size_t(k)].is_object()) { if (prop_ == 3) c[size_t(k)][kProps[3]] = v; else c[size_t(k)][kProps[prop_]] = int(v); } }, "pattern.prop");
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (!pat()) return;
    const QPointF p = e->position();
    mode_ = 0;
    if (p.y() < kTop) { for (size_t i = 0; i < tabs_.size(); ++i) if (tabs_[i].contains(p)) editPattern("Pick variation", [&](json& x) { x["active"] = i; if (ja(x, "chain").size() <= 1) x["chain"] = {i}; }); return; }
    if (p.y() > height() - kProp) {
      if (p.x() < kHead) prop_ = std::clamp(int((p.y() - prop().y()) / 19), 0, 3);
      else { mode_ = 3; setProp(p); }
      update();
      return;
    }
    const int r = rowAt(p.y()), k = stepAt(p.x());
    if (r < 0) return;
    row_ = r;
    if (p.x() < 22) { editPattern("Mute row", [&](json& x) { json& w = activeVariation(x)["rows"][size_t(r)]; w["mute"] = !jv(w, "mute", false); }); return; }
    if (k < 0) { if (e->button() == Qt::RightButton) rowMenu(r, e->globalPosition().toPoint()); else { s_->preview(jv(rows()[size_t(r)], "pitch", 60), 100, true); s_->preview(jv(rows()[size_t(r)], "pitch", 60), 0, false); } update(); return; }
    const json& c = ja(rows()[size_t(r)], "cells");
    const bool on = k < int(c.size()) && c[size_t(k)].is_object();
    mode_ = on || e->button() == Qt::RightButton ? 2 : 1;
    setCell(r, k, mode_ == 1);
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!mode_ || !pat()) return;
    if (mode_ == 3) { setProp(e->position()); return; }
    const int r = rowAt(e->position().y()), k = stepAt(e->position().x());
    if (r >= 0 && k >= 0) setCell(r, k, mode_ == 1);
  }
  void mouseReleaseEvent(QMouseEvent*) override { mode_ = 0; s_->ctx->doc->endMerge(); }
  void wheelEvent(QWheelEvent* e) override { if (pat()) { top_ = std::clamp(top_ - (e->angleDelta().y() > 0 ? 1 : -1), 0, std::max(0, int(rows().size()) - 3)); update(); } }
  void rowMenu(int r, QPoint at) {
    auto* m = new QMenu(this); m->setAttribute(Qt::WA_DeleteOnClose);
    auto act = [&](const QString& n, std::function<void(json& rows, json& pattern)> fn) { connect(m->addAction(tl(n)), &QAction::triggered, this, [this, n, fn] { editPattern(n, [&](json& p) { fn(activeVariation(p)["rows"], p); }); }); };
    act("Clear row", [r](json& x, json&) { for (auto& c : x[size_t(r)]["cells"]) c = nullptr; });
    for (int d : {2, 4}) act(QObject::tr("Fill every %1 steps").arg(d), [r, d, v = s_->velocity](json& x, json& p) { json& c = x[size_t(r)]["cells"]; c = std::vector<json>(size_t(jv(p, "steps", 16)), nullptr); for (size_t k = 0; k < c.size(); k += size_t(d)) c[k] = {{"vel", v}, {"prob", 100}, {"rep", 1}, {"len", 1.0}}; });
    act("Rotate right", [r](json& x, json&) { json& c = x[size_t(r)]["cells"]; if (!c.empty()) std::rotate(c.begin(), c.end() - 1, c.end()); });
    act("Rotate left", [r](json& x, json&) { json& c = x[size_t(r)]["cells"]; if (!c.empty()) std::rotate(c.begin(), c.begin() + 1, c.end()); });
    act("Remove row", [r](json&, json& p) { for (auto& v : p["variations"]) if (v["rows"].size() > 1 && size_t(r) < v["rows"].size()) v["rows"].erase(size_t(r)); });
    auto addRow = [](int pitch, const std::string& name) { return [pitch, name](json&, json& p) { for (auto& v : p["variations"]) { json& w = v["rows"]; size_t i = 0; while (i < w.size() && jv(w[i], "pitch", 0) > pitch) ++i; if (i < w.size() && jv(w[i], "pitch", 0) == pitch) continue; w.insert(w.begin() + long(i), {{"pitch", pitch}, {"name", name}, {"mute", false}, {"cells", std::vector<json>(size_t(jv(p, "steps", 16)), nullptr)}}); } }; };
    QMenu* add = m->addMenu(QObject::tr("Add row"));
    QMenu* main = m;
    m = add;
    for (const auto& en : drumMap("gm")["entries"]) act(jq(en, "name"), addRow(jv(en, "note", 36), js(en, "name")));
    add->addSeparator();
    for (int o = 2; o < 7; ++o) { m = add->addMenu(QObject::tr("Octave %1").arg(o)); for (int k = 0; k < 12; ++k) act(noteName((o + 1) * 12 + k), addRow((o + 1) * 12 + k, s(noteName((o + 1) * 12 + k)))); }
    main->popup(at);
  }

 private:
  int row_ = 0, top_ = 0, prop_ = 0, mode_ = 0;
  std::vector<QRectF> tabs_;
};
}  // namespace
View* createPatternView(Session* s, QWidget* p) { return new PatternView(s, p); }
}  // namespace tram::ed
