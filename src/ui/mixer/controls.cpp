#include "controls.h"

#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QPainterPath>
#include <QToolButton>
#include <QWheelEvent>
#include <QSettings>

namespace tram::ui {
const json& ja(const json& o, const char* k) {
  static const json e = json::array();
  auto it = o.is_object() ? o.find(k) : o.end();
  return o.is_object() && it != o.end() && it->is_array() ? *it : e;
}
const json& jo(const json& o, const char* k) {
  static const json e = json::object();
  auto it = o.is_object() ? o.find(k) : o.end();
  return o.is_object() && it != o.end() && it->is_object() ? *it : e;
}
json& arr(json& o, const char* k) { json& a = o[k]; if (!a.is_array()) a = json::array(); return a; }
json& obj(json& o, const char* k) { json& a = o[k]; if (!a.is_object()) a = json::object(); return a; }

double faderPos(double db) { return std::pow(std::clamp((db - kFloorDb) / (kTopDb - kFloorDb), 0.0, 1.0), 1.6); }
double faderDb(double p) { return kFloorDb + (kTopDb - kFloorDb) * std::pow(std::clamp(p, 0.0, 1.0), 1 / 1.6); }
QString dbText(double db) {
  if (db <= kFloorDb) return QStringLiteral("-inf");
  const double r = std::round(db * 10) / 10;
  return (r > 0 ? "+" : "") + QString::number(r == 0 ? 0.0 : r, 'f', 1);
}
double parseDb(const QString& t, bool* ok) {
  const QString x = t.trimmed().toLower().remove("db").trimmed().replace(',', '.');
  if (x.startsWith("-inf")) { *ok = true; return -200; }
  return x.toDouble(ok);
}

QColor colorOf(const json& t) {
  if (t.is_object() && t.contains("color") && t["color"].is_number()) { QColor c = QColor::fromRgb(QRgb(t["color"].get<int64_t>())); c.setAlpha(255); return c; }
  switch (kindIcon(t)) {
    case Ico::Audio: return {0xb8, 0x9a, 0x5e};
    case Ico::Keys: return {0x7d, 0x9f, 0x6b};
    case Ico::Fx: return {0x5f, 0x95, 0x9c};
    case Ico::Bus: case Ico::Folder: return {0x9b, 0x78, 0x5b};
    case Ico::Vca: return {0x8e, 0x7a, 0xa6};
    case Ico::Cue: return {0xa8, 0x6f, 0x7c};
    default: return theme::accent;
  }
}
QString noteName(int p) {
  static const char* n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return QString(n[((p % 12) + 12) % 12]) + QString::number(int(std::floor(p / 12.0)) - 1);
}
QString styleSheet() {
  auto h = [](const QColor& c) { return c.alpha() == 255 ? c.name() : QString("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha()); };
  return QString(
             "QWidget{color:%1;font-size:11px} QScrollArea,QAbstractScrollArea,QScrollArea > QWidget > QWidget{background:transparent;border:0}"
             "QPushButton,QToolButton,QComboBox,QLineEdit,QSpinBox,QDoubleSpinBox{background:%3;border:1px solid transparent;border-radius:5px;padding:2px 6px;min-height:16px}"
             "QComboBox,QLineEdit,QSpinBox,QDoubleSpinBox{background:%2} QPushButton:focus,QToolButton:focus,QComboBox:focus,QLineEdit:focus{border-color:%5}"
             "QToolButton{padding:2px 4px} QPushButton:hover,QToolButton:hover{background:%8} QPushButton:checked,QToolButton:checked{background:%9;color:%10}"
             "QPushButton:disabled,QToolButton:disabled,QComboBox:disabled{color:%6}"
             "QComboBox::drop-down{border:0;width:12px} QComboBox QAbstractItemView,QListWidget,QMenu{background:%7;color:%1;border:1px solid %11;selection-background-color:%5;selection-color:%4}"
             "QMenu::item{padding:4px 22px 4px 14px} QMenu::item:selected{background:%5;color:%4} QMenu::item:disabled{color:%6} QMenu::separator{height:1px;background:%11;margin:3px}"
             "QScrollBar{background:transparent;border:0} QScrollBar:horizontal{height:9px} QScrollBar:vertical{width:9px} QScrollBar::handle{background:%3;border-radius:4px;min-width:24px;min-height:24px}"
             "QScrollBar::add-line,QScrollBar::sub-line{width:0;height:0} QLabel{background:transparent} QToolTip{background:%7;color:%1;border:1px solid %11}")
      .arg(h(theme::text), h(theme::well), h(theme::control), h(theme::line), h(theme::accent), h(theme::dim), h(theme::panel), h(theme::hover), h(theme::tint))
      .arg(h(theme::lit), h(theme::raised));
}

// ---------------------------------------------------------------- icons (unit square, stroked or filled)
void drawIcon(QPainter& g, const QRectF& r, Ico i, const QColor& c) {
  g.save();
  g.setRenderHint(QPainter::Antialiasing);
  const double k = std::min(r.width(), r.height());
  g.translate(r.center().x() - k / 2, r.center().y() - k / 2);
  g.scale(k, k);
  QPen pen(c, 0.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  g.setPen(pen);
  g.setBrush(Qt::NoBrush);
  auto L = [&](double a, double b, double x, double y) { g.drawLine(QPointF(a, b), QPointF(x, y)); };
  auto poly = [&](std::initializer_list<QPointF> p, bool fill) { if (fill) { g.setBrush(c); g.setPen(Qt::NoPen); } g.drawPolygon(QPolygonF(QList<QPointF>(p))); g.setBrush(Qt::NoBrush); g.setPen(pen); };
  switch (i) {
    case Ico::Audio: for (int n = 0; n < 5; ++n) { const double h[5] = {.12, .3, .4, .22, .1}; L(.14 + n * .18, .5 - h[n], .14 + n * .18, .5 + h[n]); } break;
    case Ico::Wave: { QPainterPath p({.05, .5}); p.cubicTo(.22, -.15, .32, -.05, .5, .5); p.cubicTo(.68, 1.05, .78, 1.15, .95, .5); g.drawPath(p); break; }
    case Ico::Keys: g.drawRoundedRect(QRectF(.1, .2, .8, .6), .08, .08); L(.37, .5, .37, .8); L(.63, .5, .63, .8); g.fillRect(QRectF(.29, .2, .15, .33), c); g.fillRect(QRectF(.55, .2, .15, .33), c); break;
    case Ico::Bus: L(.1, .2, .5, .5); L(.1, .5, .9, .5); L(.1, .8, .5, .5); poly({{.72, .34}, {.95, .5}, {.72, .66}}, true); break;
    case Ico::Fx: g.drawEllipse(QRectF(.14, .32, .36, .36)); g.drawEllipse(QRectF(.36, .2, .5, .6)); break;
    case Ico::Vca: L(.12, .8, .88, .8); L(.12, .8, .5, .2); L(.5, .2, .88, .8); break;
    case Ico::Main: g.drawEllipse(QRectF(.12, .12, .76, .76)); g.setBrush(c); g.drawEllipse(QRectF(.4, .4, .2, .2)); break;
    case Ico::Cue: g.drawArc(QRectF(.15, .15, .7, .8), 0, 180 * 16); g.fillRect(QRectF(.08, .52, .2, .32), c); g.fillRect(QRectF(.72, .52, .2, .32), c); break;
    case Ico::Folder: case Ico::Folded: poly({{.1, .25}, {.42, .25}, {.5, .36}, {.9, .36}, {.9, .8}, {.1, .8}}, false); break;
    case Ico::Power: g.drawArc(QRectF(.18, .2, .64, .64), 125 * 16, 290 * 16); L(.5, .1, .5, .45); break;
    case Ico::Plus: L(.5, .2, .5, .8); L(.2, .5, .8, .5); break;
    case Ico::Minus: L(.2, .5, .8, .5); break;
    case Ico::Search: g.drawEllipse(QRectF(.14, .14, .48, .48)); L(.56, .56, .86, .86); break;
    case Ico::Eye: { QPainterPath p({.06, .5}); p.quadTo(.5, .05, .94, .5); p.quadTo(.5, .95, .06, .5); g.drawPath(p); g.setBrush(c); g.drawEllipse(QRectF(.4, .4, .2, .2)); break; }
    case Ico::Wide: L(.08, .5, .92, .5); L(.08, .5, .26, .32); L(.08, .5, .26, .68); L(.92, .5, .74, .32); L(.92, .5, .74, .68); break;
    case Ico::Narrow: L(.05, .5, .4, .5); L(.4, .5, .24, .34); L(.4, .5, .24, .66); L(.95, .5, .6, .5); L(.6, .5, .76, .34); L(.6, .5, .76, .66); break;
    case Ico::Pencil: poly({{.12, .88}, {.2, .62}, {.7, .12}, {.88, .3}, {.38, .8}}, false); break;
    case Ico::Cursor: poly({{.24, .08}, {.24, .8}, {.44, .62}, {.74, .62}}, true); L(.48, .62, .6, .9); break;
    case Ico::Eraser: poly({{.1, .62}, {.5, .2}, {.88, .5}, {.5, .86}, {.3, .86}}, false); L(.32, .4, .68, .7); break;
    case Ico::Line: L(.15, .85, .85, .15); g.setBrush(c); g.drawEllipse(QRectF(.09, .79, .12, .12)); g.drawEllipse(QRectF(.79, .09, .12, .12)); break;
    case Ico::Knife: L(.5, .06, .5, .94); poly({{.38, .3}, {.38, .7}, {.08, .5}}, true); poly({{.62, .3}, {.62, .7}, {.92, .5}}, true); break;
    case Ico::Speaker: poly({{.12, .36}, {.3, .36}, {.52, .16}, {.52, .84}, {.3, .64}, {.12, .64}}, true); g.drawArc(QRectF(.42, .26, .4, .48), -55 * 16, 110 * 16); break;
    case Ico::Steps: for (int n = 0; n < 4; ++n) g.fillRect(QRectF(.06 + n * .235, n == 2 ? .5 : .25, .17, .28), c); break;
    case Ico::Drum: g.drawEllipse(QRectF(.1, .3, .8, .3)); L(.1, .45, .1, .72); L(.9, .45, .9, .72); g.drawArc(QRectF(.1, .57, .8, .3), 180 * 16, 180 * 16); L(.35, .4, .1, .08); L(.65, .4, .9, .08); break;
    case Ico::Notes: g.fillRect(QRectF(.08, .62, .34, .18), c); g.fillRect(QRectF(.36, .4, .3, .18), c); g.fillRect(QRectF(.62, .18, .3, .18), c); break;
    case Ico::Score: for (int n = 0; n < 4; ++n) { pen.setWidthF(.05); g.setPen(pen); L(.05, .2 + n * .2, .95, .2 + n * .2); } g.setBrush(c); g.drawEllipse(QRectF(.34, .5, .22, .18)); L(.55, .58, .55, .1); break;
    case Ico::Undo: g.drawArc(QRectF(.2, .28, .6, .56), -60 * 16, 200 * 16); poly({{.08, .4}, {.3, .16}, {.42, .48}}, true); break;
    case Ico::Dice: g.drawRoundedRect(QRectF(.15, .15, .7, .7), .12, .12); g.setBrush(c); for (auto p : {QPointF(.34, .34), QPointF(.5, .5), QPointF(.66, .66)}) g.drawEllipse(p, .05, .05); break;
    case Ico::Magnet: g.drawArc(QRectF(.2, .35, .6, .55), 180 * 16, 180 * 16); L(.2, .62, .2, .2); L(.8, .62, .8, .2); L(.1, .2, .3, .2); L(.7, .2, .9, .2); break;
    case Ico::Bend: L(.5, .08, .5, .92); poly({{.5, .38}, {.62, .5}, {.5, .62}, {.38, .5}}, true); L(.1, .5, .28, .5); L(.72, .5, .9, .5); break;
    case Ico::Copy: g.drawRect(QRectF(.14, .14, .5, .5)); g.drawRect(QRectF(.36, .36, .5, .5)); break;
    case Ico::Trash: L(.16, .26, .84, .26); L(.4, .14, .6, .14); poly({{.24, .26}, {.76, .26}, {.7, .88}, {.3, .88}}, false); break;
    case Ico::Scene: g.drawRect(QRectF(.1, .18, .8, .64)); L(.35, .18, .35, .82); L(.35, .5, .9, .5); break;
    case Ico::Link: g.drawEllipse(QRectF(.06, .32, .46, .36)); g.drawEllipse(QRectF(.48, .32, .46, .36)); break;
    case Ico::Step: L(.1, .85, .35, .85); L(.35, .85, .35, .55); L(.35, .55, .62, .55); L(.62, .55, .62, .25); L(.62, .25, .9, .25); break;
  }
  g.restore();
}
QIcon icon(Ico i, const QColor& c) {
  QIcon ic;
  auto pm = [&](QColor col) { QPixmap p(32, 32); p.fill(Qt::transparent); QPainter g(&p); drawIcon(g, QRectF(2, 2, 28, 28), i, col); return p; };
  ic.addPixmap(pm(c), QIcon::Normal, QIcon::Off);
  ic.addPixmap(pm(theme::lit), QIcon::Normal, QIcon::On);
  ic.addPixmap(pm(theme::dim), QIcon::Disabled, QIcon::Off);
  return ic;
}
Ico kindIcon(const json& t) {
  const std::string k = js(t, "kind", "AUDIO");
  if (jv(jo(t, "extra"), "cue", false)) return Ico::Cue;
  if (k == "INSTRUMENT" || k == "MIDI") return Ico::Keys;
  if (k == "BUS" || k == "GROUP") return Ico::Bus;
  if (k == "FOLDER") return Ico::Folder;
  if (k == "AUX") return Ico::Fx;
  if (k == "VCA") return Ico::Vca;
  if (k == "MASTER" || k == "MONITOR") return Ico::Main;
  return Ico::Audio;
}

// ---------------------------------------------------------------- commands
void reg(AppContext* ctx, QObject* owner, const char* id, const char* group, const QString& title, const char* key, std::function<void()> fn) {
  QPointer<QObject> alive(owner);
  ctx->add({id, group, title, QKeySequence(QString::fromLatin1(key)), [alive, fn = std::move(fn)] { if (alive) fn(); }});
}
const Command* KeyRouter::match(QKeyEvent* k, bool* partial) const {
  // Keypad and shifted symbols: compare with and without Shift so "+" works on any layout.
  const QKeyCombination c = k->keyCombination();
  const auto mods = c.keyboardModifiers() & ~Qt::KeypadModifier;
  const QKeyCombination full(mods, c.key()), noShift(mods & ~Qt::ShiftModifier, c.key());
  const bool symbol = c.key() < 0x80 && !QChar(int(c.key())).isLetterOrNumber() && c.key() != Qt::Key_Space;
  *partial = false;
  for (const Command& cmd : ctx_->commands) {
    if (cmd.key.isEmpty()) continue;
    if (std::none_of(prefixes_.begin(), prefixes_.end(), [&](const QString& p) { return cmd.id.startsWith(p); })) continue;
    auto same = [&](QKeyCombination want) { return want == full || (symbol && want == noShift); };
    if (pending_) { if (cmd.key.count() == 2 && cmd.key[0] == first_ && same(cmd.key[1])) return &cmd; continue; }
    if (!same(cmd.key[0])) continue;
    if (cmd.key.count() == 1) return &cmd;
    *partial = true;
  }
  return nullptr;
}
bool KeyRouter::handle(QEvent* e) {
  if (e->type() != QEvent::ShortcutOverride && e->type() != QEvent::KeyPress) return false;
  auto* k = static_cast<QKeyEvent*>(e);
  if (k->key() >= Qt::Key_Shift && k->key() <= Qt::Key_ScrollLock) return false;  // bare modifiers keep a pending chord alive
  bool partial = false;
  const Command* c = match(k, &partial);
  if (e->type() == QEvent::ShortcutOverride) {
    if (c || partial || pending_) { e->accept(); return true; }
    return false;
  }
  if (partial) { first_ = QKeyCombination(k->modifiers() & ~Qt::KeypadModifier, Qt::Key(k->key())); pending_ = true; e->accept(); return true; }
  const bool was = pending_;
  pending_ = false;
  if (c) { const QString id = c->id; e->accept(); ctx_->run(id); return true; }
  if (was) e->accept();
  return was;
}

QWidget* cmdButton(AppContext* ctx, const char* id, int ico, const QString& text, QWidget* parent, bool checkable) {
  auto* b = new QToolButton(parent);
  const QString cid = id;
  b->setObjectName(cid);
  if (ico >= 0) b->setIcon(icon(Ico(ico)));
  b->setText(tl(text));
  b->setToolButtonStyle(ico < 0 ? Qt::ToolButtonTextOnly : text.isEmpty() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
  b->setCheckable(checkable);
  b->setFocusPolicy(Qt::TabFocus);
  const Command c = ctx->commands.value(cid);
  b->setAccessibleName(c.title);
  b->setToolTip(c.key.isEmpty() ? c.title : c.title + "  (" + c.key.toString(QKeySequence::NativeText) + ")");
  QObject::connect(b, &QToolButton::clicked, b, [ctx, cid] { ctx->run(cid); });
  return b;
}

// ---------------------------------------------------------------- Toggle
Toggle::Toggle(const QString& t, QColor on, QWidget* p) : QAbstractButton(p), on_(on) {
  setText(t);
  setCheckable(true);
  setCursor(Qt::ArrowCursor);
  setFocusPolicy(Qt::TabFocus);
}
void Toggle::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::RightButton) { if (alt) alt(); return; }
  if (ctrl && e->modifiers() & Qt::ControlModifier) { ctrl(); return; }
  if (only && e->modifiers() & Qt::AltModifier) { only(); return; }
  QAbstractButton::mousePressEvent(e);
}
void Toggle::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.setRenderHint(QPainter::Antialiasing);
  const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
  const bool on = isChecked();
  g.setPen(hasFocus() ? QPen(theme::text, 1) : QPen(Qt::NoPen));
  g.setBrush(on ? on_ : underMouse() ? theme::hover : theme::control);
  g.drawRoundedRect(r, theme::radius, theme::radius);
  const QColor ink = on ? theme::line : isEnabled() ? theme::text : theme::dim;
  if (ico_ >= 0) drawIcon(g, r.adjusted(3, 3, -3, -3), Ico(ico_), ink);
  else { QFont f = font(); f.setBold(on); g.setFont(f); g.setPen(ink); g.drawText(r, Qt::AlignCenter, text()); }
}

// ---------------------------------------------------------------- Knob: open arc with a needle
Knob::Knob(double lo, double hi, double def, QWidget* p) : QWidget(p), lo_(lo), hi_(hi), def_(def), v_(def) { setFocusPolicy(Qt::TabFocus); }
double Knob::norm(double v) const {
  if (hi_ <= lo_) return 0;
  if (log_ && lo_ > 0) return std::clamp(std::log(std::max(v, lo_) / lo_) / std::log(hi_ / lo_), 0.0, 1.0);
  return std::clamp((v - lo_) / (hi_ - lo_), 0.0, 1.0);
}
double Knob::denorm(double n) const {
  n = std::clamp(n, 0.0, 1.0);
  double v = log_ && lo_ > 0 ? lo_ * std::pow(hi_ / lo_, n) : lo_ + n * (hi_ - lo_);
  if (steps_ > 1) v = lo_ + std::round((v - lo_) / (hi_ - lo_) * (steps_ - 1)) * (hi_ - lo_) / (steps_ - 1);
  return v;
}
void Knob::push(double n) { const double v = denorm(n); if (v == v_) return; v_ = v; update(); if (changed) changed(v); }
void Knob::mousePressEvent(QMouseEvent* e) { if (e->button() != Qt::LeftButton) { e->ignore(); return; } drag_ = true; dragN_ = norm(v_); last_ = e->position(); }
void Knob::mouseMoveEvent(QMouseEvent* e) {
  if (!drag_) return;
  const QPointF d = e->position() - last_;
  last_ = e->position();
  dragN_ = std::clamp(dragN_ + (d.x() - d.y()) / (e->modifiers() & Qt::ShiftModifier ? 1200.0 : 160.0), 0.0, 1.0);
  push(dragN_);
}
void Knob::mouseReleaseEvent(QMouseEvent*) { if (drag_) { drag_ = false; if (done) done(); } }
void Knob::mouseDoubleClickEvent(QMouseEvent* e) { if (e->button() == Qt::LeftButton) { push(norm(def_)); if (done) done(); } }
void Knob::wheelEvent(QWheelEvent* e) { push(norm(v_) + (e->angleDelta().y() > 0 ? 1 : -1) * (steps_ > 1 ? 1.0 / (steps_ - 1) : e->modifiers() & Qt::ShiftModifier ? .002 : .02)); if (done) done(); e->accept(); }
void Knob::keyPressEvent(QKeyEvent* e) {
  const double st = steps_ > 1 ? 1.0 / (steps_ - 1) : .02;
  if (e->key() == Qt::Key_Up) push(norm(v_) + st); else if (e->key() == Qt::Key_Down) push(norm(v_) - st); else { QWidget::keyPressEvent(e); return; }
  if (done) done();
}
void Knob::contextMenuEvent(QContextMenuEvent* e) { if (menu) menu(e->globalPos()); else e->ignore(); }
void Knob::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.setRenderHint(QPainter::Antialiasing);
  const bool lab = !label_.isEmpty();
  const double dia = lab ? std::min(30, width() - 4) : std::min(width(), height()) - 4;
  const QRectF r((width() - dia) / 2, lab ? 15 : (height() - dia) / 2, dia, dia);
  const double n = norm(v_), a0 = 225, sweep = 270;
  g.setPen(QPen(theme::hover, 3.2, Qt::SolidLine, Qt::RoundCap));
  g.drawArc(r, int((a0 - sweep) * 16), int(sweep * 16));
  const double z = bipolar_ ? norm(std::clamp(0.0, lo_, hi_)) : 0;
  g.setPen(QPen(isEnabled() ? col_ : theme::dim, 3.2, Qt::SolidLine, Qt::RoundCap));
  g.drawArc(r, int((a0 - sweep * z) * 16), int(-sweep * (n - z) * 16));
  const double an = (a0 - sweep * n) * M_PI / 180;
  const QPointF dir(std::cos(an), -std::sin(an)), c = r.center();
  g.setPen(QPen(hasFocus() ? theme::solo : theme::text, 2, Qt::SolidLine, Qt::RoundCap));
  g.drawLine(c + dir * dia * .12, c + dir * dia * .36);
  if (!lab) return;
  g.setPen(theme::dim);
  g.drawText(QRectF(0, 0, width(), 13), Qt::AlignCenter, g.fontMetrics().elidedText(label_, Qt::ElideRight, width()));
  g.setPen(theme::text);
  g.drawText(QRectF(0, height() - 14, width(), 14), Qt::AlignCenter, format ? format(v_) : QString::number(v_, 'f', 2));
}

// ---------------------------------------------------------------- Fader
Fader::Fader(QWidget* p) : QWidget(p) { setFocusPolicy(Qt::TabFocus); setMinimumHeight(90); setAccessibleName(QObject::tr("Level")); }
double Fader::yOf(double db) const { return 9 + (1 - faderPos(db)) * (height() - 18); }
void Fader::push(double db) { const double g = toGain(std::min(db, kTopDb)); if (g == g_) return; g_ = g; update(); if (changed) changed(g); }
void Fader::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) { e->ignore(); return; }
  drag_ = true; lastY_ = e->position().y(); dragPos_ = faderPos(toDb(g_));
  if (pressed) pressed();
}
void Fader::mouseMoveEvent(QMouseEvent* e) {
  if (!drag_) return;
  const double dy = e->position().y() - lastY_;
  lastY_ = e->position().y();
  dragPos_ = std::clamp(dragPos_ - dy / std::max(1, height() - 18) * (e->modifiers() & Qt::ShiftModifier ? .12 : 1), 0.0, 1.0);
  double db = faderDb(dragPos_);
  if (std::fabs(db) < .15) db = 0;  // light detent at unity
  push(db);
}
void Fader::mouseReleaseEvent(QMouseEvent*) { if (drag_) { drag_ = false; if (done) done(); } }
void Fader::mouseDoubleClickEvent(QMouseEvent*) { if (pressed) pressed(); push(0); if (done) done(); }
void Fader::wheelEvent(QWheelEvent* e) { if (pressed) pressed(); push(std::max(toDb(g_), kFloorDb) + (e->angleDelta().y() > 0 ? 1 : -1) * (e->modifiers() & Qt::ShiftModifier ? .1 : .5)); if (done) done(); e->accept(); }
void Fader::keyPressEvent(QKeyEvent* e) {
  const double d = e->key() == Qt::Key_Up ? .5 : e->key() == Qt::Key_Down ? -.5 : 0;
  if (!d) { QWidget::keyPressEvent(e); return; }
  if (pressed) pressed();
  push(std::max(toDb(g_), kFloorDb) + d);
  if (done) done();
}
void Fader::paintEvent(QPaintEvent*) {
  QPainter g(this);
  g.setRenderHint(QPainter::Antialiasing);
  const double cx = width() / 2.0;
  QFont f = font(); f.setPixelSize(8); g.setFont(f);
  for (int db : {10, 5, 0, -5, -10, -20, -30, -40, -60}) {
    const double y = yOf(db);
    g.setPen(QPen(db ? theme::hover : theme::dim, 1));
    g.drawLine(QPointF(cx - 9, y), QPointF(cx - 4, y));
    g.drawLine(QPointF(cx + 4, y), QPointF(cx + 9, y));
  }
  g.setPen(Qt::NoPen);
  g.setBrush(theme::well);
  g.drawRoundedRect(QRectF(cx - 2, 6, 4, height() - 12), 2, 2);
  const double y = yOf(toDb(g_));
  g.setBrush(theme::accent);
  if (g_ > 0) g.drawRoundedRect(QRectF(cx - 1.5, y, 3, height() - 6 - y), 1.5, 1.5);
  const double w = std::min(12.0, cx - 1), h = 6.5;
  g.setPen(hasFocus() ? QPen(theme::accent, 1.5) : QPen(Qt::NoPen));
  g.setBrush(drag_ ? theme::text : theme::text.darker(108));
  g.drawRoundedRect(QRectF(cx - w, y - h, 2 * w, 2 * h), 4, 4);
}

// ---------------------------------------------------------------- Meter
static int& holdTime() { static int v = std::clamp(QSettings().value("mixer/peakHold", -1).toInt(), -1, 60); return v; }
int peakHold() { return holdTime(); }
void setPeakHold(int s) { holdTime() = s; QSettings().setValue("mixer/peakHold", s); }
void Meter::setK(int k) {
  if (k == k_) return;
  k_ = k; lvl_[0] = lvl_[1] = mark_ = -200;
  setToolTip(k ? tr("K-%1: 0 is at -%1 dBFS. Bar: average. Line: peak").arg(k) : QString());
  update();
}
Meter::Meter(QWidget* p) : QWidget(p) { setAccessibleName(QObject::tr("Meter")); }
void Meter::feed(const json& m) {
  const char* key = mode_ == Rms || mode_ == PeakRms || k_ ? "rms" : "peak";
  const json& v = ja(m, key);
  const bool lufs = mode_ == Lufs && !k_;
  double top = -200;
  nch_ = lufs ? 1 : std::clamp<int>(int(v.size()), 1, 2);
  for (int c = 0; c < nch_; ++c) {
    const double db = lufs ? jv(m, "lufsShort", -200.0) : c < int(v.size()) && v[c].is_number() ? toDb(v[c].get<double>()) + (k_ ? 3.01 : 0) : -200;  // on a K scale a sine reads the same as its peak
    lvl_[c] = std::max(db, lvl_[c] - (lufs ? 200 : .9));  // ~27 dB/s fall at 30 Hz
    if (lvl_[c] < -120) lvl_[c] = -200;
    top = std::max(top, db);
  }
  if (const json& pk = ja(m, "peak"); mode_ == PeakRms && !k_) for (int c = 0; c < nch_; ++c) {
    pk_[c] = std::max(c < int(pk.size()) && pk[c].is_number() ? toDb(pk[c].get<double>()) : -200, pk_[c] - .9);
    if (pk_[c] < -120) pk_[c] = -200;
  }
  if (k_ || mode_ == PeakRms) { top = -200; for (const json& x : ja(m, "peak")) if (x.is_number()) top = std::max(top, toDb(x.get<double>())); }
  hold_ = std::max(hold_, top);
  if (const int s = peakHold(); top >= mark_ || !s || (s > 0 && since_.elapsed() > s * 1000)) { mark_ = top; since_.restart(); }
  if (nch_ == 1) lvl_[1] = lvl_[0];
  integrated_ = jv(m, "lufsIntegrated", -200.0);
  clip_ |= jv(m, "clip", false);
  update();
}
void Meter::mousePressEvent(QMouseEvent* e) { if (e->button() == Qt::RightButton && menu) { menu(e->globalPosition().toPoint()); return; } hold_ = mark_ = -200; clip_ = false; update(); if (cleared) cleared(); }
void Meter::paintEvent(QPaintEvent*) {
  QPainter g(this);
  const double top = 9, hgt = height() - 18, w = (width() - 2.0) / nch_;
  auto y = [&](double db) { return top + (1 - faderPos(db)) * hgt; };
  const double warm = k_ ? -k_ : -9, hot = k_ ? 4 - k_ : 0;
  g.fillRect(QRectF(0, 0, width(), 5), clip_ ? theme::rec : theme::well);
  for (int c = 0; c < nch_; ++c) {
    const QRectF col(1 + c * w, top, w - 1, hgt);
    g.fillRect(col, theme::well);
    const bool both = mode_ == PeakRms && !k_;
    for (int back = both; back >= 0; --back) if (const double db = std::min(back ? pk_[c] : lvl_[c], kTopDb); db > kFloorDb) {
      g.setOpacity(back ? .45 : 1);
      const double y0 = y(db);
      g.fillRect(QRectF(col.x(), std::max(y0, y(warm)), col.width(), top + hgt - std::max(y0, y(warm))), theme::meter);
      if (db > warm) g.fillRect(QRectF(col.x(), std::max(y0, y(hot)), col.width(), y(warm) - std::max(y0, y(hot))), theme::solo);
      if (db > hot) g.fillRect(QRectF(col.x(), y0, col.width(), y(hot) - y0), theme::rec);
    }
    g.setOpacity(1);
  }
  if (mark_ > kFloorDb && (k_ || peakHold())) g.fillRect(QRectF(1, y(std::min(mark_, kTopDb)) - 1, width() - 2, 1.5), mark_ > 0 ? theme::rec : theme::text);
  if (k_) { g.setPen(QPen(theme::text, 1, Qt::DotLine)); g.drawLine(QPointF(0, y(-k_)), QPointF(width(), y(-k_))); }
  else if (mode_ == Lufs) {
    if (integrated_ > kFloorDb) g.fillRect(QRectF(0, y(integrated_) - 1, width(), 2), theme::accent);
    g.setPen(QPen(theme::dim, 1, Qt::DotLine));
    g.drawLine(QPointF(0, y(-14)), QPointF(width(), y(-14)));
  }
}
}  // namespace tram::ui
