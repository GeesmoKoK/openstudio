#include "ui/mixer/mixer_ops.h"
#include "view.h"
#include <QAction>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>
#include "ui/theme.h"

namespace tram::arrange {
double projectEnd(const json& p, const TimeMap& m) {
  double e = 0;
  for (const json& t : jx::arr(p, "tracks")) for (const json& c : jx::arr(t, "clips")) e = std::max(e, ops::q1(c, m));
  return e;
}

ArrangeView::ArrangeView(ArrangeState* st, QWidget* parent) : QWidget(parent), s(st) {
  hbar = new QScrollBar(Qt::Horizontal);
  vbar = new QScrollBar(Qt::Vertical);
  canvas = new Canvas(this);
  list = new TrackList(this);
  globals = new GlobalLanes(this, false);
  globalHeads = new GlobalLanes(this, true);
  overview = new Overview(this);

  auto* left = heads = new QWidget;
  auto* right = new QWidget;
  auto* lv = new QVBoxLayout(left);
  auto* rv = new QVBoxLayout(right);
  for (QVBoxLayout* l : {lv, rv}) { l->setContentsMargins(0, 0, 0, 0); l->setSpacing(0); }
  auto button = [this](const QString& text, const QString& cmd, const QString& tip) {
    auto* b = new QPushButton(text);
    b->setFlat(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setToolTip(tip);
    b->setAccessibleName(tip);
    b->setFixedHeight(22);
    connect(b, &QPushButton::clicked, this, [this, cmd] { s->ctx->run(cmd); });
    return b;
  };
  auto* head = new QWidget;
  head->setFixedHeight(overview->height());
  auto* hh = new QHBoxLayout(head);
  hh->setContentsMargins(6, 0, 6, 0);
  auto* add = new QPushButton(tr("+ Track"));
  add->setFocusPolicy(Qt::NoFocus);
  connect(add, &QPushButton::clicked, this, [this, add] { menu({"track.addMany", "track.addAudio", "track.addInstrument", "track.addFolder", "-", "track.addBus", "track.addFx", "track.addVca"}, add->mapToGlobal(QPoint(0, add->height()))); });
  hh->addWidget(add);
  auto* which = new QPushButton(tr("List"));
  which->setFocusPolicy(Qt::NoFocus);
  which->setToolTip(tr("Track list: show and hide tracks"));
  which->setAccessibleName(which->toolTip());
  connect(which, &QPushButton::clicked, this, [this] { s->ctx->run("track.list"); });
  hh->addWidget(which);
  hh->addStretch();
  auto* lanes = new QPushButton(tr("Global tracks"));
  lanes->setFocusPolicy(Qt::NoFocus);
  connect(lanes, &QPushButton::clicked, this, [this, lanes] { menu({"view.global.markers", "view.global.arranger", "view.global.chords", "view.global.key", "view.global.tempo", "view.global.signature", "view.global.lyrics"}, lanes->mapToGlobal(QPoint(0, lanes->height()))); });
  hh->addWidget(lanes);
  auto* foot = new QWidget;
  hbar->setFixedHeight(17);
  foot->setFixedHeight(17);  // as tall as the scroll bar beside it
  foot->setStyleSheet("QPushButton { padding: 0 6px; border: none; background: transparent; }");
  auto* fh = new QHBoxLayout(foot);
  fh->setContentsMargins(4, 0, 4, 0);
  fh->setSpacing(2);
  for (QPushButton* b : {button("-", "view.zoomOut", tr("Zoom out")), button("+", "view.zoomIn", tr("Zoom in"))}) { b->setFixedSize(24, foot->height()); fh->addWidget(b); }
  auto* fit = button(tr("Fit"), "view.zoomFit", tr("Zoom to the whole session"));
  fit->setFixedHeight(foot->height());
  fh->addWidget(fit);
  auto* fx = button(tr("Inserts"), "inserts.toggle", tr("Turn all inserts off, and back to what they were"));
  fx->setObjectName("allInserts");
  fx->setFixedHeight(foot->height());
  fx->setCheckable(true);
  fx->setStyleSheet("QPushButton { background: transparent; color: " + theme::text.name() + "; } QPushButton:!checked { color: " + theme::accent.name() + "; font-weight: bold; }");
  auto lit = [this, fx] { const bool on = !ops::insertsOff(s->p()); fx->setChecked(on); fx->setText(on ? tr("Inserts") : tr("Inserts off")); };
  connect(fx, &QPushButton::clicked, this, lit);
  connect(s->ctx->doc, &Doc::changed, this, lit);
  lit();
  fh->addWidget(fx);
  fh->addStretch();
  lv->setContentsMargins(0, 3, 0, 3);
  head->setFixedHeight(overview->height() - 3);
  lv->addWidget(head);
  lv->addWidget(globalHeads);
  lv->addWidget(list, 1);
  lv->addWidget(foot);
  rv->addWidget(overview);
  rv->addWidget(globals);
  rv->addWidget(canvas, 1);
  rv->addWidget(hbar);
  auto* split = new QSplitter;
  split->addWidget(left);
  split->addWidget(right);
  split->setStretchFactor(1, 1);
  split->setSizes({286, 1000});
  split->setHandleWidth(6);
  split->setChildrenCollapsible(false);
  left->setMinimumWidth(188);
  auto* h = new QHBoxLayout(this);
  h->setContentsMargins(0, 0, 0, 0);
  h->setSpacing(0);
  h->addWidget(split, 1);
  h->addWidget(vbar);

  connect(s->ctx->doc, &Doc::changed, this, [this] { layoutRows(); sync(); });
  connect(s, &ArrangeState::viewChanged, this, &ArrangeView::sync);
  connect(s, &ArrangeState::filterChanged, this, [this] { layoutRows(); sync(); canvas->update(); });
  connect(hbar, &QScrollBar::valueChanged, this, [this](int x) { if (!syncing_) s->scrollTo(x / 8., s->y0); });
  connect(vbar, &QScrollBar::valueChanged, this, [this](int y) { if (!syncing_) s->scrollTo(s->x0, y); });
  connect(s, &ArrangeState::ticked, this, [this] {
    if (!s->follow || !s->playing || canvas->dragging() || globals->dragging()) return;
    if (s->followMode) {
      const double left = std::max(0.0, s->posQn - canvas->width() * (s->followMode == 1 ? .5 : .08) / s->pxQn);
      if (std::abs(left - s->x0) * s->pxQn >= .5) s->scrollTo(left, s->y0);
      return;
    }
    const double x = s->x(s->posQn);
    if (x > canvas->width() * .9 || x < 0) s->scrollTo(s->posQn - canvas->width() * .08 / s->pxQn, s->y0);
  });
  auto cmd = [this](const char* id, const QString& t, const char* key, std::function<void()> fn) { s->ctx->add({id, "View", t, QKeySequence(QString::fromLatin1(key)), std::move(fn)}); };
  cmd("view.zoomFit", tr("Zoom to the whole session"), "Shift+F", [this] { zoomToFit(); });
  cmd("view.zoomSelection", tr("Zoom to the selection"), "Shift+S", [this] { zoomToSelection(); });
  cmd("view.zoomLoop", tr("Zoom to the loop"), "Shift+L", [this] { zoomToLoop(); });
  layoutRows();
  QTimer::singleShot(0, this, [this] { sync(); });
}

void ArrangeView::layoutRows() {
  rows.clear();
  int y = 0;
  const json& p = s->p();
  QHash<QString, int> depth;
  QSet<QString> closed;
  const bool some = !s->trackFilter().isEmpty();
  const ops::Ids show = s->filtered(), found = some ? ops::named(p, s->trackFilter()) : ops::Ids{};
  for (const json& t : jx::arr(p, "tracks")) {
    const std::string id = jx::s(t, "id");
    const QString qid = QString::fromStdString(id), up = jx::q(t, "parentId");
    const int d = up.isEmpty() ? 0 : depth.value(up, 0) + 1;
    depth[qid] = d;
    const bool hiddenByFolder = !up.isEmpty() && closed.contains(up);
    if (hiddenByFolder || jx::b(t, "hidden") || jx::s(t, "folderCompact") == "COLLAPSED") closed.insert(qid);
    if (some ? !show.contains(qid) || s->away().count(id) || (hiddenByFolder && !found.contains(qid)) : hiddenByFolder || jx::b(t, "hidden")) continue;  // a name that matches is shown even in a closed folder
    const int h = std::clamp(qRound(jx::d(t, "height", 76)), 28, 400);
    rows.push_back({Row::Track, id, -1, y, h, d});
    y += h;
    if (jx::b(jx::at(t, "extra"), "layersOpen"))
      for (size_t i = 0; i < jx::arr(t, "lanes").size(); ++i) { rows.push_back({Row::Layer, id, int(i), y, 40, d}); y += 40; }
    const json& a = jx::arr(t, "automation");
    for (size_t i = 0; i < a.size(); ++i) if (jx::b(a[i], "visible")) { const int ah = std::clamp(int(jx::d(a[i], "height", 60)), 30, 300); rows.push_back({Row::Auto, id, int(i), y, ah, d}); y += ah; }
  }
  totalH = y;
}
int ArrangeView::rowAt(int y) const {
  for (size_t i = 0; i < rows.size(); ++i) if (y >= rows[i].y && y < rows[i].y + rows[i].h) return int(i);
  return -1;
}
QRectF ArrangeView::clipRect(const QString& id) const {
  const json* t = nullptr;
  const json* c = ops::findClip(s->p(), id.toStdString(), &t);
  if (!c) return {};
  const int lane = jx::i(*c, "lane", -1);
  for (const Row& r : rows)
    if (r.track == jx::s(*t, "id") && (lane < 0 ? r.kind == Row::Track : r.kind == Row::Layer && r.index == lane)) {
      const double a = s->x(ops::q0(*c, s->tm()));
      return {a, double(r.y - s->y0 + 1), s->x(ops::q1(*c, s->tm())) - a, double(r.h - 3)};
    }
  return {};
}
void ArrangeView::sync() {
  syncing_ = true;
  const double span = std::max(projectEnd(s->p(), s->tm()) + 64, s->x0 + canvas->width() / s->pxQn);
  hbar->setRange(0, int(std::min(2e9, (span - canvas->width() / s->pxQn) * 8)));
  hbar->setPageStep(std::max(1, int(canvas->width() / s->pxQn * 8)));
  hbar->setSingleStep(std::max(1, int(320 / s->pxQn)));
  hbar->setValue(int(s->x0 * 8));
  const int maxY = std::max(0, totalH + 80 - canvas->height());
  if (s->y0 > maxY && canvas->height() > 40) s->y0 = maxY;
  vbar->setRange(0, maxY);
  vbar->setPageStep(canvas->height());
  vbar->setSingleStep(24);
  vbar->setValue(s->y0);
  syncing_ = false;
  list->update();
  globals->update();
  overview->update();
  canvas->update();
}
void ArrangeView::zoomToFit() {
  const double e = projectEnd(s->p(), s->tm());
  s->pxQn = std::clamp((canvas->width() - 40) / std::max(16.0, e), .05, 4000.0);
  s->scrollTo(0, 0);
}
void ArrangeView::zoomToSelection() {
  double a = s->range.a, b = s->range.b;
  if (!s->range.valid()) {
    a = 1e18; b = 0;
    for (const QString& id : s->ctx->clips) if (const json* c = ops::findClip(s->p(), id.toStdString())) { a = std::min(a, ops::q0(*c, s->tm())); b = std::max(b, ops::q1(*c, s->tm())); }
  }
  zoomTo(a, b);
}
void ArrangeView::zoomToLoop() {
  const json& l = jx::at(s->p(), "loop");
  if (!l.is_object()) return;
  auto at = [&](const char* k) { return jx::s(l, "timeBase", "TIME") == "BEATS" ? jx::d(l, k) : s->tm().qn(jx::d(l, k)); };
  zoomTo(at("start"), at("end"));
}
void ArrangeView::zoomTo(double a, double b) {
  if (b <= a) return;
  s->pxQn = std::clamp((canvas->width() - 80) / (b - a), .05, 4000.0);
  s->scrollTo(a - 40 / s->pxQn, s->y0);
}
void ArrangeView::menu(const QStringList& ids, const QPoint& at) {
  QMenu m(this);
  for (const QString& id : ids) {
    if (id == "-") { m.addSeparator(); continue; }
    if (id == "tool.*") {
      QMenu* t = m.addMenu(tr("Tool"));
      for (const char* n : {"tool.arrow", "tool.range", "tool.split", "tool.erase", "tool.paint", "tool.mute", "tool.bend", "tool.listen", "arrow.smart"}) {
        QAction* a = t->addAction(s->ctx->commands.value(n).title);
        a->setShortcut(s->ctx->commands.value(n).key);
        a->setCheckable(true); a->setChecked(s->checks.value(n)());
        connect(a, &QAction::triggered, this, [this, n] { s->ctx->run(n); });
      }
      continue;
    }
    const auto it = s->ctx->commands.constFind(id);
    if (it == s->ctx->commands.cend()) continue;
    QAction* a = m.addAction(it->title);
    a->setShortcut(it->key);
    if (auto c = s->checks.constFind(id); c != s->checks.cend()) { a->setCheckable(true); a->setChecked((*c)()); }
    connect(a, &QAction::triggered, this, [this, id] { s->ctx->run(id); });
  }
  m.exec(at);
}

bool ArrangeView::acceptsDrop(const QMimeData* m) const { return m->hasUrls() || m->hasFormat("application/x-openstudio-item"); }
void ArrangeView::dropData(const QMimeData* m, const std::string& track, double q, const QString& over, Qt::KeyboardModifiers mods) {
  const QString id = QString::fromStdString(track);
  ops::Ids swap;  // Alt over an event: other audio for it and for the rest of the selection; with Ctrl, for all that use its file
  if (const json* c = mods & Qt::AltModifier ? ops::findClip(s->p(), over.toStdString()) : nullptr; c && !ops::isMidi(*c)) {
    const json* t = ops::activeTake(*c);
    const std::string media = t ? jx::s(jx::at(*t, "source"), "mediaId") : "";
    if (mods & Qt::ControlModifier && !media.empty()) {
      for (const json& k : jx::arr(s->p(), "tracks")) for (const json& e : jx::arr(k, "clips")) if (const json* x = ops::activeTake(e); x && jx::s(jx::at(*x, "source"), "mediaId") == media) swap.insert(jx::q(e, "id"));
    } else if (s->ctx->clips.contains(over)) swap = s->ctx->clips;
    else swap = {over};
  }
  if (m->hasFormat("application/x-openstudio-item")) {
    const json j = json::parse(m->data("application/x-openstudio-item").toStdString(), nullptr, false);
    const std::string type = jx::s(j, "type");
    if (type == "insert") {
      const std::string from = jx::s(j, "track"), fx = jx::s(j, "fx");
      const json *a = Doc::track(s->p(), from), *b = Doc::track(s->p(), track), *x = a ? mix::slot(*a, fx) : nullptr;
      if (!x || !b || jx::s(*b, "kind") == "VCA" || (jx::b(jx::at(*x, "extra"), "instrument") && jx::s(*b, "kind") != "INSTRUMENT")) return;
      s->ctx->doc->edit(tr("Copy insert"), [&](json& p) { mix::copyInsert(p, from, fx, track); });
    } else if (type == "source" && !swap.isEmpty()) s->replaceAudio(swap, {}, jx::s(j, "id"));
    else if (type == "plugin") s->addPlugin(jx::q(j, "id"), jx::q(j, "name"), jx::b(j, "instrument"), jx::q(j, "format"), id);
    else if (type == "source") {  // pool item
      const json* src = s->source(jx::s(j, "id"));
      if (!src) return;
      const double len = jx::d(*src, "sampleRate") > 0 ? jx::d(*src, "lengthFrames") / jx::d(*src, "sampleRate") : 1;
      ops::Ids made;
      const std::string sid = jx::s(*src, "id"), name = jx::s(*src, "name");
      s->ctx->doc->edit(tr("Insert from pool"), [&](json& p) {
        json* t = Doc::track(p, track);
        if (!t || jx::s(*t, "kind", "AUDIO") != "AUDIO") {
          json n = ops::newTrack("AUDIO", QString::fromStdString(name), int(jx::arr(p, "tracks").size()));
          const std::string nid = n["id"];
          ops::insertTrack(p, std::move(n), track);
          t = Doc::track(p, nid);
        }
        json c = ops::newAudioClip(sid, s->tm().sec(q), len, name);
        made.insert(jx::q(c, "id"));
        jx::arr(*t, "clips").push_back(std::move(c));
        ops::resolveOverlaps(p, made, s->autoCrossfade, s->tm());
      });
      s->ctx->select(s->ctx->tracks, made);
    }
    return;
  }
  QStringList audio, other;
  for (const QUrl& u : m->urls()) {
    const QString f = u.toLocalFile();
    static const QStringList ext{"wav", "aif", "aiff", "flac", "mp3", "ogg", "w64", "rf64"};
    (ext.contains(f.section('.', -1).toLower()) ? audio : other) << f;
  }
  if (!audio.isEmpty() && !swap.isEmpty()) s->replaceAudio(swap, audio[0]);
  else if (!audio.isEmpty()) s->importAudio(audio, id, q);
  if (s->openFile) for (const QString& f : other) s->openFile(f);
}
}  // namespace tram::arrange
