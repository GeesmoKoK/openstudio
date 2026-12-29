// Arrangement page: overview strip, ruler, global tracks, track list, timeline and scroll bars around one ArrangeState.
#pragma once
#include <QLineEdit>
#include <QKeyEvent>
#include <QScrollBar>
#include <QWidget>
#include "state.h"

class QMimeData;

namespace tram::arrange {
struct Row {
  enum Kind { Track, Layer, Auto } kind;
  std::string track;
  int index;  // layer or automation lane index
  int y, h, depth;
};
class Canvas;
class TrackList;
class GlobalLanes;
class Overview;

class ArrangeView : public QWidget {
  Q_OBJECT
 public:
  explicit ArrangeView(ArrangeState* s, QWidget* parent = nullptr);
  ArrangeState* const s;
  std::vector<Row> rows;
  int totalH = 0;
  void layoutRows();
  int rowAt(int y) const;  // content y; -1 below the last row
  QRectF clipRect(const QString& id) const;  // canvas coordinates; empty when not shown
  void zoomToFit();
  void zoomToSelection();
  void zoomToLoop();
  void zoomTo(double a, double b);
  void menu(const QStringList& commandIds, const QPoint& globalPos);  // "-" separates
  bool acceptsDrop(const QMimeData* m) const;
  void dropData(const QMimeData* m, const std::string& track, double q, const QString& over = {}, Qt::KeyboardModifiers mods = {});  // over: the event under the mouse

  Canvas* canvas;
  TrackList* list;
  GlobalLanes *globals, *globalHeads;
  Overview* overview;
  QScrollBar *hbar, *vbar;
  QWidget* heads;  // the column of the track list, without a background of its own

 private:
  void sync();
  bool syncing_ = false;
};

struct NameBox : QLineEdit {  // over the name it changes; Esc leaves it, Shift+Enter asks for more
  NameBox(const QString& now, QWidget* parent) : QLineEdit(now, parent), was(now) {}
  const QString was;
  bool more = false;
 protected:
  void keyPressEvent(QKeyEvent* e) override {
    if (e->key() == Qt::Key_Escape) { setText(was); emit editingFinished(); return; }
    more = (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && e->modifiers() & Qt::ShiftModifier;
    QLineEdit::keyPressEvent(e);
  }
};
class Canvas : public QWidget {
  Q_OBJECT
 public:
  explicit Canvas(ArrangeView* v);
  bool dragging() const { return mode_ != None; }

 protected:
  bool event(QEvent*) override;
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void keyReleaseEvent(QKeyEvent*) override;
  void leaveEvent(QEvent*) override;
  void dragEnterEvent(QDragEnterEvent*) override;
  void dragMoveEvent(QDragMoveEvent*) override;
  void dragLeaveEvent(QDragLeaveEvent*) override;
  void dropEvent(QDropEvent*) override;

 private:
  enum Mode { None, Move, ResizeL, ResizeR, Stretch, Both, FadeIn, FadeOut, BendIn, BendOut, Gain, Slip, Rubber, ZoomBox, RangeSel, RangeMove, AutoTrim, EraseDrag, MuteDrag, PaintClip,
              AutoPoint, AutoTension, AutoDraw, AutoErase, AutoBox, Comp, Listen, Bend, Pan };
  enum Zone { Nothing, Body, EdgeL, EdgeR, HandleIn, HandleOut, HandleGain, CurveIn, CurveOut, Junction };
  struct Hit {
    int row = -1; QString clip; Zone zone = Nothing;
    QString other;  // at a junction, the event across it
    ops::Ids all;   // on a closed folder, every event of the block
    ops::Ids ids() const { return !all.isEmpty() ? all : clip.isEmpty() ? ops::Ids{} : ops::Ids{clip}; }
  };
  Hit hit(QPointF p) const;
  QPointF curveHandle(const json& clip, const QRectF& r, bool out) const;
  AppContext::Tool toolFor(const Hit& h, QPointF at, Qt::KeyboardModifiers mods) const;
  int autoPointAt(const Row& r, QPointF p) const;
  void drawClip(QPainter& g, const json& track, const json& clip, const QRectF& r, bool layer, const QRect& exposed);
  void drawWave(QPainter& g, const json& clip, const QRectF& r, const QColor& ink, const QRect& exposed);
  void drawNotes(QPainter& g, const json& clip, const QRectF& r, const QColor& ink, const QRect& exposed);
  void drawAuto(QPainter& g, const json& track, const Row& r, const QRect& exposed);
  void apply(const QString& name, const std::function<void(json&)>& fn);  // re-applies the gesture on the document it started from
  void finish(bool cancel);
  bool onName(const Hit& h, QPointF at) const;  // on the name written in an event
  void rename(const QString& clip);
  void autoApply(QPointF at, Qt::KeyboardModifiers mods);
  void hover(QPointF p, Qt::KeyboardModifiers mods);
  void setTip(const QString& t) { if (tip_ != t) { tip_ = t; update(); } }

  ArrangeView* v;
  ArrangeState* s;
  Mode mode_ = None;
  json base_;
  std::set<std::string> shared_;
  AppContext::Tool shownTool_ = AppContext::Arrow;
  Qt::KeyboardModifiers borrowed_;
  bool amended_ = false, applying_ = false, moved_ = false, muteTo_ = false;
  QPointF press_, now_;
  double pressQ_ = 0, x0_ = 0, value_ = 0;
  int y0_ = 0, row_ = -1, point_ = -1, wheel_ = 0;
  QString grabbed_;
  ops::Ids aimed(Qt::KeyboardModifiers m) const { return m & Qt::AltModifier ? ops::Ids{grabbed_} : ids_; }  // Alt: only the event under the hand
  ops::Ids ids_, sweep_, whole_;  // whole_: the block of a closed folder being dragged
  std::map<std::string, json> fresh_;  // tracks made by dragging below the last one, by the track the events come from
  std::vector<std::pair<double, double>> stroke_;
  QString tip_;
  double splitX_ = -1, dropX_ = -1;
  std::set<int> picked_;  // points that move, by their place in the lane when the drag began
  void addPoint(const Row& r, bool free);
  void pickPoints(const Row& r, const std::function<bool(double, double)>& in);  // by place on the screen
  void pointValue(const QString& typed);
  int lastHead_ = -100, dropRow_ = -1;
  ArrangeState::Range rangeBase_;
};

class TrackList : public QWidget {
  Q_OBJECT
 public:
  QRect input(const Row& r) const;  // input selector; empty when the row is too low or has none
  QRect instrument(const Row& r) const;  // name of the instrument, a click opens it; the arrow at its end changes it
  explicit TrackList(ArrangeView* v);
  QRect button(const Row& r, const QString& name) const;  // "mute" "solo" "arm" "monitor" "auto" "layers" "fold"

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void dragEnterEvent(QDragEnterEvent*) override;
  void dragMoveEvent(QDragMoveEvent*) override;
  void dropEvent(QDropEvent*) override;

 private:
  QRect fader(const Row& r) const;
  QRect pan(const Row& r) const;
  QStringList buttons(const json& track) const;
  void rename(int row);
  void autoMenu(const Row& r, const QPoint& at);
  ArrangeView* v;
  ArrangeState* s;
  enum { Idle, Height, Volume, Pan, Reorder, Armed } mode_ = Idle;
  int row_ = -1, dropY_ = -1, y_ = 0;
  QSet<QString> clipped_;  // until the meter is clicked
  double start_ = 0;
  std::string dropBefore_, dropParent_;
};

class GlobalLanes : public QWidget {
  Q_OBJECT
 public:
  GlobalLanes(ArrangeView* v, bool heads);
  struct Item { QString id, label; double a, b; QColor color; double value = 0; };
  std::vector<Item> items(const QString& key) const;
  void create(const QString& key, double q);
  void editItem(const QString& key, const QString& id);
  bool dragging() const { return mode_ != Idle; }
  QStringList keys() const;
  int laneY(const QString& key) const;
  static constexpr int kRuler = 34;

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void wheelEvent(QWheelEvent*) override;

 private:
  int laneH(const QString& key) const { return key == "tempo" ? 44 : 22; }
  void relayout();
  QString keyAt(int y) const;
  const Item* itemAt(const std::vector<Item>& v, const QString& key, double x) const;
  void move(const QString& key, const QString& id, double a, double b, double value);
  ArrangeView* v;
  ArrangeState* s;
  bool heads_;
  double zoomY_ = 0, pressX_ = 0;
  enum { Idle, Seek, Zoom, LoopNew, LoopA, LoopB, ItemMove, ItemA, ItemB, Section, FitBar } mode_ = Idle;
  QString key_, id_;
  double pressQ_ = 0, a_ = 0, b_ = 0, val_ = 0, drop_ = -1;  // drop_: where the section goes in, or where the bar line falls
  bool copy_ = false;
  double sectionDrop(double q, double start) const;
  int pressY_ = 0;
};

class Overview : public QWidget {
  Q_OBJECT
 public:
  explicit Overview(ArrangeView* v);

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;

 private:
  double span() const;
  ArrangeView* v;
  ArrangeState* s;
  int mode_ = 0;  // 1 pan, 2 left edge, 3 right edge
  double grab_ = 0;
};

double projectEnd(const json& p, const TimeMap& m);  // qn after the last event
}  // namespace tram::arrange
