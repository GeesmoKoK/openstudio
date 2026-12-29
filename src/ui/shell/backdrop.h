// What lies behind the panels: their rounded shapes and, with the glass on, the colours of the arrangement out of focus.
#pragma once
#include <QImage>
#include <QPixmap>
#include <QTimer>
#include <QWidget>

namespace tram::arrange { class ArrangeView; }
namespace tram::shell {
class Backdrop : public QWidget {
 public:
  explicit Backdrop(QWidget* parent = nullptr);
  void show(arrange::ArrangeView* v);  // whose colours the glass takes
  void add(QWidget* panel);            // paints nothing behind its own contents
  void setGlass(bool on);
  bool glass() const { return glass_; }

 protected:
  bool eventFilter(QObject* o, QEvent* e) override;
  void paintEvent(QPaintEvent* e) override;

 private:
  QImage colours() const;  // small and blurred
  void later() { if (!wait_.isActive()) wait_.start(); }
  void rebuild();
  arrange::ArrangeView* view_ = nullptr;
  QList<QWidget*> panels_;
  QTimer wait_;
  QImage seen_;
  QList<QRect> places_;
  QPixmap shown_;
  bool glass_ = true;
};
}  // namespace tram::shell
