#include "x11_window.h"
#include <QLibrary>
#include <xcb/xcb.h>
#include <cstdlib>
#include <cstring>

// xcb rather than Xlib: an X error is a value here, while Xlib's default handler ends the process.
// Plugins do use Xlib, so that handler is replaced as well: a plugin's X error must not close the session.
namespace tram {
namespace {
xcb_atom_t atom(xcb_connection_t* c, const char* name) {
  auto* r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)std::strlen(name), name), nullptr);
  const xcb_atom_t a = r ? r->atom : 0;
  std::free(r);
  return a;
}
int logXError(void*, void*) { qWarning("X11 error in a plug-in editor (ignored)"); return 0; }
}  // namespace

void X11Window::surviveXlibErrors() {
  using Set = void* (*)(int (*)(void*, void*));
  static const auto set = reinterpret_cast<Set>(QLibrary::resolve("X11", 6, "XSetErrorHandler"));
  if (set) set(logXError);
}

std::unique_ptr<X11Window> X11Window::create(const QString& title, int w, int h, bool resizable) {
  int screen = 0;
  auto* c = xcb_connect(nullptr, &screen);
  if (xcb_connection_has_error(c)) { xcb_disconnect(c); return nullptr; }
  auto it = xcb_setup_roots_iterator(xcb_get_setup(c));
  while (screen-- > 0 && it.rem > 1) xcb_screen_next(&it);
  std::unique_ptr<X11Window> x(new X11Window);
  x->c_ = c; x->w_ = w; x->h_ = h; x->resizable_ = resizable;
  x->win_ = xcb_generate_id(c);
  const uint32_t vals[] = {it.data->black_pixel, XCB_EVENT_MASK_STRUCTURE_NOTIFY};
  xcb_create_window(c, XCB_COPY_FROM_PARENT, x->win_, it.data->root, 0, 0, (uint16_t)w, (uint16_t)h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                    it.data->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, vals);
  const QByteArray t = title.toUtf8();
  xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->win_, atom(c, "_NET_WM_NAME"), atom(c, "UTF8_STRING"), 8, (uint32_t)t.size(), t.constData());
  xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->win_, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, (uint32_t)t.size(), t.constData());
  xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->win_, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, 22, "openstudio\0OpenStudio\0");
  x->wmDelete_ = atom(c, "WM_DELETE_WINDOW");
  xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->win_, atom(c, "WM_PROTOCOLS"), XCB_ATOM_ATOM, 32, 1, &x->wmDelete_);
  x->hints(w, h);
  xcb_map_window(c, x->win_);
  std::free(xcb_get_input_focus_reply(c, xcb_get_input_focus(c), nullptr));  // round trip: the plugin has its own connection
  x->note_ = std::make_unique<QSocketNotifier>(xcb_get_file_descriptor(c), QSocketNotifier::Read);
  QObject::connect(x->note_.get(), &QSocketNotifier::activated, x->note_.get(), [p = x.get()] { p->poll(); });
  return x;
}

X11Window::~X11Window() {
  if (note_) { note_->setEnabled(false); note_.release()->deleteLater(); }  // may be running poll()
  if (c_) { xcb_destroy_window(c_, win_); xcb_disconnect(c_); }
}

void X11Window::hints(int w, int h) {
  uint32_t v[18] = {};
  v[0] = 1u << 4 | (resizable_ ? 0 : 1u << 5);  // PMinSize, PMaxSize
  v[5] = resizable_ ? 80 : w; v[6] = resizable_ ? 60 : h;
  v[7] = w; v[8] = h;
  xcb_change_property(c_, XCB_PROP_MODE_REPLACE, win_, XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32, 18, v);
}

void X11Window::resize(int w, int h) {
  if (w == w_ && h == h_) return;
  w_ = w; h_ = h;
  hints(w, h);
  const uint32_t v[] = {(uint32_t)w, (uint32_t)h};
  xcb_configure_window(c_, win_, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, v);
  xcb_flush(c_);
}

void X11Window::raise() {
  const uint32_t v[] = {XCB_STACK_MODE_ABOVE};
  xcb_configure_window(c_, win_, XCB_CONFIG_WINDOW_STACK_MODE, v);
  xcb_flush(c_);
}

void X11Window::poll() {
  bool close = false;
  int w = w_, h = h_;
  while (auto* e = xcb_poll_for_event(c_)) {
    switch (e->response_type & 0x7f) {
      case XCB_CONFIGURE_NOTIFY: {
        auto* k = reinterpret_cast<xcb_configure_notify_event_t*>(e);
        if (k->window == win_) { w = k->width; h = k->height; }
        break;
      }
      case XCB_CLIENT_MESSAGE:
        close |= reinterpret_cast<xcb_client_message_event_t*>(e)->data.data32[0] == wmDelete_;
        break;
      default: break;
    }
    std::free(e);
  }
  close |= xcb_connection_has_error(c_) != 0;
  if (!close && (w != w_ || h != h_)) { w_ = w; h_ = h; if (onResize) onResize(w, h); }
  if (close && onClose) onClose();  // may delete this
}

void X11Window::adoptChildren(uint32_t parent) {
  auto* c = xcb_connect(nullptr, nullptr);
  if (!xcb_connection_has_error(c)) {
    if (auto* t = xcb_query_tree_reply(c, xcb_query_tree(c, parent), nullptr)) {
      const xcb_window_t* kids = xcb_query_tree_children(t);
      for (int i = 0; i < xcb_query_tree_children_length(t); ++i) {
        xcb_client_message_event_t m{};
        m.response_type = XCB_CLIENT_MESSAGE;
        m.format = 32;
        m.window = kids[i];
        m.type = atom(c, "_XEMBED");
        m.data.data32[3] = parent;  // [1] = XEMBED_EMBEDDED_NOTIFY (0)
        xcb_send_event(c, 0, kids[i], XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&m));
        xcb_map_window(c, kids[i]);
      }
      std::free(t);
    }
    xcb_flush(c);
  }
  xcb_disconnect(c);
}
}  // namespace tram
