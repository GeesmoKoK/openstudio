#include "backdrop.h"
#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include "ui/arrange/view.h"
#include "ui/theme.h"

namespace tram::shell {
namespace {
constexpr int kScale = 12;  // the blur works on a picture this many times smaller, which is what makes it cheap

void blur(QImage& im, int r) {  // a box blur along the rows
  std::vector<int> sum(size_t(im.width() + 1) * 3);
  for (int y = 0; y < im.height(); ++y) {
    auto* p = reinterpret_cast<QRgb*>(im.scanLine(y));
    for (int x = 0; x < im.width(); ++x) { const size_t i = size_t(x) * 3; sum[i + 3] = sum[i] + qRed(p[x]); sum[i + 4] = sum[i + 1] + qGreen(p[x]); sum[i + 5] = sum[i + 2] + qBlue(p[x]); }
    for (int x = 0; x < im.width(); ++x) {
      const int a = std::max(0, x - r), b = std::min(im.width(), x + r + 1), n = b - a;
      const size_t i = size_t(a) * 3, j = size_t(b) * 3;
      p[x] = qRgb((sum[j] - sum[i]) / n, (sum[j + 1] - sum[i + 1]) / n, (sum[j + 2] - sum[i + 2]) / n);
    }
  }
}
}  // namespace

Backdrop::Backdrop(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_OpaquePaintEvent);
  wait_.setSingleShot(true);
  wait_.setInterval(60);
  connect(&wait_, &QTimer::timeout, this, &Backdrop::rebuild);
  installEventFilter(this);
}
void Backdrop::show(arrange::ArrangeView* v) {
  view_ = v;
  connect(v->s, &ArrangeState::viewChanged, this, &Backdrop::later);
  connect(v->s, &ArrangeState::filterChanged, this, &Backdrop::later);
  connect(v->s->ctx->doc, &Doc::changed, this, &Backdrop::later);
}
void Backdrop::add(QWidget* w) { panels_ << w; w->installEventFilter(this); }
void Backdrop::setGlass(bool on) { if (on == glass_) return; glass_ = on; places_.clear(); rebuild(); }
bool Backdrop::eventFilter(QObject* o, QEvent* e) {
  if (e->type() == QEvent::Resize || e->type() == QEvent::Move || e->type() == QEvent::Show || e->type() == QEvent::Hide) QTimer::singleShot(0, this, &Backdrop::rebuild);  // at once: a panel must not leave its shape behind
  return QWidget::eventFilter(o, e);
}

// The events as they are placed on the screen. They go on below the panels, and are repeated as in a mirror where the song has nothing.
QImage Backdrop::colours() const {
  QImage im(width() / kScale + 1, height() / kScale + 1, QImage::Format_RGB32);
  im.fill(theme::bg);
  if (!view_ || view_->totalH <= 0) return im;
  const ArrangeState* s = view_->s;
  const QPoint o = view_->canvas->mapTo(this, QPoint());
  const double start = s->x(0), end = std::max(start + 1, s->x(arrange::projectEnd(s->p(), s->tm())));
  {
    QPainter g(&im);
    g.scale(1.0 / kScale, 1.0 / kScale);
    g.setPen(Qt::NoPen);
    const int first = (o.y() - s->y0) / view_->totalH + 1, last = (height() - o.y() + s->y0) / view_->totalH;
    for (const arrange::Row& r : view_->rows) {
      const json* t = r.kind == arrange::Row::Auto ? nullptr : Doc::track(s->p(), r.track);
      if (!t) continue;
      for (const json& c : jx::arr(*t, "clips")) {
        if (jx::i(c, "lane", -1) != (r.kind == arrange::Row::Layer ? r.index : -1)) continue;
        QColor k = jx::argb(c) ? QColor::fromRgb(jx::argb(c)) : jx::argb(*t) ? QColor::fromRgb(jx::argb(*t)) : theme::meter;
        k = QColor::fromHsv(std::max(0, k.hsvHue()), std::min(255, k.hsvSaturation() * 5 / 4), std::min(k.value(), 135));  // dark enough for the text over it
        const double a = s->x(ops::q0(c, s->tm())), b = s->x(ops::q1(c, s->tm()));
        for (const auto& [x0, x1] : {std::pair{a, b}, {2 * start - b, 2 * start - a}, {2 * end - b, 2 * end - a}}) {
          if (x1 + o.x() < 0 || x0 + o.x() > width()) continue;
          for (int n = -std::min(first, 4); n <= std::min(last, 40); ++n) g.fillRect(QRectF(x0 + o.x(), o.y() + r.y - s->y0 + n * view_->totalH, x1 - x0, r.h - 3), k);
        }
      }
    }
  }
  const QTransform turn(0, 1, 1, 0, 0, 0);  // rows for columns
  for (int i = 0; i < 6; ++i) { blur(im, 3); im = im.transformed(turn).convertToFormat(QImage::Format_RGB32); }
  return im;
}

void Backdrop::rebuild() {
  if (!isVisible() || size().isEmpty()) return;
  QList<QRect> now;
  for (QWidget* w : panels_) now << (w->isVisibleTo(this) ? QRect(w->mapTo(this, QPoint()), w->size()) : QRect());
  const QImage im = glass_ ? colours() : QImage();
  const qreal dpr = devicePixelRatioF();
  if (now == places_ && im == seen_ && shown_.size() == size() * dpr) return;
  places_ = now; seen_ = im;
  shown_ = QPixmap(size() * dpr);
  shown_.setDevicePixelRatio(dpr);
  shown_.fill(theme::bg);
  QPainter g(&shown_);
  g.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
  for (const QRect& r : now) {
    if (r.isEmpty()) continue;
    QPainterPath shape;
    shape.addRoundedRect(QRectF(r).adjusted(.5, .5, -.5, -.5), 12, 12);
    if (glass_) {
      QBrush b(im);
      b.setTransform(QTransform::fromScale(kScale, kScale));
      g.fillPath(shape, b);
      g.fillPath(shape, QColor(0x22, 0x24, 0x28, 120));
    } else g.fillPath(shape, theme::panel);
    g.setPen(QPen(QColor(255, 255, 255, glass_ ? 34 : 18), 1));
    g.drawPath(shape);
  }
  g.end();
  update();
}
void Backdrop::paintEvent(QPaintEvent* e) {
  QPainter g(this);
  if (shown_.isNull()) { g.fillRect(e->rect(), theme::bg); return; }
  g.setClipRegion(e->region());
  g.fillRect(e->rect(), theme::bg);
  g.drawPixmap(0, 0, shown_);
}
}  // namespace tram::shell
