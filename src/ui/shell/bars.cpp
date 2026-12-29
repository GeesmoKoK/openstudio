// Toolbar and transport bar.
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QToolBar>
#include <cmath>
#include "icons.h"
#include "shell.h"
#include "ui/theme.h"
namespace tram::ui { int peakHold(); }  // mixer/controls.h, whose names would hide those of this file

namespace tram::shell {
using namespace theme;

CommandButton::CommandButton(ArrangeState* s, const QString& id, const QString& ic, QWidget* parent) : QToolButton(parent), s_(s), id_(id) {
  const bool tool = id.startsWith("tool.");
  if (tool) setObjectName("tool");
  setIcon(shell::icon(ic, id == "transport.play" ? Always : tool || id == "transport.record" ? Solid : Tint));
  setIconSize({20, 20});
  setFocusPolicy(Qt::NoFocus);
  setCheckable(s->checks.contains(id));
  connect(this, &QToolButton::clicked, this, [this] { s_->ctx->run(id_); refresh(); });
  connect(s->ctx, &AppContext::toolChanged, this, &CommandButton::refresh);
  connect(s->ctx, &AppContext::commandsChanged, this, &CommandButton::refresh);
  connect(s, &ArrangeState::flagsChanged, this, &CommandButton::refresh);
  connect(s->ctx->doc, &Doc::changed, this, &CommandButton::refresh);
  if (id.startsWith("transport.")) connect(s, &ArrangeState::ticked, this, &CommandButton::refresh);
  refresh();
}
bool CommandButton::second() const {
  static const char* tools[] = {"arrow", "range", "split", "erase", "paint", "mute", "bend", "listen"};
  return id_.startsWith("tool.") && id_.mid(5) == tools[s_->ctx->secondTool];
}
void CommandButton::paintEvent(QPaintEvent* e) {
  QToolButton::paintEvent(e);
  if (!second()) return;
  QPainter g(this);
  g.setRenderHint(QPainter::Antialiasing);
  g.setPen(Qt::NoPen); g.setBrush(isChecked() ? theme::text : theme::accent);
  g.drawPolygon(QPolygonF{{width() - 9., height() - 3.}, {width() - 3., height() - 9.}, {width() - 3., height() - 3.}});
}
void CommandButton::refresh() {
  if (const auto c = s_->checks.constFind(id_); c != s_->checks.cend()) { if (!isCheckable()) setCheckable(true); setChecked((*c)()); }
  const auto it = s_->ctx->commands.constFind(id_);
  if (it == s_->ctx->commands.cend()) return;
  const QString k = it->key.toString(QKeySequence::NativeText), tip = (k.isEmpty() ? it->title : it->title + "  (" + k + ")") + (id_ == "transport.metronome" ? tr(". Right-click for level and sound") : second() ? tr(". Ctrl borrows it from the arrow") : QString());
  if (id_.startsWith("tool.")) update();
  if (toolTip() != tip) { setToolTip(tip); setAccessibleName(it->title); }
}

namespace {
// A row that does without some of its widgets where the window is narrow: the others would keep it from fitting the screen.
class Row : public QWidget {
 public:
  using QWidget::QWidget;
  std::vector<QWidget*> spare;  // the last one is the first to go
  QSize minimumSizeHint() const override { QSize s = QWidget::minimumSizeHint(); for (auto* x : spare) if (!x->isHidden()) s.rwidth() -= room(x); return s; }

 protected:
  void resizeEvent(QResizeEvent* e) override {
    QWidget::resizeEvent(e);
    int left = width() - minimumSizeHint().width();
    for (auto* x : spare) { const bool fits = left >= room(x); x->setVisible(fits); left = fits ? left - room(x) : 0; }
  }

 private:
  int room(const QWidget* x) const { return (x->minimumWidth() == x->maximumWidth() ? x->maximumWidth() : x->sizeHint().width()) + layout()->spacing(); }
};
QWidget* gap(int w = 10) { auto* g = new QWidget; g->setFixedWidth(w); return g; }
QLabel* small(const QString& t) { auto* l = new QLabel(t); l->setObjectName("dim"); return l; }

class Meter : public QWidget {  // peaks are held as the console is told to
 public:
  explicit Meter(ArrangeState* s) : s_(s) {
    setFixedHeight(22); setMinimumWidth(90); setMaximumWidth(168);
    setAccessibleName(QObject::tr("Main output level"));
    setToolTip(QObject::tr("Main output. Click to clear the clip light and the peaks"));
    connect(s, &ArrangeState::ticked, this, [this] {
      const json& m = jx::at(jx::at(s_->last, "meters"), "master");
      const json& pk = jx::arr(m, "peak");
      for (int c = 0; c < 2; ++c) {
        const double v = c < int(pk.size()) && pk[c].is_number() ? pk[c].get<double>() : 0;
        lv_[c] = std::max(v, lv_[c] * .86);
        if (const int s = ui::peakHold(); v >= hold_[c] || !s || (s > 0 && since_[c].elapsed() > s * 1000)) { hold_[c] = v; since_[c].restart(); }
      }
      clip_ |= jx::b(m, "clip");
      update();
    });
  }
  QSize sizeHint() const override { return {168, 22}; }

 protected:
  void mousePressEvent(QMouseEvent*) override { clip_ = false; hold_[0] = hold_[1] = 0; update(); }
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    auto pos = [&](double v) { return v <= 1e-4 ? 0 : int(std::clamp(1 + 20 * std::log10(v) / 60, 0.0, 1.0) * (width() - 12)); };
    for (int c = 0; c < 2; ++c) {
      const int y = 2 + c * 10, w = pos(lv_[c]), hot = pos(.7);
      g.fillRect(QRect(2, y, width() - 12, 8), well);
      g.fillRect(QRect(2, y, std::min(w, hot), 8), meter);
      if (w > hot) g.fillRect(QRect(2 + hot, y, w - hot, 8), solo);
      if (const int h = pos(hold_[c]); h > 1 && ui::peakHold()) g.fillRect(QRect(1 + h, y, 2, 8), text);
    }
    g.fillRect(width() - 8, 2, 6, 18, clip_ ? rec : control);
  }
 private:
  ArrangeState* s_;
  double lv_[2] = {}, hold_[2] = {};
  QElapsedTimer since_[2];
  bool clip_ = false;
};

// Bars on top, clock below. Double-click to type a position in either form.
// Start or end of the loop, as a position that can be typed.
QLineEdit* loopEdge(ArrangeState* s, bool end) {
  auto* e = new QLineEdit;
  e->setObjectName(end ? "loopEnd" : "loopStart");
  e->setAccessibleName(end ? QObject::tr("Loop end") : QObject::tr("Loop start"));
  e->setToolTip(QObject::tr("%1: type a position, 12.3 or 1:05.5").arg(e->accessibleName()));
  e->setFocusPolicy(Qt::ClickFocus);
  e->setFixedWidth(84);
  auto edge = [s](bool last) {
    const json& l = jx::at(s->p(), "loop");
    const double x = jx::d(l, last ? "end" : "start");
    return jx::s(l, "timeBase", "TIME") == "BEATS" ? x : s->tm().qn(x);
  };
  auto show = [=] { if (!e->hasFocus() || !e->isModified()) e->setText(s->tm().bars(edge(end))); };
  QObject::connect(s->ctx->doc, &Doc::changed, e, show);
  QObject::connect(e, &QLineEdit::editingFinished, e, [=] {
    if (!e->isModified()) return;
    e->setModified(false);
    bool ok;
    const double q = s->tm().parse(e->text(), &ok);
    double a = end ? edge(false) : q, b = end ? q : edge(true);
    if (!end && ok && !jx::at(s->p(), "loop").is_object()) b = a + 4 * s->tm().sig(a).barLen();  // the first loop of the session
    if (!ok) emit s->message(QObject::tr("Not a position: %1").arg(e->text()));
    else if (a < 0 || b - a < 1e-3) emit s->message(QObject::tr("The loop has to end after it starts"));
    else if (std::abs(q - edge(end)) > 1e-6 || !jx::at(s->p(), "loop").is_object())
      s->ctx->doc->edit(QObject::tr("Loop range"), [&](json& p) { p["loop"] = {{"start", a}, {"end", b}, {"enabled", jx::b(jx::at(p, "loop"), "enabled", jx::at(p, "loop").is_object())}, {"timeBase", "BEATS"}}; });
    show();
    e->clearFocus();
  });
  show();
  return e;
}

class Position : public QWidget {
 public:
  explicit Position(ArrangeState* s) : s_(s) {
    setFixedSize(206, 42);
    setAccessibleName(QObject::tr("Position"));
    setToolTip(QObject::tr("Double-click to type a position: 12.3 or 1:05.5, or what the clock below shows"));
    connect(s, &ArrangeState::ticked, this, qOverload<>(&QWidget::update));
  }
 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(Qt::NoPen); g.setBrush(well); g.drawRoundedRect(rect(), 7, 7);
    QFont f = font();
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    f.setFeature("tnum", 1);  // digits that do not dance
#endif
    f.setPointSizeF(17); f.setBold(true);
    g.setFont(f);
    g.setPen(s_->recording ? rec.lighter(130) : lit);
    g.drawText(QRect(8, 1, width() - 18, 26), Qt::AlignVCenter | Qt::AlignRight, s_->tm().bars(std::max(0.0, s_->posQn)));
    f.setPointSizeF(8.5); f.setBold(false);
    g.setFont(f);
    g.setPen(dim);
    g.drawText(QRect(8, 25, width() - 18, 15), Qt::AlignVCenter | Qt::AlignRight, s_->clock(s_->posSec));
    if (jx::b(jx::at(s_->last, "transport"), "countingIn")) { g.setPen(solo); g.drawText(QRect(8, 25, 80, 15), Qt::AlignVCenter, QObject::tr("count-in"));
      f.setPointSizeF(15); f.setBold(true); g.setFont(f);
      g.drawText(QRect(8, 1, 60, 22), Qt::AlignVCenter, QString::number(jx::i(jx::at(s_->last, "transport"), "countInBeats")));  // beats left
    }
  }
  void mouseDoubleClickEvent(QMouseEvent*) override {
    auto* e = new QLineEdit(s_->ruler < ArrangeState::Frames ? s_->tm().bars(s_->posQn) : s_->clock(s_->posSec), this);
    e->setGeometry(rect());
    e->selectAll();
    e->show();
    e->setFocus();
    connect(e, &QLineEdit::editingFinished, this, [this, e] {
      if (!e->isEnabled()) return;
      e->setEnabled(false);
      bool ok;
      const QString t = e->text();
      const double q = s_->parseClock(t, &ok);
      if (ok) s_->setCursor(q); else emit s_->message(QObject::tr("Not a position: %1").arg(t));
      e->deleteLater();
    });
  }
 private:
  ArrangeState* s_;
};
}  // namespace

QWidget* createToolbar(ArrangeState* s, QWidget* parent) {
  auto* w = new Row(parent);
  w->setObjectName("bar");
  auto* h = new QHBoxLayout(w);
  h->setContentsMargins(8, 3, 8, 3);
  h->setSpacing(2);
  auto cmd = [&](const char* id, const char* ic) { auto* b = new CommandButton(s, id, ic); h->addWidget(b); return b; };
  cmd("file.save", "save");
  cmd("edit.undo", "undo");
  cmd("edit.redo", "redo");
  h->addWidget(gap());
  for (const char* t : {"arrow", "range", "split", "erase", "paint", "mute", "bend", "listen"}) {
    auto* b = cmd(QByteArray("tool.").append(t).constData(), t);
    if (t != std::string("arrow")) continue;
    b->setPopupMode(QToolButton::MenuButtonPopup);
    auto* m = new QMenu(b);
    QObject::connect(m, &QMenu::aboutToShow, m, [s, m] {
      m->clear();
      for (const char* id : {"second.range", "second.split", "second.erase", "second.paint", "second.mute", "second.bend", "second.listen"}) { QAction* a = m->addAction(s->ctx->commands[id].title); a->setCheckable(true); a->setChecked(s->checks[id]()); QObject::connect(a, &QAction::triggered, m, [s, id] { s->ctx->run(id); }); }
    });
    b->setMenu(m);
  }
  cmd("arrow.smart", "smart");
  auto* shape = new QComboBox;
  shape->setAccessibleName(QObject::tr("Drawing shape"));
  shape->setToolTip(QObject::tr("Shape the paint tool draws on automation"));
  shape->setFocusPolicy(Qt::ClickFocus);
  shape->addItems({QObject::tr("Freehand"), QObject::tr("Line"), QObject::tr("Curve"), QObject::tr("Sine"), QObject::tr("Triangle"), QObject::tr("Saw"), QObject::tr("Square")});
  static const char* shapeCmd[] = {"draw.free", "draw.line", "draw.curve", "draw.sine", "draw.triangle", "draw.saw", "draw.square"};
  QObject::connect(shape, &QComboBox::activated, w, [s](int i) { s->ctx->run(shapeCmd[i]); });
  h->addWidget(shape);
  w->spare.push_back(shape);
  h->addWidget(gap());
  auto* snap = cmd("snap.toggle", "snap");
  snap->setPopupMode(QToolButton::MenuButtonPopup);
  auto* sm = new QMenu(snap);
  QObject::connect(sm, &QMenu::aboutToShow, sm, [s, sm] {
    sm->clear();
    for (const char* id : {"grid.adaptive", "snap.relative", "snap.events", "snap.markers", "snap.ends"}) { QAction* a = sm->addAction(s->ctx->commands[id].title); a->setCheckable(true); a->setChecked(s->checks[id]()); QObject::connect(a, &QAction::triggered, sm, [s, id] { s->ctx->run(id); }); }
  });
  snap->setMenu(sm);
  auto* grid = new QComboBox;
  grid->setAccessibleName(QObject::tr("Grid"));
  grid->setToolTip(QObject::tr("Grid and quantize value"));
  grid->setFocusPolicy(Qt::ClickFocus);
  static const std::pair<const char*, const char*> grids[] = {{"grid.adaptive", "Adaptive"}, {"grid.bar", "Bar"}, {"grid.half", "1/2"}, {"grid.quarter", "1/4"}, {"grid.eighth", "1/8"}, {"grid.sixteenth", "1/16"}, {"grid.thirtysecond", "1/32"}, {"grid.sixtyfourth", "1/64"},
    {"grid.quarterT", "1/4 T"}, {"grid.eighthT", "1/8 T"}, {"grid.sixteenthT", "1/16 T"}, {"grid.eighthD", "1/8 D"}, {"grid.sixteenthD", "1/16 D"}};
  for (const auto& [id, t] : grids) grid->addItem(QObject::tr(t), id);
  QObject::connect(grid, &QComboBox::activated, w, [s, grid](int i) { const QString id = grid->itemData(i).toString(); if (id != "grid.adaptive" || !s->adaptiveGrid) s->ctx->run(id); });
  h->addWidget(grid);
  cmd("event.quantize", "quantize");
  auto percent = [&](const QString& name, double AppContext::*f) {
    auto* l = small(name);
    h->addWidget(l);
    w->spare.push_back(l);
    auto* b = new QSpinBox;
    b->setToolTip(name);
    b->setRange(0, 100); b->setSuffix(" %"); b->setValue(int(s->ctx->*f * 100)); b->setFixedWidth(52); b->setAccessibleName(name); b->setFocusPolicy(Qt::ClickFocus);
    QObject::connect(b, &QSpinBox::valueChanged, w, [s, f](int v) { s->ctx->*f = v / 100.0; });
    h->addWidget(b);
  };
  percent(QObject::tr("Strength"), &AppContext::quantStrength);
  percent(QObject::tr("Swing"), &AppContext::swing);
  auto* feel = new QPushButton;
  feel->setObjectName("groove"); feel->setAccessibleName(QObject::tr("Groove")); feel->setToolTip(QObject::tr("What Quantize goes by: the grid or the feel of another event, note ends, range")); feel->setFocusPolicy(Qt::NoFocus);
  auto* gm = new QMenu(feel);
  QObject::connect(gm, &QMenu::aboutToShow, gm, [s, gm] {
    gm->clear();
    const json* now = ops::groove(s->p());
    auto pick = [&](const QString& name, const std::string& id, bool on) { QAction* a = gm->addAction(QString(name).replace("&", "&&")); a->setCheckable(true); a->setChecked(on); QObject::connect(a, &QAction::triggered, gm, [s, id] { s->setGroove(id); }); };
    pick(QObject::tr("Off: the grid"), "", !now);
    for (const json& g : jx::arr(s->p(), "grooves")) pick(jx::q(g, "name"), jx::s(g, "id"), now && jx::s(*now, "id") == jx::s(g, "id"));
    gm->addSeparator();
    QObject::connect(gm->addAction(QObject::tr("Take from the selected events")), &QAction::triggered, gm, [s] { s->ctx->run("groove.take"); });
    gm->addSection(QObject::tr("Quantize"));
    QAction* ends = gm->addAction(QObject::tr("Note ends too"));
    ends->setCheckable(true); ends->setChecked(s->ctx->quantEnds);
    QObject::connect(ends, &QAction::triggered, gm, [s](bool on) { s->ctx->quantEnds = on; });
    QMenu* far = gm->addMenu(QObject::tr("Range"));
    for (int v : {0, 40, 30, 20, 10}) {
      QAction* a = far->addAction(v ? QObject::tr("Up to %1 % of a step from the grid").arg(v) : QObject::tr("Everything"));
      a->setCheckable(true); a->setChecked(qRound(s->ctx->quantRange * 100) == v);
      QObject::connect(a, &QAction::triggered, gm, [s, v] { s->ctx->quantRange = v / 100.0; });
    }
    if (now) QObject::connect(gm->addAction(QObject::tr("Delete this groove")), &QAction::triggered, gm, [s, id = jx::s(*now, "id")] {
      s->ctx->doc->edit(QObject::tr("Delete groove"), [&](json& p) { json& l = jx::arr(p, "grooves"); for (size_t i = l.size(); i-- > 0;) if (jx::s(l[i], "id") == id) l.erase(l.begin() + long(i)); jx::obj(p, "extra").erase("grooveId"); });
    });
  });
  feel->setMenu(gm);
  auto named = [s, feel] { const json* g = ops::groove(s->p()); feel->setText(g ? feel->fontMetrics().elidedText(jx::q(*g, "name"), Qt::ElideRight, 90) : QObject::tr("Groove")); };
  QObject::connect(s->ctx->doc, &Doc::changed, feel, named);
  named();
  h->addWidget(feel);
  h->addWidget(gap());
  cmd("edit.ripple", "ripple");
  cmd("edit.autoCrossfade", "xfade");
  h->addStretch();
  cmd("view.inspector", "inspector");
  cmd("view.editor", "editor");
  cmd("view.mixer", "mixer");
  cmd("view.browser", "browser");
  auto sync = [s, grid, shape] {
    shape->setCurrentIndex(s->shape);
    if (s->adaptiveGrid) { grid->setCurrentIndex(0); return; }
    for (int i = 1; i < grid->count(); ++i) if (s->checks[grid->itemData(i).toString()]()) { grid->setCurrentIndex(i); return; }
  };
  QObject::connect(s, &ArrangeState::flagsChanged, w, sync);
  sync();
  return w;
}

QWidget* createMacroBar(ArrangeState* s, QWidget* parent) {
  auto* w = new QToolBar(QObject::tr("Macro bar"), parent);  // what does not fit goes behind its own arrow
  w->setObjectName("macroBar");
  w->setToolButtonStyle(Qt::ToolButtonTextOnly);
  if (auto* more = w->findChild<QToolButton*>("qt_toolbar_ext_button")) { more->setIcon(icon("forward")); more->setStyleSheet("padding:0;margin:0;border:0"); more->setAccessibleName(QObject::tr("More macros")); }  // the arrow of the style is dark on dark
  auto fill = [s, w] {
    w->clear();
    for (const Macro& m : loadMacros()) { const QString id = "macro." + m.id; w->addAction(QString(m.name).replace("&", "&&"), w, [s, id] { s->ctx->run(id); })->setToolTip(m.name + (s->ctx->commands[id].key.isEmpty() ? QString() : " (" + s->ctx->commands[id].key.toString(QKeySequence::NativeText) + ')')); }
    w->addAction(QObject::tr("Edit macros..."), w, [s] { s->ctx->run("tools.macros"); });
  };
  QObject::connect(s->ctx, &AppContext::commandsChanged, w, fill, Qt::QueuedConnection);  // not from inside the click of a button it would delete
  fill();
  return w;
}

namespace {
// Lit while notes or controllers arrive, whatever the tracks do with them.
class MidiLight : public QWidget {
 public:
  explicit MidiLight(ArrangeState* s) {
    setObjectName("midiLight");
    setFixedSize(38, 22);
    setAccessibleName(QObject::tr("MIDI input"));
    setToolTip(QObject::tr("No MIDI has arrived"));
    off_.setSingleShot(true);
    off_.setInterval(200);
    connect(&off_, &QTimer::timeout, this, [this] { level_ = 0; update(); });
    connect(s->ctx->engine, &EngineBridge::polled, this, [this](const json& st) {
      const json* e = nullptr;
      for (const json& x : jx::arr(st, "events")) if (jx::s(x, "type") == "MidiActivity" && jx::i(x, "status") < 0xF0) {
        const int kind = jx::i(x, "status") & 0xF0;
        if (kind == 0x80 || (kind == 0x90 && !jx::i(x, "d2"))) continue;  // letting go is not news
        e = &x;
        level_ = kind == 0x90 ? jx::i(x, "d2") : 90;
      }
      if (!e) return;
      const int kind = jx::i(*e, "status") & 0xF0, d1 = jx::i(*e, "d1"), d2 = jx::i(*e, "d2");
      const QString what = kind == 0x90 ? QObject::tr("note %1, velocity %2").arg(d1).arg(d2) : kind == 0xB0 ? QObject::tr("controller %1, value %2").arg(d1).arg(d2) : kind == 0xE0 ? QObject::tr("pitch bend") : kind == 0xC0 ? QObject::tr("program %1").arg(d1) : QObject::tr("pressure");
      const QString t = QObject::tr("Last MIDI: %1, channel %2, from %3").arg(what).arg(jx::i(*e, "channel") + 1).arg(ops::midiPortName(jx::q(*e, "deviceId")));
      setToolTip(t.toHtmlEscaped());
      setAccessibleDescription(t);
      off_.start();
      update();
    });
  }
  bool lit() const { return level_ > 0; }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    QColor c = theme::accent;
    if (level_) c.setAlphaF(.45 + .55 * level_ / 127.0); else c = theme::hover;
    g.setPen(Qt::NoPen); g.setBrush(c); g.drawEllipse(QRectF(width() / 2.0 - 4, 1, 8, 8));
    QFont f = font(); f.setPixelSize(9); g.setFont(f); g.setPen(level_ ? theme::text : theme::dim);
    g.drawText(QRect(0, 10, width(), 12), Qt::AlignCenter, QObject::tr("MIDI"));
  }

 private:
  QTimer off_;
  int level_ = 0;
};
}  // namespace

QWidget* createTransport(ArrangeState* s, QWidget* parent) {
  auto* w = new Row(parent);
  w->setObjectName("bar");
  auto* h = new QHBoxLayout(w);
  h->setContentsMargins(8, 4, 8, 4);
  h->setSpacing(3);
  auto cmd = [&](const char* id, const char* ic, int px = 26) { auto* b = new CommandButton(s, id, ic); b->setIconSize({px - 4, px - 4}); h->addWidget(b); return b; };
  auto* perf = small({});
  perf->setAccessibleName(QObject::tr("Engine load"));
  perf->setFixedWidth(200);
  h->addWidget(perf);
  h->addStretch();
  cmd("marker.previous", "markerBack");
  cmd("marker.next", "markerNext");
  cmd("transport.toStart", "start");
  cmd("transport.barBack", "back");
  cmd("transport.barForward", "forward");
  auto* halt = cmd("transport.stop", "stop", 30);
  halt->setObjectName("halt");
  halt->setContextMenuPolicy(Qt::CustomContextMenu);
  QObject::connect(halt, &QWidget::customContextMenuRequested, w, [s, halt](const QPoint& at) {
    QMenu m;
    QAction* a = m.addAction(s->ctx->commands["transport.returnToStart"].title);
    a->setCheckable(true); a->setChecked(s->checks["transport.returnToStart"]());
    if (m.exec(halt->mapToGlobal(at)) == a) s->ctx->run("transport.returnToStart");
  });
  auto* play = cmd("transport.play", "play", 30);
  play->setObjectName("go");
  play->setCheckable(true);
  s->checks["transport.play"] = [s] { return s->playing; };
  cmd("transport.record", "record", 30)->setObjectName("record");
  cmd("transport.loop", "loop");
  for (bool end : {false, true}) { auto* e = loopEdge(s, end); h->addWidget(e); w->spare.push_back(e); }
  w->spare.push_back(perf);
  cmd("transport.punch", "punch");
  h->addWidget(gap(8));
  h->addWidget(new Position(s));
  h->addWidget(gap(8));
  auto* tempo = new QDoubleSpinBox;
  tempo->setRange(10, 999);
  tempo->setDecimals(2);
  tempo->setSuffix(" bpm");
  tempo->setKeyboardTracking(false);
  tempo->setFocusPolicy(Qt::ClickFocus);
  tempo->setFixedWidth(92);
  tempo->setAccessibleName(QObject::tr("Tempo"));
  h->addWidget(tempo);
  auto* sig = new QPushButton;
  sig->setFocusPolicy(Qt::NoFocus);
  sig->setToolTip(QObject::tr("Time signature at the position"));
  sig->setAccessibleName(sig->toolTip());
  h->addWidget(sig);
  auto* tone = new QPushButton;
  tone->setObjectName("key"); tone->setFocusPolicy(Qt::NoFocus);
  tone->setToolTip(QObject::tr("Key at the position"));
  tone->setAccessibleName(tone->toolTip());
  h->addWidget(tone);
  auto* tap = new QPushButton(QObject::tr("Tap"));
  tap->setFocusPolicy(Qt::NoFocus);
  QObject::connect(tap, &QPushButton::clicked, w, [s] { s->ctx->run("tempo.tap"); });
  h->addWidget(tap);
  w->spare.insert(w->spare.begin(), tap);  // the last to go: it is also in the menu
  auto* click = cmd("transport.metronome", "metronome");
  click->setContextMenuPolicy(Qt::CustomContextMenu);
  QObject::connect(click, &QWidget::customContextMenuRequested, w, [s] { s->ctx->run("transport.metronomeSetup"); });
  cmd("transport.countIn", "countin");
  cmd("transport.preRoll", "preroll");
  h->addStretch();
  h->addWidget(new MidiLight(s));
  h->addWidget(new Meter(s));
  for (const auto& [id, t] : {std::pair{"tools.prepareSong", QObject::tr("Prepare a song")}, {"live.window", QObject::tr("Live")}}) {
    auto* b = new QPushButton(t);
    b->setFocusPolicy(Qt::NoFocus);
    QObject::connect(b, &QPushButton::clicked, w, [s, id = id] { s->ctx->run(id); });
    h->addWidget(b);
    if (id != std::string("live.window")) w->spare.push_back(b);
  }
  auto at = [s] { return s->playing ? s->posQn : s->ctx->cursorQn; };
  QObject::connect(tempo, &QDoubleSpinBox::valueChanged, w, [s, at](double v) { s->ctx->doc->edit(QObject::tr("Tempo"), [&](json& p) { ops::setTempoAt(p, at(), v); }); });
  QObject::connect(sig, &QPushButton::clicked, w, [s, sig, at] {
    bool ok;
    const QString t = QInputDialog::getText(sig, QObject::tr("Time signature"), QObject::tr("Beats / unit"), QLineEdit::Normal, sig->text(), &ok);
    if (ok) s->setGlobalText("signature", {}, s->tm().barQn(s->tm().sig(at()).bar), t);
  });
  QObject::connect(tone, &QPushButton::clicked, w, [s, tone, at] {
    int i;
    const QString now = s->keyText(at(), &i);
    bool ok;
    const QString t = QInputDialog::getText(tone, QObject::tr("Key"), QObject::tr("Key (for example: F# minor)"), QLineEdit::Normal, now.isEmpty() ? "C major" : now, &ok).trimmed();
    if (!ok || t.isEmpty()) return;
    const json& l = jx::arr(s->p(), "keyEvents");  // that of the section, or of the song when there is none yet
    const double q = i < 0 ? 0 : jx::s(l[size_t(i)], "timeBase", "BEATS") == "BEATS" ? jx::d(l[size_t(i)], "position") : s->tm().qn(jx::d(l[size_t(i)], "position"));
    s->setGlobalText("key", i < 0 ? QString() : QString::number(i), q, t);
  });
  auto refresh = [=] {
    const QString key = s->keyText(at());
    tone->setText(key.isEmpty() ? QObject::tr("Key") : key.endsWith(" major") ? key.chopped(6) : key.endsWith(" minor") ? key.chopped(6) + 'm' : key);
    if (!tempo->hasFocus()) { const QSignalBlocker b(tempo); tempo->setValue(s->tm().bpm(at())); }
    const auto& g = s->tm().sig(at());
    sig->setText(QStringLiteral("%1/%2").arg(g.num).arg(g.den));
    const json& st = jx::at(s->last, "state");
    const QString t = QObject::tr("CPU %1 %   disk %2 %").arg(int(jx::d(st, "cpuLoad") * 100)).arg(int(jx::d(st, "diskLoad") * 100)) + '\n' +
                      (jx::b(st, "running") ? QObject::tr("%1 kHz  %2 smp  %3 dropouts").arg(jx::d(st, "sampleRate") / 1000).arg(jx::i(st, "bufferFrames")).arg(jx::i(st, "xruns")) : QObject::tr("audio is off"));
    if (perf->text() != t) perf->setText(t);
  };
  QObject::connect(s, &ArrangeState::ticked, w, refresh);
  QObject::connect(s->ctx->doc, &Doc::changed, w, refresh);
  refresh();
  return w;
}
}  // namespace tram::shell
