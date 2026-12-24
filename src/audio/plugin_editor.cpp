#include "plugin_editor.h"
#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QSocketNotifier>
#include <QThread>
#include <QTimer>
#include <QWidget>
#include <map>
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#ifdef Q_OS_LINUX
#include "x11_window.h"
#else
namespace tram { class X11Window {}; }
#endif

using namespace Steinberg;

namespace tram {
namespace {
#ifdef Q_OS_LINUX
// Linux plugins have no event loop of their own: the host watches their file descriptors and runs their timers.
// Handlers are plain pointers: JUCE's are not reference counted and die right after they are unregistered.
class RunLoop final : public Linux::IRunLoop {
 public:
  static RunLoop& get() { static RunLoop* r = new RunLoop; return *r; }
  tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override {
    if (!h || !uiThread()) return kResultFalse;
    auto* n = new QSocketNotifier(fd, QSocketNotifier::Read, qApp);
    QObject::connect(n, &QSocketNotifier::activated, n, [h, fd] { h->onFDIsSet(fd); });
    fds_.emplace(h, n);
    return kResultTrue;
  }
  tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override {
    auto [a, b] = fds_.equal_range(h);
    if (a == b) return kResultFalse;
    for (auto it = a; it != b; ++it) if (it->second) { it->second->setEnabled(false); it->second->deleteLater(); }
    fds_.erase(a, b);
    return kResultTrue;
  }
  tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override {
    if (!h || ms == 0 || !uiThread()) return kResultFalse;
    auto* t = new QTimer(qApp);
    t->setTimerType(Qt::PreciseTimer);
    QObject::connect(t, &QTimer::timeout, t, [h] { h->onTimer(); });
    t->start((int)ms);
    timers_.emplace(h, t);
    return kResultTrue;
  }
  tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override {
    auto [a, b] = timers_.equal_range(h);
    if (a == b) return kResultFalse;
    for (auto it = a; it != b; ++it) if (it->second) { it->second->stop(); it->second->deleteLater(); }
    timers_.erase(a, b);
    return kResultTrue;
  }
  tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
    if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) { *obj = this; return kResultOk; }
    *obj = nullptr;
    return kNoInterface;
  }
  uint32 PLUGIN_API addRef() override { return 1000; }
  uint32 PLUGIN_API release() override { return 1000; }

 private:
  static bool uiThread() { return qApp && QThread::currentThread() == qApp->thread(); }
  std::multimap<Linux::IEventHandler*, QPointer<QSocketNotifier>> fds_;
  std::multimap<Linux::ITimerHandler*, QPointer<QTimer>> timers_;
};
const bool runLoopSet = [] { pro::setHostRunLoop(&RunLoop::get()); return true; }();
#endif

FIDString platformType() {
#if defined(Q_OS_WIN)
  return kPlatformTypeHWND;
#elif defined(Q_OS_MACOS)
  return kPlatformTypeNSView;
#else
  return kPlatformTypeX11EmbedWindowID;
#endif
}
}  // namespace

struct PluginEditor::Frame final : IPlugFrame {
  PluginEditor* e;
  explicit Frame(PluginEditor* o) : e(o) {}
  tresult PLUGIN_API resizeView(IPlugView* v, ViewRect* r) override {
    if (!r || v != e->view_) return kInvalidArgument;
    e->setWindowSize(r->getWidth(), r->getHeight());
    ViewRect now(0, 0, r->getWidth(), r->getHeight());
    v->onSize(&now);
    return kResultTrue;
  }
  tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
#ifdef Q_OS_LINUX
    if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid)) { *obj = &RunLoop::get(); return kResultOk; }
#endif
    if (FUnknownPrivate::iidEqual(iid, IPlugFrame::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) { *obj = this; return kResultOk; }
    *obj = nullptr;
    return kNoInterface;
  }
  uint32 PLUGIN_API addRef() override { return 1000; }
  uint32 PLUGIN_API release() override { return 1000; }
};

PluginEditor::PluginEditor(std::shared_ptr<Vst3Processor> p) : proc_(std::move(p)) {}

PluginEditor* PluginEditor::open(std::shared_ptr<Vst3Processor> p, const QString& title, QWidget* over, QString* error) {
  QString why;
  if (!p || !p->plugin()) why = p ? QString::fromStdString(p->error()) : QStringLiteral("no such plug-in");
  else {
    auto* e = new PluginEditor(std::move(p));
    if (e->attach(title, over, &why)) return e;
    delete e;
  }
  if (error) *error = why;
  return nullptr;
}

bool PluginEditor::attach(const QString& title, QWidget* over, QString* error) {
  view_ = proc_->plugin()->createEditorView();
  if (!view_) { *error = "the plug-in has no editor of its own"; return false; }
  if (view_->isPlatformTypeSupported(platformType()) != kResultTrue) { *error = "the plug-in's editor does not support this system"; return false; }
  ViewRect r;
  if (view_->getSize(&r) != kResultOk || r.getWidth() <= 0 || r.getHeight() <= 0) r = ViewRect(0, 0, 600, 400);
  size_ = QSize(r.getWidth(), r.getHeight());
  const bool resizable = view_->canResize() == kResultTrue;
  frame_ = std::make_unique<Frame>(this);
  view_->setFrame(frame_.get());

  void* native = nullptr;
#ifdef Q_OS_LINUX
  if (QGuiApplication::platformName() != "xcb") {
    x11_ = X11Window::create(title, size_.width(), size_.height(), resizable);
    if (!x11_) { *error = "plug-in editors need an X server (XWayland)"; return false; }
    x11_->onClose = [this] { close(); };
    x11_->onResize = [this](int w, int h) { userResized(w, h); };
    native = reinterpret_cast<void*>((uintptr_t)x11_->id());
  }
#endif
  if (!x11_) {
    widget_ = new QWidget(over, Qt::Window);
    widget_->setAttribute(Qt::WA_NativeWindow);
    widget_->setAttribute(Qt::WA_QuitOnClose, false);
    widget_->setWindowTitle(title);
    const QSize s(qRound(size_.width() / scale()), qRound(size_.height() / scale()));
    if (resizable) widget_->resize(s); else widget_->setFixedSize(s);
    widget_->show();
    widget_->installEventFilter(this);
    native = reinterpret_cast<void*>(widget_->winId());
    FUnknownPtr<IPlugViewContentScaleSupport> cs(view_);
    if (cs && scale() != 1.0) cs->setContentScaleFactor((float)scale());
  }
#ifdef Q_OS_LINUX
  X11Window::surviveXlibErrors();  // after the view exists: toolkits install their own handler when they connect
#endif
  if (view_->attached(native, platformType()) != kResultOk) {
    *error = "the plug-in refused to open its editor";
    view_->setFrame(nullptr);
    view_->release();
    view_ = nullptr;
    return false;
  }
#ifdef Q_OS_LINUX
  X11Window::adoptChildren((uint32_t)(uintptr_t)native);
#endif
  if (view_->getSize(&r) == kResultOk && r.getWidth() > 0) setWindowSize(r.getWidth(), r.getHeight());
  auto* sync = new QTimer(this);  // automation and MIDI controllers move the knobs
  connect(sync, &QTimer::timeout, this, [this] { proc_->plugin()->syncController(); });
  sync->start(33);
  return true;
}

double PluginEditor::scale() const {
#ifdef Q_OS_MACOS
  return 1.0;  // NSView sizes are points
#else
  return widget_ ? widget_->devicePixelRatioF() : 1.0;
#endif
}

void PluginEditor::setWindowSize(int w, int h) {
  if (size_ == QSize(w, h)) return;
  size_ = QSize(w, h);
#ifdef Q_OS_LINUX
  if (x11_) x11_->resize(w, h);
#endif
  if (!widget_) return;
  const QSize s(qRound(w / scale()), qRound(h / scale()));
  if (view_->canResize() == kResultTrue) widget_->resize(s); else widget_->setFixedSize(s);
}

void PluginEditor::userResized(int w, int h) {
  if (!view_ || size_ == QSize(w, h)) return;
  ViewRect r(0, 0, w, h);
  if (view_->canResize() != kResultTrue) return;
  view_->checkSizeConstraint(&r);
  size_ = QSize(w, h);
  view_->onSize(&r);
  setWindowSize(r.getWidth(), r.getHeight());
}

bool PluginEditor::eventFilter(QObject* o, QEvent* e) {
  if (o == widget_ && e->type() == QEvent::Close) close();
  else if (o == widget_ && e->type() == QEvent::Resize) userResized(qRound(widget_->width() * scale()), qRound(widget_->height() * scale()));
  return QObject::eventFilter(o, e);
}

void PluginEditor::raise() {
  if (widget_) { widget_->show(); widget_->raise(); widget_->activateWindow(); }
#ifdef Q_OS_LINUX
  if (x11_) x11_->raise();
#endif
}

void PluginEditor::close() {
  if (closing_) return;
  closing_ = true;
  detach();
  emit closed();
  deleteLater();
}

void PluginEditor::detach() {
  if (view_) {
    view_->removed();
    view_->setFrame(nullptr);
    view_->release();
    view_ = nullptr;
  }
  if (widget_) { widget_->removeEventFilter(this); widget_->hide(); widget_->deleteLater(); widget_ = nullptr; }
  x11_.reset();
}

PluginEditor::~PluginEditor() { detach(); }
}  // namespace tram
