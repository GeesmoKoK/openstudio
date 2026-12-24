// Native editor window of a hosted VST3 plugin. The IPlugView is embedded in a QWidget (Windows, macOS, Qt on X11);
// with Qt on Wayland, which cannot embed X11 windows, in an X11 window of our own shown through XWayland.
#pragma once
#include <QObject>
#include <QSize>
#include <memory>
#include "vst3_processor.h"

class QWidget;

namespace tram {
class X11Window;
class PluginEditor : public QObject {
  Q_OBJECT
 public:
  // nullptr + error when the plugin is missing or has no usable editor. Deletes itself after closed().
  static PluginEditor* open(std::shared_ptr<Vst3Processor> p, const QString& title, QWidget* over, QString* error);
  ~PluginEditor() override;
  Vst3Processor* processor() const { return proc_.get(); }
  QWidget* widget() const { return widget_; }  // null when shown through XWayland
  QSize viewSize() const { return size_; }     // in the plugin's pixels
  void raise();
  void close();

 signals:
  void closed();

 protected:
  bool eventFilter(QObject* o, QEvent* e) override;

 private:
  struct Frame;
  explicit PluginEditor(std::shared_ptr<Vst3Processor> p);
  bool attach(const QString& title, QWidget* over, QString* error);
  void detach();
  void setWindowSize(int w, int h);    // from the plugin
  void userResized(int w, int h);      // from the window
  double scale() const;                // plugin pixels per window unit

  std::shared_ptr<Vst3Processor> proc_;  // keeps the engine's instance alive while the window is open
  Steinberg::IPlugView* view_ = nullptr;
  std::unique_ptr<Frame> frame_;
  QWidget* widget_ = nullptr;
  std::unique_ptr<X11Window> x11_;
  QSize size_;
  bool closing_ = false;
};
}  // namespace tram
