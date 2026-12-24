#include "plugin_scanner.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <nlohmann/json.hpp>
#include "sonora/processor_registry.h"

namespace tram {
using json = nlohmann::json;
namespace {
// Changes whenever any file of the bundle does.
qint64 stampOf(const QString& path) {
  const QFileInfo top(path);
  qint64 t = top.lastModified().toMSecsSinceEpoch(), size = top.isDir() ? 0 : top.size();
  if (top.isDir())
    for (QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
      it.next();
      t = std::max(t, it.fileInfo().lastModified().toMSecsSinceEpoch());
      size += it.fileInfo().size();
    }
  return t ^ (size << 20);
}

std::vector<pro::PluginInfo> parse(const json& classes, const std::string& path) {
  std::vector<pro::PluginInfo> v;
  for (const auto& c : classes)
    v.push_back({path, c.value("name", ""), c.value("vendor", ""), c.value("category", ""), c.value("uid", ""), c.value("instrument", false)});
  return v;
}

QString scannerExe() {
#ifdef Q_OS_WIN
  const QString name = "tram_vst3scan.exe";
#else
  const QString name = "tram_vst3scan";
#endif
  return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}
}  // namespace

PluginScanner& PluginScanner::instance() {
  static PluginScanner* s = new PluginScanner;  // outlives QApplication and every engine
  return *s;
}

PluginScanner::PluginScanner() {
  if (auto* app = QCoreApplication::instance()) moveToThread(app->thread());
  kill_.moveToThread(thread());
  kill_.setSingleShot(true);
  connect(&kill_, &QTimer::timeout, this, [this] { timedOut_ = true; if (proc_) proc_->kill(); });
  cache_ = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath("vst3-cache.json");
  load();
}

QStringList PluginScanner::defaultDirs() {
  QStringList l;
  for (const auto& d : pro::defaultVst3Dirs()) l << QString::fromStdString(d);
  return l;
}

void PluginScanner::setCacheFile(const QString& path) { cache_ = path; load(); }

void PluginScanner::load() {
  QMap<QString, Entry> e;
  QFile f(cache_);
  if (f.open(QIODevice::ReadOnly)) {
    const json j = json::parse(f.readAll().toStdString(), nullptr, false);
    try {  // a damaged cache only costs a new scan
      if (j.is_object() && j.value("version", 0) == 1)
        for (const auto& p : j.at("modules")) {
          const std::string path = p.at("path");
          e[QString::fromStdString(path)] = {p.value("stamp", qint64(0)), parse(p.value("classes", json::array()), path), QString::fromStdString(p.value("blocked", ""))};
        }
    } catch (const json::exception&) { e.clear(); }
  }
  { std::lock_guard<std::mutex> l(mx_); entries_ = std::move(e); }
  publish();
}

bool PluginScanner::save() const {
  json mods = json::array();
  for (auto it = entries_.begin(); it != entries_.end(); ++it) {
    json classes = json::array();
    for (const auto& p : it->plugins) classes.push_back({{"uid", p.uid}, {"name", p.name}, {"vendor", p.vendor}, {"category", p.category}, {"instrument", p.instrument}});
    mods.push_back({{"path", it.key().toStdString()}, {"stamp", it->stamp}, {"classes", classes}, {"blocked", it->blocked.toStdString()}});
  }
  QDir().mkpath(QFileInfo(cache_).path());
  QSaveFile f(cache_);
  if (!f.open(QIODevice::WriteOnly)) return false;
  f.write(QByteArray::fromStdString(json{{"version", 1}, {"modules", mods}}.dump(1, ' ', false, json::error_handler_t::replace)));
  return f.commit();
}

// ponytail: edits the registry vector in place, on the UI thread; an offline render that starts a plugin at that very
// moment could read it half written. Scans are started by the user, renders are modal.
void PluginScanner::publish() {
  auto& reg = sonora::ProcessorRegistry::entries();
  reg.erase(std::remove_if(reg.begin(), reg.end(), [](auto& d) { return d.id.rfind("vst3:", 0) == 0; }), reg.end());
  for (const auto& p : plugins()) reg.push_back({"vst3:" + p.uid, p.category, p.name, p.instrument, nullptr});
}

std::vector<pro::PluginInfo> PluginScanner::plugins() const {
  std::lock_guard<std::mutex> l(mx_);
  std::vector<pro::PluginInfo> v;
  for (const auto& e : entries_)
    if (e.blocked.isEmpty())
      for (const auto& p : e.plugins)
        if (std::none_of(v.begin(), v.end(), [&](auto& q) { return q.uid == p.uid; })) v.push_back(p);
  return v;
}

std::optional<pro::PluginInfo> PluginScanner::find(const std::string& uid) const {
  for (auto& p : plugins()) if (p.uid == uid) return p;
  return {};
}

QMap<QString, QString> PluginScanner::blocked() const {
  std::lock_guard<std::mutex> l(mx_);
  QMap<QString, QString> m;
  for (auto it = entries_.begin(); it != entries_.end(); ++it) if (!it->blocked.isEmpty()) m[it.key()] = it->blocked;
  return m;
}

void PluginScanner::unblock(const QString& path) {
  { std::lock_guard<std::mutex> l(mx_); entries_.remove(path); }
  save();
}

void PluginScanner::scan(const QStringList& dirs) {
  if (scanning_) return;
  scanning_ = true;
  std::vector<std::string> d;
  for (const auto& s : dirs) d.push_back(s.toStdString());
  QStringList files;
  for (const auto& f : pro::findVst3Files(d)) files << QString::fromStdString(f);
  {
    std::lock_guard<std::mutex> l(mx_);
    for (const auto& k : entries_.keys()) if (!files.contains(k)) entries_.remove(k);
    queue_.clear();
    for (const auto& f : files) if (!entries_.contains(f) || entries_[f].stamp != stampOf(f)) queue_ << f;
  }
  count_ = (int)queue_.size();
  QMetaObject::invokeMethod(this, [this] { next(); }, Qt::QueuedConnection);
}

void PluginScanner::next() {
  if (queue_.isEmpty()) {
    save();
    publish();
    scanning_ = false;
    emit finished();
    return;
  }
  emit progress(queue_.first(), count_ - (int)queue_.size(), count_);
  timedOut_ = false;
  proc_ = new QProcess(this);
  proc_->setStandardInputFile(QProcess::nullDevice());
  connect(proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
    if (e != QProcess::FailedToStart) return;  // everything else also ends in finished()
    // Our own installation is broken: do not blame the plugins, leave them unscanned.
    qWarning("plugin scanner not found: %s", qPrintable(proc_->program()));
    kill_.stop();
    proc_->deleteLater();
    proc_ = nullptr;
    queue_.clear();
    next();
  });
  connect(proc_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
    kill_.stop();
    QString why;
    if (timedOut_) why = "did not answer in time";
    else if (st == QProcess::CrashExit) why = "crashed while it was being scanned";
    else if (code != 0) why = QString::fromUtf8(proc_->readAllStandardError()).trimmed().right(300);
    if (code != 0 && why.isEmpty()) why = "could not be loaded";
    probed(why);
  });
  kill_.start(timeoutMs);
  proc_->start(scannerExe(), {queue_.first()});
}

void PluginScanner::probed(const QString& reason) {
  const QString path = queue_.takeFirst();
  Entry e;
  e.stamp = stampOf(path);
  e.blocked = reason;
  for (const auto& line : proc_->readAllStandardOutput().split('\n'))
    if (line.startsWith("TRAMSCAN [")) {
      const json j = json::parse(line.mid(9).toStdString(), nullptr, false);
      if (j.is_array()) e.plugins = parse(j, path.toStdString());
    }
  // Slow to start but it did list its contents: probably a licence dialog, which the user can answer in the app.
  if (timedOut_ && !e.plugins.empty()) e.blocked.clear();
  proc_->deleteLater();
  proc_ = nullptr;
  { std::lock_guard<std::mutex> l(mx_); entries_[path] = e; }
  save();  // after each one: a killed session does not start over
  next();
}
}  // namespace tram
