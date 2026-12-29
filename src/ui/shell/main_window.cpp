#include "main_window.h"
#include "virtual_keys.h"
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include "backdrop.h"
#include "icons.h"
#include "shell.h"
#include "audio_menu.h"
#include "live_ui.h"
#include "song_prep.h"
#include "ui/arrange/view.h"
#include "ui/midi_links.h"
#if __has_include("ui/mixer/mixer.h")
#include "ui/mixer/mixer.h"
#define TRAM_HAS_MIXER 1
#endif
#if __has_include("ui/mixer/plugin_editor.h")
#include "ui/mixer/plugin_editor.h"
#define TRAM_HAS_PLUGIN_EDITOR 1
#endif
#if __has_include("ui/editors/editors.h")
#include "ui/editors/editors.h"
#define TRAM_HAS_EDITORS 1
#endif
#if __has_include("audio/plugin_host.h")
#include "audio/plugin_host.h"
#define TRAM_HAS_HOST 1
#endif
#if __has_include("format/interchange.h")
#include "format/interchange.h"
#define TRAM_HAS_INTERCHANGE 1
#endif

namespace tram::shell {
namespace {
const QString kSessionFilter = QObject::tr("Sessions (*.tram *.song *.dawproject);;OpenStudio sessions (*.tram);;Song files (*.song);;DAWproject (*.dawproject)");
QWidget* missing(const QString& what) { auto* l = new QLabel(QObject::tr("The %1 is not part of this build.").arg(what)); l->setAlignment(Qt::AlignCenter); l->setObjectName("dim"); return l; }
}  // namespace

MainWindow::MainWindow(WindowOptions o, QWidget* parent) : QMainWindow(parent), opt_(o) {
  doc_ = new Doc(this);
  bridge_ = new EngineBridge(doc_, this);
  ctx_ = new AppContext(doc_, bridge_, this);
  s_ = new ArrangeState(ctx_);
  connect(new MidiLinks(ctx_), &MidiLinks::message, s_, &ArrangeState::message);
  session_ = new Session(ctx_, this);
  director_ = new live::Director(ctx_, this);
  server_ = new live::Server(director_, this);
  server_->name = [this] { return jx::q(doc_->p(), "name"); };
  setWindowIcon(icon("app"));
  setAcceptDrops(true);
  registerArrangeCommands(s_);
  commands();

  workspace_ = new Backdrop;
  auto* v = new QVBoxLayout(workspace_);
  v->setContentsMargins(8, 2, 8, 2);
  v->setSpacing(8);
  auto* across = new QSplitter;
  across->setHandleWidth(8);
  inspector_ = createInspector(s_, nullptr);
  browser_ = createBrowser(s_, nullptr);
  auto* down = new QSplitter(Qt::Vertical);
  down->setHandleWidth(8);
  view_ = new arrange::ArrangeView(s_);
  bottom_ = new QTabWidget;
  bottom_->setDocumentMode(true);
  bottom_->tabBar()->setExpanding(false);
#ifdef TRAM_HAS_MIXER
  mixer_ = createMixer(ctx_, nullptr);
#else
  mixer_ = missing(tr("mixer"));
#endif
#ifdef TRAM_HAS_EDITORS
  editor_ = createEditorPanel(ctx_, nullptr);
#else
  editor_ = missing(tr("editor"));
#endif
  for (QWidget** w : {&editor_, &mixer_}) {  // their minimum sizes must not push the window off a small screen
    auto* a = new QScrollArea;
    a->setWidgetResizable(true);
    a->setWidget(*w);
    *w = a;
  }
  bottom_->tabBar()->setDrawBase(false);
  bottom_->addTab(editor_, tr("Editor"));
  bottom_->addTab(mixer_, tr("Mixer"));
  auto* shut = new QToolButton;
  shut->setText("x");
  shut->setAccessibleName(tr("Close the lower panel"));
  connect(shut, &QToolButton::clicked, this, [this] { bottom_->hide(); emit s_->flagsChanged(); });
  auto* apart = new QToolButton;
  apart->setObjectName("detachPanel");
  apart->setText(tr("Detach"));
  apart->setToolTip(tr("Open this panel in its own window"));
  connect(apart, &QToolButton::clicked, this, [this] { detach(bottom_->currentWidget() == mixer_ ? "mixer" : "editor", true); });
  auto* corner = new QWidget;
  auto* ch = new QHBoxLayout(corner);
  ch->setContentsMargins(0, 0, 0, 0);
  ch->addWidget(apart); ch->addWidget(shut);
  bottom_->setCornerWidget(corner);
  connect(bottom_, &QTabWidget::currentChanged, this, [this] { emit s_->flagsChanged(); });
  bottom_->hide();
  down->addWidget(view_);
  down->addWidget(bottom_);
  down->setStretchFactor(0, 3);
  down->setStretchFactor(1, 2);
  down->setSizes({360, 440});
  across->addWidget(inspector_);
  across->addWidget(down);
  across->addWidget(browser_);
  across->setStretchFactor(1, 1);
  across->setSizes({240, 1000, 236});
  across->setCollapsible(1, false);
  auto* top = new QWidget;
  auto* tv = new QVBoxLayout(top);
  tv->setContentsMargins(4, 3, 4, 3);
  tv->setSpacing(0);
  tv->addWidget(createTransport(s_, top));
  tv->addWidget(createToolbar(s_, top));  // after the panels: its buttons mirror their visibility
  macroBar_ = createMacroBar(s_, top);
  macroBar_->setVisible(QSettings().value("macroBar", false).toBool());
  tv->addWidget(macroBar_);
  v->addWidget(top);
  v->addWidget(across, 1);
  workspace_->show(view_);
  for (QWidget* w : {top, inspector_, browser_, static_cast<QWidget*>(bottom_), view_->heads}) workspace_->add(w);
  start_ = new StartPage(nullptr);
  stack_ = new QStackedWidget;
  auto* page = new QScrollArea;  // many pinned sessions scroll instead of making the window taller
  page->setObjectName("startScroll");
  page->setWidgetResizable(true);
  page->setFrameShape(QFrame::NoFrame);
  page->setWidget(start_);
  stack_->addWidget(page);
  stack_->addWidget(workspace_);
  stack_->setCurrentWidget(workspace_);
  setCentralWidget(stack_);
  status_ = new QLabel;
  work_ = new QLabel;
  statusBar()->addWidget(status_, 1);
  statusBar()->addPermanentWidget(work_);
  statusBar()->setSizeGripEnabled(false);

  saveMacros(ctx_, loadMacros());
  applyKeys(ctx_);
  menus();

  connect(ctx_, &AppContext::openEditor, this, &MainWindow::openEditorFor);
  connect(ctx_, &AppContext::openPlugin, this, [this](const QString& t, const QString& fx) { openPluginFor(t, fx); });
  connect(ctx_, &AppContext::message, s_, &ArrangeState::message);
  connect(ctx_, &AppContext::showPanel, this, &MainWindow::panel);
  auto say = [this](const QString& t) { status_->setText(t); lastProblems << t; };
  connect(s_, &ArrangeState::message, this, say);
  connect(bridge_, &EngineBridge::error, this, say);
  connect(s_, &ArrangeState::jobsChanged, this, [this](int n, const QString& t) { work_->setText(n ? t + "..." : QString()); });
  connect(s_, &ArrangeState::ticked, this, [this] {
    if (s_->busy()) for (const json& e : jx::arr(s_->last, "events")) if (jx::s(e, "type") == "RenderProgress") work_->setText(tr("Rendering %1 %").arg(int(jx::d(e, "fraction") * 100)));
  });
  auto queue = [this] { if (syncQueued_) return; syncQueued_ = true; QTimer::singleShot(0, this, [this] { syncQueued_ = false; syncActions(); }); };
  for (auto sig : {&ArrangeState::flagsChanged}) connect(s_, sig, this, queue);
  connect(ctx_, &AppContext::commandsChanged, this, queue);
  connect(ctx_, &AppContext::toolChanged, this, queue);
  connect(doc_, &Doc::changed, this, queue);
  connect(doc_, &Doc::dirtyChanged, this, &MainWindow::retitle);
  ctx_->readable = [s = QPointer(s_)](const std::string& f) { return !s || QFileInfo(s->absPath(f)).isReadable(); };
  ctx_->loadSound = [s = QPointer(s_)](const QString& t, const QString& fx, int pad, const QString& f) { if (s) s->loadSound(t, fx, pad, f); };
  connect(session_, &Session::opened, this, [this] {
    for (const auto& d : dialogs_) if (d) d->close();  // they were showing the session that is gone
    s_->clearRange();
    s_->globalId.clear();
    s_->x0 = 0; s_->y0 = 0;
    s_->ruler = jx::b(jx::at(doc_->p(), "extra"), "rulerSeconds") ? int(ArrangeState::Seconds) : std::clamp(QSettings().value("view/ruler", 0).toInt(), 0, 3);
    s_->setCursor(0);
    emit s_->flagsChanged();
    view_->layoutRows();
    if (arrange::projectEnd(doc_->p(), s_->tm()) > 0) view_->zoomToFit(); else { s_->pxQn = 24; emit s_->viewChanged(); }
    retitle();
    showStart(false);
    if (director_->active() && !opt_.headless) QTimer::singleShot(0, this, [this] { ctx_->run("live.window"); });  // once the one of the session before is gone
    if (const auto gone = s_->missingMedia().size(); gone && !opt_.headless) {
      auto* b = new QMessageBox(QMessageBox::Warning, tr("Missing files"), tr("%1 audio files of this session are not where they were.").arg(gone), QMessageBox::Close, this);
      b->setAttribute(Qt::WA_DeleteOnClose);
      connect(b->addButton(tr("Locate..."), QMessageBox::AcceptRole), &QAbstractButton::clicked, this, [this] { ctx_->run("pool.locateMissing"); });
      b->open();
    }
  });
  connect(session_, &Session::saved, this, [this] { if (dialogs_["versions"]) dialogs_["versions"]->close(); retitle(); status_->setText(tr("Saved")); });
  connect(session_, &Session::warnings, this, [this](const QStringList& l) {
    lastProblems += l;
    if (opt_.headless) return;
    auto* b = new QDialog(this);
    b->setWindowTitle(tr("Notes about this session"));
    b->setAttribute(Qt::WA_DeleteOnClose);
    b->resize(620, 380);
    auto* v = new QVBoxLayout(b);
    v->addWidget(new QLabel(tr("%1 item(s) could not be carried over exactly:").arg(l.size())));
    auto* t = new QListWidget;
    t->setWordWrap(true);
    t->setSpacing(3);
    t->addItems(l);
    v->addWidget(t, 1);
    auto* ok = new QPushButton(tr("Close"));
    connect(ok, &QPushButton::clicked, b, &QDialog::close);
    v->addWidget(ok, 0, Qt::AlignRight);
    b->show();
  });
  connect(start_->back, &QPushButton::clicked, this, [this] { showStart(false); });
  connect(start_, &StartPage::openRequested, this, [this](const QString& f) { if (f.isEmpty()) ctx_->run("file.open"); else openPath(f); });
  connect(start_, &StartPage::createRequested, this, [this](const QString& t) { if (maybeSave()) session_->create(t); });
  connect(start_, &StartPage::recoverRequested, this, [this](const Recovery& r) { QString e; if (maybeSave() && !session_->recover(r, &e)) complain(tr("Recovery"), e); });
  s_->openFile = [this](const QString& f) { openPath(f); };
#ifdef TRAM_HAS_HOST
  host_ = new PluginHost(ctx_, this);
  session_->beforeSave = s_->beforeRender = [this] { host_->captureAll(); };
  connect(host_, &PluginHost::problem, s_, &ArrangeState::message);
#endif
  session_->create("empty");
  applySettings();
  if (!opt_.headless) {
    const QByteArray g = QSettings().value("window").toByteArray();
    if (g.isEmpty() || !restoreGeometry(g)) resize(1480, 900);
    QTimer::singleShot(0, this, [this] { startAudio(); if (ctx_->links) ctx_->links->refreshInputs(); if (QString e; QSettings().value("live/web").toBool()) startServer(server_, &e); });
  } else resize(1480, 900);
}
MainWindow::~MainWindow() {
  bridge_->engine().stop();
  QThreadPool::globalInstance()->waitForDone();  // file previews still decoding use the engine
  for (const auto& d : dialogs_) delete d.data();
}

bool MainWindow::idle() const { return !s_->busy() && s_->peaks.idle(); }
void MainWindow::begin(bool opened) {
  QSettings q;
  const QString how = q.value("start", q.value("startPage", true).toBool() ? "page" : "none").toString();
  if (!Session::recoveries().isEmpty()) { showStart(true); return; }  // it offers what a crash left behind
  if (opened || how == "none") return;
  if (const QString last = q.value("recent").toStringList().value(0); how == "last" && QFile::exists(last) && openPath(last)) return;
  showStart(true);
}
void MainWindow::showStart(bool on) { if (on) { start_->refresh(); start_->back->setVisible(!session_->path.isEmpty() || !jx::arr(doc_->p(), "tracks").empty()); } stack_->setCurrentIndex(on ? 0 : 1); if (!actions_.isEmpty()) syncActions(); }
void MainWindow::retitle() {
  const QString n = session_->path.isEmpty() ? tr("Untitled") : QFileInfo(session_->path).fileName();
  setWindowTitle(n + "[*] - OpenStudio");
  setWindowModified(doc_->dirty());
}
void MainWindow::complain(const QString& t, const QString& x) {
  lastProblems << x;
  if (opt_.headless) std::fprintf(stderr, "%s: %s\n", qPrintable(t), qPrintable(x)); else QMessageBox::warning(this, t, x);
}
void MainWindow::startAudio() {
  if (s_->beforeRender) s_->beforeRender();
  if (bridge_->engine().start(audioConfig().dump())) restoreAudioLinks();
}
void MainWindow::applySettings() {
  QSettings q;
  workspace_->setGlass(q.value("view/glass", true).toBool());
  s_->follow = q.value("edit/follow", true).toBool();
  s_->followMode = std::clamp(q.value("edit/followMode", 0).toInt(), 0, 2);
  s_->keepCountIn = q.value("midi/keepCountIn", false).toBool();
  s_->autoCrossfade = q.value("edit/autoCrossfade", true).toBool();
  s_->autoFollow = q.value("edit/automationFollows", true).toBool();
  s_->instrumentFollows = q.value("edit/instrumentFollows", false).toBool();
  s_->audioFollows = q.value("edit/audioFollows", false).toBool();
  s_->loopFollows = q.value("edit/loopFollows", false).toBool();
  ctx_->cursorFollows = q.value("edit/cursorFollows", false).toBool();
  s_->tracksToLayers = q.value("edit/takesToLayers", true).toBool();
  s_->fps = std::clamp(q.value("midi/fps", 25).toInt(), 1, 60);
  s_->fadeMs = q.value("edit/fadeMs", 20).toDouble();
  session_->setAutosave(opt_.headless ? 0 : q.value("autosave", 60).toInt());
  bridge_->command({{"op", "setRecordOffset"}, {"frames", q.value("audio/recordOffset", 0).toInt()}, {"midiMs", q.value("midi/recordOffset", 0).toInt()}});
  bridge_->command({{"op", "setTapeMonitor"}, {"enabled", q.value("audio/tapeMonitor", false).toBool()}});
  bridge_->command({{"op", "setChase"}, {"enabled", q.value("midi/chase", true).toBool()}});
  const std::string port = q.value("midi/clockPort").toString().toStdString();
  bridge_->command({{"op", "setMidiClock"}, {"port", port}, {"enabled", !port.empty() && q.value("midi/clock", true).toBool()}, {"mtc", !port.empty() && q.value("midi/mtc", false).toBool()}, {"fps", q.value("midi/fps", 25).toInt()}});
  emit s_->flagsChanged();
}

// ---------------------------------------------------------------- panels
bool MainWindow::panelOn(const QString& n) const {
  if (n == "inspector" || n == "channel") return !inspector_->isHidden();
  if (n == "browser") return !browser_->isHidden();
  if (floats_.contains(n)) return !floats_[n]->isHidden();
  return !bottom_->isHidden() && bottom_->currentWidget() == (n == "mixer" ? mixer_ : editor_);
}
namespace {
class PanelWindow : public QWidget {  // closing it puts the panel back
 public:
  PanelWindow(QWidget* main, std::function<void()> closed) : QWidget(main, Qt::Window), closed_(std::move(closed)) {}
 protected:
  void closeEvent(QCloseEvent* e) override { e->accept(); QTimer::singleShot(0, this, closed_); }  // refusing would also stop the program from quitting
 private:
  std::function<void()> closed_;
};
}  // namespace
void MainWindow::detach(const QString& n, bool on) {
  if (floats_.contains(n) == on) return;
  QWidget* w = n == "mixer" ? mixer_ : editor_;
  const QString title = n == "mixer" ? tr("Mixer") : tr("Editor");
  if (on) {
    bottom_->removeTab(bottom_->indexOf(w));
    if (!bottom_->count()) bottom_->hide();
    auto* f = new PanelWindow(this, [this, n] { detach(n, false); });
    f->setObjectName(n + "Window");
    f->setWindowTitle(title + " - OpenStudio");
    auto* l = new QVBoxLayout(f);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(w);
    f->addActions(actions());  // shortcuts work here too
    f->resize(1100, 640);
    if (!opt_.headless) f->restoreGeometry(QSettings().value("panel/" + n).toByteArray());
    floats_[n] = f;
    w->show();
    f->show();
  } else {
    QWidget* f = floats_.take(n);
    if (!opt_.headless) QSettings().setValue("panel/" + n, f->saveGeometry());
    bottom_->insertTab(n == "editor" ? 0 : bottom_->count(), w, title);  // takes the panel out of the window
    f->hide();
    f->deleteLater();
    panel(n, true);
  }
  emit s_->flagsChanged();
}
void MainWindow::panel(const QString& n, bool on) {
  if (n == "inspector" || n == "channel") inspector_->setVisible(on);
  else if (n == "browser") browser_->setVisible(on);
  else if (floats_.contains(n)) { floats_[n]->setVisible(on); if (on) { floats_[n]->raise(); floats_[n]->activateWindow(); } }
  else if (n == "mixer" || n == "editor") {
    QWidget* w = n == "mixer" ? mixer_ : editor_;
    if (on) {
      bottom_->show();
      bottom_->setCurrentWidget(w);
      // tall enough for the whole console when the window allows it, never the whole of it
      auto* down = static_cast<QSplitter*>(bottom_->parentWidget());
      auto* area = static_cast<QScrollArea*>(w);
      const int all = down->height(), want = std::min(area->widget()->minimumSizeHint().height() + bottom_->tabBar()->sizeHint().height() + 18, all * (n == "mixer" ? 70 : 50) / 100);
      if (bottom_->height() < want) down->setSizes({all - want, want});
      if (n == "mixer") QTimer::singleShot(0, area, [area] { area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum()); });  // faders first
    } else if (bottom_->currentWidget() == w) bottom_->hide();
  }
  emit s_->flagsChanged();
}
void MainWindow::openEditorFor(const QString&) { showStart(false); panel("editor", true); }  // the panel itself follows openEditor
void MainWindow::openPluginFor(const QString& track, const QString& fx, QDialog* in) {
#ifdef TRAM_HAS_HOST
  if (host_->openEditor(track, fx)) return;
#endif
#ifdef TRAM_HAS_PLUGIN_EDITOR
  const QString key = "fx/" + track + '/' + fx;
  if (!dialogs_[key]) {
    const json* t = Doc::track(doc_->p(), track.toStdString());
    QString name;
    if (t) for (const json& f : jx::arr(jx::at(*t, "fx"), "slots")) if (jx::q(f, "id") == fx) name = jx::q(f, "name").isEmpty() ? jx::q(f, "pluginId") : jx::q(f, "name");
    if (name.isEmpty()) return;
    auto* d = in ? in : new QDialog(this);
    const bool byKeys = in && in->focusWidget() && in->focusWidget()->objectName().startsWith("chain.");  // the names take the focus from the keyboard only
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(jx::q(*t, "name") + ": " + name);
    if (!in) {
      auto* v = new QVBoxLayout(d);
      v->setContentsMargins(0, 0, 0, 0);
      connect(doc_, &Doc::changed, d, [this, d, track] {  // the slot can vanish: undo, removal, another session
        if (const json* k = Doc::track(doc_->p(), track.toStdString())) for (const json& f : jx::arr(jx::at(*k, "fx"), "slots")) if (jx::q(f, "id") == d->property("fx").toString()) return;
        d->close();
      });
    } else {
      dialogs_.remove("fx/" + track + '/' + d->property("fx").toString());
      while (QLayoutItem* i = d->layout()->takeAt(0)) { i->widget()->hide(); i->widget()->deleteLater(); delete i; }  // the click came from in there
    }
    d->setProperty("fx", fx);
    QWidget* editor = createPluginEditor(ctx_, track, fx, d, [this, track, d](const QString& other) { openPluginFor(track, other, d); });
    d->layout()->addWidget(editor);
    if (in) d->adjustSize();
    if (byKeys) if (auto* b = editor->findChild<QWidget*>("chain." + fx)) b->setFocus();
    dialogs_[key] = d;
  }
  dialogs_[key]->show();
  dialogs_[key]->raise();
#else
  Q_UNUSED(track) Q_UNUSED(fx)
  emit s_->message(tr("The plug-in editor is not part of this build"));
#endif
}

// ---------------------------------------------------------------- files
bool MainWindow::maybeSave() {
  if (s_->busy()) { complain(tr("Still working"), tr("Wait until the current rendering or import has finished.")); return false; }
  if (!doc_->dirty()) return true;
  if (opt_.headless) return true;
  QMessageBox b(QMessageBox::Warning, tr("Unsaved changes"), tr("Save the changes to \"%1\"?").arg(session_->path.isEmpty() ? tr("Untitled") : QFileInfo(session_->path).fileName()), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
  b.setInformativeText(tr("Without saving, everything since the last save is lost."));
  b.setDefaultButton(QMessageBox::Save);
  const int r = b.exec();
  return r == QMessageBox::Save ? save(false) && !doc_->dirty() : r == QMessageBox::Discard;
}
bool MainWindow::save(bool as) {
  QString f = session_->path;
  if (as || QFileInfo(f).suffix().toLower() != "tram") {  // a session opened from a .song gets its own project file
    if (opt_.headless) return false;
    const QString start = f.isEmpty() ? QSettings().value("sessionDir", QDir::homePath()).toString() + "/Untitled.tram" : QFileInfo(f).path() + '/' + QFileInfo(f).completeBaseName() + ".tram";
    f = QFileDialog::getSaveFileName(this, tr("Save session"), start, tr("OpenStudio session (*.tram)"));
    if (f.isEmpty()) return false;
    if (const QString x = QFileInfo(f).suffix().toLower(); x != "tram" && x != "song") f += ".tram";
    QSettings().setValue("sessionDir", QFileInfo(f).path());
  }
  QString e;
  if (session_->save(f, &e)) return true;
  complain(tr("The session was not saved"), e);
  return false;
}
QDialog* MainWindow::importSession(const QString& f) {
  QString e;
  QStringList warn;
  json p = Session::read(f, &warn, &e);
  if (p.is_null()) { complain(tr("Import from another session"), e); return nullptr; }
  if (!warn.isEmpty()) emit session_->warnings(warn);
  showStart(false);
  QDialog* d = createImportSession(s_, this, std::move(p), QFileInfo(f).completeBaseName());
  d->setAttribute(Qt::WA_DeleteOnClose);
  d->open();
  return d;
}
bool MainWindow::openPath(const QString& f) {
  const QString x = QFileInfo(f).suffix().toLower();
  if (QStringList{"wav", "aif", "aiff", "flac", "mp3", "ogg", "w64"}.contains(x)) { showStart(false); s_->importAudio({f}, {}, ctx_->cursorQn); return true; }
#ifdef TRAM_HAS_INTERCHANGE
  if (x == "mid" || x == "midi") {
    QFile in(f);
    if (!in.open(QIODevice::ReadOnly)) { complain(tr("Import"), in.errorString()); return false; }
    try {
      const auto got = parseMidi(in.readAll(), QFileInfo(f).completeBaseName());
      const double at = ctx_->cursorQn;
      doc_->edit(tr("Import MIDI file"), [&](json& p) {
        const TimeMap m(p), theirs(got.project);
        if (jx::arr(p, "tracks").empty() && got.project.contains("tempoMap")) p["tempoMap"] = got.project["tempoMap"];
        for (json t : jx::arr(got.project, "tracks")) {
          for (json& c : jx::arr(t, "clips")) { const double a = ops::q0(c, theirs), b = ops::q1(c, theirs); c["timeBase"] = "BEATS"; c["position"] = a + at; c["length"] = b - a; }
          json k = ops::newTrack("INSTRUMENT", jx::q(t, "name"), int(p["tracks"].size()));
          for (auto it = k.begin(); it != k.end(); ++it) if (!t.contains(it.key())) t[it.key()] = it.value();
          t["kind"] = "INSTRUMENT";
          if (jx::arr(jx::obj(t, "fx"), "slots").empty()) { t["fx"]["slots"].push_back({{"id", newId("fx")}, {"pluginId", "sonora.piano"}, {"name", "Piano"}, {"position", "INPUT"}, {"enabled", true}}); ui::startPreset(t["fx"]["slots"][0]); }
          ops::insertTrack(p, std::move(t));
        }
        for (const json& src : jx::arr(got.project, "midiPool")) jx::arr(p, "midiPool").push_back(src);
      });
      if (!got.warnings.isEmpty()) emit session_->warnings(got.warnings);
    } catch (const std::exception& e) { complain(tr("Import"), QString::fromUtf8(e.what())); return false; }
    showStart(false);
    return true;
  }
#endif
  if (!maybeSave()) return false;
  QString e;
#ifdef TRAM_HAS_INTERCHANGE
  if (x == "dawproject") {
    QFile in(f);
    if (!in.open(QIODevice::ReadOnly)) { complain(tr("Open"), in.errorString()); return false; }
    try {
      const QString root = Session::freshRoot();
      auto got = parseDawproject(in.readAll(), QFileInfo(f).absoluteFilePath(), root + "/Media");
      got.project["root"] = root.toStdString();
      session_->openImported(std::move(got.project));
      if (!got.warnings.isEmpty()) emit session_->warnings(got.warnings);
      return true;
    } catch (const std::exception& x2) { complain(tr("The file could not be opened"), QString::fromUtf8(x2.what())); return false; }
  }
#endif
  if (session_->open(f, &e)) return true;
  complain(tr("The session could not be opened"), QFileInfo(f).fileName() + ": " + e);
  return false;
}
void MainWindow::closeEvent(QCloseEvent* e) {
  if (!maybeSave()) { e->ignore(); return; }
  if (!opt_.headless) QSettings().setValue("window", saveGeometry());
  bridge_->engine().stop();
  session_->closeClean();
  e->accept();
}

// ---------------------------------------------------------------- commands and menus
void MainWindow::commands() {
  auto add = [this](const char* id, const char* group, const QString& t, const char* key, std::function<void()> fn, std::function<bool()> check = {}) {
    ctx_->add({id, group, t, QKeySequence(QString::fromLatin1(key)), std::move(fn)});
    if (check) s_->checks[id] = std::move(check);
  };
  auto suggest = [this](const QString& ext) { return (session_->path.isEmpty() ? QDir::homePath() + "/Untitled" : QFileInfo(session_->path).path() + '/' + QFileInfo(session_->path).completeBaseName()) + ext; };
  add("view.macroBar", "View", tr("Macro bar"), "", [this] { macroBar_->setVisible(macroBar_->isHidden()); QSettings().setValue("macroBar", !macroBar_->isHidden()); emit s_->flagsChanged(); }, [this] { return !macroBar_->isHidden(); });
  add("view.detachEditor", "View", tr("Editor in its own window"), "", [this] { detach("editor", !floats_.contains("editor")); }, [this] { return floats_.contains("editor"); });
  add("view.detachMixer", "View", tr("Mixer in its own window"), "", [this] { detach("mixer", !floats_.contains("mixer")); }, [this] { return floats_.contains("mixer"); });
  add("file.new", "File", tr("New session..."), "Ctrl+N", [this] { showStart(true); });
  add("file.open", "File", tr("Open..."), "Ctrl+O", [this] { const QString f = QFileDialog::getOpenFileName(this, tr("Open session"), QSettings().value("sessionDir", QDir::homePath()).toString(), kSessionFilter); if (!f.isEmpty()) { QSettings().setValue("sessionDir", QFileInfo(f).path()); openPath(f); } });
  add("file.save", "File", tr("Save"), "Ctrl+S", [this] { save(false); });
  add("file.saveAs", "File", tr("Save as..."), "Ctrl+Shift+S", [this] { save(true); });
  add("file.saveSong", "File", tr("Save a .song copy..."), "", [=, this] {
    QString f = QFileDialog::getSaveFileName(this, tr("Save a .song copy"), suggest(".song"), tr("Song file (*.song)"));
    if (f.isEmpty()) return;
    if (QFileInfo(f).suffix().toLower() != "song") f += ".song";
    QString e;
    if (!session_->save(f, &e)) complain(tr("The .song file was not saved"), e);
  });
  add("file.startPage", "File", tr("Start page"), "", [this] { showStart(stack_->currentIndex() != 0); });
  add("file.import", "File", tr("Import audio or MIDI..."), "Ctrl+Shift+O", [this] { for (const QString& f : QFileDialog::getOpenFileNames(this, tr("Import"), QSettings().value("browserDir").toString(), tr("Audio and MIDI (*.wav *.aif *.aiff *.flac *.mp3 *.ogg *.w64 *.mid *.midi)"))) openPath(f); });
  add("file.importSession", "File", tr("Import from another session..."), "", [this] {
    const QString f = QFileDialog::getOpenFileName(this, tr("Import from another session"), QSettings().value("browserDir").toString(), tr("Sessions (*.tram *.song)"));
    if (!f.isEmpty()) importSession(f);
  });
  auto dialog = [this](const char* key, std::function<QDialog*()> make) {
    if (!dialogs_[key]) { dialogs_[key] = make(); dialogs_[key]->setAttribute(Qt::WA_DeleteOnClose); }
    dialogs_[key]->show();
    dialogs_[key]->raise();
  };
  add("file.saveVersion", "File", tr("Save new version..."), "Ctrl+Alt+S", [this] {
    if (session_->path.isEmpty() && !save(false)) return;
    bool ok; const QString n = QInputDialog::getText(this, tr("Save new version"), tr("Name of this version"), QLineEdit::Normal, tr("Version %1").arg(session_->versions().size() + 1), &ok).trimmed();
    if (!ok) return;
    QString e;
    if (session_->saveVersion(n.isEmpty() ? tr("Version") : n, &e)) emit s_->message(tr("Version \"%1\" saved").arg(n)); else complain(tr("Save new version"), e);
  });
  add("file.restoreVersion", "File", tr("Restore version..."), "", [=, this] { dialog("versions", [this] { return createVersions(session_, this); }); });
  add("event.stripSilence", "Event", tr("Strip silence..."), "", [=, this] { dialog("strip", [this] { return createStripSilence(s_, this); }); });
  keys_ = new VirtualKeys(s_, this);
  add("midi.keyboard", "MIDI", tr("Play notes with the computer keyboard"), "Ctrl+Alt+K", [this] { keys_->set(!keys_->on()); });
  s_->checks["midi.keyboard"] = [this] { return keys_->on(); };
  add("transport.metronomeSetup", "Transport", tr("Metronome settings..."), "Ctrl+Shift+M", [=, this] { dialog("metronome", [this] { return createMetronome(s_, this); }); });
#ifdef TRAM_HAS_HOST
  add("plugin.capture", "Plug-in", tr("Store plug-in settings in the session"), "", [this] { host_->captureAll(); });
#endif
  add("file.saveTemplate", "File", tr("Save as template..."), "", [this] {
    bool ok; const QString n = QInputDialog::getText(this, tr("Save as template"), tr("Template name"), QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || n.isEmpty()) return;
    if (Session::userTemplates().contains(n) && QMessageBox::question(this, tr("Save as template"), tr("There is already a template called \"%1\". Replace it?").arg(n)) != QMessageBox::Yes) return;
    QString e;
    if (session_->saveTemplate(n, &e)) emit s_->message(tr("Template \"%1\" saved").arg(n)); else complain(tr("Save as template"), e);
  });
  add("track.freeze", "Track", tr("Freeze / unfreeze..."), "", [this] {
    QStringList cold, warm;
    for (const json& t : jx::arr(doc_->p(), "tracks")) if (const QString id = jx::q(t, "id"); ctx_->tracks.contains(id)) (jx::at(jx::at(t, "extra"), "frozen").is_object() ? cold : warm) << id;
    for (const QString& id : cold) s_->freeze(id, false);
    if (!cold.isEmpty()) return;
    if (warm.isEmpty()) { emit s_->message(tr("Select a track first")); return; }
    QDialog* d = createFreeze(s_, this, warm);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setObjectName("freeze");
    d->open();
  });
  add("track.list", "Track", tr("Track list..."), "", [=, this] { dialog("trackList", [this] { return createTrackList(s_, this); }); });
  add("marker.list", "Marker", tr("List of markers..."), "", [=, this] { dialog("markers", [this] { return createMarkers(s_, this); }); });
  add("view.performance", "View", tr("Performance..."), "", [=, this] { dialog("performance", [this] { return createPerformance(s_, this); }); });
  add("track.addMany", "Track", tr("Add tracks..."), "T", [=, this] { dialog("addTracks", [=, this] { return createAddTracks(s_, this); }); });
  add("file.exportMix", "File", tr("Export mix..."), "Ctrl+E", [=, this] { dialog("mix", [=, this] { return createExport(s_, this, suggest(".wav"), false); }); });
  add("file.exportStems", "File", tr("Export stems..."), "", [=, this] { dialog("stems", [=, this] { return createExport(s_, this, suggest("-stems.wav"), true); }); });
#ifdef TRAM_HAS_INTERCHANGE
  auto other = [=, this](const QString& ext, const QString& filter, Exported (*fn)(const json&)) {
    s_->beforeRender();
    const QString f = QFileDialog::getSaveFileName(this, tr("Export"), suggest(ext), filter);
    if (f.isEmpty()) return;
    try {
      const Exported x = fn(doc_->p());
      QSaveFile o(f);
      if (!o.open(QIODevice::WriteOnly) || o.write(x.data) != x.data.size() || !o.commit()) { complain(tr("Export"), o.errorString()); return; }
      if (!x.warnings.isEmpty()) emit session_->warnings(x.warnings);
      status_->setText(tr("Exported %1").arg(QFileInfo(f).fileName()));
    } catch (const std::exception& e) { complain(tr("Export"), QString::fromUtf8(e.what())); }
  };
  add("file.exportMidi", "File", tr("Export MIDI file..."), "", [=] { other(".mid", tr("MIDI file (*.mid)"), &writeMidi); });
  add("file.exportDawproject", "File", tr("Export DAWproject..."), "", [=] { other(".dawproject", tr("DAWproject (*.dawproject)"), &writeDawproject); });
#endif
  add("file.close", "File", tr("Close session"), "Ctrl+W", [this] { if (maybeSave()) { session_->create("empty"); showStart(true); } });
  add("file.quit", "File", tr("Quit"), "Ctrl+Q", [this] { close(); });
  add("edit.undo", "Edit", tr("Undo"), "Ctrl+Z", [this] { doc_->undo(); });
  add("edit.redo", "Edit", tr("Redo"), "Ctrl+Shift+Z", [this] { doc_->redo(); });
  add("edit.history", "Edit", tr("Undo history..."), "", [=, this] { dialog("history", [this] { return createHistory(s_, this); }); });
  for (const auto& [n, t, k] : std::initializer_list<std::tuple<const char*, QString, const char*>>{{"inspector", tr("Inspector"), "F4"}, {"editor", tr("Editor"), "F6"}, {"mixer", tr("Mixer"), "F3"}, {"browser", tr("Browser"), "F5"}}) {
    const QString name = n;
    add(("view." + name).toLatin1().constData(), "View", t, k, [this, name] { panel(name, !panelOn(name)); }, [this, name] { return panelOn(name); });
  }
  add("view.fullscreen", "View", tr("Full screen"), "Shift+F11", [this] { isFullScreen() ? showNormal() : showFullScreen(); }, [this] { return isFullScreen(); });
  add("tools.options", "Tools", tr("Options..."), "Ctrl+,", [=, this] {
    dialog("options", [this] {
      QDialog* d = createOptions(s_, this);
      const json was = audioConfig();
      connect(d, &QDialog::accepted, this, [this, was] { applySettings(); if (audioConfig() != was) startAudio(); if (QString e; server_->running()) startServer(server_, &e); });
      return d;
    });
  });
  add("tools.prepareSong", "Tools", tr("Prepare a song..."), "", [=, this] {
    dialog("prepareSong", [this] {
      auto* d = new SongPrep(this);
      d->open = [this](const QString& f) { openPath(f); };
      return d;
    });
  });
  add("tools.setlist", "Tools", tr("Songs for a service..."), "", [=, this] {
    dialog("setlist", [this] {
      auto* d = new Setlist(ctx_, this);
      d->open = [this](const QString& f) { openPath(f); };
      return d;
    });
  });
  add("live.window", "Live", tr("Live"), "F9", [=, this] {
    dialog("live", [this] {
      auto* d = new LiveWindow(ctx_, director_, server_, this);
      d->options = [this] { ctx_->run("tools.options"); };
      d->edit = [this] { ctx_->run("tools.setlist"); };
      return d;
    });
  });
  director_->addCommands();
  add("tools.find", "Tools", tr("Find a command..."), "Ctrl+K", [=, this] { dialog("find", [this] { return createFinder(s_, this); }); });
  add("tools.keys", "Tools", tr("Key commands..."), "", [=, this] { dialog("keys", [this] { return createKeyEditor(s_, this); }); });
  add("tools.macros", "Tools", tr("Macros..."), "", [=, this] { dialog("macros", [this] { return createMacroEditor(s_, this); }); });
  add("tools.audioRestart", "Tools", tr("Restart audio"), "", [this] { startAudio(); });
  add("pool.locateMissing", "Tools", tr("Locate missing files..."), "", [this] {
    const int gone = int(s_->missingMedia().size());
    if (!gone) { emit s_->message(tr("No files are missing")); return; }
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder with the missing files"), QSettings().value("browserDir").toString());
    if (dir.isEmpty()) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int n = s_->locateMissing(dir);
    QApplication::restoreOverrideCursor();
    emit s_->message(tr("%1 of %2 missing files found").arg(n).arg(gone));
  });
  add("pool.removeUnused", "Tools", tr("Remove unused media from the pool"), "", [this] {
    std::string used;  // takes can sit in clips, layers, frozen tracks and snapshots: look for the id anywhere outside the pool
    { json rest = doc_->p(); rest.erase("pool"); used = rest.dump(); }
    int n = 0;
    doc_->edit(tr("Remove unused media"), [&](json& p) {
      json keep = json::array();
      for (json& x : jx::arr(jx::obj(p, "pool"), "sources")) if (used.find('"' + jx::s(x, "id") + '"') != std::string::npos) keep.push_back(std::move(x)); else ++n;
      p["pool"]["sources"] = std::move(keep);
    });
    status_->setText(tr("%1 removed from the pool. The files stay on disk.").arg(n));
  });
  add("help.about", "Help", tr("About OpenStudio"), "", [this] { QMessageBox::about(this, tr("About OpenStudio"), tr("<b>OpenStudio %1</b><br>A digital audio workstation. Free software, GPL 3.0 or later.<br>https://github.com/GeesmoKoK/openstudio").arg(QCoreApplication::applicationVersion())); });
}

void MainWindow::menus() {
  auto build = [this](const QString& title, const QStringList& ids) {
    QMenu* m = menuBar()->addMenu(title);
    for (const QString& id : ids) {
      if (id == "-") { m->addSeparator(); continue; }
      if (!ctx_->commands.contains(id)) continue;
      QAction* a = m->addAction(ctx_->commands[id].title);
      connect(a, &QAction::triggered, this, [this, id] { ctx_->run(id); });
      actions_[id] = a;
    }
    return m;
  };
  auto submenu = [this](QMenu* in, const QString& title, const QString& prefix) {
    QMenu* m = in->addMenu(title);
    for (const Command& c : ctx_->commands) {
      if (!c.id.startsWith(prefix) || actions_.contains(c.id)) continue;
      const QString id = c.id;
      QAction* a = m->addAction(c.title);
      connect(a, &QAction::triggered, this, [this, id] { ctx_->run(id); });
      actions_[id] = a;
    }
    return m;
  };
  QMenu* f = build(tr("&File"), {"file.new", "file.open"});
  recentMenu_ = f->addMenu(tr("Recent"));
  connect(recentMenu_, &QMenu::aboutToShow, this, [this] { recentMenu_->clear(); for (const QString& p : Session::recent()) recentMenu_->addAction(QFileInfo(p).fileName(), this, [this, p] { openPath(p); })->setToolTip(p); if (recentMenu_->isEmpty()) recentMenu_->addAction(tr("Nothing yet"))->setEnabled(false); });
  auto more = [&](QMenu* m, const QStringList& ids) { for (const QString& id : ids) { if (id == "-") { m->addSeparator(); continue; } if (!ctx_->commands.contains(id)) continue; QAction* a = m->addAction(ctx_->commands[id].title); connect(a, &QAction::triggered, this, [this, id] { ctx_->run(id); }); actions_[id] = a; } };
  more(f, {"file.startPage", "file.close", "-", "file.save", "file.saveAs", "file.saveSong", "file.saveTemplate", "-", "file.saveVersion", "file.restoreVersion", "-", "file.import", "file.importSession", "-", "file.exportMix", "file.exportStems", "file.exportMidi", "file.exportDawproject", "-", "file.quit"});
  build(tr("&Edit"), {"edit.undo", "edit.redo", "edit.history", "-", "edit.cut", "edit.copy", "edit.paste", "edit.pasteOriginal", "edit.delete", "-", "edit.duplicate", "edit.duplicateInsert", "edit.duplicateShared", "edit.separateShared", "edit.repeat", "-", "edit.selectAll", "edit.selectNone", "edit.selectTrackEvents", "edit.selectToEnd", "edit.selectMuted", "-", "time.insert", "time.delete", "-", "edit.ripple", "edit.autoCrossfade", "edit.automationFollows", "edit.cursorFollows"});
  build(tr("&Event"), {"event.edit", "event.rename", "event.color", "event.colorReset", "-", "event.split", "event.splitGrid", "event.glue", "event.nextTake", "event.previousTake", "event.dissolve", "event.bounce", "-", "event.quantize", "event.quantizeHalf", "event.restoreTiming", "groove.take", "-", "event.trimStart", "event.trimEnd", "event.fadeInToCursor", "event.fadeOutFromCursor", "event.crossfade", "event.clearFades", "-", "event.gainUp", "event.gainDown", "event.gainReset", "event.normalize", "event.reverse", "event.stripSilence", "event.fitTempo", "event.detectTempo", "event.tempoTrack", "event.tempoTrackBeats", "-",
                       "event.transposeUp", "event.transposeDown", "event.octaveUp", "event.octaveDown", "event.loopSource", "-", "event.moveToCursor", "event.nudgeLeft", "event.nudgeRight", "event.nudgeBarLeft", "event.nudgeBarRight", "-", "event.mute", "event.lock", "event.group", "event.ungroup"});
  QMenu* tracks = build(tr("T&rack"), {"track.addMany", "track.addInputs", "-", "track.addAudio", "track.addInstrument", "track.addFolder", "track.addBus", "track.addFx", "track.addVca", "-", "track.duplicateEmpty", "track.duplicate", "track.delete", "track.color", "track.moveUp", "track.moveDown", "track.extendUp", "track.extendDown", "-", "track.list", "track.hide", "track.showAll", "track.showSelected", "track.showAtCursor", "track.showInLoop", "track.showSoloed", "track.hideEmpty", "track.hideDisabled", "-", "track.packFolder", "track.unpackFolder", "track.group", "track.ungroup", "-", "track.mute", "track.solo", "track.disable", "track.arm", "track.monitor", "input.instrumentFollows", "input.audioFollows", "inserts.toggle", "track.clearSolo", "track.clearMute", "-",
                       "track.showAutomation", "track.clearAutomation", "track.showLayers", "track.addLayer", "track.mainToLayer", "track.compRange", "edit.takesToLayers", "-", "track.freeze", "track.bounce"});
  submenu(tracks, tr("Automation mode"), "automation.");
  QMenu* t = build(tr("Tra&nsport"), {"transport.toggle", "transport.play", "transport.pause", "transport.stop", "transport.returnToStart", "transport.record", "-", "transport.toStart", "transport.toEnd", "transport.barBack", "transport.barForward", "cursor.previousTransient", "cursor.nextTransient", "range.nextTransient", "range.previousTransient", "-", "transport.loop", "transport.loopSelection", "transport.loopFollows", "transport.locateMouse", "transport.toLoopStart", "transport.toLoopEnd", "transport.setLoopStart", "transport.setLoopEnd", "transport.loopBack", "transport.loopForward", "transport.punch", "transport.punchSelection", "-", "transport.metronome", "transport.metronomeSetup", "transport.renderClick", "transport.countIn", "transport.preRoll", "transport.preRollLength", "tempo.tap", "-", "transport.follow", "transport.follow.turn", "transport.follow.centre", "transport.follow.left", "-"});
  more(t, {"marker.add", "marker.next", "marker.previous", "marker.recall", "marker.list", "section.fromSelection", "section.fromMarkers", "section.duplicate", "section.moveToCursor", "section.delete", "chords.extract"});
  QMenu* v = build(tr("&View"), {"view.inspector", "view.editor", "view.mixer", "view.browser", "view.macroBar", "view.detachEditor", "view.detachMixer", "-", "view.zoomIn", "view.zoomOut", "view.zoomFit", "view.zoomSelection", "view.zoomLoop", "view.taller", "view.shorter", "-", "view.performance"});
  submenu(v, tr("Ruler"), "view.ruler.");
  submenu(v, tr("Global tracks"), "view.global.");
  more(v, {"-", "view.fullscreen"});
  QMenu* o = build(tr("T&ools"), {});
  submenu(o, tr("Mouse tools"), "tool.");
  more(o, {"arrow.smart", "midi.keyboard", "import.fitTempo"});
  submenu(o, tr("Second mouse tool"), "second.");
  submenu(o, tr("Automation shapes"), "draw.");
  submenu(o, tr("Snap"), "snap.");
  submenu(o, tr("Grid"), "grid.");
  o->addSeparator();
  macroMenu_ = o->addMenu(tr("Macros"));
  connect(macroMenu_, &QMenu::aboutToShow, this, [this] { macroMenu_->clear(); for (const Command& c : ctx_->commands) if (c.id.startsWith("macro.")) macroMenu_->addAction(QString(c.title).replace("&", "&&"), this, [this, id = c.id] { ctx_->run(id); }); if (macroMenu_->isEmpty()) macroMenu_->addAction(tr("Nothing yet"))->setEnabled(false); });
  more(o, {"tools.prepareSong", "tools.setlist", "live.window", "-", "tools.find", "tools.macros", "tools.keys", "-", "pool.locateMissing", "pool.removeUnused", "tools.audioRestart", "tools.options"});
  menuBar()->addMenu(createAudioMenu(ctx_, this, [this] { startAudio(); }));
  build(tr("&Help"), {"help.about"});
  syncActions();
}

// One QAction per command: menu entries above, invisible ones for everything else, so every shortcut works everywhere.
void MainWindow::syncActions() {
  for (const Command& c : ctx_->commands)
    if (!actions_.contains(c.id)) {
      auto* a = new QAction(c.title, this);
      connect(a, &QAction::triggered, this, [this, id = c.id] { ctx_->run(id); });
      addAction(a);
      for (QWidget* f : std::as_const(floats_)) f->addAction(a);
      actions_[c.id] = a;
      if (const QVariant k = QSettings().value("keys/" + c.id); k.isValid()) { defaultKey(ctx_, c.id); ctx_->commands[c.id].key = QKeySequence::fromString(k.toString(), QKeySequence::PortableText); }
    }
  QHash<QString, QString> owner;  // a doubled shortcut would make Qt fire neither: the first registered group keeps it
  for (auto it = actions_.begin(); it != actions_.end();) {
    if (!ctx_->commands.contains(it.key())) { delete it.value(); it = actions_.erase(it); } else ++it;
  }
  for (const Command& c : ctx_->commands) {
    QAction* a = actions_[c.id];
    const QString k = keyScope(c.id).isEmpty() ? c.key.toString() : QString();  // panels route their own keys while focused
    const bool own = k.isEmpty() || !owner.contains(k);
    if (own && !k.isEmpty()) owner[k] = c.id;
    const QKeySequence want = own && !k.isEmpty() ? c.key : QKeySequence();
    if (a->shortcut() != want) a->setShortcut(want);
    if (a->text() != c.title) a->setText(c.title);
    if (const auto f = s_->checks.constFind(c.id); f != s_->checks.cend()) { a->setCheckable(true); a->setChecked((*f)()); }
  }
  const bool page = stack_->currentIndex() == 0;  // the session is behind it: nothing may change it unseen
  for (auto it = actions_.begin(); it != actions_.end(); ++it) it.value()->setEnabled(!page || it.key().startsWith("file.") || it.key().startsWith("help.") || it.key().startsWith("tools.") || it.key() == "view.fullscreen");
  actions_["edit.undo"]->setEnabled(!page && doc_->canUndo());
  actions_["edit.redo"]->setEnabled(!page && doc_->canRedo());
  actions_["edit.undo"]->setText(doc_->canUndo() ? tr("Undo %1").arg(tl(doc_->undoNames().last())) : tr("Undo"));
}
}  // namespace tram::shell
