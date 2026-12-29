// Right panel: instruments, effects, files and the session pool, all searchable and draggable.
#include "ui/mixer/plugin_editor.h"
#include "ui/theme.h"
#include <QTextDocument>
#include <filesystem>
#include <QDesktopServices>
#include <QInputDialog>
#include <QSignalBlocker>
#include <QSlider>
#include <QMessageBox>
#include <QUrl>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <atomic>
#include <mutex>
#include <QApplication>
#include <QCheckBox>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QItemSelectionModel>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>
#include "icons.h"
#include "shell.h"
#if __has_include("audio/plugin_scanner.h")
#include "audio/plugin_scanner.h"
#define TRAM_HAS_SCANNER 1
#endif

namespace tram::shell {
namespace {
constexpr const char* kMime = "application/x-openstudio-item";
const QStringList kAudio{"*.wav", "*.aif", "*.aiff", "*.flac", "*.mp3", "*.ogg", "*.w64"};

// Rows carry their drag payload as JSON in UserRole.
class ItemTree : public QTreeWidget {
 public:
  ItemTree() { setHeaderHidden(true); setDragEnabled(true); setIndentation(14); setAlternatingRowColors(true); }
  void filter(const QString& t) {
    for (int i = 0; i < topLevelItemCount(); ++i) {
      QTreeWidgetItem* g = topLevelItem(i);
      if (!g->childCount() && !g->data(0, Qt::UserRole).toString().isEmpty()) { g->setHidden(!g->text(0).contains(t, Qt::CaseInsensitive)); continue; }
      if (!g->childCount()) { g->setHidden(true); continue; }
      int shown = 0;
      const bool all = g->text(0).contains(t, Qt::CaseInsensitive);
      for (int k = 0; k < g->childCount(); ++k) { const bool on = all || g->child(k)->text(0).contains(t, Qt::CaseInsensitive); g->child(k)->setHidden(!on); shown += on; }
      g->setHidden(!shown);
      if (!t.isEmpty()) g->setExpanded(true);
    }
  }
 protected:
  QStringList mimeTypes() const override { return {kMime}; }
  QMimeData* mimeData(const QList<QTreeWidgetItem*>& l) const override {
    if (l.isEmpty() || l[0]->data(0, Qt::UserRole).toString().isEmpty()) return nullptr;
    auto* m = new QMimeData;
    m->setData(kMime, l[0]->data(0, Qt::UserRole).toString().toUtf8());
    return m;
  }
};

class Browser : public QWidget {
 public:
  Browser(ArrangeState* s, QWidget* parent) : QWidget(parent), s_(s) {
    setObjectName("side");
    setMinimumWidth(200);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    find_ = new QLineEdit;
    find_->setPlaceholderText(tr("Search"));
    find_->setAccessibleName(tr("Search the browser"));
    find_->setClearButtonEnabled(true);
    v->addWidget(find_);
    tabs_ = new QTabWidget;
    tabs_->setDocumentMode(true);
    tabs_->tabBar()->setExpanding(false);
    tabs_->tabBar()->setDrawBase(false);
    tabs_->tabBar()->setUsesScrollButtons(false);
    tabs_->setElideMode(Qt::ElideRight);  // the long words of some languages
    tabs_->tabBar()->setStyleSheet("QTabBar::tab { padding: 5px 5px; }");
    v->addWidget(tabs_, 1);
    instruments_ = new ItemTree;
    effects_ = new ItemTree;
    instruments_->setObjectName("instruments");
    effects_->setObjectName("effects");
    for (ItemTree* t : {instruments_, effects_}) {
      t->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(t, &QWidget::customContextMenuRequested, this, [this, t](const QPoint& at) {
        const QTreeWidgetItem* i = t->itemAt(at);
        const json j = i ? json::parse(i->data(0, Qt::UserRole).toString().toStdString(), nullptr, false) : json();
        auto* m = new QMenu(this);
        m->setAttribute(Qt::WA_DeleteOnClose);
        m->setObjectName("pluginMenu");
        QAction* all = new QAction(tr("Show hidden"), m);
        all->setCheckable(true);
        all->setChecked(showHidden_);
        connect(all, &QAction::triggered, this, [this](bool on) { showHidden_ = on; fillPlugins(); });
        if (!j.is_object()) { m->addAction(all); m->popup(t->viewport()->mapToGlobal(at)); return; }
        const QString id = jx::q(j, "id");
        QAction* a = m->addAction(tr("Favourite"));
        a->setCheckable(true);
        a->setChecked(QSettings().value("favourites").toStringList().contains(id));
        connect(a, &QAction::triggered, this, [this, id](bool on) { QStringList l = QSettings().value("favourites").toStringList(); l.removeAll(id); if (on) l << id; QSettings().setValue("favourites", l); fillPlugins(); });
        QAction* h = m->addAction(tr("Hide"));
        h->setCheckable(true);
        h->setChecked(ui::hiddenPlugins().contains(id));
        connect(h, &QAction::triggered, this, [this, id](bool on) { QStringList l = ui::hiddenPlugins(); l.removeAll(id); if (on) l << id; QSettings().setValue("hiddenPlugins", l); fillPlugins(); });
        m->addSeparator();
        m->addAction(all);
        m->popup(t->viewport()->mapToGlobal(at));
      });
    }
    connect(s_->ctx->doc, &Doc::changed, this, [this] { used(); });
    pool_ = new ItemTree;
    pool_->setObjectName("pool");
    for (ItemTree* t : {instruments_, effects_})
      connect(t, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) {
        const json j = json::parse(i->data(0, Qt::UserRole).toString().toStdString(), nullptr, false);
        if (!j.is_object()) return;
        QString track;
        for (const json& t : jx::arr(s_->p(), "tracks")) if (s_->ctx->tracks.contains(jx::q(t, "id"))) { track = jx::q(t, "id"); break; }
        if (track.isEmpty() && s_->ctx->tracks.contains("master")) track = "master";
        s_->addPlugin(jx::q(j, "id"), jx::q(j, "name"), jx::b(j, "instrument"), jx::q(j, "format"), track);
      });
    // files
    auto* files = new QWidget;
    auto* fv = new QVBoxLayout(files);
    fv->setContentsMargins(0, 4, 0, 0);
    fv->setSpacing(4);
    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    auto* place = new QPushButton(tr("Places"));
    where_ = new QLabel;
    where_->setObjectName("dim");
    row->addWidget(place);
    row->addWidget(where_, 1);
    fv->addLayout(row);
    fs_ = new QFileSystemModel(this);
    fs_->setNameFilters(kAudio + QStringList{"*.mid", "*.midi", "*.tram", "*.song"});
    fs_->setNameFilterDisables(false);
    tree_ = new QTreeView;
    tree_->setModel(fs_);
    tree_->setHeaderHidden(true);
    for (int c = 1; c < 4; ++c) tree_->hideColumn(c);
    tree_->setDragEnabled(true);
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setIndentation(14);
    fv->addWidget(tree_, 1);
    found_ = new QTreeWidget;  // search results below the current folder
    found_->setHeaderHidden(true);
    found_->hide();
    fv->addWidget(found_, 1);
    auto* listen = new QHBoxLayout;
    hear_ = new QPushButton(tr("Listen"));
    hear_->setObjectName("listen");
    hear_->setCheckable(true);
    hear_->setToolTip(tr("Play the selected file without adding it"));
    auto* each = new QCheckBox(tr("On select"));
    each->setObjectName("listenOnSelect");
    each->setToolTip(tr("Play every file as soon as it is selected"));
    each->setChecked(QSettings().value("listenOnSelect", false).toBool());
    listen->addWidget(hear_); listen->addWidget(each); listen->addStretch();
    fv->addLayout(listen);
    where2_ = new QSlider(Qt::Horizontal);
    where2_->setObjectName("listenAt");
    where2_->setRange(0, 1000);
    where2_->setEnabled(false);
    where2_->setAccessibleName(tr("Position in the file"));
    fv->addWidget(where2_);
    auto* how = new QHBoxLayout;
    step_ = new QCheckBox(tr("Song tempo"));
    step_->setObjectName("listenTempo");
    step_->setToolTip(tr("Play loops at the tempo of the song and in step with it. The tempo is read in the pool or in the file name, as in beat_100bpm.wav"));
    step_->setChecked(QSettings().value("listenTempo", true).toBool());
    loop_ = new QCheckBox(tr("Loop"));
    loop_->setObjectName("listenLoop");
    loop_->setChecked(QSettings().value("listenLoop", true).toBool());
    loud_ = new QSlider(Qt::Horizontal);
    loud_->setObjectName("listenLevel");
    loud_->setRange(-48, 6);
    loud_->setValue(QSettings().value("listenLevel", -2).toInt());
    loud_->setMinimumWidth(50);
    loud_->setAccessibleName(tr("Listening level"));
    loud_->setToolTip(tr("Listening level: %1 dB").arg(loud_->value()));
    how->addWidget(step_); how->addWidget(loop_); how->addWidget(loud_, 1);
    fv->addLayout(how);
    connect(loud_, &QSlider::valueChanged, this, [this](int v) { QSettings().setValue("listenLevel", v); loud_->setToolTip(tr("Listening level: %1 dB").arg(v)); s_->ctx->engine->command({{"op", "previewGain"}, {"gain", loudness()}}); });
    for (auto [b, key] : {std::pair{step_, "listenTempo"}, {loop_, "listenLoop"}}) connect(b, &QCheckBox::toggled, this, [this, key = key](bool on) { QSettings().setValue(key, on); if (hear_->isChecked()) hear(heard_); });
    connect(where2_, &QSlider::sliderReleased, this, [this] {
      if (!hear_->isChecked()) return;
      const double at = where2_->value() / 1000.0;
      s_->ctx->engine->command({{"op", "previewSeek"}, {"at", at}});
      if (ended_.isActive()) ended_.start(int((1 - at) * length_ * 1000) + 100);
    });
    connect(s_, &ArrangeState::ticked, this, [this] { if (!where2_->isSliderDown() && hear_->isChecked()) where2_->setValue(int(std::max(0.0, jx::d(jx::at(s_->last, "state"), "preview", -1)) * 1000)); });
    ended_.setSingleShot(true);
    connect(&ended_, &QTimer::timeout, hear_, [this] { hear_->setChecked(false); where2_->setValue(0); where2_->setEnabled(false); });
    connect(hear_, &QPushButton::clicked, this, [this](bool on) { hear(on ? chosen() : QString()); });
    connect(each, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("listenOnSelect", on); });
    auto picked = [this, each] { if (each->isChecked()) hear(chosen()); };
    connect(tree_->selectionModel(), &QItemSelectionModel::selectionChanged, this, picked);
    connect(found_, &QTreeWidget::itemSelectionChanged, this, picked);
    connect(place, &QPushButton::clicked, this, [this, place] {
      QMenu m(place);
      QStringList dirs{QDir::homePath(), QStandardPaths::writableLocation(QStandardPaths::MusicLocation), s_->mediaDir()};
      dirs += QSettings().value("locations").toStringList();
      for (const QString& d : dirs) if (QDir(d).exists()) m.addAction(QDir(d).dirName(), this, [this, d] { go(d); })->setToolTip(d);
      m.addSeparator();
      m.addAction(tr("Choose folder..."), this, [this] { const QString d = QFileDialog::getExistingDirectory(this, tr("Folder"), dir_); if (!d.isEmpty()) go(d); });
      m.addAction(tr("Remember this folder"), this, [this] { QSettings k; QStringList l = k.value("locations").toStringList(); if (!l.contains(dir_)) k.setValue("locations", l << dir_); });
      m.exec(place->mapToGlobal(QPoint(0, place->height())));
    });
    connect(tree_, &QTreeView::doubleClicked, this, [this](const QModelIndex& i) { if (!fs_->isDir(i)) use(fs_->filePath(i)); });
    for (QAbstractItemView* view : {static_cast<QAbstractItemView*>(tree_), static_cast<QAbstractItemView*>(found_)}) {
      view->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(view, &QWidget::customContextMenuRequested, this, [this, view](const QPoint& at) {
        const QTreeWidgetItem* hit = view == found_ ? found_->itemAt(at) : nullptr;
        const QModelIndex i = view == tree_ ? tree_->indexAt(at) : QModelIndex();
        fileMenu(hit ? hit->toolTip(0) : i.isValid() ? fs_->filePath(i) : QString(), view->viewport()->mapToGlobal(at));
      });
    }
    s_->ctx->folderAt = [me = QPointer(this)](QPoint at) -> QString {
      if (!me || !me->tree_->isVisible()) return {};
      const QPoint in = me->tree_->viewport()->mapFromGlobal(at);
      if (!me->tree_->viewport()->rect().contains(in)) return {};
      const QModelIndex i = me->tree_->indexAt(in);
      return !i.isValid() ? me->dir_ : me->fs_->isDir(i) ? me->fs_->filePath(i) : QFileInfo(me->fs_->filePath(i)).path();
    };
    connect(found_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) { use(i->toolTip(0)); });
    // pool
    auto* pw = new QWidget;
    auto* pv = new QVBoxLayout(pw);
    pv->setContentsMargins(0, 4, 0, 0);
    pv->addWidget(pool_, 1);
    auto* clean = new QPushButton(tr("Remove unused"));
    connect(clean, &QPushButton::clicked, this, [this] { s_->ctx->run("pool.removeUnused"); });
    pv->addWidget(clean);
    pool_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(pool_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
      QTreeWidgetItem* i = pool_->itemAt(at);
      if (!i) return;
      const std::string id = i->data(0, Qt::UserRole + 1).toString().toStdString();
      QMenu m(this);
      m.addAction(tr("Select the events that use it"), this, [&] {
        QSet<QString> k;
        const auto hidden = ops::hiddenTracks(s_->p());
        bool out = false;
        for (const json& t : jx::arr(s_->p(), "tracks"))
          for (const json& c : jx::arr(t, "clips")) {
            if (!ops::mediaOf(jx::at(c, "takes")).count(id)) continue;
            if (hidden.count(jx::s(t, "id")) || (jx::i(c, "lane", -1) >= 0 && !jx::b(jx::at(t, "extra"), "layersOpen"))) out = true;  // nothing out of sight is selected
            else k.insert(jx::q(c, "id"));
          }
        s_->ctx->select(s_->ctx->tracks, k);
        if (out) emit s_->message(tr("Events on hidden tracks or closed layers also use it and were not selected"));
      });
      m.addAction(tr("Locate missing files..."), this, [&] { s_->ctx->run("pool.locateMissing"); });
      m.addAction(tr("Locate file..."), this, [&] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Locate %1").arg(i->text(0)), dir_, tr("Audio (%1)").arg(kAudio.join(' ')));
        if (!f.isEmpty()) s_->ctx->doc->edit(tr("Relink media"), [&](json& p) { for (json& x : jx::arr(p["pool"], "sources")) if (jx::s(x, "id") == id) x["path"] = f.toStdString(); });
      });
      m.addSeparator();
      const json* src = s_->source(id);
      const QString file = src ? s_->absPath(jx::s(*src, "path")) : QString(), name = i->text(0);
      const bool there = !file.isEmpty() && QFile::exists(file);
      auto used = [this, id] { json rest = s_->p(); rest.erase("pool"); return rest.dump().find('"' + id + '"') != std::string::npos; };  // in clips, layers, frozen tracks
      m.addAction(tr("Rename file..."), this, [&] {
        const QFileInfo was(file);
        bool ok; QString n = QInputDialog::getText(this, tr("Rename file"), tr("Name"), QLineEdit::Normal, was.completeBaseName(), &ok).trimmed();
        if (ok && !n.isEmpty()) renameMedia(id, file, n);
      })->setEnabled(there);
      m.addAction(tr("Show in folder"), this, [&] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(file).absolutePath())); })->setEnabled(there);
      m.addAction(tr("Remove from the pool"), this, [&] { drop(id); emit s_->message(tr("Removed from the pool. The file stays on disk.")); })->setEnabled(src && !used());
      m.addAction(tr("Delete file..."), this, [&] {
        const bool busy = used();
        if (QMessageBox::question(this, tr("Delete file"), (busy ? tr("Events of this session use this file and will be silent. ") : QString()) + tr("Move %1 to the trash and take it out of the pool? Undo does not bring the file back, and saved versions may use it too.").arg(QDir::toNativeSeparators(file)), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
        if (!QFile::moveToTrash(file)) { QMessageBox::warning(this, tr("Delete file"), tr("The file could not be moved to the trash. Nothing was changed.")); return; }
        drop(id);
        emit s_->message(tr("%1 is in the trash").arg(name));
      })->setEnabled(there);
      m.exec(pool_->mapToGlobal(at));
    });
    tabs_->addTab(instruments_, tr("Instruments"));
    tabs_->addTab(effects_, tr("Effects"));
    tabs_->addTab(files, tr("Files"));
    tabs_->addTab(pw, tr("Pool"));
    for (int i = 0; i < tabs_->count(); ++i) tabs_->setTabToolTip(i, tabs_->tabText(i));
    connect(find_, &QLineEdit::textChanged, this, [this] { search(); });
    connect(tabs_, &QTabWidget::currentChanged, this, [this] { search(); });
    connect(s->ctx->doc, &Doc::changed, this, [this] { fillPool(); });
    connect(s->ctx, &AppContext::selectionChanged, this, [this] { showInPool(); });
#ifdef TRAM_HAS_SCANNER
    connect(&PluginScanner::instance(), &PluginScanner::finished, this, [this] { fillPlugins(); });
#endif
    fillPlugins();
    fillPool();
    go(QSettings().value("browserDir", QStandardPaths::writableLocation(QStandardPaths::MusicLocation)).toString());
  }

 private:
  void drop(const std::string& id) { s_->ctx->doc->edit(tr("Remove from the pool"), [&](json& p) { json& l = jx::arr(jx::obj(p, "pool"), "sources"); for (size_t i = 0; i < l.size(); ++i) if (jx::s(l[i], "id") == id) { l.erase(l.begin() + i); break; } }); }
  // The menu of a file or folder; an empty path is the space below them, in the folder shown.
  void fileMenu(const QString& path, QPoint at) {
    const QFileInfo f(path.isEmpty() ? dir_ : path);
    const QString in = f.isDir() ? f.absoluteFilePath() : f.absolutePath();
    auto* m = new QMenu(this);
    m->setAttribute(Qt::WA_DeleteOnClose);
    m->setObjectName("fileMenu");
    m->addAction(tr("New folder..."), this, [this, in] {
      bool ok; const QString n = fileName(QInputDialog::getText(this, tr("New folder"), tr("Name"), QLineEdit::Normal, {}, &ok));
      if (ok && !n.isEmpty() && !QDir(in).mkdir(n)) QMessageBox::warning(this, tr("New folder"), tr("%1 could not be made. There may be one with that name.").arg(n));
    });
    if (!path.isEmpty()) {
      m->addAction(tr("Rename..."), this, [this, f] { renameFile(f); });
      m->addAction(tr("Move to the trash..."), this, [this, f] { trashFile(f); });
    }
    m->addAction(tr("Show in folder"), this, [f, path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path.isEmpty() ? f.absoluteFilePath() : f.absolutePath())); });
    if (!path.isEmpty() && f.isFile() && QDir::match(kAudio, f.fileName())) m->addAction(tr("Import to the pool"), this, [this, f] { s_->poolAudio(f.absoluteFilePath()); });
    m->addSeparator();
    if (!path.isEmpty() && f.isDir()) m->addAction(tr("Open as the top folder"), this, [this, in] { go(in); });
    m->addAction(tr("Go up"), this, [this] { QDir d(dir_); if (d.cdUp()) go(d.absolutePath()); })->setEnabled(!QDir(dir_).isRoot());
    m->popup(at);
  }
  static QString fileName(QString n) {
    for (QChar& c : n) if (c.unicode() < 32 || QStringLiteral("/\\:*?\"<>|").contains(c)) c = '-';
    n = n.trimmed();
    return n.startsWith('.') ? QString() : n;
  }
  static QString real(const QFileInfo& f) { const QString c = f.canonicalFilePath(); return c.isEmpty() ? f.absoluteFilePath() : c; }  // the same file through any link
  static bool inside(const QFileInfo& x, const QFileInfo& f) {  // x is f or lies in it, whether as it is or by a path that goes through it
    const QString to = real(f);
    if (real(x).startsWith(to + '/')) return true;
    for (QString a = QDir::cleanPath(x.absoluteFilePath());;) {
      if (real(QFileInfo(a)) == to) return true;
      const QString up = QFileInfo(a).absolutePath();
      if (up == a) return false;
      a = up;
    }
  }
  std::vector<std::string> usedIn(const QFileInfo& f) const {  // sources of the session that are this file or lie in this folder
    std::vector<std::string> v;
    for (const json& x : jx::arr(jx::at(p(), "pool"), "sources")) if (inside(QFileInfo(s_->absPath(jx::s(x, "path"))), f)) v.push_back(jx::s(x, "id"));
    return v;
  }
  bool holdsSession(const QFileInfo& f) {  // a folder that cannot go away under the open session
    const QString root = jx::q(p(), "root");
    if (!f.isDir() || (usedIn(f).empty() && !inside(QFileInfo(s_->mediaDir()), f) && (root.isEmpty() || !inside(QFileInfo(root), f)))) return false;
    QMessageBox::warning(this, f.fileName(), tr("Files of the open session are in this folder. It was left as it is."));
    return true;
  }
  void renameFile(const QFileInfo& f) {
    if (holdsSession(f)) return;
    const bool dir = f.isDir();
    const QString was = dir ? f.fileName() : f.completeBaseName();
    bool ok; const QString n = fileName(QInputDialog::getText(this, tr("Rename"), tr("Name"), QLineEdit::Normal, was, &ok));
    if (!ok || n.isEmpty() || n == was) return;
    if (const auto ids = usedIn(f); !ids.empty()) {
      renameMedia(ids[0], f.absoluteFilePath(), n);
      emit s_->message(tr("The session uses this file, so the one with the old name stays too"));
    } else if (const QString to = f.absolutePath() + '/' + n + (dir || f.suffix().isEmpty() ? QString() : '.' + f.suffix()); QFileInfo::exists(to) || !QFile::rename(f.absoluteFilePath(), to))
      QMessageBox::warning(this, tr("Rename"), QFileInfo::exists(to) ? tr("%1 already exists.").arg(QFileInfo(to).fileName()) : tr("%1 could not be renamed.").arg(f.fileName()));
    search();
  }
  void trashFile(const QFileInfo& f) {
    if (holdsSession(f)) return;
    const QString path = QDir::toNativeSeparators(f.absoluteFilePath());
    if (QMessageBox::question(this, tr("Move to the trash"), (usedIn(f).empty() ? QString() : tr("Events of this session use this file and will be silent. ")) + (f.isDir() ? tr("Move the folder %1 and everything in it to the trash?") : tr("Move %1 to the trash?")).arg(path), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (!QFile::moveToTrash(f.absoluteFilePath())) QMessageBox::warning(this, tr("Move to the trash"), tr("%1 could not be moved to the trash. Nothing was changed.").arg(path));
    else emit s_->message(tr("%1 is in the trash").arg(f.fileName()));
    search();
  }
  const json& p() const { return s_->p(); }
  // The file gets a second name and the session uses it. The first one stays, because undo, saved versions and the
  // session as it was last saved still ask for it; a hard link takes no space, and where there are none it is a copy.
  void renameMedia(const std::string& id, const QString& file, QString n) {
    for (QChar& c : n) if (c.unicode() < 32 || QStringLiteral("/\\:*?\"<>|").contains(c)) c = '-';
    const QFileInfo was(file);
    if (n == was.completeBaseName() || n.startsWith('.')) return;
    const QString to = was.absolutePath() + '/' + n + '.' + was.suffix();
    if (QFile::exists(to)) { QMessageBox::warning(this, tr("Rename file"), tr("%1 already exists.").arg(QFileInfo(to).fileName())); return; }
    std::error_code e;
    std::filesystem::create_hard_link(file.toStdU16String(), to.toStdU16String(), e);
    if (e && !QFile::copy(file, to)) { QMessageBox::warning(this, tr("Rename file"), tr("Cannot write %1").arg(to)); return; }
    s_->ctx->doc->edit(tr("Rename file"), [&](json& p) {
      for (json& x : jx::arr(p["pool"], "sources")) if (jx::s(x, "id") == id) { const QString old = jx::q(x, "path"); const int cut = int(old.lastIndexOf('/')) + 1; x["path"] = (old.left(cut) + QFileInfo(to).fileName()).toStdString(); x["name"] = n.toStdString(); }
    });
  }
  QString chosen() const {
    if (!found_->isHidden()) return found_->currentItem() ? found_->currentItem()->toolTip(0) : QString();
    const QModelIndex i = tree_->currentIndex();
    return i.isValid() && !fs_->isDir(i) ? fs_->filePath(i) : QString();
  }
  void hear(const QString& file) {  // empty: stop
    ended_.stop();
    const bool audio = QDir::match(kAudio, QFileInfo(file).fileName());
    hear_->setChecked(audio);
    where2_->setEnabled(audio);
    if (!audio) where2_->setValue(0);
    heard_ = audio ? file : QString();
    double own = 0;  // the tempo of the file, when it is known
    if (audio && step_->isChecked()) {
      for (const json& x : jx::arr(jx::at(s_->p(), "pool"), "sources")) if (s_->absPath(jx::s(x, "path")) == file) own = jx::d(x, "bpm");
      if (own <= 0) own = ops::tempoInName(QFileInfo(file).fileName());
    }
    const bool loop = loop_->isChecked();
    const json ask = {{"op", "preview"}, {"gain", loudness()}, {"loop", loop}, {"bpm", s_->tm().bpm(s_->playing ? s_->posQn : s_->ctx->cursorQn)}, {"fileBpm", own}, {"path", heard_.toStdString()}};
    const int turn = ++*turn_;
    auto* engine = &s_->ctx->engine->engine();
    QPointer<Browser> self(this);
    QThreadPool::globalInstance()->start([=, latest = turn_, path = heard_.toStdString()] {
      static std::mutex order;  // one at a time, and only the newest choice: a slow file must not replace a later one
      const std::lock_guard lock(order);
      if (turn != *latest) return;
      const json r = json::parse(engine->command(ask.dump()), nullptr, false);
      QMetaObject::invokeMethod(qApp, [=] {
        if (!self || turn != *latest || path.empty()) return;
        if (jx::b(r, "ok")) { self->length_ = jx::d(r, "seconds"); if (!loop) self->ended_.start(int(self->length_ * 1000) + 100); }
        else { self->hear_->setChecked(false); emit self->s_->message(tr("Cannot play this file: %1").arg(jx::q(r, "error"))); }
      });
    });
  }
  double loudness() const { return loud_->value() <= loud_->minimum() ? 0 : std::pow(10, loud_->value() / 20.0); }
  QPushButton* hear_ = nullptr;
  QSlider *where2_ = nullptr, *loud_ = nullptr;
  QCheckBox *step_ = nullptr, *loop_ = nullptr;
  QString heard_;
  double length_ = 0;
  QTimer ended_;
  std::shared_ptr<std::atomic<int>> turn_ = std::make_shared<std::atomic<int>>(0);
  void go(const QString& d) {
    dir_ = QDir(d).exists() ? d : QDir::homePath();
    QSettings().setValue("browserDir", dir_);
    fs_->setRootPath(dir_);
    tree_->setRootIndex(fs_->index(dir_));
    where_->setText(QDir(dir_).dirName());
    where_->setToolTip(dir_);
  }
  void use(const QString& f) { if (kAudio.contains("*." + QFileInfo(f).suffix().toLower())) s_->importAudio({f}, {}, s_->ctx->cursorQn); else if (s_->openFile) s_->openFile(f); }
  void search() {
    const QString t = find_->text().trimmed();
    for (ItemTree* k : {instruments_, effects_, pool_}) k->filter(t);
    const bool look = tabs_->currentIndex() == 2 && t.size() > 1;
    tree_->setVisible(!look);
    found_->setVisible(look);
    if (!look) return;
    found_->clear();
    int seen = 0;  // ponytail: capped synchronous walk; index in the background if people search whole disks
    for (QDirIterator it(dir_, kAudio + QStringList{"*.mid", "*.midi"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext() && ++seen < 20000 && found_->topLevelItemCount() < 300;) {
      it.next();
      if (!it.fileName().contains(t, Qt::CaseInsensitive)) continue;
      auto* i = new QTreeWidgetItem(found_, {it.fileName()});
      i->setToolTip(0, it.filePath());
    }
  }
  void fillPlugins() {
    const json r = json::parse(s_->ctx->engine->engine().command(R"({"op":"listProcessors"})"), nullptr, false);
    for (ItemTree* t : {instruments_, effects_}) t->clear();
    QMap<QString, QTreeWidgetItem*> groups;
    const QStringList hidden = ui::hiddenPlugins();
    for (const json& p : jx::arr(r, "processors")) {
      const bool out = hidden.contains(jx::q(p, "id"));
      if (out && !showHidden_) continue;
      const bool inst = jx::b(p, "instrument"), vst = jx::s(p, "id").rfind("vst3:", 0) == 0;
      const QString cat = inst ? (vst ? tr("Plug-ins") : tr("Built in")) : jx::q(p, "category", "Other");
      const QString key = (inst ? "i" : "e") + cat;
      if (!groups.contains(key)) { auto* g = new QTreeWidgetItem(inst ? instruments_ : effects_, {cat}); g->setFlags(Qt::ItemIsEnabled); g->setExpanded(inst); groups[key] = g; }
      auto* i = new QTreeWidgetItem(groups[key], {jx::q(p, "name")});
      i->setIcon(0, icon(inst ? "instrument" : "effect"));
      if (out) i->setForeground(0, theme::dim);
      i->setData(0, Qt::UserRole, QString::fromStdString(json{{"type", "plugin"}, {"id", jx::s(p, "id")}, {"name", jx::s(p, "name")}, {"instrument", inst}, {"format", vst ? "VST3" : "BUILTIN"}}.dump()));
    }
    for (ItemTree* t : {instruments_, effects_}) t->sortItems(0, Qt::AscendingOrder);
    // on top, in this order: what was marked, and what was used last
    int place = 0;
    for (const auto& [title, key] : {std::pair{tr("Favourites"), "favourites"}, {tr("Recent"), "recentPlugins"}}) {
      const QStringList ids = QSettings().value(key).toStringList();
      for (ItemTree* t : {instruments_, effects_}) {
        auto* g = new QTreeWidgetItem({title});
        g->setFlags(Qt::ItemIsEnabled);
        for (const QString& id : ids) for (int i = place; i < t->topLevelItemCount(); ++i) for (int k = 0; k < t->topLevelItem(i)->childCount(); ++k)
          if (QTreeWidgetItem* x = t->topLevelItem(i)->child(k); jx::q(json::parse(x->data(0, Qt::UserRole).toString().toStdString(), nullptr, false), "id") == id && g->childCount() < 10 + 1000 * !place) g->addChild(x->clone());
        t->insertTopLevelItem(place, g);
        g->setExpanded(true);
        g->setHidden(!g->childCount());
      }
      ++place;
    }
    search();
  }
  void used() {  // new inserts, wherever they were added, are the ones used last
    QSet<QString> now;
    QStringList fresh;
    auto look = [&](const json& t) { for (const json& x : jx::arr(jx::at(t, "fx"), "slots")) { const QString id = jx::q(x, "id"); now.insert(id); if (!slots_.contains(id)) fresh << jx::q(x, "pluginId"); } };
    look(jx::at(s_->p(), "master"));
    for (const json& t : jx::arr(s_->p(), "tracks")) look(t);
    slots_ = std::move(now);
    if (fresh.isEmpty() || s_->ctx->doc->historic()) return;
    QStringList l = QSettings().value("recentPlugins").toStringList();
    const QStringList was = l;
    for (const QString& id : fresh) { l.removeAll(id); l.prepend(id); }
    if (l == was) return;
    QSettings().setValue("recentPlugins", l.mid(0, 40));  // ten of each kind are shown
    fillPlugins();
  }
  void showInPool() {  // the file of the event that is selected
    if (s_->ctx->clips.size() != 1) return;
    const json* c = ops::findClip(s_->p(), s_->ctx->clips.begin()->toStdString());
    const json* t = c && !ops::isMidi(*c) ? ops::activeTake(*c) : nullptr;
    const QString id = t ? jx::q(jx::at(*t, "source"), "mediaId") : QString();
    if (!id.isEmpty()) for (int i = 0; i < pool_->topLevelItemCount(); ++i) if (auto* x = pool_->topLevelItem(i); x->data(0, Qt::UserRole + 1).toString() == id) { pool_->setCurrentItem(x); pool_->scrollToItem(x); return; }
  }
  void fillPool() {
    const json& src = jx::arr(jx::at(s_->p(), "pool"), "sources");
    if (src == poolSeen_) return;
    poolSeen_ = src;
    pool_->clear();
    for (const json& x : src) {
      const QString path = s_->absPath(jx::s(x, "path"));
      const bool there = QFileInfo(path).isReadable();
      auto* i = new QTreeWidgetItem(pool_, {(jx::q(x, "name").isEmpty() ? QFileInfo(path).fileName() : jx::q(x, "name")) + (there ? QString() : tr("  (missing)"))});
      i->setIcon(0, icon("audio"));
      i->setToolTip(0, Qt::mightBeRichText(path) ? "<span>" + path.toHtmlEscaped() + "</span>" : path);
      i->setData(0, Qt::UserRole, QString::fromStdString(json{{"type", "source"}, {"id", jx::s(x, "id")}}.dump()));
      i->setData(0, Qt::UserRole + 1, jx::q(x, "id"));
    }
  }

  ArrangeState* s_;
  bool showHidden_ = false;
  QLineEdit* find_;
  QTabWidget* tabs_;
  ItemTree *instruments_, *effects_, *pool_;
  QFileSystemModel* fs_;
  QTreeView* tree_;
  QTreeWidget* found_;
  QLabel* where_;
  QString dir_;
  json poolSeen_;
  QSet<QString> slots_;
};
}  // namespace
QWidget* createBrowser(ArrangeState* s, QWidget* parent) { return new Browser(s, parent); }
}  // namespace tram::shell
