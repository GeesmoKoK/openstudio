// Live playing: exact jumps in the engine, the setlist, the director, the web server and the menu of sound cards.
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include "../engine/core/audio_file.h"
#include "core/app_context.h"
#include "live/director.h"
#include "live/server.h"
#include "ui/shell/audio_menu.h"
#include "ui/shell/live_ui.h"
#include "ui/shell/main_window.h"
#include "ui/shell/song_prep.h"
#include "sonora/engine_api.h"
#include "ui/arrange/ops.h"

using namespace tram;
static std::atomic<int> fails = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++fails; } } while (0)

// A file whose samples say where they are: at frame i the left side is i / 2^20
static void ruler(const QString& path, int frames) {
  sonora::WriterSpec ws;
  ws.format = sonora::FileFormat::Wav; ws.channels = 2; ws.sampleRate = 48000; ws.bits = 32;
  std::string e;
  auto w = sonora::createAudioWriter(path.toStdString(), ws, &e);
  std::vector<float> x(size_t(frames) * 2);
  for (int i = 0; i < frames; ++i) x[size_t(i) * 2] = x[size_t(i) * 2 + 1] = float(i) / float(1 << 20);
  CHECK(w && w->write(x.data(), size_t(frames)) && w->close());
}
static json session(const QString& file, int tracks, double seconds) {
  json p = emptyProject();
  p["pool"]["sources"] = json::array({json{{"id", "s"}, {"name", "s"}, {"path", file.toStdString()}, {"sampleRate", 48000}, {"lengthFrames", int(seconds * 48000)}, {"channels", 2}}});
  for (int i = 0; i < tracks; ++i) {
    json t = ops::newTrack("AUDIO", QString::number(i), 0);
    t["input"] = {{"kind", "NONE"}};
    if (i) t["volume"] = 0.;
    t["clips"].push_back(ops::newAudioClip("s", 0, seconds, "s"));
    p["tracks"].push_back(t);
  }
  return p;
}
static void jumps() {
  QTemporaryDir dir;
  const QString f = dir.filePath("r.wav");
  ruler(f, 20 * 48000);
  for (const bool live : {false, true}) {
    sonora::Engine e;
    e.setOfflineMode(!live);
    e.prepare(48000, 256);
    std::string err;
    CHECK(e.loadProjectJson(session(f, live ? 12 : 1, 20).dump(), &err));
    std::vector<float> l(256), r(256), all;
    float* out[2] = {l.data(), r.data()};
    auto next = std::chrono::steady_clock::now();
    auto run = [&](double seconds) {
      for (int n = int(seconds * 48000 / 256); n > 0; --n) {
        e.processBlock(nullptr, 0, out, 2, 256);
        all.insert(all.end(), l.begin(), l.end());
        if (live) { next = std::max(next + std::chrono::microseconds(5333), std::chrono::steady_clock::now() - std::chrono::milliseconds(20)); std::this_thread::sleep_until(next); }
      }
    };
    auto cmd = [&](json c) { CHECK(json::parse(e.command(c.dump()))["ok"] == true); };
    auto where = [&](size_t i) { return qint64(std::llround(double(all[i]) * (1 << 20))); };
    // The places where the song does not go on: {after this frame, goes to}
    auto seams = [&] { std::vector<std::pair<qint64, qint64>> v; for (size_t i = 1; i < all.size(); ++i) if (where(i) != where(i - 1) + 1 && where(i) + where(i - 1)) v.push_back({where(i - 1), where(i)}); return v; };
    using Seams = std::vector<std::pair<qint64, qint64>>;
    e.play(); run(.4); all.clear();
    cmd({{"op", "setJump"}, {"at", 1.}, {"to", 3.}});                  // forwards, once
    run(1.);
    CHECK(seams() == Seams({{47999, 144000}}));
    cmd({{"op", "setJump"}, {"at", 4.}, {"to", 3.5}, {"repeat", true}});  // round and round
    run(1.9);
    all.erase(all.begin(), all.begin() + 48000);
    CHECK(seams() == Seams({{191999, 168000}, {191999, 168000}}) || seams() == Seams({{191999, 168000}, {191999, 168000}, {191999, 168000}}));
    cmd({{"op", "setJump"}, {"enabled", false}});                      // and on
    all.clear(); run(1.);
    CHECK(seams().size() <= 1 && where(all.size() - 1) > 192000);
    // Asked for too late to be read ahead: a short silence, nothing else
    e.seekSeconds(5); run(.5); all.clear();
    const double now = e.positionSeconds();
    cmd({{"op", "setJump"}, {"at", now + .05}, {"to", 10.}});
    run(.5);
    CHECK(where(all.size() - 1) > 480000 && where(all.size() - 1) < 480000 + 24000);
    size_t gap = 0;
    for (size_t i = 1; i < all.size(); ++i) gap += where(i) == 0;
    if (live) std::printf("late jump of 12 tracks: %.1f ms of silence\n", double(gap) / 48);
    CHECK(gap < 9600);
    // At once
    all.clear();
    cmd({{"op", "go"}, {"seconds", 2.}});
    run(.4);
    gap = 0;
    for (float x : all) gap += x == 0;
    if (live) std::printf("move at once: %.1f ms of silence\n", double(gap) / 48);
    CHECK(gap < 9600 && where(all.size() - 1) > 96000 && where(all.size() - 1) < 96000 + 20000);
    // A stop after a jump back still stops
    cmd({{"op", "setStopAt"}, {"seconds", 3.}});
    cmd({{"op", "setJump"}, {"at", 2.8}, {"to", 2.6}});
    run(1.4);
    CHECK(!e.isPlaying() && std::abs(e.positionSeconds() - 3) < 1e-6);
  }
}

// A prepared song: `bars` bars of `num`/4 at `bpm`, sections of two bars, one file of its own for each track
struct Stem { const char *bus, *name; double volume = 1; bool stereo = false; };
static json prepared(const QString& root, const QString& title, double bpm, int num, int bars, const std::vector<Stem>& stems) {
  QDir().mkpath(root + "/Media");
  const double seconds = bars * num * 60 / bpm;
  json p = emptyProject();
  p["root"] = root.toStdString();
  p["tempoMap"] = {{"tempi", json::array({json{{"qn", 0.}, {"bpm", bpm}}})}, {"timeSigs", json::array({json{{"bar", 0}, {"num", num}, {"den", 4}}})}};
  p["extra"]["live"] = {{"title", title.toStdString()}, {"endBar", bars}};
  for (int b = 0; b < bars; b += 2) p["regions"].push_back({{"id", newId("reg")}, {"name", std::string("S") + std::to_string(b / 2)}, {"start", b * num * 1.}, {"end", (b + 2) * num * 1.}, {"timeBase", "BEATS"}, {"kind", "SECTION"}});
  ruler(root + "/Media/r.wav", int(seconds * 48000));
  for (const Stem& s : stems) {
    std::string up;
    for (const json& t : p["tracks"]) if (jx::s(jx::at(t, "extra"), "liveBus") == s.bus) up = t["id"];
    if (up.empty()) { json f = ops::newTrack("FOLDER", s.bus, 0); f["extra"]["liveBus"] = s.bus; up = f["id"]; p["tracks"].push_back(f); }
    const std::string id = newId("src");
    p["pool"]["sources"].push_back({{"id", id}, {"name", s.name}, {"path", "Media/r.wav"}, {"sampleRate", 48000}, {"lengthFrames", int(seconds * 48000)}, {"channels", 2}});
    json t = ops::newTrack("AUDIO", s.name, 0);
    t["parentId"] = up; t["input"] = {{"kind", "NONE"}}; t["volume"] = s.volume;
    t["clips"].push_back(ops::newAudioClip(id, 0, seconds, s.name));
    p["tracks"].push_back(t);
  }
  return p;
}
static const json* named(const json& p, const char* n) { for (const json& t : p["tracks"]) if (jx::s(t, "name") == n) return &t; return nullptr; }
static QTemporaryDir* place;
static void twoSongs(std::map<QString, json>* files, json* list) {
  (*files)["a"] = prepared(place->filePath("a"), "One", 120, 4, 8, {{"CLICK", "Click"}, {"DRUMS", "Kick", .5}, {"KEYS", "Piano"}, {"KEYS", "Organ"}});
  (*files)["b"] = prepared(place->filePath("b"), "Two", 90, 3, 6, {{"CLICK", "Metronome"}, {"KEYS", "Organ"}, {"BASS", "Bass"}});
  *list = json::array({live::entry("a", "One"), live::entry("b", "Two")});
}
static void list() {
  std::map<QString, json> files;
  json songs;
  twoSongs(&files, &songs);
  songs[1]["transpose"] = 2;
  auto read = [&](const QString& f, QString* e) { if (!files.count(f)) { *e = "not there"; return json(); } return files[f]; };
  QStringList bad;
  json p = live::build(emptyProject(), songs, read, &bad);
  CHECK(bad.isEmpty());
  const TimeMap m(p);
  const auto s = live::songsOf(p);
  CHECK(s.size() == 2 && s[0].a == 0 && s[0].b == 32 && s[1].a == 36 && s[1].b == 54);  // an empty bar between them
  CHECK(s.size() == 2 && s[0].sections.size() == 4 && s[1].sections.size() == 3 && s[1].sections[1].a == 42);
  CHECK(std::abs(m.bpm(35) - 120) < 1e-9 && std::abs(m.bpm(36) - 90) < 1e-9 && m.sig(36).num == 3 && m.bar(36) == 9);
  auto count = [&](const json& p, const char* k) { int n = 0; for (const json& t : p["tracks"]) n += jx::s(t, "kind") == k; return n; };
  CHECK(count(p, "FOLDER") == 4 && count(p, "AUDIO") == 5);  // click, kick, piano, organ and bass
  const json *kick = named(p, "Kick"), *organ = named(p, "Organ"), *click = named(p, "CLICK 1"), *bass = named(p, "Bass");
  CHECK(kick && organ && click && bass);
  if (!kick || !organ || !click || !bass) return;
  CHECK((*kick)["volume"] == 1. && std::abs(jx::d((*kick)["clips"][0], "gain") - .5) < 1e-9);
  CHECK((*organ)["clips"].size() == 2 && jx::d((*organ)["clips"][0]["takes"][0], "pitchSemis") == 0 && jx::d((*organ)["clips"][1]["takes"][0], "pitchSemis") == 2);
  CHECK((*click)["clips"].size() == 2 && jx::d((*click)["clips"][1]["takes"][0], "pitchSemis") == 0);
  CHECK(std::abs(ops::q0((*organ)["clips"][1], m) - 36) < 1e-6 && std::abs(ops::q1((*organ)["clips"][1], m) - 54) < 1e-4);
  for (const json& x : p["pool"]["sources"]) CHECK(QFile::exists(jx::q(x, "path")));
  CHECK(jx::q(p["tracks"][0], "name") == "CLICK" && p["tracks"][1]["parentId"] == p["tracks"][0]["id"]);
  // Made again: what the user set on buses and tracks stays, his own tracks too, and nothing is there twice
  for (json& t : p["tracks"]) {
    if (jx::s(t, "name") == "KEYS") t["volume"] = .7;
    if (jx::s(t, "name") == "Kick") { t["volume"] = .4; t["fx"]["slots"].push_back({{"id", "fx1"}, {"pluginId", "sonora.comp"}}); }
  }
  json mine = ops::newTrack("AUDIO", "Preacher", 0);
  p["tracks"].push_back(mine);
  songs = p["extra"]["setlist"]["songs"];
  songs.push_back(live::entry("lost", "Three"));
  p = live::build(p, songs, read, &bad);
  CHECK(bad.size() == 1 && p["extra"]["setlist"]["songs"].size() == 3 && live::songsOf(p).size() == 2);
  CHECK(count(p, "FOLDER") == 4 && count(p, "AUDIO") == 6 && named(p, "Preacher") && p["pool"]["sources"].size() == 7 && p["regions"].size() == 9);
  CHECK(jx::d(*named(p, "KEYS"), "volume") == .7 && jx::d(*named(p, "Kick"), "volume") == .4 && (*named(p, "Kick"))["fx"]["slots"].size() == 1);
  CHECK(live::songsOf(p)[1].sections[1].id == s[1].sections[1].id);
}

static void wait(const std::function<bool()>& f, int ms) { QElapsedTimer t; t.start(); while (!f() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5); }
static void directs() {
  std::map<QString, json> files;
  json songs;
  twoSongs(&files, &songs);
  QStringList bad;
  json p = live::build(emptyProject(), songs, [&](const QString& f, QString*) { return files[f]; }, &bad);
  Doc doc;
  doc.reset(p);
  EngineBridge bridge(&doc);
  AppContext ctx(&doc, &bridge);
  live::Director d(&ctx, nullptr);
  CHECK(bridge.engine().start(R"({"driver":"null"})"));
  CHECK(d.active() && d.songs().size() == 2);
  if (!d.active()) return;
  const auto one = d.songs()[0], two = d.songs()[1];
  auto at = [&](int song, int section) { return d.song() == song && d.section() == section; };
  auto cmd = [&](json c) { CHECK(d.command(c)); };
  auto spin = [&](int ms) { wait([] { return false; }, ms); };
  // At once
  cmd({{"op", "play"}});
  wait([&] { return bridge.playing(); }, 3000);
  CHECK(at(0, 0));
  cmd({{"op", "go"}, {"id", one.sections[2].id.toStdString()}});
  CHECK(at(0, 2));
  spin(300);
  CHECK(at(0, 2) && bridge.playing() && bridge.positionSeconds() > 8.05 && bridge.positionSeconds() < 9);
  // At the end of the section
  bridge.command({{"op", "go"}, {"seconds", 11.2}});
  spin(100);
  cmd({{"op", "go"}, {"id", one.sections[1].id.toStdString()}, {"when", "end"}});
  CHECK(at(0, 2) && d.queued() == one.sections[1].id);
  wait([&] { return at(0, 1); }, 3000);
  CHECK(at(0, 1) && d.queued().isEmpty() && bridge.positionSeconds() < 4.5);
  // Round and round
  cmd({{"op", "loop"}});
  CHECK(d.flag(0, 1, "loop"));
  bridge.command({{"op", "go"}, {"seconds", 7.5}});
  spin(1200);
  CHECK(at(0, 1) && bridge.positionSeconds() < 6);
  cmd({{"op", "loop"}});
  // Skipped, though it was read ahead already
  cmd({{"op", "set"}, {"id", one.sections[2].id.toStdString()}, {"skip", true}});
  bridge.command({{"op", "go"}, {"seconds", 7.5}});
  wait([&] { return !at(0, 1); }, 2000);
  CHECK(at(0, 3) && bridge.positionSeconds() > 11.9 && bridge.positionSeconds() < 13);
  // The song ends: stops, ready at the next one
  bridge.command({{"op", "go"}, {"seconds", 15.4}});
  wait([&] { return !bridge.playing() && d.song() == 1; }, 3000);
  CHECK(at(1, 0) && !bridge.playing());
  spin(100);
  cmd({{"op", "toggle"}});
  wait([&] { return bridge.playing(); }, 2000);
  spin(200);
  CHECK(at(1, 0) && bridge.positionSeconds() > 18 && bridge.positionSeconds() < 19);
  // Or goes straight on, in the order of the list
  cmd({{"op", "set"}, {"id", two.id.toStdString()}, {"atEnd", "next"}});
  cmd({{"op", "order"}, {"ids", json::array({two.id.toStdString(), one.id.toStdString()})}});
  CHECK(d.songs()[0].id == two.id && at(0, 0) && bridge.playing());
  bridge.command({{"op", "go"}, {"seconds", 29.6}});
  wait([&] { return d.song() == 1; }, 3000);
  CHECK(at(1, 0) && bridge.playing() && bridge.positionSeconds() < 1);
  // Or after a while
  cmd({{"op", "set"}, {"id", one.id.toStdString()}, {"atEnd", "wait"}, {"wait", 1}});
  cmd({{"op", "order"}, {"ids", json::array({one.id.toStdString(), two.id.toStdString()})}});
  bridge.command({{"op", "go"}, {"seconds", 15.6}});
  wait([&] { return !bridge.playing(); }, 3000);
  wait([&] { return d.waiting() >= 0; }, 500);
  CHECK(d.song() == 1 && d.waiting() > 0);
  wait([&] { return bridge.playing(); }, 3000);
  CHECK(bridge.playing() && d.song() == 1);
  cmd({{"op", "stop"}});
  spin(150);
  CHECK(!bridge.playing() && at(1, 0));
  CHECK(!d.command({{"op", "go"}, {"id", "nothing"}}) && !d.command({{"op", 5}}) && !d.command(json::array()));
  doc.reset(emptyProject());
  CHECK(!d.active() && !d.command({{"op", "play"}}));
}

static QByteArray ask(quint16 port, const QByteArray& method, const QByteArray& path, const QByteArray& body = {}, const QByteArray& head = {}, const QByteArray& host = "127.0.0.1") {
  QTcpSocket s;
  s.connectToHost("127.0.0.1", port);
  wait([&] { return s.state() == QAbstractSocket::ConnectedState; }, 3000);
  s.write(method + ' ' + path + " HTTP/1.1\r\nHost: " + host + "\r\n" + head + (body.isEmpty() ? QByteArray() : "Content-Length: " + QByteArray::number(body.size()) + "\r\n") + "\r\n" + body);
  wait([&] { return s.state() == QAbstractSocket::UnconnectedState; }, 5000);
  return s.readAll();
}
static void serves() {
  std::map<QString, json> files;
  json songs;
  twoSongs(&files, &songs);
  QStringList bad;
  Doc doc;
  doc.reset(live::build(emptyProject(), songs, [&](const QString& f, QString*) { return files[f]; }, &bad));
  EngineBridge bridge(&doc);
  AppContext ctx(&doc, &bridge);
  doc.edit("names", [](json& p) {  // of a session made to do harm
    p["extra"]["setlist"]["songs"][1]["title"] = "<img src=x onerror='a()'>&lt;b&gt; R&B";
    for (json& r : p["regions"]) if (r["kind"] == "SECTION") { r["name"] = "\"<script>"; break; }
    json bad = p["regions"].back();
    bad["id"] = "x')\"><b>"; bad["kind"] = "SECTION";
    p["regions"].push_back(bad);
  });
  live::Director d(&ctx, nullptr);
  live::Server s(&d, nullptr);
  QString e;
  live::Server::setPin("1234");
  CHECK(s.start(0, &e) && s.port());
  const quint16 port = s.port();
  auto code = [](const QByteArray& r) { return r.mid(9, 3).toInt(); };
  const QByteArray page = ask(port, "GET", "/");
  CHECK(code(page) == 200 && page.contains("openstudio.js") && page.size() > 400000);
  for (const char* f : {"/main.js", "/openstudio.js", "/Sortable.min.js", "/LICENSE"}) CHECK(code(ask(port, "GET", f)) == 200);
  CHECK(code(ask(port, "GET", "/../CMakeLists.txt")) == 404 && code(ask(port, "DELETE", "/")) == 405 && code(ask(port, "GET", "/", {}, {}, "evil.example:80")) == 403);
  CHECK(code(ask(port, "GET", "/a b")) == 400 && code(ask(port, "POST", "/command", "{}", "X-OpenStudio: -\r\n", "127.0.0.1")) == 403);
  const QByteArray cmd = R"({"op":"option","key":"queue","value":true})";
  CHECK(code(ask(port, "POST", "/command", cmd)) == 403 && !d.option("queue"));
  CHECK(code(ask(port, "POST", "/login", R"({"pin":""})", "X-OpenStudio: -\r\n")) == 403);
  const QByteArray in = ask(port, "POST", "/login", R"({"pin":"1234"})", "X-OpenStudio: -\r\n");
  const json t = json::parse(in.mid(in.indexOf("\r\n\r\n") + 4).toStdString(), nullptr, false);
  CHECK(code(in) == 200 && jx::s(t, "token").size() == 48);
  const QByteArray key = "X-OpenStudio: " + QByteArray::fromStdString(jx::s(t, "token")) + "\r\n";
  CHECK(code(ask(port, "POST", "/command", cmd, key)) == 200 && d.option("queue"));
  CHECK(code(ask(port, "POST", "/command", R"({"op":"go","id":"x"})", key)) == 409 && code(ask(port, "POST", "/command", "[", key)) == 400);
  // Whoever watches gets the list, and what changes
  QTcpSocket w;
  w.connectToHost("127.0.0.1", port);
  wait([&] { return w.state() == QAbstractSocket::ConnectedState; }, 3000);
  w.write("GET /events HTTP/1.1\r\nHost: localhost\r\n\r\n");
  QByteArray got;
  auto until = [&](const char* x) { wait([&] { got += w.readAll(); return got.contains(x); }, 3000); return got.contains(x); };
  CHECK(until("\"playing\":") && got.contains("\"name\":\"One\"") && got.contains("\"sections\":[") && s.watching() == 1);
  CHECK(!got.contains("<") && !got.contains("&lt;") && !got.contains("onerror='") && got.contains("onerror=") && !got.contains("x')"));
  got.clear();
  d.command({{"op", "set"}, {"id", d.songs()[0].id.toStdString()}, {"loop", true}});
  CHECK(until("\"loop\":true"));
  // Guessing does not go on for long, and another PIN puts everybody out
  for (int i = 0; i < 5; ++i) ask(port, "POST", "/login", R"({"pin":"0"})", "X-OpenStudio: -\r\n");
  CHECK(code(ask(port, "POST", "/login", R"({"pin":"1234"})", "X-OpenStudio: -\r\n")) == 429);
  live::Server::setPin("");
  CHECK(code(ask(port, "POST", "/command", cmd, key)) == 403);
  s.stop();
  wait([&] { return w.state() == QAbstractSocket::UnconnectedState; }, 2000);
  CHECK(!s.running() && w.state() == QAbstractSocket::UnconnectedState);
}

static void windows(const QString& shots) {
  const QString lib = place->filePath("library");
  QSettings().setValue("live/library", lib);
  std::map<QString, json> files;
  json songs;
  twoSongs(&files, &songs);
  for (const auto& [k, title] : {std::pair{"a", "One"}, std::pair{"b", "Two"}}) {
    QDir().mkpath(lib + '/' + title);
    CHECK(QDir().rename(place->filePath(k) + "/Media", lib + '/' + title + "/Media"));
    json p = files[k];
    p.erase("root");
    QFile f(lib + '/' + title + '/' + title + ".tram");
    CHECK(f.open(QIODevice::WriteOnly) && f.write(QByteArray::fromStdString(p.dump())) > 0);
  }
  shell::MainWindow w({true});
  w.setAttribute(Qt::WA_DontShowOnScreen);
  w.show();
  auto shot = [&](QWidget* x, const char* n) { if (!shots.isEmpty()) x->grab().save(shots + '/' + n); };
  QString made;
  {
    shell::Setlist d(w.context(), &w);
    d.setAttribute(Qt::WA_DontShowOnScreen);
    d.show();
    auto* l = d.findChild<QListWidget*>("library");
    CHECK(l->count() == 2);
    l->selectAll();
    d.findChild<QPushButton*>("add")->click();
    auto* t = d.findChild<QTableWidget*>("songs");
    CHECK(t->rowCount() == 2);
    t->selectRow(1);
    d.findChild<QPushButton*>("earlier")->click();
    CHECK(t->item(0, 0)->text() == "Two");
    static_cast<QSpinBox*>(t->cellWidget(0, 1))->setValue(-2);
    static_cast<QComboBox*>(t->cellWidget(0, 2))->setCurrentIndex(2);
    d.name->setText("Sunday: 10/11");
    shot(&d, "setlist.png");
    d.open = [&](const QString& f) { made = f; };
    QString e;
    CHECK(d.make(&e) && made == lib + "/Setlists/Sunday- 10-11/Sunday- 10-11.tram");
  }
  CHECK(w.openPath(made) && w.lastProblems.isEmpty());
  AppContext* c = w.context();
  CHECK(jx::arr(jx::at(jx::at(c->doc->p(), "extra"), "setlist"), "songs").size() == 2);
  CHECK(c->run("live.window") && c->run("live.nextSection"));
  auto* live = w.findChild<shell::LiveWindow*>();
  CHECK(live);
  if (!live) return;
  auto* tree = live->findChild<QTreeWidget*>("list");
  CHECK(tree->topLevelItemCount() == 2 && tree->topLevelItem(0)->childCount() == 3 && tree->topLevelItem(0)->text(0) == "1. Two  (-2)" && tree->topLevelItem(0)->text(2) == "Straight on");
  wait([&] { return live->findChild<QLabel*>("section")->text() == "S1"; }, 2000);
  CHECK(live->findChild<QLabel*>("song")->text() == "Two" && live->findChild<QLabel*>("section")->text() == "S1");
  emit tree->itemClicked(tree->topLevelItem(1), 0);
  wait([&] { return live->findChild<QLabel*>("song")->text() == "One"; }, 2000);
  CHECK(live->findChild<QLabel*>("song")->text() == "One");
  shot(live, "live.png");
  {  // The open session is brought up to date, and undone in one step
    c->engine->engine().stopTransport();
    wait([&] { return !c->engine->playing(); }, 2000);
    shell::Setlist d(c, &w);
    auto* t = d.findChild<QTableWidget*>("songs");
    CHECK(t->rowCount() == 2 && static_cast<QSpinBox*>(t->cellWidget(0, 1))->value() == -2);
    t->selectRow(0);
    d.findChild<QPushButton*>("remove")->click();
    QString e;
    CHECK(d.make(&e) && live::songsOf(c->doc->p()).size() == 1 && tree->topLevelItemCount() == 1);
    c->doc->undo();
    CHECK(live::songsOf(c->doc->p()).size() == 2 && tree->topLevelItemCount() == 2);
  }
  auto* m = shell::createAudioMenu(c, &w, [] {});
  emit m->aboutToShow();
  bool device = false;
  for (QAction* a : m->actions()) device |= a->menu() || a->isCheckable();
  CHECK(device && m->actions().size() >= 5);
  m->ensurePolished(); m->adjustSize();
  shot(m, "audio.png");
  shot(&w, "main.png");
}

int main(int argc, char** argv) {
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  app.setOrganizationName("openstudio-test"); app.setApplicationName("live_test");
  QTemporaryDir dir;
  place = &dir;
  std::thread t(jumps);  // needs no Qt
  list();
  directs();
  serves();
  windows(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString());
  t.join();
  if (!fails) std::puts("live ok");
  return fails ? 1 : 0;
}
