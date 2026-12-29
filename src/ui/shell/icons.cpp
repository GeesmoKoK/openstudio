#include "icons.h"
#include <QHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QStandardPaths>
#include <QPainterPath>
#include "ui/theme.h"

namespace tram::shell {
using namespace theme;
namespace {
using P = QPointF;
void draw(QPainter& g, const QString& n, const QColor& ink) {
  const QPen pen(ink, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  g.setPen(pen);
  auto solid = [&](const QPolygonF& p, const QColor& c) { g.setPen(Qt::NoPen); g.setBrush(c); g.drawPolygon(p); g.setBrush(Qt::NoBrush); g.setPen(pen); };
  auto lines = [&](std::initializer_list<P> p) { g.drawPolyline(QPolygonF(QList<P>(p))); };
  if (n == "play") solid({P(7, 5), P(19, 12), P(7, 19)}, ink);
  else if (n == "stop") solid({P(6.5, 6.5), P(17.5, 6.5), P(17.5, 17.5), P(6.5, 17.5)}, ink);
  else if (n == "record") { g.setPen(Qt::NoPen); g.setBrush(ink); g.drawEllipse(P(12, 12), 6, 6); }
  else if (n == "start") { lines({P(6, 6), P(6, 18)}); solid({P(18, 6), P(9, 12), P(18, 18)}, ink); }
  else if (n == "markerBack" || n == "markerNext") {  // a flag and the way to it
    const bool b = n == "markerBack"; auto X = [b](double x) { return b ? x : 24 - x; };
    solid({P(X(10), 7), P(X(4), 12), P(X(10), 17)}, ink); solid({P(X(13), 5), P(X(20), 8.5), P(X(14.6), 12), P(X(14.6), 19), P(X(13), 19)}, ink);
  }
  else if (n == "back") { solid({P(12, 7), P(5, 12), P(12, 17)}, ink); solid({P(19, 7), P(12, 12), P(19, 17)}, ink); }
  else if (n == "forward") { solid({P(12, 7), P(19, 12), P(12, 17)}, ink); solid({P(5, 7), P(12, 12), P(5, 17)}, ink); }
  else if (n == "loop") { g.drawArc(QRectF(4, 7, 16, 10), 40 * 16, 280 * 16); solid({P(14.5, 5), P(20.5, 7.5), P(15.5, 11.5)}, ink); }
  else if (n == "punch") { lines({P(8, 5), P(5, 5), P(5, 19), P(8, 19)}); lines({P(16, 5), P(19, 5), P(19, 19), P(16, 19)}); g.setPen(Qt::NoPen); g.setBrush(rec); g.drawEllipse(P(12, 12), 3, 3); }
  else if (n == "metronome") { g.drawPolygon(QPolygonF{P(9, 4), P(15, 4), P(18, 20), P(6, 20)}); lines({P(12, 16), P(18, 6)}); g.setBrush(ink); g.drawEllipse(P(16, 9.3), 1.2, 1.2); }
  else if (n == "countin") { for (int i = 0; i < 4; ++i) lines({P(6 + 4 * i, i ? 12 : 7), P(6 + 4 * i, 18)}); }
  else if (n == "preroll") { lines({P(16, 5), P(16, 19)}); lines({P(4, 12), P(13, 12)}); solid({P(9.5, 8), P(14, 12), P(9.5, 16)}, ink); }
  else if (n == "smart") { lines({P(4, 12), P(20, 12)}); lines({P(9, 4), P(9, 9)}); lines({P(15, 4), P(15, 9)}); solid({P(9, 14), P(16, 18), P(12.5, 18.6), P(10.5, 21.5)}, ink); }
  else if (n == "arrow") solid({P(7, 4), P(18, 13), P(12.8, 13.6), P(15.5, 19), P(12.8, 20.2), P(10.3, 14.8), P(7, 18)}, ink);
  else if (n == "range") { g.drawRect(QRectF(7, 6, 10, 12)); lines({P(4, 4), P(4, 20)}); lines({P(20, 4), P(20, 20)}); }
  else if (n == "split") { g.drawRect(QRectF(4, 8, 6, 8)); g.drawRect(QRectF(14, 8, 6, 8)); lines({P(12, 4), P(12, 20)}); }
  else if (n == "erase") { g.drawPolygon(QPolygonF{P(5, 15), P(13, 6), P(19, 11), P(11, 19), P(8, 19)}); lines({P(9, 10.6), P(15, 15.4)}); }
  else if (n == "paint") { lines({P(5, 19), P(6, 15), P(16, 5), P(19, 8), P(9, 18), P(5, 19)}); lines({P(14, 7), P(17, 10)}); }
  else if (n == "mute") { solid({P(5, 9.5), P(8, 9.5), P(12, 6), P(12, 18), P(8, 14.5), P(5, 14.5)}, ink); lines({P(15, 9.5), P(20, 14.5)}); lines({P(20, 9.5), P(15, 14.5)}); }
  else if (n == "bend") { QPainterPath p; p.moveTo(4, 16); p.cubicTo(9, 16, 9, 7, 12, 7); p.cubicTo(15, 7, 15, 16, 20, 16); g.drawPath(p); lines({P(12, 4), P(12, 20)}); }
  else if (n == "listen") { g.drawArc(QRectF(5, 5, 14, 14), 0, 180 * 16); g.setBrush(ink); g.drawRoundedRect(QRectF(4, 12, 3.4, 6.5), 1, 1); g.drawRoundedRect(QRectF(16.6, 12, 3.4, 6.5), 1, 1); }
  else if (n == "snap") { for (int x : {6, 12, 18}) lines({P(x, 5), P(x, 19)}); solid({P(8, 9), P(16, 9), P(12, 14)}, accent); }
  else if (n == "ripple") { g.drawRect(QRectF(4, 9, 5, 6)); lines({P(12, 12), P(20, 12)}); lines({P(17, 9), P(20, 12), P(17, 15)}); }
  else if (n == "xfade") { QPainterPath p; p.moveTo(4, 6); p.cubicTo(12, 6, 14, 18, 20, 18); p.moveTo(4, 18); p.cubicTo(10, 18, 12, 6, 20, 6); g.drawPath(p); }
  else if (n == "quantize") { for (int x : {6, 12, 18}) lines({P(x, 4), P(x, 8)}); for (int x : {6, 12, 18}) { g.setBrush(ink); g.drawEllipse(P(x, 15), 2, 2); } }
  else if (n == "undo" || n == "redo") { if (n == "redo") { g.translate(24, 0); g.scale(-1, 1); } QPainterPath p; p.moveTo(6, 10); p.lineTo(14, 10); p.arcTo(QRectF(10, 10, 9, 9), 90, -180); p.lineTo(9, 19); g.drawPath(p); solid({P(9.5, 5.5), P(4, 10), P(9.5, 14.5)}, ink); }
  else if (n == "inspector") { g.drawRect(QRectF(4, 5, 16, 14)); g.fillRect(QRectF(5, 6, 4.5, 12), ink); }
  else if (n == "browser") { g.drawRect(QRectF(4, 5, 16, 14)); g.fillRect(QRectF(14.5, 6, 4.5, 12), ink); }
  else if (n == "mixer") { for (int i = 0; i < 3; ++i) { const double x = 6 + 6 * i, y = i == 1 ? 9 : 14; lines({P(x, 4), P(x, 20)}); g.fillRect(QRectF(x - 2.5, y - 1.5, 5, 3.4), ink); } }
  else if (n == "editor") { g.drawRect(QRectF(4, 5, 16, 14)); g.fillRect(QRectF(6, 13, 5, 2.6), ink); g.fillRect(QRectF(11, 9.5, 6, 2.6), ink); }
  else if (n == "save") { g.drawPolygon(QPolygonF{P(5, 5), P(16, 5), P(19, 8), P(19, 19), P(5, 19)}); g.fillRect(QRectF(8, 13, 8, 6), ink); lines({P(9, 5), P(9, 9), P(14, 9), P(14, 5)}); }
  else if (n == "instrument") { g.drawRect(QRectF(4, 6, 16, 12)); for (int x : {8, 12, 16}) lines({P(x, 6), P(x, 18)}); for (int x : {8, 12}) g.fillRect(QRectF(x - 1.4, 6, 2.8, 7), ink); }
  else if (n == "effect") { for (int i = 0; i < 3; ++i) lines({P(5 + 3 * i, 17 - 4 * i), P(5 + 3 * i, 19)}); g.drawEllipse(P(16, 9), 4, 4); }
  else if (n == "audio") for (int i = 0; i < 7; ++i) { const double h[] = {2, 5, 8, 4, 7, 3, 1.5}; lines({P(4.5 + 2.5 * i, 12 - h[i]), P(4.5 + 2.5 * i, 12 + h[i])}); }
  else if (n == "file") { lines({P(7, 4), P(14, 4), P(18, 8), P(18, 20), P(7, 20), P(7, 4)}); lines({P(14, 4), P(14, 8), P(18, 8)}); }
  else if (n == "app") {  // a north wind: three gusts over a ridge
    solid({P(2, 20), P(9, 9), P(13, 14), P(16, 11), P(22, 20)}, accent);
    g.setPen(QPen(text, 1.6, Qt::SolidLine, Qt::RoundCap));
    for (int i = 0; i < 3; ++i) { QPainterPath p; p.moveTo(4 + 3 * i, 7 - 2 * i + 1.5); p.cubicTo(9 + 2 * i, 4 - 1.2 * i + 1.5, 12 + i, 10 - 2.4 * i + 1.5, 20, 6 - 2 * i + 1.5); g.drawPath(p); }
  }
}
}  // namespace

QIcon icon(const QString& name, Lit how) {
  static QHash<QString, QIcon> cache;
  const QString key = name + QChar('0' + how);
  if (cache.contains(key)) return cache[key];
  QIcon ic;
  for (int size : {18, 24, 36, 48, 128})
    for (int st = 0; st < 3; ++st) {
      QPixmap pm(size, size);
      pm.fill(Qt::transparent);
      QPainter g(&pm);
      g.setRenderHint(QPainter::Antialiasing);
      g.scale(size / 24., size / 24.);
      draw(g, name, st == 0 ? how == Always ? QColor(line) : name == "record" ? QColor(rec) : QColor(text) : st == 1 ? how == Tint ? QColor(theme::lit) : name == "record" ? QColor(text) : QColor(line) : QColor(0x5c, 0x5e, 0x56));
      g.end();
      if (st == 2) ic.addPixmap(pm, QIcon::Disabled);
      else ic.addPixmap(pm, QIcon::Normal, st ? QIcon::On : QIcon::Off);
    }
  return cache[key] = ic;
}

QString styleSheet() {
  QString q = QStringLiteral(R"(
* { color: @text; font-size: 9pt; }
QMainWindow, QWidget#page { background: @bg; } QDialog { background: @panel; }
QLabel { background: transparent; } QLabel#title { font-size: 20pt; } QLabel#section { font-weight: bold; } QLabel#dim { color: @dim; }
QMenuBar { background: @bg; } QMenuBar::item { padding: 5px 9px; background: transparent; border-radius: 5px; } QMenuBar::item:selected { background: @raised; }
QMenu { background: @panel; border: 1px solid @raised; padding: 5px; } QMenu::item { padding: 5px 26px 5px 22px; border-radius: 5px; } QMenu::item:selected { background: @accent; color: @line; }
QMenu::item:disabled { color: #7d8187; } QMenu::separator { height: 1px; background: @raised; margin: 4px 6px; }
QToolTip { background: @panel; color: @text; border: 1px solid @raised; padding: 3px; }
QToolBar { background: transparent; border: none; spacing: 4px; }
QToolButton { background: transparent; border: none; border-radius: 6px; padding: 4px; }
QToolButton[popupMode="1"] { padding-right: 17px; } QToolButton::menu-button { width: 14px; border: none; } QToolButton::menu-arrow { image: url(@arrow); width: 8px; height: 8px; }
QToolButton:hover { background: @hover; } QToolButton:checked { background: @tint; color: @lit; } QToolButton:pressed { background: @well; }
QToolButton#tool:checked { background: @accent; color: @line; }
QToolButton#go { background: @accent; padding: 4px 11px; } QToolButton#go:hover { background: @lit; } QToolButton#go:checked { background: @play; }
QToolButton#record { background: @control; } QToolButton#record:checked { background: @rec; } QToolButton#halt { background: @control; }
QPushButton { background: @control; border: none; border-radius: 6px; padding: 4px 11px; } QPushButton:hover { background: @hover; } QPushButton:pressed { background: @well; }
QPushButton:default, QPushButton:checked { background: @accent; color: @line; } QPushButton:disabled { color: #7d8187; } QPushButton:flat { background: transparent; padding: 1px 6px; } QPushButton:focus { border: 1px solid @accent; padding: 3px 10px; }
QPushButton::menu-indicator { image: url(@arrow); width: 8px; height: 8px; subcontrol-position: right center; right: 5px; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QKeySequenceEdit, QPlainTextEdit, QTextEdit { background: @well; border: 1px solid transparent; border-radius: 6px; padding: 2px 6px; selection-background-color: @accent; selection-color: @line; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: @accent; }
QComboBox::drop-down { width: 15px; border: none; } QComboBox::down-arrow { image: url(@arrow); width: 8px; height: 8px; } QComboBox QAbstractItemView { background: @panel; border: 1px solid @raised; selection-background-color: @accent; selection-color: @line; }
QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 0; }
QTreeView, QListView, QTableView { background: @well; alternate-background-color: rgba(255,255,255,8); border: none; border-radius: 6px; outline: none; selection-background-color: @accent; selection-color: @line; }
QHeaderView { background: transparent; } QHeaderView::section { background: @control; border: none; border-right: 1px solid @hair; padding: 3px 6px; color: @dim; }
QTabWidget::pane { border: none; } QTabWidget::tab-bar { left: 6px; } QTabBar { background: transparent; } QTabBar::tab { background: transparent; color: @dim; padding: 4px 11px; margin: 4px 1px; border-radius: 6px; } QTabBar::tab:hover { background: @control; } QTabBar::tab:selected { background: @accent; color: @line; }
QScrollBar { background: transparent; } QScrollBar:horizontal { height: 12px; } QScrollBar:vertical { width: 12px; }
QScrollBar::handle { background: @hover; border-radius: 3px; margin: 3px; min-width: 24px; min-height: 24px; } QScrollBar::handle:hover { background: @dim; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; } QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QSplitter::handle { background: transparent; } QScrollArea, QScrollArea > QWidget > QWidget { border: none; background: transparent; }
QSlider::groove:horizontal { height: 4px; background: @well; border-radius: 2px; } QSlider::sub-page:horizontal { background: @accent; border-radius: 2px; } QSlider::handle:horizontal { width: 10px; margin: -4px 0; background: @text; border-radius: 5px; }
QCheckBox { background: transparent; } QCheckBox::indicator { width: 14px; height: 14px; border: none; border-radius: 4px; background: @hover; } QCheckBox::indicator:checked { background: @accent; image: url(@tick); } QCheckBox::indicator:focus { border: 1px solid @text; }
QProgressBar { background: @well; border: none; border-radius: 5px; text-align: center; } QProgressBar::chunk { background: @accent; border-radius: 5px; }
QStatusBar { background: @bg; } QStatusBar::item { border: none; }
)");
  const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);  // style sheets only take files
  QDir().mkpath(dir);
  auto mark = [&](const char* key, const QString& file, const QColor& c, const QPolygonF& p) {
    const QString path = dir + '/' + file;
    if (!QFile::exists(path)) {
      QImage im(36, 36, QImage::Format_ARGB32);
      im.fill(Qt::transparent);
      { QPainter g(&im); g.setRenderHint(QPainter::Antialiasing); g.setPen(QPen(c, 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); g.drawPolyline(p); }
      im.save(path);
    }
    q.replace(key, '"' + path + '"');
  };
  mark("@arrow", "arrow2.png", dim, {{6, 12}, {18, 25}, {30, 12}});
  mark("@tick", "tick.png", line, {{8, 19}, {15, 26}, {28, 10}});
  auto css = [](const QColor& c) { return c.alpha() == 255 ? c.name() : QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha()); };
  for (const auto& [k, c] : std::initializer_list<std::pair<const char*, QColor>>{{"@control", control}, {"@hover", hover}, {"@well", well}, {"@hair", hair}, {"@tint", tint}, {"@lit", lit}, {"@rec", rec}, {"@text", text}, {"@bg", bg}, {"@panel", panel}, {"@raised", raised}, {"@line", line}, {"@accent", accent}, {"@dim", dim}, {"@play", play}, {"@meter", meter}}) q.replace(k, css(c));
  return q;
}
}  // namespace tram::shell
