#include "ui/arrange/ops.h"
#include "ui/mixer/plugin_editor.h"
#include "session.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>
#if __has_include("format/song.h")
#include "format/song.h"
#define TRAM_HAS_SONG 1
#endif

namespace tram::shell {
namespace {
struct Tpl { const char *id, *title, *info; };
constexpr Tpl kTemplates[] = {
  {"empty", "Empty session", "No tracks, 120 bpm, 4/4"},
  {"songwriter", "Songwriter", "Vocal, guitar and piano with a shared reverb"},
  {"band", "Band recording", "Drums in a folder, bass, two guitars, keys and vocals"},
  {"beats", "Beat making", "Drum machine, bass and lead synths, eight bars looped"},
  {"podcast", "Voice and podcast", "Two microphones and a music track, ruler in seconds"},
  {"mix", "Mixing stems", "Drum, bass, music and vocal buses, reverb and delay channels"}};
QString songSuffix(const QString& f) { return QFileInfo(f).suffix().toLower(); }
bool sameFile(const QString& a, const QString& b) {
  QFile x(a), y(b);
  if (x.size() != y.size() || !x.open(QIODevice::ReadOnly) || !y.open(QIODevice::ReadOnly)) return false;
  while (!x.atEnd()) if (x.read(1 << 20) != y.read(1 << 20)) return false;
  return true;
}
}  // namespace

QString Session::userTemplateFile(const QString& n) { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/templates/" + QString::fromLatin1(QUrl::toPercentEncoding(n, " ")) + ".json"; }
QStringList Session::userTemplates() {
  QStringList l;
  for (const QFileInfo& f : QFileInfo(userTemplateFile("x")).dir().entryInfoList({"*.json"}, QDir::Files | QDir::Hidden, QDir::Name)) l << QUrl::fromPercentEncoding(f.completeBaseName().toLatin1());
  return l;
}
bool Session::saveTemplate(const QString& name, QString* err) {
  if (beforeSave) beforeSave();
  json p = ctx_->doc->p();
  const json pool = jx::arr(jx::at(p, "pool"), "sources");
  const QString root = jx::q(p, "root");
  for (const char* k : {"root", "markers", "regions", "chords", "keyEvents", "loop", "punch"}) p.erase(k);
  if (p.contains("pool")) p["pool"]["sources"] = json::array();
  if (p.contains("extra")) for (const char* k : {"song", "lyrics", "recoveredAt"}) p["extra"].erase(k);
  auto clean = [](json& t) {
    ops::unfreeze(t);  // a frozen track is a rendering; the template wants the real one
    t["clips"] = json::array(); t.erase("lanes"); t["automation"] = json::array(); t["recArm"] = false; };
  if (p.contains("tracks")) for (json& t : p["tracks"]) clean(t);
  if (p.contains("master")) p["master"]["automation"] = json::array();
  const auto sounds = ops::mediaOf(jx::arr(p, "tracks"), "mediaId");  // of samplers and pads; the template finds them where they are now
  for (json x : pool) if (sounds.count(jx::s(x, "id"))) {
    if (const QString f = jx::q(x, "path"); !root.isEmpty() && !QDir::isAbsolutePath(f)) x["path"] = (root + '/' + f).toStdString();
    p["pool"]["sources"].push_back(std::move(x));
  }
  const QString file = userTemplateFile(name);
  QDir().mkpath(QFileInfo(file).path());
  QSaveFile f(file);
  const std::string text = p.dump(1);
  if (f.open(QIODevice::WriteOnly) && f.write(text.data(), qint64(text.size())) == qint64(text.size()) && f.commit()) return true;
  if (err) *err = f.errorString();
  return false;
}

QString Session::versionDir() const { return path.isEmpty() ? QString() : QFileInfo(path).absolutePath() + "/Versions/" + QFileInfo(path).completeBaseName(); }
QList<Session::Version> Session::versions() const {
  QList<Version> l;
  if (path.isEmpty()) return l;
  for (const QFileInfo& f : QDir(versionDir()).entryInfoList({"*.tram"}, QDir::Files, QDir::Name | QDir::Reversed)) {
    const QString b = f.completeBaseName();
    l << Version{f.absoluteFilePath(), QUrl::fromPercentEncoding(b.mid(20).toLatin1()), QDateTime::fromString(b.left(19), "yyyyMMdd-HHmmss-zzz")};
  }
  return l;
}
bool Session::saveVersion(const QString& name, QString* err) {
  if (path.isEmpty()) { if (err) *err = tr("Save the session first"); return false; }
  if (beforeSave) beforeSave();
  json p = ctx_->doc->p();
  p.erase("root");  // media stays where it is, next to the session
  const QString file = versionDir() + '/' + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz") + ' ' + QString::fromLatin1(QUrl::toPercentEncoding(name, " ")) + ".tram";
  QDir().mkpath(versionDir());
  QSaveFile f(file);
  const std::string text = p.dump(1, ' ', false, json::error_handler_t::replace);
  if (f.open(QIODevice::WriteOnly) && f.write(text.data(), qint64(text.size())) == qint64(text.size()) && f.commit()) return true;
  if (err) *err = f.errorString();
  return false;
}
bool Session::restoreVersion(const QString& file, QString* err) {
  if (path.isEmpty() || QFileInfo(file).absolutePath() != QFileInfo(versionDir()).absoluteFilePath()) { if (err) *err = tr("That version belongs to another session"); return false; }
  QFile f(file);
  if (!f.open(QIODevice::ReadOnly)) { if (err) *err = f.errorString(); return false; }
  json p = json::parse(f.readAll().toStdString(), nullptr, false);
  if (!p.is_object() || !jx::at(p, "tracks").is_array()) { if (err) *err = tr("The version is damaged"); return false; }
  ctx_->engine->engine().stopTransport();
  ctx_->doc->endMerge();
  ctx_->doc->edit(tr("Restore version"), [&](json& now) { for (const char* k : {"root", "name", "id"}) if (now.contains(k)) p[k] = now[k]; now = p; });
  ctx_->select({}, {});
  return true;
}

QStringList Session::templates() { QStringList l; for (const Tpl& t : kTemplates) l << t.id; return l; }
QString Session::templateTitle(const QString& id) { for (const Tpl& t : kTemplates) if (id == t.id) return tr(t.title); return id; }
QString Session::templateInfo(const QString& id) { for (const Tpl& t : kTemplates) if (id == t.id) return tr(t.info); return {}; }

json Session::templateProject(const QString& id) {
  if (id.startsWith("user:")) {
    QFile f(userTemplateFile(id.mid(5)));
    json t = f.open(QIODevice::ReadOnly) ? json::parse(f.readAll().toStdString(), nullptr, false) : json();
    return t.is_object() && t.contains("tracks") ? t : emptyProject();
  }
  json p = emptyProject();
  json& tracks = p["tracks"];
  auto add = [&](const char* kind, const char* name, const std::string& parent = {}, const char* plugin = nullptr) {
    json t = ops::newTrack(kind, name, int(tracks.size()));
    if (!parent.empty()) t["parentId"] = parent;
    if (plugin) { t["fx"]["slots"].push_back({{"id", newId("fx")}, {"pluginId", plugin}, {"name", name}, {"position", std::string(kind) == "INSTRUMENT" ? "INPUT" : "PRE_FADER"}, {"enabled", true}}); ui::startPreset(t["fx"]["slots"][0]); }
    tracks.push_back(t);
    return tracks.back()["id"].get<std::string>();
  };
  auto mono = [&](int ch) { tracks.back()["input"]["hw"] = {{"start", ch}, {"count", 1}}; tracks.back()["channels"] = 1; };
  auto sendTo = [&](const std::string& bus, double level) { for (json& t : tracks) if (t["kind"] == "AUDIO" || t["kind"] == "INSTRUMENT") t["sends"].push_back({{"id", newId("snd")}, {"targetTrackId", bus}, {"level", level}}); };
  if (id == "songwriter") { add("AUDIO", "Vocal"); mono(0); add("AUDIO", "Guitar"); mono(1); add("INSTRUMENT", "Piano", {}, "sonora.piano"); sendTo(add("AUX", "Room", {}, "sonora.reverb"), .15); }
  if (id == "band") {
    const auto f = add("FOLDER", "Drums");
    int ch = 0;
    for (const char* n : {"Kick", "Snare", "Toms", "Overheads"}) { add("AUDIO", n, f); mono(ch++); }
    for (const char* n : {"Bass", "Guitar left", "Guitar right", "Keys", "Lead vocal", "Backing vocal"}) { add("AUDIO", n); mono(ch++); }
    tracks[6]["pan"] = -.6; tracks[7]["pan"] = .6;
    sendTo(add("AUX", "Hall", {}, "sonora.reverb"), .1);
  }
  if (id == "beats") { add("INSTRUMENT", "Drum pads", {}, "sonora.drums"); add("INSTRUMENT", "Bass", {}, "sonora.synth"); add("INSTRUMENT", "Lead", {}, "sonora.fm"); add("AUX", "Echo", {}, "sonora.delay"); p["tempoMap"]["tempi"][0]["bpm"] = 92.0; p["loop"] = {{"start", 0.0}, {"end", 32.0}, {"enabled", true}, {"timeBase", "BEATS"}}; }
  if (id == "podcast") { add("AUDIO", "Host", {}, "sonora.comp"); mono(0); add("AUDIO", "Guest", {}, "sonora.comp"); mono(1); add("AUDIO", "Music"); p["extra"]["rulerSeconds"] = true; }
  if (id == "mix") { for (const char* n : {"Drums", "Bass", "Music", "Vocals"}) add("BUS", n); add("AUX", "Reverb", {}, "sonora.reverb"); add("AUX", "Delay", {}, "sonora.delay"); }
  return p;
}

QString Session::recoveryDir() {
  const QString d = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/recovery";
  QDir().mkpath(d);
  return d;
}

Session::Session(AppContext* c, QObject* parent) : QObject(parent), ctx_(c), id_(QUuid::createUuid().toString(QUuid::Id128).left(12)) {
  lock_ = std::make_unique<QLockFile>(recoveryDir() + '/' + id_ + ".lock");
  lock_->setStaleLockTime(0);  // only a dead owner frees it
  lock_->tryLock(0);
  connect(&timer_, &QTimer::timeout, this, &Session::autosave);
}
Session::~Session() { if (lock_) lock_->unlock(); }
void Session::setAutosave(int s) { if (s > 0) timer_.start(s * 1000); else timer_.stop(); }

void Session::adopt(json p, const QString& file) {
  path = file;
  if (!path.isEmpty()) p["root"] = QFileInfo(path).absolutePath().toStdString();
  else if (jx::s(p, "root").empty()) {  // takes recorded before the first save live here and are copied on save
    p["root"] = freshRoot().toStdString();
  }
  autosaved_ = nullptr;
  ctx_->engine->engine().stopTransport();
  ctx_->doc->reset(std::move(p));
  ctx_->select({}, {});
  ctx_->cursorQn = 0;
  emit opened();
}

QString Session::freshRoot() { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Unsaved/" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"); }
void Session::openImported(json p) { closeClean(); adopt(std::move(p), {}); }
void Session::create(const QString& t) { closeClean(); adopt(templateProject(t), {}); }

json Session::read(const QString& file, QStringList* warn, QString* err) {
  const QString f = QFileInfo(file).absoluteFilePath();
  json p;
  if (songSuffix(f) == "song") {
#ifdef TRAM_HAS_SONG
    try { SongImport s = readSong(f); p = std::move(s.project); *warn = s.warnings; }
    catch (const std::exception& e) { if (err) *err = QString::fromUtf8(e.what()); return nullptr; }
#else
    if (err) *err = tr("This build cannot read .song files");
    return nullptr;
#endif
  } else {
    QFile in(f);
    if (!in.open(QIODevice::ReadOnly)) { if (err) *err = in.errorString(); return nullptr; }
    p = json::parse(in.readAll().toStdString(), nullptr, false);
    if (!p.is_object() || !jx::at(p, "tracks").is_array()) { if (err) *err = tr("Not an OpenStudio session, or the file is damaged"); return nullptr; }
    if (jx::i(p, "schemaVersion", 1) > 1) *warn << tr("The session was written by a newer version; anything unknown is kept as it is");
  }
  p["root"] = QFileInfo(f).absolutePath().toStdString();
  return p;
}
bool Session::open(const QString& file, QString* err) {
  const QString f = QFileInfo(file).absoluteFilePath();
  QStringList warn;
  json p = read(f, &warn, err);
  if (p.is_null()) return false;
  closeClean();
  adopt(std::move(p), f);
  remember(f);
  if (!warn.isEmpty()) emit warnings(warn);
  return true;
}

bool Session::save(const QString& file, QString* err) {
  const QString f = QFileInfo(file).absoluteFilePath(), dir = QFileInfo(f).absolutePath();
  if (beforeSave) beforeSave();
  if (!QDir().mkpath(dir)) { if (err) *err = tr("Cannot create %1").arg(dir); return false; }
  return songSuffix(f) == "song" ? saveSongFile(f, err) : saveOwn(f, dir, err);
}

// Not everything fits in a .song, so writing one never replaces the project file: the session counts as saved only if
// it lives in that .song and nothing was left out.
bool Session::saveSongFile(const QString& f, QString* err) {
#ifdef TRAM_HAS_SONG
  SongSaved r;
  try { r = saveSong(ctx_->doc->p(), f); }
  catch (const std::exception& e) { if (err) *err = QString::fromUtf8(e.what()); return false; }
  ctx_->doc->edit(tr("Save"), [&](json& d) { jx::obj(d, "extra")["song"] = r.link; });  // lets the next save patch the archive
  if (path.isEmpty() || songSuffix(path) == "song") path = f;
  if (path == f && r.warnings.isEmpty()) { ctx_->doc->markSaved(); closeClean(); }
  remember(f);
  emit saved();
  if (!r.warnings.isEmpty()) emit warnings(r.warnings);
  return true;
#else
  if (err) *err = tr("This build cannot write .song files");
  return false;
#endif
}

bool Session::saveOwn(const QString& f, const QString& dir, QString* err) {
  json p = ctx_->doc->p();
  const QString root = jx::q(p, "root"), was = versionDir();
  auto relocate = [&](json& p) {  // relative media travels with the session
    if (root.isEmpty() || QDir(root) == QDir(dir)) return true;
    for (json& s : jx::arr(jx::obj(p, "pool"), "sources")) {
      const QString rel = jx::q(s, "path"), from = root + '/' + rel;
      if (rel.isEmpty() || QDir::isAbsolutePath(rel) || !QFile::exists(from)) continue;
      const QFileInfo ri(rel);
      QString to = rel;  // another session's file may already have this name
      for (int n = 2; QFile::exists(dir + '/' + to) && !sameFile(from, dir + '/' + to); ++n) to = QDir::cleanPath(ri.path() + '/' + ri.completeBaseName() + '-' + QString::number(n) + '.' + ri.suffix());
      QDir().mkpath(QFileInfo(dir + '/' + to).absolutePath());
      if (!QFile::exists(dir + '/' + to) && !QFile::copy(from, dir + '/' + to)) { if (err) *err = tr("Cannot copy %1 to the session folder").arg(rel); return false; }
      if (to != rel) s["path"] = to.toStdString();
    }
    return true;
  };
  if (!relocate(p)) return false;
  p["root"] = dir.toStdString();
  p["name"] = QFileInfo(f).completeBaseName().toStdString();
  json out = p;
  out.erase("root");
  out["modifiedAt"] = QDateTime::currentMSecsSinceEpoch();
  out["appVersion"] = QCoreApplication::applicationVersion().toStdString();
  const std::string text = out.dump(1, ' ', false, json::error_handler_t::replace);
  QSaveFile o(f);  // replaces the old file only once everything is on disk
  if (!o.open(QIODevice::WriteOnly) || o.write(text.data(), qint64(text.size())) != qint64(text.size()) || !o.commit()) { if (err) *err = o.errorString(); return false; }
  ctx_->doc->edit(tr("Save"), [&](json& d) { d = std::move(p); });
  path = f;
  ctx_->doc->markSaved();
  closeClean();
  remember(f);
  // The versions already in the target's folder belong to the session that was just replaced: they are kept, but apart.
  if (const QString now = versionDir(); now != was && QDir(now).exists() && QDir(now).canonicalPath() != QDir(was.isEmpty() ? QStringLiteral("/nowhere") : was).canonicalPath()) {
    const QString apart = now + tr(" (replaced %1)").arg(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"));
    if (!QDir(now).entryList({"*.tram"}, QDir::Files).isEmpty()) emit warnings({QDir().rename(now, apart) ? tr("The versions of the replaced session are now in %1").arg(apart) : tr("The versions of the replaced session could not be moved and are listed together with this one's")});
  }
  if (const QString now = versionDir(); !was.isEmpty() && now != was && QDir(was).exists()) {  // so do its versions
    QStringList lost;
    QDir().mkpath(now);
    for (const QFileInfo& v : QDir(was).entryInfoList({"*.tram"}, QDir::Files)) {
      const QString to = now + '/' + v.fileName();
      if (QFile::exists(to)) continue;
      QFile in(v.absoluteFilePath());
      json old = in.open(QIODevice::ReadOnly) ? json::parse(in.readAll().toStdString(), nullptr, false) : json();
      const bool moved = old.is_object() && relocate(old);
      if (err) err->clear();
      QSaveFile copy(to);
      const std::string body = moved ? old.dump(1, ' ', false, json::error_handler_t::replace) : std::string();
      if (!moved || !copy.open(QIODevice::WriteOnly) || copy.write(body.data(), qint64(body.size())) != qint64(body.size()) || !copy.commit()) lost << v.fileName();
    }
    if (!lost.isEmpty()) emit warnings({tr("These versions stay only with the old session file: %1").arg(lost.join(", "))});
  }
  emit saved();
  return true;
}

QStringList Session::pinned() { return QSettings().value("pinned").toStringList(); }
void Session::pin(const QString& f, bool on) {
  QStringList l = pinned();
  l.removeAll(f);
  if (on) l << f;
  QSettings().setValue("pinned", l);
}
QStringList Session::recent() {
  QStringList l = pinned();
  for (const QString& f : QSettings().value("recent").toStringList()) if (!l.contains(f)) l << f;
  l.removeIf([](const QString& f) { return !QFile::exists(f); });
  return l;
}
void Session::remember(const QString& f) {
  QStringList l = QSettings().value("recent").toStringList();
  l.removeAll(f);
  l.prepend(f);
  QSettings().setValue("recent", QStringList(l.mid(0, 20)));
}

bool Session::autosave() {
  if (!ctx_->doc->dirty() || ctx_->doc->p() == autosaved_) return false;
  const json out = {{"path", path.toStdString()}, {"savedAt", QDateTime::currentMSecsSinceEpoch()}, {"project", ctx_->doc->p()}};
  QSaveFile f(recoveryDir() + '/' + id_ + ".json");
  const std::string t = out.dump(-1, ' ', false, json::error_handler_t::replace);
  if (!f.open(QIODevice::WriteOnly) || f.write(t.data(), qint64(t.size())) != qint64(t.size()) || !f.commit()) { emit warnings({tr("Autosave failed: %1").arg(f.errorString())}); return false; }
  autosaved_ = ctx_->doc->p();
  return true;
}
void Session::closeClean() { QFile::remove(recoveryDir() + '/' + id_ + ".json"); autosaved_ = nullptr; }

QList<Recovery> Session::recoveries() {
  QList<Recovery> l;
  for (const QFileInfo& f : QDir(recoveryDir()).entryInfoList({"*.json"}, QDir::Files, QDir::Time)) {
    QLockFile k(f.absolutePath() + '/' + f.completeBaseName() + ".lock");
    k.setStaleLockTime(0);
    if (!k.tryLock(0)) continue;  // its owner is alive
    k.unlock();
    QFile in(f.absoluteFilePath());
    if (!in.open(QIODevice::ReadOnly)) continue;
    const json j = json::parse(in.readAll().toStdString(), nullptr, false);
    if (!j.is_object() || !jx::at(j, "project").is_object()) continue;
    const QString path = jx::q(j, "path");
    l.push_back({f.absoluteFilePath(), path, path.isEmpty() ? jx::q(j["project"], "name", "Untitled") : QFileInfo(path).completeBaseName(), QDateTime::fromMSecsSinceEpoch(qint64(jx::d(j, "savedAt")))});
  }
  return l;
}
bool Session::recover(const Recovery& r, QString* err) {
  QFile in(r.file);
  if (!in.open(QIODevice::ReadOnly)) { if (err) *err = in.errorString(); return false; }
  json j = json::parse(in.readAll().toStdString(), nullptr, false);
  if (!j.is_object() || !jx::at(jx::at(j, "project"), "tracks").is_array()) { if (err) *err = tr("The recovery file is damaged"); return false; }
  closeClean();
  adopt(std::move(j["project"]), r.path);
  ctx_->doc->edit(tr("Recovered session"), [](json& p) { jx::obj(p, "extra")["recoveredAt"] = QDateTime::currentMSecsSinceEpoch(); });  // stays unsaved until the user decides
  autosave();  // our own copy first, only then drop the old one
  discard(r);
  return true;
}
void Session::discard(const Recovery& r) { QFile::remove(r.file); }
}  // namespace tram::shell
