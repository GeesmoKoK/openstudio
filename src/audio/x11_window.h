// Bare X11 top-level window on its own connection (Linux only). Used when Qt itself does not run on X11.
#pragma once
#include <QSocketNotifier>
#include <QString>
#include <functional>
#include <memory>

struct xcb_connection_t;

namespace tram {
class X11Window {
 public:
  static std::unique_ptr<X11Window> create(const QString& title, int w, int h, bool resizable);  // null without an X server
  ~X11Window();
  uint32_t id() const { return win_; }
  void resize(int w, int h);
  void raise();
  std::function<void()> onClose;
  std::function<void(int, int)> onResize;

  // XEmbed handshake for the windows that a plugin created inside `parent`: some toolkits wait for it to show up.
  static void adoptChildren(uint32_t parent);
  static void surviveXlibErrors();

 private:
  X11Window() = default;
  void poll();
  void hints(int w, int h);
  xcb_connection_t* c_ = nullptr;
  uint32_t win_ = 0, wmDelete_ = 0;
  int w_ = 0, h_ = 0;
  bool resizable_ = false;
  std::unique_ptr<QSocketNotifier> note_;
};
}  // namespace tram
