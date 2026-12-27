// Small painted controls and helpers shared by the console, the plug-in editor and the event editors.
#pragma once
#include <QElapsedTimer>
#include <QTextDocument>
#include <QAbstractButton>
#include <QIcon>
#include <QKeyEvent>
#include <QPainter>
#include <QPointer>
#include <QWidget>
#include <cmath>
#include "core/app_context.h"
#include "ui/theme.h"

namespace tram::ui {
// ---- tolerant JSON readers: imported projects may hold null or a different type
template <class T> T jv(const json& o, const char* k, T d) {
  if (!o.is_object()) return d;
  auto it = o.find(k);
  if (it == o.end()) return d;
  if constexpr (std::is_same_v<T, bool>) return it->is_boolean() ? it->get<bool>() : d;
  else if constexpr (std::is_arithmetic_v<T>) return it->is_number() ? it->get<T>() : d;
  else return it->is_string() ? T(it->get<std::string>()) : d;
}
inline std::string js(const json& o, const char* k, const char* d = "") { return jv<std::string>(o, k, d); }
inline QString jq(const json& o, const char* k, const char* d = "") { return QString::fromStdString(js(o, k, d)); }
const json& ja(const json& o, const char* k);  // array or an empty one
const json& jo(const json& o, const char* k);  // object or an empty one
json& arr(json& o, const char* k);             // creates the array when missing
json& obj(json& o, const char* k);             // creates the object when missing
inline std::string s(const QString& q) { return q.toStdString(); }
inline QString plain(const QString& t) { return Qt::mightBeRichText(t) ? "<span>" + t.toHtmlEscaped() + "</span>" : t; }  // a name from a session, for a tooltip: never markup
inline QString q(const std::string& x) { return QString::fromStdString(x); }

// ---- levels
constexpr double kFloorDb = -70, kTopDb = 10;
inline double toDb(double g) { return g > 1e-7 ? 20 * std::log10(g) : -200; }
inline double toGain(double db) { return db <= kFloorDb ? 0 : std::pow(10.0, db / 20); }
double faderPos(double db);   // 0..1 along the fader travel
double faderDb(double pos);   // inverse; <= kFloorDb means silence
QString dbText(double db);    // "-inf", "-3.2", "+1.0"
double parseDb(const QString& t, bool* ok);

QColor colorOf(const json& t);  // channel colour, or a stable one derived from the kind
QString styleSheet();
QString noteName(int pitch);

// ---- icons, all drawn here
enum class Ico { Audio, Keys, Bus, Fx, Vca, Main, Cue, Folder, Power, Plus, Minus, Search, Eye, Wide, Narrow, Pencil, Cursor, Eraser,
                 Line, Knife, Speaker, Steps, Drum, Notes, Score, Wave, Undo, Dice, Magnet, Bend, Copy, Trash, Folded, Scene, Link, Step };
void drawIcon(QPainter& g, const QRectF& r, Ico i, const QColor& c);
QIcon icon(Ico i, const QColor& c = theme::text);
Ico kindIcon(const json& track);

// ---- commands
// Registers a command whose body only runs while `owner` is alive.
void reg(AppContext* ctx, QObject* owner, const char* id, const char* group, const QString& title, const char* key, std::function<void()> fn);
// Contextual shortcuts: a panel forwards its events here, so its own commands win over global ones while it has focus.
class KeyRouter {
 public:
  KeyRouter(AppContext* c, QStringList prefixes) : ctx_(c), prefixes_(std::move(prefixes)) {}
  bool handle(QEvent* e);  // true = consumed

 private:
  const Command* match(QKeyEvent* k, bool* partial) const;
  AppContext* ctx_;
  QStringList prefixes_;
  QKeyCombination first_{};
  bool pending_ = false;
};

// ---- controls. `changed` fires while dragging, `done` once at the end of the gesture.
class Toggle : public QAbstractButton {
 public:
  Toggle(const QString& text, QColor on, QWidget* parent = nullptr);
  void setIconKind(Ico i) { ico_ = int(i); update(); }
  void setState(bool on) { if (on != isChecked()) setChecked(on); }
  std::function<void()> alt, ctrl, only;  // right click, Ctrl+click, Alt+click
  QSize sizeHint() const override { return {24, 20}; }

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void enterEvent(QEnterEvent*) override { update(); }
  void leaveEvent(QEvent*) override { update(); }
  QColor on_;
  int ico_ = -1;
};

// Tool button bound to a command: runs it, shows its title and shortcut as tooltip.
QWidget* cmdButton(AppContext* ctx, const char* id, int ico, const QString& text, QWidget* parent, bool checkable = false);

class Knob : public QWidget {
 public:
  Knob(double lo, double hi, double def, QWidget* parent = nullptr);
  void setValue(double v) { if (v != v_) { v_ = v; update(); } }
  double value() const { return v_; }
  void setLog(bool l) { log_ = l; update(); }
  void setSteps(int n) { steps_ = n; }
  void setLabel(const QString& l) { label_ = l; setAccessibleName(l); update(); }
  void setBipolar(bool b) { bipolar_ = b; }
  void setColor(QColor c) { col_ = c; update(); }
  std::function<void(double)> changed;
  std::function<void()> done;
  std::function<QString(double)> format;
  std::function<void(QPoint)> menu;
  double norm(double v) const;
  double denorm(double n) const;
  QSize sizeHint() const override { return {56, label_.isEmpty() ? 26 : 62}; }

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;

 private:
  void push(double n);
  double lo_, hi_, def_, v_, dragN_ = 0;
  int steps_ = 0;
  bool log_ = false, bipolar_ = false, drag_ = false;
  QPointF last_;
  QString label_;
  QColor col_ = theme::accent;
};

class Fader : public QWidget {
 public:
  explicit Fader(QWidget* parent = nullptr);
  void setGain(double g) { if (g != g_) { g_ = g; update(); } }
  double gain() const { return g_; }
  std::function<void(double)> changed;       // linear gain
  std::function<void()> pressed, done;
  QSize sizeHint() const override { return {34, 170}; }
  double yOf(double db) const;               // shared with Meter so both scales line up

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;

 private:
  void push(double db);
  double g_ = 1, dragPos_ = 0;
  bool drag_ = false;
  double lastY_ = 0;
};

int peakHold();  // of every meter: seconds, 0 for no mark, -1 until it is clicked
void setPeakHold(int seconds);

class Meter : public QWidget {
 public:
  enum Mode { Peak, Rms, Lufs, PeakRms };  // the last: the average as the bar, the peak as a paler one behind it
  explicit Meter(QWidget* parent = nullptr);
  void feed(const json& m);  // one entry of polled()["meters"]
  void setMode(Mode m) { mode_ = m; update(); }
  Mode mode() const { return mode_; }
  void setK(int k);  // K scale: average, with its zero at -k dBFS, and peak as a line. 0: none
  int k() const { return k_; }
  double markDb() const { return mark_; }
  double shownDb(int ch) const { return lvl_[ch]; }
  double peakDb(int ch) const { return pk_[ch]; }  // PeakRms only
  double holdDb() const { return hold_; }
  bool clipped() const { return clip_; }
  std::function<void()> cleared;
  std::function<void(QPoint)> menu;  // right click
  QSize sizeHint() const override { return {16, 170}; }

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;

 private:
  Mode mode_ = Peak;
  int k_ = 0;
  double mark_ = -200;  // the line; hold_ is the highest since the last click
  QElapsedTimer since_;
  double lvl_[2] = {-200, -200}, pk_[2] = {-200, -200}, hold_ = -200, integrated_ = -200;
  int nch_ = 2;
  bool clip_ = false;
};
}  // namespace tram::ui
