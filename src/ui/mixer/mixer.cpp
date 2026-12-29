#include "ui/midi_links.h"
#include "ui/arrange/ops.h"
#include "mixer.h"

#include <QFrame>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QSlider>
#include <QListWidget>
#include <QElapsedTimer>
#include <QTimer>
#include <QMessageBox>
#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSettings>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QToolButton>
#include <set>
#include "controls.h"
#include "mixer_ops.h"
#include "plugin_editor.h"
#include "sonora/processor_registry.h"

namespace tram {
using namespace ui;
namespace {
constexpr int kRow = 17;
class Console;

// Vertical list of inserts, sends or cue sends. Rows are painted; the first cell is the on/off switch.
class Rack : public QWidget {
 public:
  struct Row { std::string id; QString text; bool on = true; double level = -1; QString tag; };
  Rack(QString title, int rows, QWidget* p) : QWidget(p), title_(std::move(title)), most_(rows), visible_(rows) { setMinimumHeight(kRow * (std::min(rows, 2) + 1)); setMaximumHeight(kRow * (rows + 1)); setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred); setAccessibleName(title_); }
  void setRows(std::vector<Row> r) { rows_ = std::move(r); scroll_ = std::clamp(scroll_, 0, std::max(0, int(rows_.size()) - visible_)); update(); }
  const std::vector<Row>& rows() const { return rows_; }
  std::string current;                                     // highlighted row
  std::function<void(std::string)> toggle, open, pick;
  std::function<void(std::string, double)> level;
  std::function<void()> levelDone;
  std::function<void(std::string, QPoint)> menu;           // empty id = add
  std::function<void(std::string, QPoint, Qt::KeyboardModifiers)> drop;  // id, global position
  int indexAt(double y) const { return int(y / kRow) - 1 + scroll_; }
  QSize sizeHint() const override { return {60, kRow * (most_ + 1)}; }  // gives rows up first when the console is low

 protected:
  void resizeEvent(QResizeEvent*) override { visible_ = std::clamp(height() / kRow - 1, 1, most_); scroll_ = std::clamp(scroll_, 0, std::max(0, int(rows_.size()) - visible_)); }
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setPen(theme::dim);
    QFont f = font(); f.setPixelSize(9); g.setFont(f);
    g.drawText(QRect(4, 0, width() - 20, kRow), Qt::AlignVCenter, title_);
    drawIcon(g, QRectF(width() - 15, 3, 11, 11), Ico::Plus, theme::dim);
    f.setPixelSize(10); g.setFont(f);
    for (int v = 0; v < visible_; ++v) {
      const QRectF r(1, (v + 1) * kRow, width() - 2, kRow - 1);
      const int i = v + scroll_;
      if (i >= int(rows_.size())) { g.fillRect(r, QColor(0, 0, 0, 40)); continue; }
      const Row& w = rows_[i];
      g.fillRect(r, w.id == current ? theme::hover : theme::control);
      if (w.level >= 0) { QColor c = theme::meter; c.setAlpha(w.on ? 110 : 50); g.fillRect(QRectF(r.x(), r.y(), r.width() * faderPos(toDb(w.level)), r.height()), c); }
      g.fillRect(QRectF(r.x(), r.y(), 4, r.height()), w.on ? theme::accent : theme::well);
      g.setPen(w.on ? theme::text : theme::dim);
      const int tw = w.tag.isEmpty() || width() < 80 ? 0 : g.fontMetrics().horizontalAdvance(w.tag) + 5;
      g.drawText(r.adjusted(8, 0, -tw - 1, 0), Qt::AlignVCenter, g.fontMetrics().elidedText(w.text, Qt::ElideRight, int(r.width()) - 9 - tw));
      if (tw) { g.setPen(theme::solo); g.drawText(r.adjusted(0, 0, -3, 0), Qt::AlignVCenter | Qt::AlignRight, w.tag); }
    }
    if (int(rows_.size()) > visible_) {
      const double h = visible_ * kRow, n = rows_.size();
      g.fillRect(QRectF(width() - 2, kRow + h * scroll_ / n, 2, h * visible_ / n), theme::accent);
    }
    if (dragging_) { g.setPen(QPen(theme::accent, 2)); const int y = std::clamp(int((dragPos_.y() + kRow / 2.0) / kRow), 1, visible_ + 1) * kRow; if (rect().contains(dragPos_)) g.drawLine(0, y, width(), y); }
  }
  const Row* at(QPointF p) const { const int i = p.y() < kRow ? -1 : indexAt(p.y()); return i >= 0 && i < int(rows_.size()) ? &rows_[i] : nullptr; }
  void mousePressEvent(QMouseEvent* e) override {
    const Row* r = at(e->position());
    if (e->button() == Qt::RightButton || !r) { if (menu) menu(r ? r->id : "", e->globalPosition().toPoint()); return; }
    current = pressed_ = r->id;
    start_ = e->position();
    from_ = r->level;
    send_ = r->level >= 0;
    if (pick) pick(current);
    if (start_.x() < 8 && toggle) { pressed_.clear(); toggle(current); }
    update();
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (pressed_.empty()) return;
    const QPointF d = e->position() - start_;
    if (from_ >= 0 && drop && !dragging_ && std::fabs(d.y()) > 6 && std::fabs(d.y()) > std::fabs(d.x())) { from_ = -1; setCursor(Qt::DragCopyCursor); }  // up or down out of the row: the send itself
    if (from_ >= 0) {
      if (!dragging_ && std::fabs(d.x()) < 3) return;
      dragging_ = true;
      if (level) level(pressed_, toGain(faderDb(faderPos(toDb(from_)) + d.x() / width() * (e->modifiers() & Qt::ShiftModifier ? .15 : 1))));
    } else if (dragging_ || d.manhattanLength() > 6) { dragging_ = true; dragPos_ = e->position().toPoint(); update(); }
  }
  void mouseReleaseEvent(QMouseEvent* e) override {
    const bool was = dragging_;
    const std::string id = pressed_;
    dragging_ = false;
    pressed_.clear();
    unsetCursor();
    update();
    if (!was || id.empty()) return;
    if (from_ >= 0) { if (levelDone) levelDone(); }
    else if (drop) drop(id, e->globalPosition().toPoint(), e->modifiers());
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override { if (const Row* r = at(e->position()); r && e->position().x() >= 8 && open) open(r->id); }
  void wheelEvent(QWheelEvent* e) override {
    if (int(rows_.size()) <= visible_) { e->ignore(); return; }
    scroll_ = std::clamp(scroll_ + (e->angleDelta().y() > 0 ? -1 : 1), 0, int(rows_.size()) - visible_);
    update();
  }

 private:
  QString title_;
  int most_, visible_, scroll_ = 0;
  std::vector<Row> rows_;
  std::string pressed_;
  QPointF start_;
  QPoint dragPos_;
  double from_ = -1;
  bool dragging_ = false, send_ = false;
};

// Pan field. Upper half: pan (left handle in Dual). Lower half: width, or the right handle in Dual.
// The tools of the console. Where they do not fit, those with an icon do without their text: else Main would be pushed out of sight.
class Tools : public QWidget {
 public:
  using QWidget::QWidget;
  std::vector<QToolButton*> shrink;
  QSize minimumSizeHint() const override { const QSize s = QWidget::minimumSizeHint(); return {s.width() - (small_ ? 0 : spare()), s.height()}; }

 protected:
  void resizeEvent(QResizeEvent* e) override {
    QWidget::resizeEvent(e);
    const bool small = width() < QWidget::sizeHint().width() + (small_ ? spare() : 0);
    if (small == small_) return;
    small_ = small;
    for (auto* b : shrink) b->setToolButtonStyle(small ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
  }

 private:
  int spare() const { int n = 0; for (auto* b : shrink) n += b->fontMetrics().horizontalAdvance(b->text()) + 2 * b->fontMetrics().horizontalAdvance(' ') + 4; return n; }  // as QToolButton::sizeHint adds it up
  bool small_ = false;
};

class PanBox : public QWidget {
 public:
  explicit PanBox(QWidget* p) : QWidget(p) { setFixedHeight(26); setAccessibleName(QObject::tr("Pan")); setFocusPolicy(Qt::TabFocus); }
  void set(const json& t) { mode_ = js(t, "panMode", "BALANCE"); pan_ = jv(t, "pan", 0.0); panR_ = jv(t, "panR", 0.0); width_ = jv(t, "width", 1.0); update(); }
  std::function<void(const char*, double)> changed;
  std::function<void()> pressed, done, mode, fine;

 protected:
  bool lower() const { return mode_ == "DUAL" || mode_ == "STEREO" || mode_ == "BINAURAL"; }
  double x(double pan) const { return 4 + (pan + 1) / 2 * (width() - 8); }
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(hasFocus() ? QPen(theme::accent, 1) : QPen(Qt::NoPen));
    g.setBrush(theme::well);
    g.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 3, 3);
    const double h = lower() ? height() / 2.0 : height();
    g.setPen(QPen(theme::hover, 1));
    g.drawLine(QPointF(x(0), 2), QPointF(x(0), height() - 2));
    g.setPen(Qt::NoPen);
    auto mark = [&](double v, double y0, double hh, QColor c) {
      QColor soft = c; soft.setAlpha(90);
      g.fillRect(QRectF(std::min(x(0), x(v)), y0 + 3, std::fabs(x(v) - x(0)), hh - 6), soft);
      g.setBrush(c); g.drawPolygon(QPolygonF({{x(v), y0 + 2}, {x(v) + 3.5, y0 + hh / 2}, {x(v), y0 + hh - 2}, {x(v) - 3.5, y0 + hh / 2}}));
    };
    if (mode_ == "MONO") { g.setPen(theme::dim); g.drawText(rect(), Qt::AlignCenter, QObject::tr("mono")); return; }
    mark(pan_, 0, h, theme::accent);
    if (mode_ == "DUAL") mark(panR_, h, h, theme::meter);
    else if (lower()) { const double w = std::min(1.0, width_ / 2) * (width() - 8) / 2; g.fillRect(QRectF(x(0) - w, h + 4, 2 * w, h - 8), mode_ == "BINAURAL" ? theme::mute : theme::meter); }
    QFont f = font(); f.setPixelSize(8); g.setFont(f); g.setPen(theme::dim);
    if (!lower()) g.drawText(rect().adjusted(3, 0, -3, -1), Qt::AlignBottom | Qt::AlignRight, pan_ == 0 ? "C" : (pan_ < 0 ? "L" : "R") + QString::number(qRound(std::fabs(pan_) * 100)));
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (e->button() == Qt::RightButton) { if (mode) mode(); return; }
    if (e->modifiers() & Qt::ControlModifier) { low_ = lower() && e->position().y() > height() / 2.0; centre(); return; }
    low_ = lower() && e->position().y() > height() / 2.0;
    drag_ = mode_ != "MONO";
    last_ = e->position().x();
    v_ = low_ ? (mode_ == "DUAL" ? panR_ : width_ - 1) : pan_;
    if (pressed) pressed();
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!drag_) return;
    v_ = std::clamp(v_ + (e->position().x() - last_) * 2 / std::max(1, width() - 8) * (e->modifiers() & Qt::ShiftModifier ? .15 : 1), -1.0, 1.0);
    last_ = e->position().x();
    emitValue(std::fabs(v_) < .02 ? 0 : v_);
  }
  void mouseReleaseEvent(QMouseEvent*) override { if (drag_) { drag_ = false; if (done) done(); } }
  void mouseDoubleClickEvent(QMouseEvent*) override { if (fine) fine(); else centre(); }
  void centre() { if (mode_ == "MONO") return; if (pressed) pressed(); v_ = 0; emitValue(mode_ == "DUAL" ? (low_ ? 1 : -1) : 0); if (done) done(); }
  void keyPressEvent(QKeyEvent* e) override {
    if (fine && (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)) { fine(); return; }
    const double d = e->key() == Qt::Key_Right ? .05 : e->key() == Qt::Key_Left ? -.05 : 0;
    if (!d) { QWidget::keyPressEvent(e); return; }
    if (pressed) pressed();
    low_ = false; emitValue(std::clamp(pan_ + d, -1.0, 1.0));
    if (done) done();
  }
  void emitValue(double v) { if (changed) changed(low_ ? (mode_ == "DUAL" ? "panR" : "width") : "pan", low_ && mode_ != "DUAL" ? v + 1 : v); }

 private:
  std::string mode_ = "BALANCE";
  double pan_ = 0, panR_ = 0, width_ = 1, v_ = 0, last_ = 0;
  bool low_ = false, drag_ = false;
};

struct Sections { bool io = true, inserts = true, sends = true, cues = false; bool operator==(const Sections&) const = default; };

class Strip : public QWidget {
 public:
  Strip(Console* c, const std::string& id, const std::string& kind, bool narrow, Sections sec, QWidget* parent);
  void sync(const json& p, bool force);
  void feed(const json& meters);
  const std::string id, kind;
  Rack *inserts = nullptr, *sends = nullptr, *cues = nullptr;
  Fader* fader = nullptr;
  Meter* meter = nullptr;

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void contextMenuEvent(QContextMenuEvent*) override {}
  void dragEnterEvent(QDragEnterEvent* e) override { if (!dropped(e->mimeData()).is_null()) e->acceptProposedAction(); }
  void dragMoveEvent(QDragMoveEvent* e) override { e->acceptProposedAction(); }
  void dropEvent(QDropEvent* e) override;

 private:
  json dropped(const QMimeData* m) const;  // plug-in from the browser that fits this channel, or null
  Console* con_;
  json shown_;
  QString signature_;
  bool selected_ = false, dimmed_ = false, narrow_;
  QToolButton *in_ = nullptr, *out_ = nullptr, *auto_ = nullptr, *group_ = nullptr;
  Knob* trim_ = nullptr;
  PanBox* pan_ = nullptr;
  Toggle *mute_ = nullptr, *solo_ = nullptr, *rec_ = nullptr, *mon_ = nullptr, *pol_ = nullptr;
  QLabel* peak_ = nullptr;
  QToolButton* click_ = nullptr;  // Main: the metronome
  QSlider* loud_ = nullptr;
  QToolButton* overs_ = nullptr;  // Main: how many times it went over
  int over_ = 0;  // as shown; the console counts
  void overs(int n);
  void finePan();
  QLineEdit* read_ = nullptr;
  QString name_;
  int number_ = 0;  // that of its track
  QColor col_;
};

// Horizontal signal path of one channel.
class Overview : public QWidget {
 public:
  Overview(Console* c, QWidget* p) : QWidget(p), con_(c) { row_ = new QHBoxLayout(this); row_->setContentsMargins(10, 10, 10, 10); row_->setSpacing(18); }
  void show(const std::string& id, const json& p);
  std::string shownId;

 protected:
  void paintEvent(QPaintEvent*) override;

 private:
  Console* con_;
  QHBoxLayout* row_;
  json shown_;
};

class ChannelList : public QWidget {
 public:
  ChannelList(Console* c, QWidget* p);
  void sync(const json& p);
  QLineEdit* search;

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override { scroll_ = std::clamp(scroll_ - e->angleDelta().y() / 60, 0, std::max(0, int(rows_.size()) - 4)); update(); }

 private:
  struct Row { std::string id; QString name; QColor col; Ico ico; bool hidden, sel; };
  int at(double y) const { const int i = int((y - 30) / 20) + scroll_; return y >= 30 && i < int(rows_.size()) ? i : -1; }
  Console* con_;
  std::vector<Row> rows_;
  int scroll_ = 0;
};

class Console : public QWidget {
 public:
  Console(AppContext* c, QWidget* parent);
  AppContext* const ctx;
  int overs = 0;  // of Main, also while the console is hidden or built again
  const json& p() const { return ctx->doc->p(); }

  // Commands act on `override_` when a widget started them, else on the selection.
  void act(const std::string& id, const char* cmd) { if (!ctx->tracks.contains(q(id))) override_ = {id}; ctx->run(cmd); override_.clear(); }
  mix::Ids targets(bool withMain = true) const {
    if (!override_.empty()) return override_;
    mix::Ids v;
    for (const auto& t : ja(p(), "tracks")) if (mix::isChannel(t) && ctx->tracks.contains(jq(t, "id"))) v.push_back(js(t, "id"));
    if (withMain && ctx->tracks.contains("master")) v.push_back("master");
    return v;
  }
  mix::Ids together(const std::string& id) const { const auto t = targets(); return std::find(t.begin(), t.end(), id) != t.end() ? t : mix::Ids{id}; }  // a choice on one selected channel is for all of them
  void edit(const QString& name, const std::function<void(json&)>& fn, const QString& key = {}) {
    try { ctx->doc->edit(name, fn, key); } catch (const std::exception& e) { qWarning("mixer: %s", e.what()); }
  }
  void grab() { base_ = p(); }
  void value(const std::string& id, const char* key, double v) {
    if (base_.is_null()) grab();
    const bool link = !(QApplication::keyboardModifiers() & Qt::AltModifier);  // Alt suspends the group
    edit(QString("Change ") + key, [&](json& j) { mix::setValue(j, base_, id, key, v, link); }, QString("mix.%1.%2").arg(key, q(id)));
  }
  void release() { base_ = nullptr; ctx->doc->endMerge(); sync(); }
  void touch(const std::string& id, const char* target, bool on) {
    const json* t = Doc::track(p(), id);
    const std::string m = t ? js(*t, "automationMode", "READ") : "READ";
    if (m == "TOUCH" || m == "LATCH" || m == "WRITE" || m == "TRIM") ctx->engine->command({{"op", "touch"}, {"trackId", id}, {"target", target}, {"touching", on}});
  }
  void toggle(const char* key, const QString& title, bool linkGroup = true) {
    const auto ids = targets();
    if (ids.empty()) return;
    const json* t = Doc::track(p(), ids[0]);
    if (!t) return;
    const bool on = !std::strcmp(key, "monitor") ? js(*t, "monitor", "AUTO") != "ON" : !jv(*t, key, false);
    edit(title, [&](json& j) { mix::setFlag(j, ids, key, on, linkGroup); });
  }
  void only(const std::string& id, const char* key) { edit(!std::strcmp(key, "monitor") ? "Monitoring" : "Record arm", [&](json& j) { mix::onlyFlag(j, {id}, key); }); sync(); }
  static bool grouped() { return !(QApplication::keyboardModifiers() & Qt::AltModifier); }  // Alt suspends the group
  void sendLevel(const std::string& track, const std::string& snd, double g) {
    if (base_.is_null()) grab();
    edit("Send level", [&](json& j) { mix::sendLevel(j, base_, track, snd, g, grouped()); }, "mix.send." + q(snd));
  }
  void focusInsert(const std::string& track, const std::string& fx) { insTrack_ = track; insFx_ = fx; }
  void focusSend(const std::string& track, const std::string& snd) { sndTrack_ = track; sndId_ = snd; }
  void openInsert(const std::string& track, const std::string& fx) { focusInsert(track, fx); ctx->run("mixer.insert.open"); }
  void dropInsert(const std::string& track, const std::string& fx, QPoint global, bool copy, bool move);
  void insertMenu(const std::string& track, const std::string& fx, QPoint at);
  void sendMenu(const std::string& track, const std::string& snd, QPoint at, bool cue);
  void inputMenu(const std::string& id, QPoint at);
  void outputMenu(const std::string& id, QPoint at);
  void autoMenu(const std::string& id, QPoint at);
  void groupMenu(const std::string& id, QPoint at);
  void channelMenu(const std::string& id, QPoint at);
  void sceneMenu(QPoint at);
  void instrumentMenu(QPoint at);
  void recall(const std::string& id, int parts = mix::Everything, const mix::Ids& only = {});
  QElapsedTimer sinceOver_;
  void addMenu(QPoint at);
  void pluginMenu(QMenu* m, std::function<void(const PluginInfo&)> pick, int instruments);  // -1 effects, 1 instruments
  void rename(const std::string& id);
  void select(const std::string& id, Qt::KeyboardModifiers m);
  void setHidden(const std::string& id, bool h) { edit("Channel visibility", [&](json& j) { if (json* t = Doc::track(j, id)) obj(*t, "extra")["mixerHidden"] = h; }); }
  void store(const char* key, json v) { edit("Console view", [&](json& j) { obj(obj(j, "extra"), "mixer")[key] = v; }); }
  json setting(const char* key, json d) const { const json& m = jo(jo(p(), "extra"), "mixer"); return m.contains(key) ? m[key] : d; }
  void reveal(const std::string& id);
  void sync();
  Meter::Mode meterMode = Meter::Peak;
  bool meterPre = false;  // read before the fader; a setting of the program
  void linkMenu(QMenu* o, const std::string& group, const QString& prefix);
  void setMeter(Meter::Mode m, bool pre);
  void meterMenu(QPoint at, bool main);
  int kScale = 0;  // of the main meter
  void setK(int k) { kScale = k; QSettings().setValue("mixer/kScale", k); }
  void dropSend(const std::string& track, const std::string& snd, QPoint global, bool take);
  bool globalDim() const { return dim_; }
  QMenu* popup() { auto* m = new QMenu(this); m->setAttribute(Qt::WA_DeleteOnClose); return m; }

 protected:
  bool event(QEvent* e) override { return keys_.handle(e) || QWidget::event(e); }

 private:
  void commands();
  void clearRack(const mix::Ids& ids, int what) {  // 0 inserts, 1 sends, 2 cue sends
    const auto all = grouped() ? mix::wide(p(), ids, what ? "sends" : "inserts") : ids;
    edit(what ? "Remove all sends" : "Remove all inserts", [&](json& j) { for (const auto& t : all) if (what) mix::clearSends(j, t, what == 2); else mix::clearInserts(j, t); });
  }
  void insertStep(int d);
  void syncGroups();
  QListWidget* groups_ = nullptr;
  json shownGroups_;  // what the list of groups holds
  void polled(const json& s);
  KeyRouter keys_;
  mix::Ids override_;
  json base_ = nullptr;
  std::string insTrack_, insFx_, sndTrack_, sndId_;
  json clip_ = nullptr;  // copied insert
  json channel_ = nullptr;  // or copied channel, whichever came last
  std::string overviewId() const { const auto t = targets(); return t.empty() ? "master" : t[0]; }

  ChannelList* list_;
  QStackedWidget* stack_;
  QScrollArea *scroll_, *ovScroll_;
  QWidget* bed_;
  QHBoxLayout *bedRow_, *mainRow_;
  Overview* overview_;
  std::vector<Strip*> strips_;
  QString layoutKey_;
  json lastMeters_ = json::object();
  std::map<std::string, QToolButton*> flags_;
  bool dim_ = false, mono_ = false, inSync_ = false;
};

// ================================================================ Strip
Strip::Strip(Console* c, const std::string& i, const std::string& k, bool narrow, Sections sec, QWidget* parent) : QWidget(parent), id(i), kind(k), con_(c), narrow_(narrow) {
  setObjectName("strip." + q(id));
  setAcceptDrops(true);
  setFixedWidth(narrow ? 62 : 116);
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(4, 20, 4, 24);
  v->setSpacing(3);
  auto tool = [&](const char* name) { auto* b = new QToolButton(this); b->setObjectName(name); b->setFixedHeight(18); b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); b->setStyleSheet("padding:0;min-height:16px;font-size:10px"); b->setFocusPolicy(Qt::TabFocus); return b; };
  auto below = [](QWidget* w) { return w->mapToGlobal(QPoint(0, w->height())); };
  const bool source = kind == "AUDIO" || kind == "INSTRUMENT", vca = kind == "VCA";

  if (sec.io) {
    auto* io = new QWidget(this);
    io->setFixedHeight(50);
    auto* b = new QVBoxLayout(io); b->setContentsMargins(0, 0, 0, 0); b->setSpacing(3);
    in_ = tool("input"); in_->setAccessibleName(QObject::tr("Input")); b->addWidget(in_);
    connect(in_, &QToolButton::clicked, this, [=, this] { con_->inputMenu(id, below(in_)); });
    in_->setVisible(source || kind == "BUS" || kind == "FX" || kind == "CUE");
    auto* h = new QHBoxLayout; h->setSpacing(3);
    trim_ = new Knob(-24, 24, 0, io); trim_->setFixedSize(28, 28); trim_->setBipolar(true); trim_->setObjectName("trim"); trim_->setAccessibleName(QObject::tr("Input gain")); trim_->setColor(theme::meter);
    trim_->changed = [this](double db) { trim_->setToolTip(QObject::tr("Input gain ") + dbText(db) + " dB"); con_->value(id, "trim", toGain(db)); };
    trim_->done = [this] { con_->release(); };
    pol_ = new Toggle(QString::fromUtf8("\u00d8"), theme::solo, io); pol_->setObjectName("polarity"); pol_->setAccessibleName(QObject::tr("Polarity")); pol_->setToolTip(QObject::tr("Reverse polarity"));
    connect(pol_, &QAbstractButton::clicked, this, [this] { con_->act(id, "mixer.polarity"); });
    h->addWidget(trim_); h->addWidget(pol_); h->addStretch();
    b->addLayout(h); b->addStretch();
    trim_->setVisible(!vca); pol_->setVisible(!vca);
    v->addWidget(io);
  }
  auto rackWidth = [&](Rack* r) { v->addWidget(r); };
  if (sec.inserts) {
    inserts = new Rack(QObject::tr("Inserts"), 6, this); inserts->setObjectName("inserts"); inserts->setProperty("track", q(id)); rackWidth(inserts);
    if (vca) inserts->setEnabled(false);
    else {
      inserts->toggle = [this](std::string fx) { con_->focusInsert(id, fx); con_->ctx->run("mixer.insert.bypass"); };
      inserts->pick = [this](std::string fx) { con_->focusInsert(id, fx); };
      inserts->open = [this](std::string fx) { con_->openInsert(id, fx); };
      inserts->menu = [this](std::string fx, QPoint at) { con_->insertMenu(id, fx, at); };
      inserts->drop = [this](std::string fx, QPoint at, Qt::KeyboardModifiers k) { con_->dropInsert(id, fx, at, k & Qt::ControlModifier, k & Qt::ShiftModifier); };
      inserts->setToolTip(tr("Drag onto another channel to copy an insert (Shift: move it)"));
    }
  }
  auto sendRack = [&](Rack*& r, const char* title, int rows, bool cue) {
    r = new Rack(tl(title), rows, this); r->setObjectName(cue ? "cues" : "sends"); rackWidth(r);
    if (vca || kind == "MAIN" || (cue && kind == "CUE")) { r->setEnabled(false); return; }
    r->toggle = [this](std::string x) { con_->focusSend(id, x); con_->ctx->run("mixer.send.mute"); };
    r->pick = [this](std::string x) { con_->focusSend(id, x); };
    r->menu = [this, cue](std::string x, QPoint at) { con_->sendMenu(id, x, at, cue); };
    r->level = [this](std::string x, double g) { con_->sendLevel(id, x, g); };
    r->levelDone = [this] { con_->release(); };
    if (!cue) { r->drop = [this](std::string x, QPoint at, Qt::KeyboardModifiers k) { con_->dropSend(id, x, at, k & Qt::AltModifier); }; r->setToolTip(tr("Drag along a send for its level, or onto another channel to copy it (Alt: move it)")); }
  };
  if (sec.sends) sendRack(sends, "Sends", 4, false);
  if (sec.cues) sendRack(cues, "Cue mixes", 2, true);

  out_ = tool("output"); out_->setAccessibleName(QObject::tr("Output")); v->addWidget(out_);
  connect(out_, &QToolButton::clicked, this, [=, this] { con_->outputMenu(id, below(out_)); });
  if (vca) out_->setEnabled(false);
  pan_ = new PanBox(this); pan_->setObjectName("pan"); v->addWidget(pan_);
  pan_->pressed = [this] { con_->grab(); con_->touch(id, "pan", true); };
  pan_->changed = [this](const char* key, double x) { con_->value(id, key, x); };
  pan_->done = [this] { con_->touch(id, "pan", false); con_->release(); };
  pan_->mode = [this] { con_->act(id, "mixer.pan.mode"); };
  pan_->fine = [this] { finePan(); };
  pan_->setEnabled(!vca);

  auto* grid = new QGridLayout; grid->setSpacing(2);
  auto tog = [&](Toggle*& t, const char* txt, QColor c, const char* cmd, const QString& tip, int r, int col) {
    t = new Toggle(txt, c, this); t->setObjectName(cmd); t->setAccessibleName(tip); t->setToolTip(tip); t->setFixedHeight(20);
    connect(t, &QAbstractButton::clicked, this, [this, cmd] { con_->act(id, cmd); });
    grid->addWidget(t, r, col);
  };
  tog(mute_, "M", theme::mute, "mixer.mute", QObject::tr("Mute"), 0, 0);
  if (kind != "MAIN") {
    tog(solo_, "S", theme::solo, "mixer.solo", QObject::tr("Solo (right-click: solo safe; Ctrl+click: clear the solos or bring them back)"), 0, 1);
    solo_->ctrl = [this] { con_->ctx->run("track.flipSolo"); };
    solo_->alt = [this] { con_->act(id, "mixer.solo.safe"); };
  }
  const int cr = narrow ? 1 : 0, cc = narrow ? 0 : 2;
  if (source) { tog(rec_, "R", theme::rec, "mixer.record", QObject::tr("Record arm"), cr, cc); tog(mon_, "", theme::play, "mixer.monitor", QObject::tr("Input monitoring"), cr, cc + 1); for (Toggle* t : {rec_, mon_}) { t->setToolTip(t->toolTip() + " (Alt+click: this channel only)"); t->only = [this, key = t == rec_ ? "recArm" : "monitor"] { con_->only(id, key); }; } mon_->setIconKind(Ico::Speaker); }
  v->addLayout(grid);
  if (narrow && !source) v->addSpacing(22);

  auto* fr = new QHBoxLayout; fr->setSpacing(1);
  fader = new Fader(this); fader->setObjectName("fader");
  meter = new Meter(this); meter->setObjectName("meter"); meter->setFixedWidth(narrow ? 12 : 20);
  meter->menu = [this](QPoint at) { con_->meterMenu(at, kind == "MAIN"); };
  meter->setContextMenuPolicy(Qt::PreventContextMenu);
  fader->pressed = [this] { con_->grab(); con_->touch(id, "volume", true); };
  fader->changed = [this](double g) { con_->value(id, "volume", g); if (overs_ && over_) overs(con_->overs = 0); };
  fader->done = [this] { con_->touch(id, "volume", false); con_->release(); };
  fr->addWidget(fader, 1); fr->addWidget(meter);
  if (vca) meter->setVisible(false);
  if (!narrow) {
    auto* side = new QVBoxLayout; side->setSpacing(3);
    auto_ = tool("automation"); auto_->setFixedWidth(38); auto_->setAccessibleName(QObject::tr("Automation mode"));
    group_ = tool("group"); group_->setFixedWidth(38); group_->setAccessibleName(QObject::tr("Group"));
    connect(auto_, &QToolButton::clicked, this, [=, this] { con_->autoMenu(id, below(auto_)); });
    connect(group_, &QToolButton::clicked, this, [=, this] { con_->groupMenu(id, below(group_)); });
    side->addWidget(auto_); side->addWidget(group_); side->addStretch();
    fr->addLayout(side);
  }
  v->addLayout(fr, 1);
  auto* rd = new QHBoxLayout; rd->setSpacing(2);
  read_ = new QLineEdit(this); read_->setObjectName("readout"); read_->setAlignment(Qt::AlignCenter); read_->setStyleSheet("padding:0;min-height:14px;font-size:10px"); read_->setFixedHeight(16);
  read_->setFocusPolicy(Qt::ClickFocus);
  connect(read_, &QLineEdit::editingFinished, this, [this] {
    if (!read_->isModified()) return;
    bool ok; const double db = parseDb(read_->text(), &ok);
    read_->setModified(false);
    if (ok) { con_->grab(); con_->value(id, "volume", toGain(std::min(db, kTopDb))); con_->release(); }
    else read_->setText(dbText(toDb(fader->gain())));
  });
  rd->addWidget(read_);
  if (!narrow) { peak_ = new QLabel(this); peak_->setAlignment(Qt::AlignCenter); peak_->setStyleSheet("font-size:10px;color:" + theme::dim.name()); peak_->setFixedWidth(32); rd->addWidget(peak_); }
  v->addLayout(rd);
  if (id == "master") {
    overs_ = new QToolButton(this); overs_->setObjectName("overs"); overs_->setAccessibleName(QObject::tr("Clip counter")); overs_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); overs_->setFixedHeight(16);
    overs_->setToolTip(QObject::tr("Times that Main went over 0 dB. Click, or move the fader, to start again"));
    connect(overs_, &QToolButton::clicked, this, [this] { overs(con_->overs = 0); });
    v->addWidget(overs_);
    overs(con_->overs);
    auto* row = new QHBoxLayout; row->setSpacing(3);
    click_ = new QToolButton(this); click_->setObjectName("click"); click_->setText(QObject::tr("Click")); click_->setCheckable(true); click_->setFixedHeight(16); click_->setStyleSheet("padding:0;font-size:10px");
    click_->setAccessibleName(QObject::tr("Metronome")); click_->setToolTip(QObject::tr("Metronome (right-click for its settings)")); click_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(click_, &QToolButton::clicked, this, [this] { con_->ctx->run("transport.metronome"); });
    connect(click_, &QWidget::customContextMenuRequested, this, [this] { con_->ctx->run("transport.metronomeSetup"); });
    row->addWidget(click_, narrow ? 1 : 0);
    if (!narrow) {
      loud_ = new QSlider(Qt::Horizontal, this); loud_->setObjectName("clickLevel"); loud_->setRange(-40, 6); loud_->setFixedHeight(16); loud_->setMinimumWidth(30); loud_->setAccessibleName(QObject::tr("Metronome level"));
      connect(loud_, &QSlider::valueChanged, this, [this](int db) {  // beat and accent together, as far apart as they are
        con_->edit("Metronome level", [&](json& j) {
          json& t = obj(j, "transport");
          const double beat = jv(t, "clickGain", .5), accent = jv(t, "clickAccentGain", 1.0), top = std::max(beat, accent), to = db <= -40 ? 1e-3 : toGain(db);
          t["clickGain"] = top > 1e-6 ? beat * to / top : to / 2; t["clickAccentGain"] = top > 1e-6 ? accent * to / top : to;
        }, "mix.click");
        if (!loud_->isSliderDown()) con_->ctx->doc->endMerge("mix.click");
      });
      connect(loud_, &QSlider::sliderReleased, this, [this] { con_->ctx->doc->endMerge("mix.click"); });
      row->addWidget(loud_, 1);
    }
    v->addLayout(row);
  }
}

void Strip::sync(const json& p, bool force) {
  const json* t = Doc::track(p, id);
  if (!t) return;
  const bool sel = con_->ctx->tracks.contains(q(id));
  bool anySolo = false;
  for (const auto& o : ja(p, "tracks")) anySolo |= jv(o, "solo", false);
  const bool dimNow = anySolo && kind != "MAIN" && !jv(*t, "solo", false) && !jv(*t, "soloSafe", false) && (kind == "AUDIO" || kind == "INSTRUMENT");
  if (sel != selected_ || dimNow != dimmed_) { selected_ = sel; dimmed_ = dimNow; update(); }
  // clips do not show here: compare everything else
  json key = json::object();
  for (auto& [k, x] : t->items()) if (k != "clips" && k != "lanes" && k != "automation") key[k] = x;
  if (in_ && (kind == "BUS" || kind == "FX" || kind == "CUE")) {
    const int n = int(mix::feeders(p, id).size());
    in_->setText(n == 1 ? QObject::tr("1 source") : QObject::tr("%1 sources").arg(n)); in_->setToolTip(QObject::tr("Channels routed or sent to this one"));
  }
  if (click_) {
    const json& t = jo(p, "transport");
    click_->setChecked(jv(t, "metronome", false));
    if (loud_ && !loud_->isSliderDown()) {
      const QSignalBlocker b(loud_);
      const double db = toDb(std::max(jv(t, "clickGain", .5), jv(t, "clickAccentGain", 1.0)));
      loud_->setValue(qRound(std::max(-40., db))); loud_->setToolTip(QObject::tr("Metronome level: %1 dB").arg(loud_->value()));
    }
  }
  int number = 0;
  if (kind != "MAIN") for (const auto& o : ja(p, "tracks")) { ++number; if (js(o, "id") == id) break; }
  if (number != number_) { number_ = number; update(); }
  if (!force && key == shown_) return;
  shown_ = std::move(key);
  name_ = jq(*t, "name", kind == "MAIN" ? "Main" : "");
  col_ = colorOf(*t);
  setToolTip(plain(name_));
  if (in_) {
    const json& in = jo(*t, "input");
    const std::string k = js(in, "kind", "NONE");
    const int s0 = jv(jo(in, "hw"), "start", 0), n = jv(jo(in, "hw"), "count", 2);
    if (kind == "AUDIO" || kind == "INSTRUMENT") in_->setText(k == "AUDIO_HW" ? (n == 1 ? QObject::tr("In %1").arg(s0 + 1) : QObject::tr("In %1+%2").arg(s0 + 1).arg(s0 + 2)) : k == "MIDI_ALL" || k == "MIDI_DEVICE" ? (k == "MIDI_ALL" ? QObject::tr("All MIDI") : ops::midiPortName(jq(in, "midiDeviceId")).replace("&", "&&")) + (jv(in, "midiChannel", 0) ? QObject::tr(", ch %1").arg(jv(in, "midiChannel", 0)) : QString()) : k == "TRACK" ? "From " + (Doc::track(p, js(in, "sourceTrackId")) ? jq(*Doc::track(p, js(in, "sourceTrackId")), "name").replace("&", "&&") : QString("?")) : QObject::tr("No input"));
    trim_->setValue(std::clamp(toDb(jv(*t, "trim", 1.0)), -24.0, 24.0));
    trim_->setToolTip(QObject::tr("Input gain ") + dbText(trim_->value()) + " dB");
    pol_->setState(jv(*t, "phaseInvert", false));
  }
  if (inserts) {
    std::vector<Rack::Row> r;
    for (const auto& x : ja(jo(*t, "fx"), "slots")) {
      const bool post = js(x, "position", "POST_FADER") == "POST_FADER" && !jv(jo(x, "extra"), "instrument", false);
      r.push_back({js(x, "id"), jq(x, "name").isEmpty() ? jq(x, "pluginId").section('.', -1) : jq(x, "name"), !jv(x, "bypass", false) && jv(x, "enabled", true), -1, js(x, "sidechainSource").empty() ? (post ? "post" : "") : "sc"});
    }
    inserts->setRows(std::move(r));
  }
  std::vector<Rack::Row> sr, cr;
  for (const auto& x : ja(*t, "sends")) {
    const json* d = Doc::track(p, js(x, "targetTrackId"));
    Rack::Row w{js(x, "id"), d ? jq(*d, "name") : "Hardware", !jv(x, "mute", false), jv(x, "level", 1.0), js(x, "point", "POST_FADER") == "POST_FADER" ? "" : js(x, "point") == "PRE_FX" ? "pre fx" : "pre"};
    if (jv(x, "sidechain", false)) w.tag = "sc";
    const bool cue = d && mix::kindOf(*d) == "CUE";
    if (cue) w.tag = jv(jo(x, "extra"), "followMain", false) ? "lock" : "";
    (cue ? cr : sr).push_back(std::move(w));
  }
  if (sends) sends->setRows(std::move(sr));
  if (cues) cues->setRows(std::move(cr));
  out_->setText(kind == "VCA" ? "Control" : mix::outputName(p, *t));
  pan_->set(*t);
  pan_->setToolTip(QObject::tr("Pan mode: ") + jq(*t, "panMode", "BALANCE").toLower() + " (right-click to change)\nDouble-click: larger, with numbers. Ctrl+click: centre");
  mute_->setState(jv(*t, "mute", false));
  if (solo_) { solo_->setState(jv(*t, "solo", false)); solo_->setText(jv(*t, "soloSafe", false) ? "S*" : "S"); solo_->update(); }
  if (rec_) { rec_->setState(jv(*t, "recArm", false)); mon_->setState(js(*t, "monitor", "AUTO") == "ON"); }
  fader->setGain(jv(*t, "volume", 1.0));
  if (!read_->hasFocus() || !read_->isModified()) read_->setText(dbText(toDb(fader->gain())));
  if (auto_) {
    const QString m = jq(*t, "automationMode", "READ");
    auto_->setText(tl(m.left(1) + m.mid(1).toLower()));
    QStringList g;
    for (const auto& i : ja(*t, "groupIds")) for (const auto& x : ja(p, "groups")) if (x.value("id", json()) == i) g << jq(x, "name");
    for (const auto& i : ja(*t, "vcaIds")) if (i.is_string()) if (const json* x = Doc::track(p, i.get<std::string>())) g << jq(*x, "name");
    group_->setText(g.isEmpty() ? QObject::tr("Group") : fontMetrics().elidedText(g.join(","), Qt::ElideRight, 32));
    group_->setToolTip(g.isEmpty() ? QObject::tr("Groups and VCAs") : plain("Follows: " + g.join(", ")));
  }
  update();
}
struct Number : QDoubleSpinBox {  // Esc drops what is half typed
  using QDoubleSpinBox::QDoubleSpinBox;
  void keyPressEvent(QKeyEvent* e) override { if (e->key() == Qt::Key_Escape) setValue(value()); QDoubleSpinBox::keyPressEvent(e); }
};
void Strip::finePan() {
  const json* t = Doc::track(con_->p(), id);
  const std::string how = t ? js(*t, "panMode", "BALANCE") : "MONO";
  if (how == "MONO") return;
  auto* d = new QFrame(this, Qt::Popup); d->setObjectName("finePan"); d->setAttribute(Qt::WA_DeleteOnClose); d->setFrameShape(QFrame::StyledPanel); d->setAttribute(Qt::WA_StyledBackground);
  d->setStyleSheet(QString("#finePan{background:%1;border:1px solid %2} QLabel{color:%3}").arg(theme::panel.name(), theme::line.name(), theme::text.name()));
  auto* f = new QFormLayout(d); f->setContentsMargins(8, 8, 8, 8);
  auto* big = new PanBox(d); big->setFixedSize(300, 40); f->addRow(big);
  big->pressed = pan_->pressed; big->changed = pan_->changed; big->done = pan_->done;
  std::vector<std::function<void(const json&)>> show{[big](const json& t) { big->set(t); }};
  auto number = [&](const char* name, const char* key, double lo, double hi, double def) {
    auto* b = new Number(d); b->setObjectName(key); b->setAccessibleName(tl(name)); b->setRange(lo, hi); b->setDecimals(1); b->setKeyboardTracking(false);
    show.push_back([=](const json& t) { const QSignalBlocker q(b); b->setValue(jv(t, key, def) * 100); });
    connect(b, &QDoubleSpinBox::valueChanged, this, [=, this](double v) { pan_->pressed(); con_->value(id, key, v / 100); pan_->done(); });
    f->addRow(tl(name), b);
    return b;
  };
  auto* first = number(how == "DUAL" ? "Left" : "Pan", "pan", -100, 100, 0);
  if (how == "DUAL") number("Right", "panR", -100, 100, 0); else if (how != "BALANCE") number("Width %", "width", 0, 200, 1);
  auto all = [this, show] { if (const json* t = Doc::track(con_->p(), id)) for (const auto& s : show) s(*t); };
  connect(con_->ctx->doc, &Doc::changed, d, all);
  all();
  d->adjustSize();
  d->move(pan_->mapToGlobal(QPoint(0, pan_->height() + 2)));
  d->show();
  first->setFocus(); first->selectAll();
}
void Strip::overs(int n) {
  over_ = n;
  overs_->setText(n == 1 ? QObject::tr("1 clip") : QObject::tr("%1 clips").arg(n));
  overs_->setStyleSheet(QString("padding:0;font-size:10px;color:%1;background:%2").arg((n ? theme::text : theme::dim).name(), (n ? theme::rec : theme::bg).name()));
}
void Strip::feed(const json& meters) {
  auto it = meters.find(id);
  if (it == meters.end()) return;
  meter->setMode(con_->meterMode);
  meter->setK(kind == "MAIN" ? con_->kScale : 0);
  meter->feed(*it);
  if (overs_ && over_ != con_->overs) overs(con_->overs);
  if (peak_) peak_->setText(con_->meterMode == Meter::Lufs && !meter->k() ? dbText(jv(*it, "lufsIntegrated", -200.0)) : dbText(meter->holdDb()));
}
void Strip::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.setRenderHint(QPainter::Antialiasing);
  g.setPen(Qt::NoPen);
  g.setBrush(selected_ ? QColor(255, 255, 255, 30) : kind == "MAIN" ? QColor(0xf2, 0x92, 0x2e, 24) : QColor(255, 255, 255, 9));
  g.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 6, 6);
  // head: kind icon and a colour thread; foot: name plate
  drawIcon(g, QRectF(5, 4, 13, 13), kindIcon(shown_), col_);
  double from = 22;
  if (number_) {
    QFont s = font(); s.setPixelSize(10); g.setFont(s); g.setPen(theme::dim);
    g.drawText(QRectF(22, 3, 30, 15), Qt::AlignVCenter, QString::number(number_));
    from += g.fontMetrics().horizontalAdvance(QString::number(number_)) + 5;
  }
  g.setPen(QPen(col_, 2));
  if (from < width() - 7) g.drawLine(QPointF(from, 10.5), QPointF(width() - 7, 10.5));
  QColor plate = col_; plate.setAlpha(dimmed_ ? 70 : 220);
  g.setPen(Qt::NoPen);
  g.setBrush(plate);
  g.drawRoundedRect(QRectF(3, height() - 22, width() - 6, 19), 5, 5);
  QFont f = font(); f.setBold(true); f.setPixelSize(11); g.setFont(f);
  g.setPen(dimmed_ ? theme::text : plate.lightness() > 120 ? theme::line : theme::text);
  g.drawText(QRect(6, height() - 22, width() - 12, 19), Qt::AlignCenter, g.fontMetrics().elidedText(name_, Qt::ElideRight, width() - 12));
}
void Strip::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::RightButton) { if (!con_->ctx->tracks.contains(q(id))) con_->select(id, {}); con_->channelMenu(id, e->globalPosition().toPoint()); return; }
  con_->select(id, e->modifiers());
}

// ================================================================ ChannelList
ChannelList::ChannelList(Console* c, QWidget* p) : QWidget(p), con_(c) {
  setFixedWidth(150);
  search = new QLineEdit(this);
  search->setObjectName("channelSearch");
  search->setPlaceholderText(QObject::tr("Find a channel"));
  search->setClearButtonEnabled(true);
  search->setGeometry(4, 3, 142, 22);
  connect(search, &QLineEdit::textChanged, this, [this] { con_->sync(); });
}
void ChannelList::sync(const json& p) {
  rows_.clear();
  auto add = [&](const json& t, const std::string& id) {
    if (mix::isChannel(t) && jq(t, "name").contains(search->text(), Qt::CaseInsensitive))
      rows_.push_back({id, jq(t, "name"), colorOf(t), kindIcon(t), jv(jo(t, "extra"), "mixerHidden", false), con_->ctx->tracks.contains(q(id))});
  };
  for (const auto& t : ja(p, "tracks")) add(t, js(t, "id"));
  add(jo(p, "master"), "master");
  scroll_ = std::clamp(scroll_, 0, std::max(0, int(rows_.size()) - 1));
  update();
}
void ChannelList::paintEvent(QPaintEvent*) {
  QPainter g(this);
  for (int i = scroll_; i < int(rows_.size()); ++i) {
    const Row& r = rows_[i];
    const int y = 30 + (i - scroll_) * 20;
    if (y > height()) break;
    if (r.sel) g.fillRect(QRect(0, y, width(), 19), theme::control);
    drawIcon(g, QRectF(4, y + 3, 14, 13), Ico::Eye, r.hidden ? theme::grid : theme::text);
    drawIcon(g, QRectF(24, y + 3, 13, 13), r.ico, r.col);
    g.setPen(r.hidden ? theme::dim : theme::text);
    g.drawText(QRect(42, y, width() - 46, 19), Qt::AlignVCenter, g.fontMetrics().elidedText(r.name, Qt::ElideRight, width() - 46));
  }
}
void ChannelList::mousePressEvent(QMouseEvent* e) {
  const int i = at(e->position().y());
  if (i < 0) return;
  const Row r = rows_[i];
  if (e->button() == Qt::RightButton) { if (!r.sel) con_->select(r.id, {}); con_->channelMenu(r.id, e->globalPosition().toPoint()); }
  else if (e->position().x() < 21) { if (r.id != "master") con_->setHidden(r.id, !r.hidden); }
  else { con_->select(r.id, e->modifiers()); con_->reveal(r.id); }
}
void ChannelList::mouseDoubleClickEvent(QMouseEvent* e) { if (const int i = at(e->position().y()); i >= 0 && e->position().x() > 21) con_->rename(rows_[i].id); }

// ================================================================ Overview
class Card : public QWidget {  // one stage of the path
 public:
  Card(QString title, QColor c, bool on, QWidget* p) : QWidget(p), title_(tl(title)), col_(c), on_(on) { body = new QVBoxLayout(this); body->setContentsMargins(8, 26, 8, 8); body->setSpacing(4); setFixedWidth(172); }
  QVBoxLayout* body;
  std::function<void()> power, open;
  std::function<void(QPoint)> menu;

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(Qt::NoPen); g.setBrush(theme::control);
    g.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 6, 6);
    g.setPen(Qt::NoPen); g.setBrush(on_ ? col_ : theme::grid);
    g.drawRoundedRect(QRectF(1, 1, width() - 2, 3), 1.5, 1.5);
    if (power) drawIcon(g, QRectF(7, 8, 13, 13), Ico::Power, on_ ? theme::play : theme::dim);
    QFont f = font(); f.setBold(true); g.setFont(f); g.setPen(on_ ? theme::text : theme::dim);
    g.drawText(QRect(power ? 25 : 8, 5, width() - 32, 19), Qt::AlignVCenter, g.fontMetrics().elidedText(title_, Qt::ElideRight, width() - 34));
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (e->button() == Qt::RightButton) { if (menu) menu(e->globalPosition().toPoint()); }
    else if (power && e->position().y() < 24 && e->position().x() < 23) power();
  }
  void mouseDoubleClickEvent(QMouseEvent*) override { if (open) open(); }

 private:
  QString title_;
  QColor col_;
  bool on_;
};
void Overview::show(const std::string& id, const json& p) {
  const json* t = Doc::track(p, id);
  if (!t) return;
  json key = {id, js(*t, "name"), jo(*t, "fx"), ja(*t, "sends"), jo(*t, "output"), jo(*t, "input"), jv(*t, "volume", 1.0), jv(*t, "pan", 0.0), jv(*t, "trim", 1.0), jv(*t, "phaseInvert", false), js(*t, "panMode")};
  if (key == shown_) return;
  if (QApplication::mouseButtons() != Qt::NoButton && id == shownId) return;  // rebuilt when the drag ends
  shown_ = key;
  shownId = id;
  while (QLayoutItem* i = row_->takeAt(0)) { if (i->widget()) { i->widget()->hide(); i->widget()->deleteLater(); } delete i; }
  const QColor col = colorOf(*t);
  auto label = [&](Card* c, const QString& s) { auto* l = new QLabel(c); l->setTextFormat(Qt::PlainText); l->setText(s); l->setWordWrap(true); l->setStyleSheet("color:" + theme::dim.name()); c->body->addWidget(l); };
  auto button = [&](Card* c, const QString& s, auto fn) { auto* b = new QToolButton(c); b->setText(tl(s)); b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); c->body->addWidget(b); connect(b, &QToolButton::clicked, c, [fn, b] { fn(b->mapToGlobal(QPoint(0, b->height()))); }); return b; };
  Console* con = con_;
  const std::string kind = mix::kindOf(*t);

  auto* in = new Card("Input", col, true, this);
  label(in, jq(*t, "name") + " (" + q(kind).toLower() + ")");
  if (kind == "AUDIO" || kind == "INSTRUMENT") button(in, "Source...", [con, id](QPoint at) { con->inputMenu(id, at); });
  auto* k = new Knob(-24, 24, 0, in); k->setLabel(QObject::tr("Input gain")); k->setBipolar(true); k->format = [](double v) { return dbText(v) + " dB"; }; k->setValue(std::clamp(toDb(jv(*t, "trim", 1.0)), -24.0, 24.0));
  k->changed = [con, id](double v) { con->value(id, "trim", toGain(v)); };
  k->done = [con] { con->release(); };
  in->body->addWidget(k, 0, Qt::AlignHCenter);
  button(in, jv(*t, "phaseInvert", false) ? QObject::tr("Polarity: reversed") : QObject::tr("Polarity: normal"), [con, id](QPoint) { con->act(id, "mixer.polarity"); });
  in->body->addStretch();
  row_->addWidget(in);

  for (const char* pos : {"PRE", "POST"}) {
    if (!std::strcmp(pos, "POST")) {
      auto* fd = new Card("Fader", col, true, this);
      auto* f = new Fader(fd); f->setGain(jv(*t, "volume", 1.0)); f->setObjectName("overviewFader");
      f->pressed = [con, id] { con->grab(); con->touch(id, "volume", true); }; f->changed = [con, id](double g) { con->value(id, "volume", g); }; f->done = [con, id] { con->touch(id, "volume", false); con->release(); };
      fd->body->addWidget(f, 1, Qt::AlignHCenter);
      label(fd, tr("%1 dB, pan %2").arg(dbText(toDb(jv(*t, "volume", 1.0)))).arg(qRound(jv(*t, "pan", 0.0) * 100)));
      row_->addWidget(fd);
    }
    for (const auto& x : ja(jo(*t, "fx"), "slots")) {
      const bool post = js(x, "position", "POST_FADER") == "POST_FADER" && !jv(jo(x, "extra"), "instrument", false);
      if (post != !std::strcmp(pos, "POST")) continue;
      const std::string fx = js(x, "id"), pid = js(x, "pluginId");
      auto* c = new Card(jq(x, "name", "Insert"), post ? theme::mute : theme::meter, !jv(x, "bypass", false), this);
      c->setObjectName("card." + q(fx));
      c->power = [con, id, fx] { con->focusInsert(id, fx); con->ctx->run("mixer.insert.bypass"); };
      c->open = [con, id, fx] { con->openInsert(id, fx); };
      c->menu = [con, id, fx](QPoint at) { con->insertMenu(id, fx, at); };
      if (hasGraph(pid)) { QWidget* g = createPluginGraph(con->ctx, id, fx, c); g->setFixedHeight(130); c->body->addWidget(g); }
      else {
        auto* grid = new QGridLayout; int n = 0;
        for (const Param& pr : pluginParams(pid)) {
          if (pr.stepped) continue;
          auto* kb = new Knob(pr.min, pr.max, pr.def, c); kb->setLabel(pr.name); kb->setLog(pr.unit == "Hz"); kb->setBipolar(pr.min < 0 && pr.max > 0 && pr.def == 0); kb->setValue(fxParam(x, pr));
          kb->format = [pid, pr](double v) { return paramText(pid, pr, v); };
          kb->changed = [con, id, fx, pr](double v) { con->edit("Change " + pr.name, [&](json& j) { if (json* s0 = mix::slot(*Doc::track(j, id), fx)) setFxParam(*s0, pr, v); }, "fx." + q(fx) + "." + QString::number(pr.id)); };
          kb->done = [con] { con->release(); };
          grid->addWidget(kb, n / 2, n % 2);
          if (++n == 4) break;
        }
        c->body->addLayout(grid);
      }
      c->body->addStretch();
      row_->addWidget(c);
    }
    if (!std::strcmp(pos, "PRE")) {
      auto* add = new QToolButton(this); add->setIcon(icon(Ico::Plus)); add->setToolTip(QObject::tr("Add an insert"));
      connect(add, &QToolButton::clicked, this, [con, id, add] { con->insertMenu(id, "", add->mapToGlobal(QPoint(0, add->height()))); });
      row_->addWidget(add, 0, Qt::AlignVCenter);
    }
  }
  if (id != "master") {
    auto* sd = new Card("Sends", col, true, this);
    for (const auto& x : ja(*t, "sends")) {
      const json* d = Doc::track(p, js(x, "targetTrackId"));
      const std::string sid = js(x, "id");
      auto* h = new QHBoxLayout;
      auto* kn = new Knob(0, 1, faderPos(0), sd); kn->setLabel(d ? jq(*d, "name") : "Hardware"); kn->setValue(faderPos(toDb(jv(x, "level", 1.0)))); kn->format = [](double v) { return dbText(faderDb(v)); };
      kn->changed = [con, id, sid](double v) { con->edit("Send level", [&](json& j) { (*mix::send(*Doc::track(j, id), sid))["level"] = toGain(faderDb(v)); }, "mix.send." + q(sid)); };
      const bool tied = jv(x, "followPan", false); auto* pn = new Knob(-1, 1, 0, sd); pn->setLabel(tied ? QObject::tr("Pan (channel)") : js(x, "point", "POST_FADER") == "POST_FADER" ? QObject::tr("Pan (post)") : QObject::tr("Pan (pre)")); pn->setBipolar(true); pn->setValue(jv(tied ? *t : x, "pan", 0.0));
      pn->changed = [con, id, sid](double v) { con->edit("Send pan", [&](json& j) { json& x = *mix::send(*Doc::track(j, id), sid); x["pan"] = v; x.erase("followPan"); }, "mix.sendpan." + q(sid)); };
      kn->done = pn->done = [con] { con->release(); };
      kn->menu = pn->menu = [con, id, sid](QPoint at) { con->sendMenu(id, sid, at, false); };
      h->addWidget(kn); h->addWidget(pn);
      sd->body->addLayout(h);
    }
    button(sd, "Add send...", [con, id](QPoint at) { con->sendMenu(id, "", at, false); });
    sd->body->addStretch();
    row_->addWidget(sd);
  }
  auto* out = new Card("Output", col, true, this);
  button(out, mix::outputName(p, *t), [con, id](QPoint at) { con->outputMenu(id, at); });
  out->body->addStretch();
  row_->addWidget(out);
  row_->addStretch(1);
  for (int i = 0; i < row_->count(); ++i) if (QWidget* w = row_->itemAt(i)->widget()) w->show();  // else the layout counts them as hidden
  setMinimumWidth(row_->minimumSize().width());
}
void Overview::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.setPen(QPen(theme::accent, 2));
  g.drawLine(20, 22, std::max(20, childrenRect().right() - 20), 22);
}

// ================================================================ Console
Console::Console(AppContext* c, QWidget* parent) : QWidget(parent), ctx(c), keys_(c, {"mixer."}) {
  setObjectName("mixer");
  setStyleSheet(ui::styleSheet());
  setFocusPolicy(Qt::ClickFocus);
  QPalette own = palette(); own.setColor(QPalette::Window, theme::panel); setPalette(own);  // shown when it has a window of its own
  commands();

  auto* v = new QVBoxLayout(this); v->setContentsMargins(0, 0, 0, 0); v->setSpacing(0);
  auto* tools = new Tools(this); tools->setObjectName("tools");
  auto* bar = new QHBoxLayout(tools); bar->setContentsMargins(4, 3, 4, 3); bar->setSpacing(3);
  auto btn = [&](const char* id, int ico, const QString& txt, bool chk = false) { auto* b = static_cast<QToolButton*>(cmdButton(ctx, id, ico, txt, this, chk)); bar->addWidget(b); if (chk) flags_[id] = b; if (ico >= 0 && !txt.isEmpty()) tools->shrink.push_back(b); if (ico < 0) b->setMinimumWidth(34); return b; };  // the rest shorten their text after that
  btn("mixer.show.list", int(Ico::Eye), "", true);
  btn("mixer.width.all", int(Ico::Narrow), "", true);
  btn("mixer.overview", int(Ico::Link), "Channel", true);
  bar->addSpacing(8);
  btn("mixer.show.io", -1, "I/O", true); btn("mixer.show.inserts", -1, "Inserts", true); btn("mixer.show.sends", -1, "Sends", true); btn("mixer.show.cues", -1, "Cues", true);
  bar->addSpacing(8);
  btn("mixer.mono", -1, "Mono", true)->setToolTip(QObject::tr("Hear the main output in mono; exports stay as they are"));
  auto* dim = btn("mixer.solo.dim", -1, "Dim solo", true); dim->setToolTip(QObject::tr("Channels that are not soloed stay audible, turned down. Right-click for how much (Shift+D)"));
  dim->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(dim, &QWidget::customContextMenuRequested, this, [this, dim](QPoint at) {
    QMenu* m = popup(); m->setObjectName("dimMenu");
    for (int db : {-6, -12, -18, -24}) { auto* a = m->addAction(QObject::tr("%1 dB").arg(db)); a->setCheckable(true); a->setChecked(setting("dimSoloDb", -12).get<int>() == db); connect(a, &QAction::triggered, this, [this, db] { store("dimSoloDb", db); }); }
    m->popup(dim->mapToGlobal(at));
  });
  btn("mixer.solo.clear", -1, "Clear S"); btn("mixer.mute.clear", -1, "Clear M");
  auto* mm = btn("mixer.meter.mode", int(Ico::Wave), "Peak"); mm->setObjectName("meterMode");
  if (const int k = QSettings().value("mixer/kScale", 0).toInt(); k == 20 || k == 14 || k == 12) kScale = k;
  setMeter(meterMode, QSettings().value("mixer/preFader", false).toBool());
  bar->addStretch();
  btn("mixer.group.create", int(Ico::Link), "Group"); btn("mixer.instruments", int(Ico::Keys), "Instruments"); btn("mixer.scene.menu", int(Ico::Scene), "Scenes"); btn("mixer.add.menu", int(Ico::Plus), "Channel");
  v->addWidget(tools);

  auto* h = new QHBoxLayout; h->setSpacing(2);
  list_ = new ChannelList(this, this); list_->setObjectName("channelList");
  groups_ = new QListWidget(this); groups_->setObjectName("groupList"); groups_->setAccessibleName(QObject::tr("Groups"));
  groups_->setFixedWidth(150); groups_->setContextMenuPolicy(Qt::CustomContextMenu);
  groups_->setToolTip(QObject::tr("Tick: the group links its channels. Double-click: rename. Right click: what it links"));
  auto* side = new QVBoxLayout; side->setSpacing(2); side->addWidget(list_, 1); side->addWidget(groups_);
  h->addLayout(side);
  connect(groups_, &QListWidget::itemChanged, this, [this](QListWidgetItem* i) {
    const std::string id = s(i->data(Qt::UserRole).toString()), name = s(i->text().trimmed());
    const bool on = i->checkState() == Qt::Checked;
    QTimer::singleShot(0, this, [=, this] {  // the edit fills the list again
      edit("Group", [&](json& j) { for (json& g : arr(j, "groups")) if (js(g, "id") == id) { g["active"] = on; if (!name.empty()) g["name"] = name; } });
      shownGroups_ = nullptr; syncGroups();
    });
  });
  connect(groups_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& at) {
    auto* i = groups_->itemAt(at);
    if (!i) return;
    const std::string id = s(i->data(Qt::UserRole).toString());
    auto of = [this, id] { QSet<QString> v; for (const json& t : ja(p(), "tracks")) { const json& l = ja(t, "groupIds"); if (std::find(l.begin(), l.end(), json(id)) != l.end()) v.insert(jq(t, "id")); } return v; };
    QMenu* m = popup(); m->setObjectName("groupListMenu");
    connect(m->addAction(QObject::tr("Select its channels")), &QAction::triggered, this, [this, of] { ctx->select(of(), {}); });
    connect(m->addAction(QObject::tr("Rename...")), &QAction::triggered, this, [this, id] { for (int k = 0; k < groups_->count(); ++k) if (s(groups_->item(k)->data(Qt::UserRole).toString()) == id) groups_->editItem(groups_->item(k)); });
    connect(m->addAction(QObject::tr("Remove the group")), &QAction::triggered, this, [this, id] { edit("Remove group", [&](json& j) { mix::dropGroup(j, id); }); });
    m->addSeparator();
    linkMenu(m, id, {});
    m->addSeparator();
    connect(m->addAction(ctx->commands.value("mixer.group.suspend").title), &QAction::triggered, this, [this] { ctx->run("mixer.group.suspend"); });
    m->popup(groups_->viewport()->mapToGlobal(at));
  });
  stack_ = new QStackedWidget(this);
  scroll_ = new QScrollArea(this); scroll_->setWidgetResizable(true); scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  bed_ = new QWidget; bed_->setObjectName("bed"); bed_->setStyleSheet("#bed{background:transparent}"); bedRow_ = new QHBoxLayout(bed_); bedRow_->setContentsMargins(0, 0, 0, 0); bedRow_->setSpacing(2);
  scroll_->setWidget(bed_);
  ovScroll_ = new QScrollArea(this); ovScroll_->setWidgetResizable(true);
  overview_ = new Overview(this, nullptr); overview_->setObjectName("overview");
  ovScroll_->setWidget(overview_);
  stack_->addWidget(scroll_); stack_->addWidget(ovScroll_);
  h->addWidget(stack_, 1);
  mainRow_ = new QHBoxLayout; h->addLayout(mainRow_);
  v->addLayout(h, 1);

  connect(ctx->doc, &Doc::changed, this, [this] { if (ctx->doc->historic() && ctx->doc->historicStep().isEmpty()) overs = 0; sync(); });  // another session
  connect(ctx, &AppContext::selectionChanged, this, [this] { sync(); });
  connect(ctx->engine, &EngineBridge::polled, this, [this](const json& s) { polled(s); });
  sync();
}
void Console::polled(const json& s) {
  const json& m = jo(s, "meters");
  if (jv(jo(m, "master"), "clip", false)) {  // large audio buffers leave polls with nothing new in between
    if (!sinceOver_.isValid() || sinceOver_.elapsed() > 150) ++overs;
    sinceOver_.start();
  }
  if (!isVisible()) return;
  for (Strip* x : strips_) x->feed(m);
}
void Console::syncGroups() {
  json now = json::array();
  for (const json& g : ja(p(), "groups")) {
    QStringList in;
    for (const json& t : ja(p(), "tracks")) { const json& l = ja(t, "groupIds"); if (std::find(l.begin(), l.end(), json(js(g, "id"))) != l.end()) in << jq(t, "name"); }
    now.push_back({js(g, "id"), js(g, "name"), jv(g, "active", true), s(in.join(", "))});
  }
  if (now == shownGroups_) return;  // not under a name being typed
  shownGroups_ = now;
  const QSignalBlocker b(groups_);
  const int row = groups_->currentRow();
  groups_->clear();
  for (const json& g : now) {
    auto* i = new QListWidgetItem(QString::fromStdString(g[1]), groups_);
    i->setData(Qt::UserRole, QString::fromStdString(g[0]));
    i->setFlags(i->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable);
    i->setCheckState(g[2].get<bool>() ? Qt::Checked : Qt::Unchecked);
    i->setToolTip(QString::fromStdString(g[3]));
  }
  groups_->setCurrentRow(std::min(row, groups_->count() - 1));
  groups_->setFixedHeight(std::clamp(groups_->count(), 1, 6) * std::max(18, groups_->sizeHintForRow(0)) + 6);
}
void Console::sync() {
  if (inSync_) return;
  inSync_ = true;
  dim_ = setting("dimSolo", false).get<bool>();
  const Sections sec{setting("io", true).get<bool>(), setting("inserts", true).get<bool>(), setting("sends", true).get<bool>(), setting("cues", false).get<bool>()};
  const bool allNarrow = setting("narrow", false).get<bool>(), listOn = setting("list", true).get<bool>();
  list_->setVisible(listOn);
  syncGroups();
  groups_->setVisible(listOn && groups_->count());
  for (auto& [id, on] : std::map<std::string, bool>{{"mixer.show.list", listOn}, {"mixer.width.all", allNarrow}, {"mixer.show.io", sec.io}, {"mixer.show.inserts", sec.inserts}, {"mixer.show.sends", sec.sends}, {"mixer.show.cues", sec.cues}, {"mixer.solo.dim", dim_}, {"mixer.mono", mono_}, {"mixer.overview", stack_->currentIndex() == 1}})
    if (flags_.count(id)) flags_[id]->setChecked(on);

  struct Want { std::string id, kind; bool narrow; };
  std::vector<Want> want;
  // sources first, then returns, buses, cues and controls: the order the signal travels
  for (const char* kinds : {"AUDIO INSTRUMENT", "FX", "BUS", "CUE", "VCA"})
    for (const auto& t : ja(p(), "tracks")) {
      if (!mix::isChannel(t) || jv(jo(t, "extra"), "mixerHidden", false)) continue;
      const std::string k = mix::kindOf(t);
      if (QString(kinds).split(' ').contains(q(k)) && jq(t, "name").contains(list_->search->text(), Qt::CaseInsensitive)) want.push_back({js(t, "id"), k, jv(jo(t, "extra"), "mixerNarrow", allNarrow)});
    }
  want.push_back({"master", "MAIN", false});
  QString key = QString("%1%2%3%4").arg(sec.io).arg(sec.inserts).arg(sec.sends).arg(sec.cues);
  for (auto& w : want) key += "|" + q(w.id) + q(w.kind) + (w.narrow ? "n" : "w");
  const bool rebuilt = key != layoutKey_;
  if (rebuilt) {
    layoutKey_ = key;
    for (Strip* x : strips_) { x->hide(); x->setParent(nullptr); x->deleteLater(); }
    strips_.clear();
    while (QLayoutItem* i = bedRow_->takeAt(0)) delete i;
    while (QLayoutItem* i = mainRow_->takeAt(0)) delete i;
    for (auto& w : want) {
      auto* x = new Strip(this, w.id, w.kind, w.narrow, sec, w.kind == "MAIN" ? static_cast<QWidget*>(this) : bed_);
      (w.kind == "MAIN" ? mainRow_ : bedRow_)->addWidget(x);
      x->show();
      strips_.push_back(x);
    }
    bedRow_->addStretch(1);
  }
  // names of other channels, groups and VCAs appear on every strip
  json shared = json::array();
  for (const auto& t : ja(p(), "tracks")) shared.push_back({js(t, "id"), js(t, "name")});
  shared.push_back(ja(p(), "groups"));
  static const json none;
  const bool force = rebuilt || shared != lastMeters_;
  lastMeters_ = std::move(shared);
  for (Strip* x : strips_) x->sync(p(), force);
  list_->sync(p());
  if (stack_->currentIndex() == 1) overview_->show(overviewId(), p());
  inSync_ = false;
}
void Console::select(const std::string& id, Qt::KeyboardModifiers m) {
  insFx_.clear();  // the channel is meant now, not one of its inserts
  QSet<QString> t = ctx->tracks;
  const QString x = q(id);
  if (m & Qt::ControlModifier) { if (!t.remove(x)) t.insert(x); }
  else if (m & Qt::ShiftModifier && !t.isEmpty()) {
    int a = -1, b = -1, k = 0;
    for (Strip* s0 : strips_) { if (t.contains(q(s0->id)) && a < 0) a = k; if (s0->id == id) b = k; ++k; }
    if (a >= 0 && b >= 0) for (int i = std::min(a, b); i <= std::max(a, b); ++i) t.insert(q(strips_[i]->id));
  } else {
    t = {x};
    for (const auto& o : mix::linked(p(), id, "volume")) {  // selecting one member selects groups that link selection
      for (const auto& g : ja(p(), "groups")) if (jv(g, "active", true) && ja(g, "params").dump().find("SELECTION") != std::string::npos)
        if (const json* tk = Doc::track(p(), o); tk && ja(*tk, "groupIds").dump().find(js(g, "id")) != std::string::npos) t.insert(q(o));
    }
  }
  ctx->select(t, ctx->clips);
}
void Console::reveal(const std::string& id) { for (Strip* x : strips_) if (x->id == id && x->kind != "MAIN") scroll_->ensureWidgetVisible(x); }
void Console::rename(const std::string& id) {
  const json* t = Doc::track(p(), id);
  if (!t) return;
  auto* d = new QInputDialog(this);
  d->setAttribute(Qt::WA_DeleteOnClose);
  d->setWindowTitle(QObject::tr("Rename channel")); d->setLabelText(QObject::tr("Name")); d->setTextValue(jq(*t, "name"));
  connect(d, &QInputDialog::textValueSelected, this, [this, id](const QString& n) { edit("Rename channel", [&](json& j) { if (json* x = Doc::track(j, id)) (*x)["name"] = n.toStdString(); }); });
  d->open();
}

json Strip::dropped(const QMimeData* m) const {
  const json j = json::parse(m->data("application/x-openstudio-item").toStdString(), nullptr, false);
  if (js(j, "type") != "plugin" || kind == "VCA" || (jv(j, "instrument", false) && kind != "INSTRUMENT")) return nullptr;
  return j;
}
void Strip::dropEvent(QDropEvent* e) {
  const json j = dropped(e->mimeData());
  if (j.is_null()) return;
  if (sends && sends->isVisible() && sends->isEnabled() && sends->geometry().contains(e->position().toPoint()) && !jv(j, "instrument", false)) {  // a return of its own, and a send to it
    e->acceptProposedAction();
    Console* con = con_;
    con->edit("Add effects channel", [&, from = id](json& p) { const std::string fx = mix::addChannel(p, "AUX", js(j, "name")); mix::addInsert(p, fx, js(j, "id"), js(j, "name"), false); mix::addSends(p, from, fx, "POST_FADER", Console::grouped()); });
    return;
  }
  int index = -1;  // anywhere on the strip appends; over the list, the nearest gap
  if (inserts && inserts->isVisible() && inserts->geometry().contains(e->position().toPoint()))
    index = std::max(0, inserts->indexAt(inserts->mapFrom(this, e->position().toPoint()).y() + kRow / 2));
  e->acceptProposedAction();
  Console* con = con_;  // the edit may rebuild the strips
  const std::string to = id;
  con->edit("Add insert", [&](json& p) { con->focusInsert(to, mix::addInserts(p, to, js(j, "id"), js(j, "name"), jv(j, "instrument", false), index, Console::grouped())); });
}
void Console::dropSend(const std::string& track, const std::string& snd, QPoint global, bool take) {
  for (Strip* x : strips_) {
    if (x->id == track || !x->visibleRegion().contains(x->mapFromGlobal(global))) continue;
    json now = p();
    if ((take ? mix::moveSend(now, track, snd, x->id) : mix::copySend(now, track, snd, x->id)).empty()) { emit ctx->message(QObject::tr("This send cannot go on that channel")); return; }
    edit(take ? "Move send" : "Copy send", [&](json& j) { j = std::move(now); });  // may rebuild the strips
    return;
  }
}
void Console::dropInsert(const std::string& track, const std::string& fx, QPoint global, bool copy, bool move) {
  for (Strip* x : strips_) {
    if (!x->inserts || !x->visibleRegion().contains(x->mapFromGlobal(global))) continue;  // not one scrolled out of sight
    if (x->kind == "VCA") return;
    const std::string to = x->id;
    int idx = x->inserts->indexAt(x->inserts->mapFromGlobal(global).y() + kRow / 2);
    idx = std::max(0, idx);
    if (to == track && !copy) {
      const auto& sl = ja(jo(*Doc::track(p(), track), "fx"), "slots");
      int from = 0; while (from < int(sl.size()) && js(sl[from], "id") != fx) ++from;
      if (idx > from) --idx;
      edit("Reorder inserts", [&](json& j) { mix::moveInsert(j, track, fx, idx); });
    } else {
      ctx->run("plugin.capture");  // as it sounds now, not as it was loaded
      const json* s0 = mix::slot(*Doc::track(p(), track), fx);
      if (s0 && jv(jo(*s0, "extra"), "instrument", false) && x->kind != "INSTRUMENT") return;
      if (to != track && move) edit("Move insert", [&](json& j) { focusInsert(to, mix::moveInsertTo(j, track, fx, to, idx)); });
      else edit("Copy insert", [&](json& j) { focusInsert(to, mix::copyInsert(j, track, fx, to, idx)); });
    }
    return;
  }
  // anywhere else that takes drops: a track of the arrangement, the inspector
  QWidget* w = window()->childAt(window()->mapFromGlobal(global));  // the same window first: Wayland does not say where windows are
  if (!w) w = QApplication::widgetAt(global);
  while (w && !w->acceptDrops()) w = w->parentWidget();
  if (!w || w == this || isAncestorOf(w)) return;
  QMimeData m;
  m.setData("application/x-openstudio-item", QByteArray::fromStdString(json{{"type", "insert"}, {"track", track}, {"fx", fx}}.dump()));
  const QPoint at = w->mapFromGlobal(global);
  QDragEnterEvent in(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier);  // Qt delivers a drop only to what took the entry
  QApplication::sendEvent(w, &in);
  QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(w, &e);
}
void Console::insertStep(int d) {
  const json* t = Doc::track(p(), insTrack_);
  if (!t) return;
  const auto& sl = ja(jo(*t, "fx"), "slots");
  for (int i = 0; i < int(sl.size()); ++i)
    if (js(sl[i], "id") == insFx_) { const int to = i + d; if (to >= 0 && to < int(sl.size())) edit("Reorder inserts", [&](json& j) { mix::moveInsert(j, insTrack_, insFx_, to); }); return; }
}

// ---------------------------------------------------------------- menus
void Console::pluginMenu(QMenu* m, std::function<void(const PluginInfo&)> pick, int instruments) {
  std::map<QString, QMenu*> sub;
  for (const PluginInfo& i : pluginList(ctx)) {
    if (instruments > 0 ? !i.instrument : i.instrument) continue;
    QMenu*& s0 = sub[i.category];
    if (!s0) s0 = m->addMenu(i.category);
    connect(s0->addAction(i.name), &QAction::triggered, this, [pick, i] { pick(i); });
  }
}
void Console::insertMenu(const std::string& track, const std::string& fx, QPoint at) {
  QMenu* m = popup();
  const json* t = Doc::track(p(), track);
  if (!t) return;
  if (fx.empty()) {
    if (mix::kindOf(*t) == "INSTRUMENT")
      pluginMenu(m->addMenu(QObject::tr("Instrument")), [this, track](const PluginInfo& i) {
        edit("Set instrument", [&](json& j) { mix::setInstrument(j, track, i.id, s(i.name)); });
      }, 1);
    pluginMenu(m, [this, track](const PluginInfo& i) { edit("Add " + i.name, [&](json& j) { focusInsert(track, mix::addInserts(j, track, i.id, s(i.name), false, -1, grouped())); }); }, -1);
    m->addSeparator();
    auto* a = m->addAction(QObject::tr("Paste insert")); a->setEnabled(!clip_.is_null());
    connect(a, &QAction::triggered, this, [this, track] { focusInsert(track, insFx_); act(track, "mixer.insert.paste"); });
    connect(m->addAction(QObject::tr("Remove all inserts")), &QAction::triggered, this, [this, track] { clearRack(together(track), 0); });
  } else {
    focusInsert(track, fx);
    const json* x = mix::slot(*t, fx);
    if (!x) return;
    for (const char* id : {"mixer.insert.open", "mixer.insert.bypass", "mixer.insert.position", "mixer.insert.up", "mixer.insert.down", "mixer.insert.copy", "mixer.insert.paste", "mixer.insert.remove"}) {
      const Command c = ctx->commands.value(id);
      auto* a = m->addAction(c.title);
      a->setShortcut(c.key);
      if (!std::strcmp(id, "mixer.insert.paste")) a->setEnabled(!clip_.is_null());
      connect(a, &QAction::triggered, this, [this, track, fx, n = std::string(id)] { focusInsert(track, fx); act(track, n.c_str()); });
    }
    connect(m->addAction(QObject::tr("Remove all inserts")), &QAction::triggered, this, [this, track] { clearRack(together(track), 0); });
    const std::string plug = js(*x, "pluginId");
    m->addSeparator();
    connect(m->addAction(QObject::tr("Copy settings")), &QAction::triggered, this, [this, track, fx] { ctx->run("plugin.capture"); if (const json* t = Doc::track(p(), track)) if (const json* y = mix::slot(*t, fx)) copySettings(*y); });
    auto* put = m->addAction(QObject::tr("Paste settings")); put->setEnabled(canPasteSettings(plug));
    connect(put, &QAction::triggered, this, [this, track, fx] { edit("Paste settings", [&](json& j) { if (json* t = Doc::track(j, track)) if (json* y = mix::slot(*t, fx)) pasteSettings(*y); }); });
    connect(m->addAction(QObject::tr("Set as default")), &QAction::triggered, this, [this, track, fx] {
      ctx->run("plugin.capture");
      const json* t = Doc::track(p(), track); const json* y = t ? mix::slot(*t, fx) : nullptr;
      if (QString e; y && !setDefaultPreset(js(*y, "pluginId"), *y, &e)) QMessageBox::warning(this, QObject::tr("Set as default"), "The settings could not be stored: " + e);
    });
    auto* clear = m->addAction(QObject::tr("Clear default")); clear->setEnabled(hasDefaultPreset(plug));
    connect(clear, &QAction::triggered, this, [plug] { setDefaultPreset(plug, json(), nullptr); });
    m->addSeparator();
    const auto* d = sonora::ProcessorRegistry::find(js(*x, "pluginId"));
    pluginMenu(m->addMenu(QObject::tr("Replace with")), [this, track, fx](const PluginInfo& i) { edit("Replace insert", [&](json& j) { mix::replaceInsert(j, track, fx, i.id, s(i.name)); }); }, d && d->isInstrument ? 1 : -1);
    if (js(*x, "format") == "VST3") {  // its own window has no room for our preset bar
      QMenu* pm = m->addMenu(QObject::tr("Presets"));
      const std::string pid = js(*x, "pluginId");
      for (const json lib = presetLibrary(pid); const json& o : lib) {
        auto* a = pm->addAction(jq(o, "name")); a->setCheckable(true); a->setChecked(js(o, "name") == js(*x, "presetName"));
        connect(a, &QAction::triggered, this, [this, track, fx, o] { ctx->run("plugin.capture"); edit("Load preset " + jq(o, "name"), [&](json& j) { if (json* k = Doc::track(j, track)) if (json* y = mix::slot(*k, fx)) { (*y)["stateBase64"] = js(o, "state"); y->erase("params"); (*y)["presetName"] = js(o, "name"); } }); });
      }
      pm->addSeparator();
      connect(pm->addAction(QObject::tr("Save current settings...")), &QAction::triggered, this, [this, track, fx, pid] {
        bool ok; const QString n = QInputDialog::getText(this, QObject::tr("Save preset"), QObject::tr("Preset name"), QLineEdit::Normal, {}, &ok).trimmed();
        if (!ok || n.isEmpty()) return;
        ctx->run("plugin.capture");
        const json* k = Doc::track(p(), track); const json* y = k ? mix::slot(*k, fx) : nullptr;
        const std::string state = y ? js(*y, "stateBase64") : "";
        if (state.empty()) { QMessageBox::warning(this, QObject::tr("Save preset"), QObject::tr("The plug-in did not hand over its settings.")); return; }
        json l = presetLibrary(pid);
        if (std::any_of(l.begin(), l.end(), [&](const json& o) { return jq(o, "name") == n; }) && QMessageBox::question(this, QObject::tr("Save preset"), "There is already a preset called \"" + n + "\". Replace it in every session?") != QMessageBox::Yes) return;
        l.erase(std::remove_if(l.begin(), l.end(), [&](const json& o) { return jq(o, "name") == n; }), l.end());
        l.push_back({{"name", s(n)}, {"state", state}});
        if (QString e; !storePresetLibrary(pid, l, &e)) QMessageBox::warning(this, QObject::tr("Save preset"), "The preset could not be stored: " + e);
      });
    }
    if (ctx->links) {
      QMenu* ml = m->addMenu(QObject::tr("Link parameter to MIDI"));
      connect(ml, &QMenu::aboutToShow, this, [this, ml, track, fx, pid = js(*x, "pluginId")] {
        if (!ml->isEmpty()) return;
        MidiLinks::addTo(ml, ctx, track, "fx:" + fx + ":wet", "dry / wet");
        int n = 0;
        for (const Param& p : pluginParams(pid)) { if (++n > 400) break; MidiLinks::addTo(ml->addMenu(p.name), ctx, track, "fx:" + fx + ":" + std::to_string(p.id), p.name); }
      });
    }
    QMenu* sc = m->addMenu(QObject::tr("Sidechain source"));
    auto src = [&](const QString& n, const std::string& id) {
      auto* a = sc->addAction(n); a->setCheckable(true); a->setChecked(js(*x, "sidechainSource") == id);
      if (!id.empty() && mix::feeds(p(), track, id)) a->setEnabled(false);
      connect(a, &QAction::triggered, this, [this, track, fx, id] {
        edit("Sidechain source", [&](json& j) {
          if (!mix::setSidechain(j, track, fx, id)) return;
          json* s0 = mix::slot(*Doc::track(j, track), fx);
          for (const Param& pr : pluginParams(js(*s0, "pluginId"))) if (pr.name == "External SC") setFxParam(*s0, pr, !id.empty());
        });
      });
    };
    src(QObject::tr("None"), "");
    for (const auto& o : ja(p(), "tracks")) if (js(o, "id") != track && mix::isChannel(o) && js(o, "kind") != "VCA") src(jq(o, "name"), js(o, "id"));
    QMenu* cp = m->addMenu(QObject::tr("Copy to channel"));
    for (const auto& o : ja(p(), "tracks")) {
      if (js(o, "id") == track || !mix::isChannel(o) || js(o, "kind") == "VCA" || (d && d->isInstrument && js(o, "kind") != "INSTRUMENT")) continue;
      connect(cp->addAction(jq(o, "name")), &QAction::triggered, this, [this, track, fx, id = js(o, "id")] { edit("Copy insert", [&](json& j) { mix::copyInsert(j, track, fx, id); }); });
    }
  }
  m->popup(at);
}
void Console::sendMenu(const std::string& track, const std::string& snd, QPoint at, bool cue) {
  QMenu* m = popup();
  const json* t = Doc::track(p(), track);
  if (!t) return;
  if (snd.empty()) {
    for (const auto& o : ja(p(), "tracks")) {
      const std::string id = js(o, "id"), k = mix::kindOf(o);
      if (id == track || (cue ? k != "CUE" : (k != "FX" && k != "BUS"))) continue;
      auto* a = m->addAction(jq(o, "name"));
      a->setEnabled(!mix::feeds(p(), id, track));
      connect(a, &QAction::triggered, this, [this, track, id, cue] { edit("Add send", [&](json& j) { const auto sid = mix::addSends(j, track, id, cue ? "PRE_FADER" : "POST_FADER", grouped()); if (!sid.empty()) focusSend(track, sid); if (cue && !sid.empty()) (*mix::send(*Doc::track(j, track), sid))["extra"] = {{"cue", true}}; }); });
    }
    if (!m->isEmpty()) m->addSeparator();
    connect(m->addAction(QObject::tr("Remove all sends")), &QAction::triggered, this, [this, track, cue] { clearRack(together(track), 1 + cue); });
    if (cue) connect(m->addAction(QObject::tr("New cue mix")), &QAction::triggered, this, [this] { ctx->run("mixer.add.cue"); });
    else connect(m->addAction(QObject::tr("New effects channel")), &QAction::triggered, this, [this, track] { edit("Add effects channel", [&](json& j) { mix::addSends(j, track, mix::addChannel(j, "AUX", "Effects"), "POST_FADER", grouped()); }); });
  } else {
    focusSend(track, snd);
    for (const char* id : {"mixer.send.mute", "mixer.send.point", "mixer.send.sidechain", "mixer.send.polarity", "mixer.send.lock", "mixer.send.remove"}) {
      const Command c = ctx->commands.value(id);
      auto* a = m->addAction(c.title); a->setShortcut(c.key);
      connect(a, &QAction::triggered, this, [this, track, snd, i = QString(id)] { focusSend(track, snd); ctx->run(i); });
    }
    connect(m->addAction(QObject::tr("Remove all sends")), &QAction::triggered, this, [this, track, cue] { clearRack(together(track), 1 + cue); });
    MidiLinks::addTo(m, ctx, track, "send:" + snd + ":level", "send level");
    QMenu* pan = m->addMenu(QObject::tr("Pan"));
    for (int v : {-100, -50, 0, 50, 100}) connect(pan->addAction(v ? QString("%1 %2").arg(v < 0 ? QObject::tr("Left") : QObject::tr("Right")).arg(std::abs(v)) : QObject::tr("Centre")), &QAction::triggered, this, [this, track, snd, v] { edit("Send pan", [&](json& j) { mix::onTwins(j, track, snd, true, grouped(), [&](json& x) { x["pan"] = v / 100.0; x.erase("followPan"); }); }); });
    { const json* x = nullptr; for (const auto& o : ja(*t, "sends")) if (js(o, "id") == snd) x = &o; QAction* tie = new QAction(QObject::tr("Follow the channel"), pan); tie->setCheckable(true); tie->setChecked(x && jv(*x, "followPan", false)); pan->insertAction(pan->actions().first(), tie); connect(tie, &QAction::triggered, this, [this, track, snd] { focusSend(track, snd); ctx->run("mixer.send.followPan"); }); }
  }
  m->popup(at);
}
void Console::inputMenu(const std::string& id, QPoint at) {
  QMenu* m = popup();
  if (const json* t = Doc::track(p(), id); t && mix::kindOf(*t) != "AUDIO" && mix::kindOf(*t) != "INSTRUMENT") {  // what feeds a bus
    const auto from = mix::feeders(p(), id);
    if (from.empty()) m->addAction(QObject::tr("Nothing is routed or sent here"))->setEnabled(false);
    for (const auto& f : from) connect(m->addAction(jq(*Doc::track(p(), f), "name")), &QAction::triggered, this, [this, f] { select(f, {}); reveal(f); });
    if (from.size() > 1) { m->addSeparator(); connect(m->addAction(QObject::tr("Select all")), &QAction::triggered, this, [this, from] { QSet<QString> k; for (const auto& f : from) k.insert(q(f)); insFx_.clear(); ctx->select(k, ctx->clips); }); }
    m->popup(at);
    return;
  }
  auto set = [this, id](QMenu* to, const QString& n, json in) { connect(to->addAction(n), &QAction::triggered, this, [this, id, in] { edit("Input", [&](json& j) {
    const std::string kind = mix::kindOf(*Doc::track(j, id)), from = js(in, "sourceTrackId");
    for (const auto& i : together(id)) if (json* t = Doc::track(j, i); t && mix::kindOf(*t) == kind && (from.empty() || !mix::feeds(j, i, from))) { (*t)["input"] = in; if (!from.empty()) (*t)["channels"] = 2; }
  }); }); };
  set(m, QObject::tr("No input"), {{"kind", "NONE"}});
  const json* t = Doc::track(p(), id);
  if (t && js(*t, "kind") == "INSTRUMENT") {
    auto midi = [this, id](QMenu* to, const QString& n, bool on, std::function<void(json&)> fn) { auto* a = to->addAction(n); a->setCheckable(true); a->setChecked(on); connect(a, &QAction::triggered, this, [this, id, fn] { edit("Input", [&](json& j) { for (const auto& i : together(id)) if (json* t = Doc::track(j, i); t && mix::kindOf(*t) == "INSTRUMENT") fn(*t); }); }); };
    const QString now = ops::inputCode(*t);
    midi(m, QObject::tr("All MIDI inputs"), now == "MIDI_ALL", [](json& k) { ops::setInput(k, "MIDI_ALL"); });
    if (ctx->links) { ctx->links->refreshInputs(); for (const auto& [name, port] : ctx->links->inputs) midi(m, QString(name).replace("&", "&&"), now == "midi:" + port, [port](json& k) { ops::setInput(k, "midi:" + port); }); }
    if (now != "NONE") { QMenu* c = m->addMenu(QObject::tr("MIDI channel")); for (int i = 0; i <= 16; ++i) midi(c, i ? QString::number(i) : QObject::tr("All"), jv(jo(*t, "input"), "midiChannel", 0) == i, [i](json& k) { ops::setMidiChannel(k, i); }); }
  }
  // ponytail: first 8 hardware inputs; the engine does not publish the device channel count.
  QMenu *st = m->addMenu(QObject::tr("Stereo")), *mo = m->addMenu(QObject::tr("Mono")), *ch = t && mix::kindOf(*t) == "AUDIO" ? m->addMenu(QObject::tr("From channel")) : nullptr;
  for (int i = 0; i < 8; i += 2) set(st, QObject::tr("Input %1+%2").arg(i + 1).arg(i + 2), {{"kind", "AUDIO_HW"}, {"hw", {{"start", i}, {"count", 2}}}});
  for (int i = 0; i < 8; ++i) set(mo, QObject::tr("Input %1").arg(i + 1), {{"kind", "AUDIO_HW"}, {"hw", {{"start", i}, {"count", 1}}}});
  if (ch) for (const auto& o : ja(p(), "tracks")) if (js(o, "id") != id && mix::isChannel(o) && js(o, "kind") != "VCA" && !mix::feeds(p(), id, js(o, "id"))) set(ch, jq(o, "name"), {{"kind", "TRACK"}, {"sourceTrackId", js(o, "id")}});
  m->popup(at);
}
void Console::outputMenu(const std::string& id, QPoint at) {
  QMenu* m = popup();
  auto set = [this, id](QMenu* to, const QString& n, const char* k, const std::string& tg, int hw) { auto* a = to->addAction(n); connect(a, &QAction::triggered, this, [this, id, k, tg, hw] { edit("Output", [&](json& j) { for (const auto& i : together(id)) if (const json* t = Doc::track(j, i); t && mix::kindOf(*t) != "VCA" && (i != "master" || !std::strcmp(k, "HARDWARE"))) mix::setOutput(j, i, k, tg, hw); }); }); return a; };
  if (id != "master") {
    set(m, QObject::tr("Main"), "MASTER", "", 0);
    for (const auto& o : ja(p(), "tracks")) { const auto k = mix::kindOf(o); if (js(o, "id") != id && (k == "BUS" || k == "FX")) set(m, jq(o, "name"), "TRACK", js(o, "id"), 0)->setEnabled(!mix::feeds(p(), js(o, "id"), id)); }
    m->addSeparator();
  }
  QMenu* hw = m->addMenu(QObject::tr("Hardware"));
  for (int i = 0; i < 8; i += 2) set(hw, QObject::tr("Output %1+%2").arg(i + 1).arg(i + 2), "HARDWARE", "", i);
  if (id != "master") set(m, QObject::tr("No output"), "NONE", "", 0);
  m->popup(at);
}
void Console::autoMenu(const std::string& id, QPoint at) {
  QMenu* m = popup();
  const json* t = Doc::track(p(), id);
  for (const char* k : {"OFF", "READ", "TOUCH", "LATCH", "WRITE", "TRIM"}) {
    auto* a = m->addAction(tl(QString(k).left(1) + QString(k).mid(1).toLower())); a->setCheckable(true); a->setChecked(t && js(*t, "automationMode", "READ") == k);
    connect(a, &QAction::triggered, this, [this, id, k] { edit("Automation mode", [&](json& j) { (*Doc::track(j, id))["automationMode"] = k; }); });
  }
  m->popup(at);
}
void Console::linkMenu(QMenu* o, const std::string& gid, const QString& prefix) {
  const json& all = ja(p(), "groups");
  const auto g = std::find_if(all.begin(), all.end(), [&](const json& x) { return js(x, "id") == gid; });
  if (g == all.end()) return;
  auto on = [](const json& l, const std::string& k) { return std::find(l.begin(), l.end(), json(k)) != l.end(); };
  for (auto [n, k] : {std::pair{"Active", ""}, {"Level", "VOLUME"}, {"Pan", "PAN"}, {"Mute", "MUTE"}, {"Solo", "SOLO"}, {"Record arm", "REC_ARM"}, {"Monitoring", "MONITOR"}, {"Polarity", "POLARITY"}, {"Inserts", "INSERTS"}, {"Sends", "SENDS"}, {"Selection", "SELECTION"}, {"Editing", "EDIT"}}) {
    auto* a = o->addAction(prefix + tl(n)); a->setCheckable(true);
    a->setChecked(*k ? on(ja(*g, "params"), k) : jv(*g, "active", true));
    connect(a, &QAction::triggered, this, [this, gid, key = std::string(k)](bool now) {
      edit("Group options", [&](json& j) { for (auto& x : arr(j, "groups")) if (js(x, "id") == gid) { if (key.empty()) { x["active"] = now; continue; } json& l = arr(x, "params"); const auto f = std::find(l.begin(), l.end(), json(key)); if (now && f == l.end()) l.push_back(key); else if (!now && f != l.end()) l.erase(f); } });
    });
  }
}
void Console::groupMenu(const std::string& id, QPoint at) {
  QMenu* m = popup();
  const json* t = Doc::track(p(), id);
  if (!t) return;
  auto has = [](const json& a, const std::string& v) { return std::find(a.begin(), a.end(), json(v)) != a.end(); };
  for (const auto& g : ja(p(), "groups")) {
    const std::string gid = js(g, "id");
    const bool in = has(ja(*t, "groupIds"), gid);
    auto* a = m->addAction(jq(g, "name")); a->setCheckable(true); a->setChecked(in);
    connect(a, &QAction::triggered, this, [this, id, gid, in] { edit("Group membership", [&](json& j) { json& l = arr(*Doc::track(j, id), "groupIds"); if (in) l.erase(std::find(l.begin(), l.end(), json(gid))); else l.push_back(gid); }); });
  }
  if (!ja(p(), "groups").empty()) {
    QMenu* o = m->addMenu(QObject::tr("Linked controls"));
    for (const auto& g : ja(p(), "groups")) if (has(ja(*t, "groupIds"), js(g, "id"))) linkMenu(o, js(g, "id"), jq(g, "name") + ": ");
  }
  m->addSeparator();
  bool any = false;
  for (const auto& o : ja(p(), "tracks")) if (js(o, "kind") == "VCA" && js(o, "id") != id) {
    const std::string vid = js(o, "id"); const bool in = has(ja(*t, "vcaIds"), vid); any = true;
    auto* a = m->addAction(QObject::tr("VCA: ") + jq(o, "name")); a->setCheckable(true); a->setChecked(in);
    connect(a, &QAction::triggered, this, [this, id, vid, in] { const auto ids = ctx->tracks.contains(q(id)) ? targets(false) : mix::Ids{id}; edit("VCA assignment", [&](json& j) { mix::assignVca(j, ids, vid, !in); }); });
  }
  if (any) m->addSeparator();
  for (const char* c : {"mixer.group.create", "mixer.group.dissolve", "mixer.vca.create"}) connect(m->addAction(ctx->commands.value(c).title), &QAction::triggered, this, [this, id, c] { act(id, c); });
  m->popup(at);
}
void Console::channelMenu(const std::string& id, QPoint at) {
  QMenu* m = popup();
  for (const char* c : {"mixer.channel.copy", "mixer.channel.paste", "", "mixer.rename", "mixer.overview", "mixer.width", "mixer.hide", "", "mixer.pan.mode", "mixer.solo.safe", "mixer.solo.only", "mixer.chain.copy", "", "mixer.group.create", "mixer.group.dissolve", "mixer.vca.create", "", "mixer.remove"}) {
    if (!*c) { m->addSeparator(); continue; }
    const Command k = ctx->commands.value(c);
    auto* a = m->addAction(k.title); a->setShortcut(k.key);
    if (!std::strcmp(c, "mixer.channel.paste")) a->setEnabled(channel_.is_object());
    connect(a, &QAction::triggered, this, [this, id, c] { act(id, c); });
  }
  if (ctx->links) {
    QMenu* midi = m->addMenu(QObject::tr("MIDI control"));
    for (auto [t, n] : {std::pair{"volume", "volume"}, {"pan", "pan"}, {"mute", "mute"}}) MidiLinks::addTo(midi, ctx, id, t, n);
  }
  m->popup(at);
}
void Console::recall(const std::string& id, int parts, const mix::Ids& only) {
  int dropped = 0;
  edit("Recall scene", [&](json& j) { mix::recallScene(j, id, parts, only, &dropped); });
  if (dropped) emit ctx->message(QObject::tr("%1 sends or sidechains of the scene were left out: with the routing of now they would close a loop").arg(dropped));
}
void Console::sceneMenu(QPoint at) {
  QMenu* m = popup();
  const json& list = ja(jo(p(), "extra"), "mixerScenes");
  connect(m->addAction(QObject::tr("Store as new scene")), &QAction::triggered, this, [this] { ctx->run("mixer.scene.store"); });
  if (!list.empty()) m->addSeparator();
  for (const auto& x : list) {
    const std::string id = js(x, "id");
    QMenu* o = m->addMenu(jq(x, "name").replace("&", "&&"));
    for (auto [n, part] : {std::pair{"Recall everything", int(mix::Everything)}, {"Recall levels and pan", int(mix::Levels)}, {"Recall mute and solo", int(mix::Switches)}, {"Recall sends", int(mix::Sends)}, {"Recall inserts", int(mix::Inserts)}, {"Recall visibility", int(mix::Visibility)}})
      connect(o->addAction(n), &QAction::triggered, this, [this, id, part] { recall(id, part); });
    connect(o->addAction(QObject::tr("Recall on selected channels")), &QAction::triggered, this, [this, id] { const auto ids = targets(); if (!ids.empty()) recall(id, mix::Everything, ids); });
    o->addSeparator();
    connect(o->addAction(QObject::tr("Rename...")), &QAction::triggered, this, [this, id, was = jq(x, "name")] {
      bool ok; const QString n = QInputDialog::getText(this, QObject::tr("Rename scene"), QObject::tr("Name"), QLineEdit::Normal, was, &ok).trimmed();
      if (ok && !n.isEmpty()) edit("Rename scene", [&](json& j) { for (auto& x : arr(obj(j, "extra"), "mixerScenes")) if (js(x, "id") == id) x["name"] = s(n); });
    });
    connect(o->addAction(QObject::tr("Update from console")), &QAction::triggered, this, [this, id] { edit("Update scene", [&](json& j) { mix::storeScene(j, "", id); }); });
    connect(o->addAction(QObject::tr("Delete")), &QAction::triggered, this, [this, id] { edit("Delete scene", [&](json& j) { mix::removeScene(j, id); }); });
  }
  m->popup(at);
}
void Console::instrumentMenu(QPoint at) {
  QMenu* m = popup(); m->setObjectName("instrumentMenu");
  int idle = 0;
  for (const auto& t : ja(p(), "tracks")) {
    const std::string fx = mix::instrumentOf(t), id = js(t, "id");
    if (fx.empty()) continue;
    for (const auto& x : ja(jo(t, "fx"), "slots")) if (js(x, "id") == fx) {
      const QString name = jq(x, "name").isEmpty() ? jq(x, "pluginId") : jq(x, "name");
      const bool used = mix::played(p(), t);
      idle += !used;
      QMenu* o = m->addMenu(QString("%1  -  %2%3").arg(name, jq(t, "name"), used ? "" : "  (unused)").replace("&", "&&"));
      connect(o->addAction(QObject::tr("Open")), &QAction::triggered, this, [=, this] { openInsert(id, fx); });
      auto* on = o->addAction(QObject::tr("Bypass")); on->setCheckable(true); on->setChecked(jv(x, "bypass", false));
      connect(on, &QAction::triggered, this, [=, this] { focusInsert(id, fx); ctx->run("mixer.insert.bypass"); });
      connect(o->addAction(QObject::tr("Select its channel")), &QAction::triggered, this, [=, this] { ctx->select({q(id)}, {}); });
      connect(o->addAction(QObject::tr("Rename...")), &QAction::triggered, this, [=, this] {
        bool ok; const QString n = QInputDialog::getText(this, QObject::tr("Rename instrument"), QObject::tr("Name"), QLineEdit::Normal, name, &ok).trimmed();
        if (ok && !n.isEmpty()) edit("Rename instrument", [&](json& j) { if (json* k = Doc::track(j, id)) for (auto& y : arr(obj(*k, "fx"), "slots")) if (js(y, "id") == fx) y["name"] = s(n); });
      });
      connect(o->addAction(QObject::tr("Remove")), &QAction::triggered, this, [=, this] { edit("Remove instrument", [&](json& j) { mix::removeInsert(j, id, fx); }); });
    }
  }
  if (m->isEmpty()) m->addAction(QObject::tr("No instruments in this session"))->setEnabled(false);
  m->addSeparator();
  auto* rid = m->addAction(QObject::tr("Remove unused (%1)").arg(idle)); rid->setEnabled(idle > 0);
  rid->setToolTip(QObject::tr("Those whose track has no parts, takes no notes from another one and is neither armed nor monitored"));
  connect(rid, &QAction::triggered, this, [this] { edit("Remove unused instruments", [](json& j) { mix::removeUnusedInstruments(j); }); });
  m->setToolTipsVisible(true);
  m->popup(at);
}
void Console::addMenu(QPoint at) {
  QMenu* m = popup();
  for (const char* c : {"mixer.add.audio", "mixer.add.instrument", "mixer.add.bus", "mixer.add.fx", "mixer.vca.create", "mixer.add.cue"}) { const Command k = ctx->commands.value(c); auto* a = m->addAction(k.title); a->setShortcut(k.key); connect(a, &QAction::triggered, this, [this, c] { ctx->run(c); }); }
  m->popup(at);
}

// ---------------------------------------------------------------- commands
void Console::setMeter(Meter::Mode m, bool pre) {
  meterMode = m;
  if (pre != meterPre) QSettings().setValue("mixer/preFader", pre);
  meterPre = pre;
  ctx->engine->command({{"op", "setMeterTap"}, {"preFader", pre}});
  if (auto* b = findChild<QToolButton*>("meterMode")) {
    b->setText(tl(m == Meter::Peak ? "Peak" : m == Meter::Rms ? "RMS" : m == Meter::PeakRms ? "Pk/RMS" : "LUFS") + (pre ? QObject::tr(" pre") : QString()));
    b->setToolTip(pre ? QObject::tr("Meters read before the fader") : QObject::tr("Meters read after the fader"));
  }
}
void Console::meterMenu(QPoint at, bool main) {
  auto* m = popup();
  m->setObjectName("meterMenu");
  for (auto [mode, name] : {std::pair{Meter::Peak, "Peak"}, {Meter::Rms, "RMS"}, {Meter::PeakRms, "Peak/RMS"}, {Meter::Lufs, "LUFS"}}) {
    QAction* a = m->addAction(tl(name));
    a->setCheckable(true); a->setChecked(meterMode == mode && !(main && kScale));
    connect(a, &QAction::triggered, this, [this, main, mode = mode] { if (main) setK(0); setMeter(mode, meterPre); });
  }
  if (main) for (int k : {20, 14, 12}) {
    QAction* a = m->addAction(QString("K-%1").arg(k));
    a->setCheckable(true); a->setChecked(kScale == k);
    connect(a, &QAction::triggered, this, [this, k] { setK(k); });
  }
  m->addSeparator();
  for (auto [s, name] : {std::pair{0, "No peak hold"}, {2, "Hold peaks for 2 seconds"}, {5, "Hold peaks for 5 seconds"}, {-1, "Hold peaks until clicked"}}) {
    QAction* a = m->addAction(tl(name));
    a->setCheckable(true); a->setChecked(peakHold() == s);
    connect(a, &QAction::triggered, this, [s = s] { setPeakHold(s); });
  }
  m->addSeparator();
  QAction* a = m->addAction(QObject::tr("Pre-fader metering"));
  a->setCheckable(true); a->setChecked(meterPre);
  connect(a, &QAction::triggered, this, [this] { ctx->run("mixer.meter.pre"); });
  m->popup(at);
}
void Console::commands() {
  auto add = [this](const char* id, const QString& title, const char* key, std::function<void()> fn) { reg(ctx, this, id, "Mixer", title, key, std::move(fn)); };
  add("mixer.mute", "Mute", "M", [this] { toggle("mute", "Mute"); });
  add("mixer.solo", "Solo", "S", [this] { toggle("solo", "Solo"); });
  add("mixer.solo.only", "Solo only this", "Alt+S", [this] { const auto t = targets(false); edit("Solo only", [&](json& j) { mix::soloOnly(j, t); }); });
  add("mixer.solo.safe", "Solo safe", "Shift+S", [this] { toggle("soloSafe", "Solo safe", false); });
  add("mixer.solo.clear", "Clear all solos", "Ctrl+Alt+S", [this] { edit("Clear solo", [](json& j) { mix::soloOnly(j, {}); }); });
  add("mixer.mute.clear", "Clear all mutes", "Ctrl+Alt+M", [this] { edit("Clear mute", [](json& j) { for (auto& t : arr(j, "tracks")) if (jv(t, "mute", false)) t["mute"] = false; }); });
  add("mixer.mono", "Hear the main output in mono", "", [this] { mono_ = !mono_; ctx->engine->command({{"op", "monitorMono"}, {"on", mono_}}); sync(); });
  add("mixer.solo.dim", "Dim instead of muting on solo", "Shift+D", [this] { store("dimSolo", !dim_); });
  add("mixer.record", "Record arm", "R", [this] { toggle("recArm", "Record arm"); });
  add("mixer.monitor", "Input monitoring", "U", [this] { toggle("monitor", "Monitoring"); });
  add("mixer.polarity", "Reverse polarity", "Shift+P", [this] { toggle("phaseInvert", "Polarity"); });
  add("mixer.pan.mode", "Next pan mode", "Alt+P", [this] { const auto t = targets(); edit("Pan mode", [&](json& j) { for (auto& i : t) mix::cyclePanMode(j, i); }); });
  add("mixer.pan.reset", "Centre pan", "Shift+Alt+P", [this] { const auto t = targets(); edit("Centre pan", [&](json& j) { for (auto& i : t) mix::setValue(j, json(j), i, "pan", 0, false); }); });
  auto* settle = new QTimer(this); settle->setSingleShot(true); settle->setInterval(500);  // presses in a row are one step, then the control is let go
  connect(settle, &QTimer::timeout, this, [this] { ctx->doc->endMerge("mix.nudge"); });
  auto nudge = [this, settle](double d) { settle->start(); const auto t = targets(); edit("Change volume", [&](json& j) { for (auto& i : t) if (json* x = Doc::track(j, i)) mix::setValue(j, json::object(), i, "volume", toGain(std::min(kTopDb, std::max(toDb(jv(*x, "volume", 1.0)), kFloorDb) + d)), false); }, "mix.nudge"); };
  add("mixer.level.up", "Raise level 0.5 dB", "Ctrl+Up", [nudge] { nudge(.5); });
  add("mixer.level.down", "Lower level 0.5 dB", "Ctrl+Down", [nudge] { nudge(-.5); });
  add("mixer.level.reset", "Level to 0 dB", "Ctrl+0", [this] { const auto t = targets(); edit("Reset level", [&](json& j) { for (auto& i : t) if (json* x = Doc::track(j, i)) (*x)["volume"] = 1.0; }); });
  auto step = [this](int d) {
    int k = -1;
    for (int i = 0; i < int(strips_.size()); ++i) if (ctx->tracks.contains(q(strips_[i]->id))) { k = i; break; }
    k = std::clamp(k + d, 0, int(strips_.size()) - 1);
    ctx->select({q(strips_[k]->id)}, ctx->clips); reveal(strips_[k]->id);
  };
  add("mixer.next", "Next channel", "Right", [step] { step(1); });
  add("mixer.previous", "Previous channel", "Left", [step] { step(-1); });
  add("mixer.rename", "Rename channel", "F2", [this] { const auto t = targets(); if (!t.empty()) rename(t[0]); });
  add("mixer.remove", "Remove channel", "Shift+Del", [this] { const auto t = targets(false); if (!t.empty()) edit("Remove channel", [&](json& j) { mix::removeChannels(j, t); }); });
  // view
  add("mixer.width", "Narrow or wide channel", "Shift+W", [this] { const auto t = targets(false); const bool all = setting("narrow", false).get<bool>(); edit("Channel width", [&](json& j) { for (auto& i : t) if (json* x = Doc::track(j, i)) { json& e = obj(*x, "extra"); e["mixerNarrow"] = !jv(e, "mixerNarrow", all); } }); });
  add("mixer.width.all", "Narrow or wide console", "W", [this] { const bool n = !setting("narrow", false).get<bool>(); edit("Console width", [&](json& j) { obj(obj(j, "extra"), "mixer")["narrow"] = n; for (auto& t : arr(j, "tracks")) if (t.contains("extra")) t["extra"].erase("mixerNarrow"); }); });
  add("mixer.hide", "Hide channel", "H", [this] { const auto t = targets(false); edit("Hide channel", [&](json& j) { for (auto& i : t) if (json* x = Doc::track(j, i)) obj(*x, "extra")["mixerHidden"] = true; }); });
  auto showOnly = [this](std::vector<std::string> kinds) { edit("Channel visibility", [&](json& j) { for (auto& t : arr(j, "tracks")) { const bool on = kinds.empty() || std::find(kinds.begin(), kinds.end(), mix::kindOf(t)) != kinds.end(); if (!on) obj(t, "extra")["mixerHidden"] = true; else if (t.contains("extra")) t["extra"].erase("mixerHidden"); } }); };
  add("mixer.show.all", "Show all channels", "Shift+H", [showOnly] { showOnly({}); });
  add("mixer.show.sources", "Show audio and instrument channels only", "Shift+1", [showOnly] { showOnly({"AUDIO", "INSTRUMENT"}); });
  add("mixer.show.returns", "Show buses and effects only", "Shift+2", [showOnly] { showOnly({"BUS", "FX", "CUE"}); });
  add("mixer.show.vca", "Show VCAs only", "Shift+3", [showOnly] { showOnly({"VCA"}); });
  for (auto [id, title, key, field, def] : {std::tuple{"mixer.show.list", "Channel list", "L", "list", true}, {"mixer.show.io", "Input section", "Alt+1", "io", true}, {"mixer.show.inserts", "Insert section", "Alt+2", "inserts", true}, {"mixer.show.sends", "Send section", "Alt+3", "sends", true}, {"mixer.show.cues", "Cue mix section", "Alt+4", "cues", false}})
    add(id, title, key, [this, field, def] { store(field, !setting(field, def).get<bool>()); });
  add("mixer.search", "Find a channel", "Ctrl+F", [this] { if (!setting("list", true).get<bool>()) store("list", true); list_->search->setFocus(); list_->search->selectAll(); });
  add("mixer.overview", "Channel overview", "O", [this] { stack_->setCurrentIndex(stack_->currentIndex() ? 0 : 1); sync(); });
  add("mixer.meter.mode", "Next meter mode (peak, RMS, LUFS, peak and RMS)", "Shift+M", [this] {
    setMeter(Meter::Mode((meterMode + 1) % 4), meterPre);
  });
  add("mixer.meter.pre", "Pre-fader metering", "", [this] { setMeter(meterMode, !meterPre); });
  // inserts
  auto cursor = [this] { return strips_.empty() || !isVisible() ? QPoint() : QCursor::pos(); };
  add("mixer.insert.add", "Add insert...", "I", [this, cursor] { const auto t = targets(); if (!t.empty()) insertMenu(t[0], "", cursor()); });
  add("mixer.insert.open", "Open insert editor", "Return", [this] { if (!insFx_.empty()) emit ctx->openPlugin(q(insTrack_), q(insFx_)); });
  auto onSlot = [this](const QString& name, std::function<void(json&)> fn) { edit(name, [&](json& j) { mix::onTwins(j, insTrack_, insFx_, false, grouped(), fn); }); };
  add("mixer.insert.bypass", "Bypass insert", "B", [onSlot] { onSlot("Bypass insert", [](json& x) { x["bypass"] = !jv(x, "bypass", false); }); });
  add("mixer.insert.position", "Insert before or after the fader", "Shift+F", [onSlot] { onSlot("Insert position", [](json& x) { x["position"] = js(x, "position", "POST_FADER") == "POST_FADER" ? "PRE_FADER" : "POST_FADER"; }); });
  add("mixer.insert.remove", "Remove insert", "Del", [this] { if (Doc::track(p(), insTrack_)) edit("Remove insert", [&](json& j) { mix::removeTwins(j, insTrack_, insFx_, false, grouped()); }); });
  add("mixer.insert.clear", "Remove all inserts of the channel", "", [this] { clearRack(targets(), 0); });
  add("mixer.insert.up", "Move insert up", "Alt+Up", [this] { insertStep(-1); });
  add("mixer.insert.down", "Move insert down", "Alt+Down", [this] { insertStep(1); });
  add("mixer.channel.copy", "Copy channel settings", "", [this] { const auto t = targets(); if (t.empty()) return; channel_ = *Doc::track(p(), t[0]); for (const char* k : {"clips", "lanes", "automation"}) channel_.erase(k); clip_ = nullptr; });
  add("mixer.channel.paste", "Paste channel settings", "", [this] { const auto t = targets(); if (channel_.is_object() && !t.empty()) edit("Paste channel settings", [&](json& j) { mix::pasteChannel(j, channel_, t); }); });
  add("mixer.insert.copy", "Copy insert", "Ctrl+C", [this] {  // the insert picked last, or the channel when a channel was
    const json* t = Doc::track(p(), insTrack_);
    if (const json* x = t && !insFx_.empty() ? mix::slot(*t, insFx_) : nullptr) { clip_ = *x; channel_ = nullptr; } else ctx->run("mixer.channel.copy");
  });
  add("mixer.insert.paste", "Paste insert", "Ctrl+V", [this] {
    if (channel_.is_object()) { ctx->run("mixer.channel.paste"); return; }
    if (clip_.is_null()) return;
    const auto t = targets();
    edit("Paste insert", [&](json& j) { for (auto& i : t) { json x = clip_; x["id"] = newId("fx"); x.erase("sidechainSource"); arr(obj(*Doc::track(j, i), "fx"), "slots").push_back(x); focusInsert(i, x["id"]); } });
  });
  add("mixer.insert.bypassAll", "Bypass all inserts of the channel", "Shift+B", [this] { const auto t = targets(); edit("Bypass chain", [&](json& j) { for (auto& i : t) if (json* x = Doc::track(j, i)) { json& f = obj(*x, "fx"); f["bypass"] = !jv(f, "bypass", false); } }); });
  add("mixer.chain.copy", "Copy whole chain to the other selected channels", "Ctrl+Shift+C", [this] { mix::Ids t; for (Strip* x : strips_) if (ctx->tracks.contains(q(x->id)) && x->kind != "VCA") t.push_back(x->id); const std::string from = override_.empty() ? (insTrack_.empty() && !t.empty() ? t[0] : insTrack_) : override_[0]; if (Doc::track(p(), from)) edit("Copy chain", [&](json& j) { mix::copyChain(j, from, t); }); });
  // sends
  auto onSend = [this](const QString& name, std::function<void(json&)> fn, bool alone = false) { edit(name, [&](json& j) { mix::onTwins(j, sndTrack_, sndId_, true, !alone && grouped(), fn); }); };
  add("mixer.send.add", "Add send...", "Shift+I", [this, cursor] { const auto t = targets(false); if (!t.empty()) sendMenu(t[0], "", cursor(), false); });
  add("mixer.send.mute", "Mute send", "Shift+E", [onSend] { onSend("Mute send", [](json& x) { x["mute"] = !jv(x, "mute", false); }); });
  add("mixer.send.point", "Next send point (post, pre fader, pre inserts)", "E", [onSend] { onSend("Send point", [](json& x) { const auto k = js(x, "point", "POST_FADER"); x["point"] = k == "POST_FADER" ? "PRE_FADER" : k == "PRE_FADER" ? "PRE_FX" : "POST_FADER"; }); });
  add("mixer.send.followPan", "Send pan follows the channel", "", [onSend] { onSend("Send pan lock", [](json& x) { if (jv(x, "followPan", false)) x.erase("followPan"); else x["followPan"] = true; }); });
  add("mixer.send.sidechain", "Send to the sidechain input", "Alt+E", [onSend] { onSend("Send to sidechain", [](json& x) { x["sidechain"] = !jv(x, "sidechain", false); }); });
  add("mixer.send.polarity", "Reverse send polarity", "Ctrl+Shift+P", [onSend] { onSend("Send polarity", [](json& x) { x["phaseInvert"] = !jv(x, "phaseInvert", false); }); });
  add("mixer.send.lock", "Lock cue send to the main mix", "Shift+K", [this, onSend] { onSend("Lock cue send", [this](json& x) { json& e = obj(x, "extra"); const bool on = !jv(e, "followMain", false); e["followMain"] = on; if (const json* t = Doc::track(p(), sndTrack_); on && t) { x["level"] = jv(*t, "volume", 1.0); x["pan"] = jv(*t, "pan", 0.0); } }, true); });
  add("mixer.send.remove", "Remove send", "Ctrl+Del", [this] { if (Doc::track(p(), sndTrack_)) edit("Remove send", [&](json& j) { mix::removeTwins(j, sndTrack_, sndId_, true, grouped()); }); });
  add("mixer.send.clear", "Remove all sends of the channel", "", [this] { clearRack(targets(false), 1); });
  // channels, groups, cues, scenes
  auto make = [this](const char* kind, const char* base) { int n = 1; for (const auto& t : ja(p(), "tracks")) n += js(t, "kind") == kind; std::string id; edit(QString("Add ") + base, [&](json& j) { id = mix::addChannel(j, kind, std::string(base) + " " + std::to_string(n)); }); ctx->select({q(id)}, {}); };
  add("mixer.add.menu", "Add channel...", "Shift+A", [this, cursor] { addMenu(cursor()); });
  add("mixer.add.audio", "Add audio channel", "Ctrl+M, A", [make] { make("AUDIO", "Audio"); });
  add("mixer.add.instrument", "Add instrument channel", "Ctrl+M, I", [make] { make("INSTRUMENT", "Instrument"); });
  add("mixer.add.bus", "Add bus", "Ctrl+M, B", [this] { const auto t = targets(false); int n = 1; for (const auto& x : ja(p(), "tracks")) n += js(x, "kind") == "BUS"; edit("Add bus", [&](json& j) { const auto id = mix::addChannel(j, "BUS", "Bus " + std::to_string(n)); for (auto& i : t) mix::setOutput(j, i, "TRACK", id); }); });
  add("mixer.add.fx", "Add effects channel", "Ctrl+M, F", [make] { make("AUX", "Effects"); });
  add("mixer.add.cue", "Add cue mix", "Ctrl+M, C", [this] { int n = 0; for (const auto& t : ja(p(), "tracks")) n += mix::kindOf(t) == "CUE"; edit("Add cue mix", [&](json& j) { mix::addCue(j, "Cue " + std::to_string(n + 1), 2 + 2 * n); obj(obj(j, "extra"), "mixer")["cues"] = true; }); });
  add("mixer.cue.fromMain", "Copy the main mix to the selected cue mix", "Ctrl+M, M", [this] { const auto t = targets(false); edit("Copy main mix to cue", [&](json& j) { for (auto& i : t) if (const json* x = Doc::track(j, i); x && mix::kindOf(*x) == "CUE") mix::cueFromMain(j, i); }); });
  add("mixer.vca.create", "Add VCA for the selected channels", "Ctrl+M, V", [this] { const auto t = targets(false); int n = 1; for (const auto& x : ja(p(), "tracks")) n += js(x, "kind") == "VCA"; edit("Add VCA", [&](json& j) { mix::assignVca(j, t, mix::addChannel(j, "VCA", "VCA " + std::to_string(n)), true); }); });
  add("mixer.group.create", "Group selected channels", "Ctrl+G", [this] { const auto t = targets(false); if (t.size() < 2) return; edit("Group channels", [&](json& j) { mix::addGroup(j, t, "Group " + std::to_string(ja(j, "groups").size() + 1)); }); });
  add("mixer.group.dissolve", "Remove from groups", "Ctrl+Shift+G", [this] { const auto t = targets(false); edit("Ungroup channels", [&](json& j) { mix::ungroup(j, t); }); });
  add("mixer.group.suspend", "Suspend or resume all groups", "Shift+G", [this] { edit("Suspend groups", [](json& j) { bool any = false; for (auto& g : arr(j, "groups")) any |= jv(g, "active", true); for (auto& g : arr(j, "groups")) g["active"] = !any; }); });
  add("mixer.instruments", "Instruments...", "", [this, cursor] { instrumentMenu(cursor()); });
  add("mixer.scene.menu", "Scenes...", "Shift+C", [this, cursor] { sceneMenu(cursor()); });
  add("mixer.scene.store", "Store scene", "Ctrl+M, S", [this] { edit("Store scene", [&](json& j) { mix::storeScene(j, "Scene " + std::to_string(ja(jo(j, "extra"), "mixerScenes").size() + 1)); }); });
  for (int i = 1; i <= 9; ++i)
    add(qPrintable(QString("mixer.scene.recall.%1").arg(i)), QObject::tr("Recall scene %1").arg(i), qPrintable(QString("Ctrl+M, %1").arg(i)), [this, i] { const json& l = ja(jo(p(), "extra"), "mixerScenes"); if (i <= int(l.size())) { const std::string id = js(l[i - 1], "id"); recall(id); } });
}
}  // namespace

QWidget* createMixer(AppContext* ctx, QWidget* parent) { return new Console(ctx, parent); }
}  // namespace tram
