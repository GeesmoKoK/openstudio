// Arrangement and shell: edits, undo, tools through synthetic mouse events, takes, bounce, freeze, session files, recovery.
// TRAM_SHOTS=<dir> also writes PNG renders. Runs offscreen with the silent "null" driver; settings go to Qt's test paths.
#ifndef _WIN32
#include <unistd.h>
#endif
#include <mutex>
#include <array>
#include <QFileDialog>
#include <QToolButton>
#include <QTabWidget>
#include <QTreeWidgetItemIterator>
#include <QInputDialog>
#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QCheckBox>
#include <QDropEvent>
#include <QScrollArea>
#include <QTimer>
#include <QMessageBox>
#include <QSlider>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTreeView>
#include <QThreadPool>
#include <QFileSystemModel>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QStackedWidget>
#include <QPointer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMimeData>
#include <QMouseEvent>
#include <QProcess>
#include <QUrl>
#include <sonora/audio_driver.h>
#include <QColorDialog>
#include <QAbstractButton>
#include <QWheelEvent>
#include <QToolBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <chrono>
#include <functional>
#include <map>
#include <thread>
#include <cmath>
#include <cstdio>
#include "ui/editors/audio_ops.h"
#include "ui/mixer/controls.h"
#include "ui/mixer/mixer_ops.h"
#include "format/song.h"
#include "ui/editors/session.h"
#include "ui/editors/score.h"
#include "format/interchange.h"
#include "sonora/audio_driver.h"
#include "sonora/dsp_api.h"
#include "ui/midi_links.h"
#include "ui/mixer/plugin_editor.h"
#include "ui/arrange/view.h"
#include "ui/shell/icons.h"
#include "ui/shell/main_window.h"
#include "ui/shell/shell.h"
using namespace tram;

static const char* where = "start";
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL [%s] %s:%d %s\n", where, __FILE__, __LINE__, #x); std::exit(1); } } while (0)
#define NEAR(a, b, e) do { const double a_ = (a), b_ = (b); if (!(std::fabs(a_ - b_) <= (e))) { std::fprintf(stderr, "FAIL [%s] %s:%d %s = %g, want %g\n", where, __FILE__, __LINE__, #a, a_, b_); std::exit(1); } } while (0)

namespace {
void send(QWidget* w, QEvent::Type t, QPointF p, Qt::MouseButton b, Qt::MouseButtons bs, Qt::KeyboardModifiers m) { QMouseEvent e(t, p, w->mapToGlobal(p), b, bs, m); QApplication::sendEvent(w, &e); }
void press(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}) { send(w, QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton, m); }
void move(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}) { send(w, QEvent::MouseMove, p, Qt::NoButton, Qt::LeftButton, m); }
void release(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}) { send(w, QEvent::MouseButtonRelease, p, Qt::LeftButton, Qt::NoButton, m); }
void click(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}) { press(w, p, m); release(w, p, m); }
void drag(QWidget* w, QPointF a, QPointF b, Qt::KeyboardModifiers m = {}) { press(w, a, m); for (int i = 1; i <= 5; ++i) move(w, a + (b - a) * i / 5.0, m); release(w, b, m); }
template <class F> bool waitFor(F f, int ms = 15000) { QElapsedTimer t; t.start(); while (!f()) { if (t.elapsed() > ms) return false; QApplication::processEvents(QEventLoop::AllEvents, 15); } return true; }
void pump(int ms = 40) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 10); }
// Answers the next message box, however long it takes to appear. Keep the result alive until then.
template <class F> std::unique_ptr<QTimer> onBox(F f) {
  auto t = std::make_unique<QTimer>();
  QObject::connect(t.get(), &QTimer::timeout, t.get(), [p = t.get(), f] { if (auto* m = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { p->stop(); f(m); } });
  t->start(20);
  return t;
}
void shot(QWidget* w, const char* name) { pump(); if (const QByteArray d = qgetenv("TRAM_SHOTS"); !d.isEmpty()) CHECK(w->grab().save(QDir(d).filePath(QString(name) + ".png"))); }

void writeWav(const QString& path, double seconds, double hz) {  // 48 kHz mono 16 bit, decaying bursts every half second
  const quint32 n = quint32(seconds * 48000), bytes = n * 2;
  QByteArray b;
  QDataStream d(&b, QIODevice::WriteOnly);
  d.setByteOrder(QDataStream::LittleEndian);
  d.writeRawData("RIFF", 4); d << quint32(36 + bytes); d.writeRawData("WAVEfmt ", 8);
  d << quint32(16) << quint16(1) << quint16(1) << quint32(48000) << quint32(96000) << quint16(2) << quint16(16);
  d.writeRawData("data", 4); d << bytes;
  for (quint32 i = 0; i < n; ++i) d << qint16(22000 * std::exp(-6.0 * (i % 24000) / 24000.0) * std::sin(2 * M_PI * hz * i / 48000));
  QFile f(path);
  CHECK(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
}
const json& clipOf(const json& p, const std::string& id) { const json* c = ops::findClip(p, id); CHECK(c); return *c; }
size_t clipCount(const json& p, int t) { return jx::arr(p["tracks"][t], "clips").size(); }

void testTimeMap() {
  where = "time map";
  json p = emptyProject();
  p["tempoMap"]["tempi"] = json::array({{{"id", "a"}, {"positionQn", 0}, {"bpm", 120}, {"curve", "STEP"}}, {{"id", "b"}, {"positionQn", 8}, {"bpm", 60}, {"curve", "LINEAR"}}, {{"id", "c"}, {"positionQn", 16}, {"bpm", 180}, {"curve", "STEP"}}});
  ops::setSignature(p, 2, 3, 4);
  Doc d; d.reset(p);
  EngineBridge e(&d); AppContext c(&d, &e);
  const TimeMap m(p);
  for (double q = 0; q < 40; q += .37) { NEAR(m.sec(q), c.qnToSec(q), 1e-6); NEAR(m.qn(m.sec(q)), q, 1e-6); }
  NEAR(m.barQn(2), 8, 1e-9); NEAR(m.barQn(3), 11, 1e-9);
  CHECK(m.bar(11.5) == 3 && m.sig(9).num == 3);
  for (double q : {0., 3.25, 8., 11.75, 21.5}) { bool ok = false; NEAR(m.parseBars(m.bars(q), &ok), q, .01); CHECK(ok); }
  bool ok = true; m.parseBars("abc", &ok); CHECK(!ok);
  NEAR(TimeMap::parseClock("1:05.5", &ok), 65.5, 1e-9); CHECK(ok);
}

void testOps() {
  where = "ops";
  json p = emptyProject();
  p["pool"]["sources"].push_back({{"id", "m1"}, {"path", "x.wav"}, {"durationSeconds", 10}, {"duration", 10}, {"sampleRate", 48000}, {"channels", 1}, {"lengthFrames", 480000}});
  json t = ops::newTrack("AUDIO", "A", 0), i = ops::newTrack("INSTRUMENT", "I", 1);
  t["clips"].push_back(ops::newAudioClip("m1", 1, 4, "wave"));
  json mc = ops::newMidiClip(0, 8, "part");
  for (int k = 0; k < 8; ++k) mc["takes"][0]["source"]["midi"]["notes"].push_back({{"id", "n" + std::to_string(k)}, {"pitch", 60 + k}, {"velocity", 100}, {"startQn", k + .1}, {"lengthQn", .5}, {"channel", 0}});
  i["clips"].push_back(mc);
  p["tracks"] = json::array({t, i});
  const TimeMap m(p);
  const std::string a = p["tracks"][0]["clips"][0]["id"], b = p["tracks"][1]["clips"][0]["id"];
  const QString qa = QString::fromStdString(a), qb = QString::fromStdString(b);
  json s = p;  // split keeps the audio aligned, the notes in place
  const auto right = ops::splitAt(s, {qa, qb}, 4, m);
  CHECK(right.size() == 2 && clipCount(s, 0) == 2 && clipCount(s, 1) == 2);
  double heard = 0;
  for (const json& c : s["tracks"][1]["clips"]) for (const json& n : ops::heardNotes(c, m)) { NEAR(std::fmod(ops::q0(c, m) + n["startQn"].get<double>(), 1), .1, 1e-6); ++heard; }
  NEAR(heard, 8, 0);
  for (const json& c : s["tracks"][0]["clips"]) if (right.contains(jx::q(c, "id"))) NEAR(jx::d(*ops::activeTake(c), "startOffset"), 1, 1e-6);
  json g = s;  // glue undoes the split
  ops::Ids both; for (const json& c : g["tracks"][0]["clips"]) both.insert(jx::q(c, "id"));
  CHECK(ops::glue(g, both, m) && clipCount(g, 0) == 1);
  NEAR(ops::q1(g["tracks"][0]["clips"][0], m) - ops::q0(g["tracks"][0]["clips"][0], m), 8, 1e-6);
  json z = p; ops::quantize(z, {qb}, 1, 1, 0, m);
  for (const json& n : ops::heardNotes(clipOf(z, b), m)) NEAR(std::remainder(n["startQn"].get<double>(), 1), 0, 1e-9);
  json w = p; ops::insertTime(w, 4, 4); NEAR(ops::q1(clipOf(w, b), TimeMap(w)), 4, 1e-6); CHECK(clipCount(w, 1) == 2);
  ops::removeTime(w, 4, 8); double end = 0; for (const json& c : w["tracks"][1]["clips"]) end = std::max(end, ops::q1(c, TimeMap(w))); NEAR(end, 8, 1e-6);
  json tp = p; ops::setTempoAt(tp, 0, 60); NEAR(ops::q0(clipOf(tp, a), TimeMap(tp)), 2, 1e-6);  // follows the bars
  json cb = ops::copyClips(p, {qb}, m); json pp = p; const auto n = ops::paste(pp, cb, 8, "", m); CHECK(n.size() == 1 && clipCount(pp, 1) == 2 && !n.contains(qb));
  json st = p; ops::stretch(*Doc::clip(st, a), 18, m); NEAR(jx::d(*ops::activeTake(clipOf(st, a)), "playRate"), .5, 1e-6);
  json l = p; l["tracks"][0]["clips"].push_back(ops::newAudioClip("m1", 1, 4, "take2")); const int lane = ops::addLayer(l["tracks"][0], "T2"); l["tracks"][0]["clips"][1]["lane"] = lane;
  ops::compFromLayer(l["tracks"][0], lane, 4, 6, m);
  int main = 0; for (const json& c : l["tracks"][0]["clips"]) main += jx::i(c, "lane", -1) == -1; CHECK(main == 3);
}

struct Fix {
  shell::MainWindow w{{true}};
  AppContext* c = w.context();
  ArrangeState* s = w.state();
  arrange::ArrangeView* v = w.arrangement();
  Doc* d = c->doc;
  void run(const char* id) { if (!c->run(id)) { std::fprintf(stderr, "FAIL no command %s\n", id); std::exit(1); } }
  QPointF at(const std::string& id, double fx = .5, double fy = .7) { const QRectF r = v->clipRect(QString::fromStdString(id)); CHECK(!r.isEmpty()); return {r.x() + r.width() * fx, r.y() + r.height() * fy}; }
  const json& clip(const std::string& id) { return clipOf(d->p(), id); }
  double q0(const std::string& id) { return ops::q0(clip(id), s->tm()); }
  double q1(const std::string& id) { return ops::q1(clip(id), s->tm()); }
};

void testWindow(const QString& dir) {
  Fix f;
  f.w.resize(1480, 900);
  f.w.show();
  pump();
  where = "command ids";
  for (const Command& k : f.c->commands) { CHECK(!k.id.isEmpty() && k.run); CHECK(!k.title.isEmpty()); }
  QHash<QString, QString> keys;
  for (const Command& k : f.c->commands) {
    if (k.key.isEmpty() || !shell::keyScope(k.id).isEmpty()) continue;
    if (keys.contains(k.key.toString())) std::fprintf(stderr, "note: %s and %s share %s\n", qPrintable(k.id), qPrintable(keys[k.key.toString()]), qPrintable(k.key.toString()));
    keys[k.key.toString()] = k.id;
  }

  where = "import";
  writeWav(dir + "/burst.wav", 4, 220);
  f.s->importAudio({dir + "/burst.wav"}, {}, 0);
  CHECK(waitFor([&] { return f.w.idle() && !f.d->p()["tracks"].empty(); }));
  CHECK(clipCount(f.d->p(), 0) == 1);
  const std::string a = f.d->p()["tracks"][0]["clips"][0]["id"];
  NEAR(ops::secLen(f.clip(a), f.s->tm()), 4, .01);
  f.run("track.addInstrument");
  CHECK(f.d->p()["tracks"].size() == 2);
  f.s->pxQn = 40; f.s->x0 = 0; f.c->gridQn = 1; f.s->adaptiveGrid = false; emit f.s->viewChanged();
  pump();
  f.w.grab();
  CHECK(waitFor([&] { return f.w.idle(); }));
  shot(&f.w, "arrange_basic");

  where = "move";
  QWidget* cv = f.v->canvas;
  drag(cv, f.at(a), f.at(a) + QPointF(4 * 40 + 6, 0));
  NEAR(f.q0(a), 4, 1e-6);
  const auto names = f.d->undoNames().size();
  f.run("edit.undo"); NEAR(f.q0(a), 0, 1e-6);
  f.run("edit.redo"); NEAR(f.q0(a), 4, 1e-6);
  CHECK(f.d->undoNames().size() == names);
  where = "copy";
  drag(cv, f.at(a, .3), f.at(a, .3) + QPointF(8 * 40, 0), Qt::AltModifier);
  CHECK(clipCount(f.d->p(), 0) == 2); NEAR(f.q0(a), 4, 1e-6);
  f.run("edit.undo"); CHECK(clipCount(f.d->p(), 0) == 1);
  where = "resize";
  f.c->select({}, {});
  { const QRectF r = f.v->clipRect(QString::fromStdString(a)); drag(cv, {r.right() - 2, r.center().y() + 8}, {r.right() - 2 - 80, r.center().y() + 8}); }
  NEAR(f.q1(a), 10, 1e-6);
  { const QRectF r = f.v->clipRect(QString::fromStdString(a)); drag(cv, {r.left() + 2, r.center().y() + 8}, {r.left() + 2 + 40, r.center().y() + 8}); }
  NEAR(f.q0(a), 5, 1e-6); NEAR(jx::d(*ops::activeTake(f.clip(a)), "startOffset"), .5, 1e-6);
  { const QRectF r = f.v->clipRect(QString::fromStdString(a)); drag(cv, {r.right() - 2, r.center().y() + 8}, {r.right() + 900, r.center().y() + 8}); }
  CHECK(f.q1(a) <= 12 + 1e-6);  // cannot grow past the recording
  where = "slip";
  drag(cv, f.at(a), f.at(a) + QPointF(-40, 0), Qt::ControlModifier | Qt::AltModifier);
  NEAR(f.q0(a), 5, 1e-6); CHECK(jx::d(*ops::activeTake(f.clip(a)), "startOffset") > .9);
  where = "split tool";
  f.run("tool.split");
  click(cv, {f.s->x(7) + 3, f.at(a).y()});
  CHECK(clipCount(f.d->p(), 0) == 2); NEAR(f.q1(a), 7, 1e-6);
  where = "mute tool";
  f.run("tool.mute"); click(cv, f.at(a)); CHECK(jx::b(f.clip(a), "mute")); click(cv, f.at(a)); CHECK(!jx::b(f.clip(a), "mute"));
  where = "erase tool";
  f.run("tool.erase"); click(cv, f.at(a)); CHECK(clipCount(f.d->p(), 0) == 1); f.run("edit.undo"); CHECK(clipCount(f.d->p(), 0) == 2);
  where = "paint tool";
  f.run("tool.paint");
  double yInst = 0; for (const auto& r : f.v->rows) if (r.track == jx::s(f.d->p()["tracks"][1], "id")) yInst = r.y + r.h / 2 - f.s->y0;
  drag(cv, {f.s->x(1) + 4, yInst}, {f.s->x(5) - 4, yInst});
  CHECK(clipCount(f.d->p(), 1) == 1);
  const std::string part = f.d->p()["tracks"][1]["clips"][0]["id"];
  NEAR(f.q0(part), 1, 1e-6); NEAR(f.q1(part), 5, 1e-6);
  where = "range tool";
  f.run("tool.range");
  drag(cv, {f.s->x(2) + 2, yInst}, {f.s->x(4) - 2, yInst});
  CHECK(f.s->range.valid()); NEAR(f.s->range.a, 2, 1e-6); NEAR(f.s->range.b, 4, 1e-6);
  shot(&f.w, "range");
  f.run("edit.delete"); CHECK(clipCount(f.d->p(), 1) == 2); f.run("edit.undo"); CHECK(clipCount(f.d->p(), 1) == 1);
  where = "bend tool";
  f.run("tool.bend");
  drag(cv, {f.s->x(6) , f.at(a).y()}, {f.s->x(6) + 15, f.at(a).y()}, Qt::ShiftModifier);
  { const json& k = jx::arr(*ops::activeTake(f.clip(a)), "stretchMarkers"); CHECK(k.size() == 1 && k[0]["dstPos"] > k[0]["srcPos"].get<double>() - 5); }
  f.run("edit.undo");
  f.run("tool.arrow");

  where = "fade and gain";
  f.c->select({}, {QString::fromStdString(a)});
  f.s->setCursor(6); f.run("event.fadeInToCursor"); NEAR(jx::d(jx::at(f.clip(a), "fadeIn"), "length"), .5, 1e-6);
  const double g = jx::d(f.clip(a), "gain", 1); f.run("event.gainUp"); CHECK(jx::d(f.clip(a), "gain", 1) > g);
  { const QRectF r = f.v->clipRect(QString::fromStdString(a)); drag(cv, {r.center().x(), r.bottom() - 4}, {r.center().x(), r.bottom() + 36}); }
  CHECK(jx::d(f.clip(a), "gain", 1) < g * 1.2);
  where = "crossfade by overlap";
  f.s->autoCrossfade = true;
  std::string b; for (const json& k : f.d->p()["tracks"][0]["clips"]) if (jx::s(k, "id") != a) b = k["id"];
  f.c->select({}, {});
  drag(cv, f.at(b), f.at(b) + QPointF(-40, 0));
  CHECK(jx::b(jx::at(f.clip(b), "fadeIn"), "auto") && jx::b(jx::at(f.clip(a), "fadeOut"), "auto"));  // the engine fits these to the overlap
  shot(&f.w, "crossfade");
  f.run("edit.undo");

  where = "duplicate, repeat, clipboard";
  f.c->select({}, {QString::fromStdString(part)});
  f.run("edit.duplicate"); CHECK(clipCount(f.d->p(), 1) == 2);
  f.run("edit.repeat4"); CHECK(clipCount(f.d->p(), 1) >= 5);
  f.run("edit.undo"); f.run("edit.undo"); CHECK(clipCount(f.d->p(), 1) == 1);
  f.c->select({}, {QString::fromStdString(part)});
  f.run("edit.copy"); f.s->setCursor(20); f.run("edit.paste"); CHECK(clipCount(f.d->p(), 1) == 2);
  f.run("edit.undo");
  where = "ripple delete";
  { const double was = f.q0(b); f.s->ripple = true; f.c->select({}, {QString::fromStdString(a)}); f.run("edit.delete"); CHECK(f.q0(b) < was); f.s->ripple = false; f.run("edit.undo"); NEAR(f.q0(b), was, 1e-9); }

  where = "automation";
  f.c->select({QString::fromStdString(jx::s(f.d->p()["tracks"][0], "id"))}, {});
  f.run("track.showAutomation"); pump();
  const arrange::Row* ar = nullptr; for (const auto& r : f.v->rows) if (r.kind == arrange::Row::Auto && !ar) ar = &r;
  CHECK(ar);
  { const QPointF pt(f.s->x(4), ar->y - f.s->y0 + ar->h / 2.); click(cv, pt); }
  auto points = [&]() -> const json& { return jx::arr(jx::arr(f.d->p()["tracks"][0], "automation")[0], "points"); };
  CHECK(points().size() >= 1);
  f.run("tool.paint"); f.run("draw.sine");
  { const double y = ar->y - f.s->y0 + ar->h / 2.; const auto n = points().size(); drag(cv, {f.s->x(6), y}, {f.s->x(14), y - 12}); CHECK(points().size() > n + 3); }
  shot(&f.w, "automation");
  f.run("tool.arrow"); f.run("draw.free");

  where = "folders and track list";
  f.run("track.addFolder");
  { const json& p = f.d->p(); std::string fo; for (const json& t : p["tracks"]) if (t["kind"] == "FOLDER") fo = t["id"]; CHECK(!fo.empty()); const std::string kid = p["tracks"][0]["id"];
    f.d->edit("nest", [&](json& x) { ops::moveTrack(x, kid, "", fo); }); CHECK(jx::s(*Doc::track(f.d->p(), kid), "parentId") == fo); pump();
    int depth = 0; for (const auto& r : f.v->rows) if (r.track == kid && r.kind == arrange::Row::Track) { depth = r.depth; click(f.v->list, QPointF(f.v->list->button(r, "mute").center())); } CHECK(depth == 1);
    CHECK(jx::b(*Doc::track(f.d->p(), kid), "mute")); f.run("edit.undo"); f.run("edit.undo"); f.run("edit.undo"); CHECK(f.d->p()["tracks"].size() == 2); }

  where = "global tracks";
  f.s->setCursor(8); f.run("marker.add"); f.s->setCursor(16); f.run("marker.add"); CHECK(jx::arr(f.d->p(), "markers").size() == 2);
  f.s->setCursor(0); f.run("marker.next"); NEAR(f.c->cursorQn, 8, 1e-6);
  f.s->setGlobalText("chords", {}, 0, "Am7"); f.s->setGlobalText("key", {}, 0, "F# minor"); f.s->setGlobalText("lyrics", {}, 4, "hello"); f.s->setGlobalText("signature", {}, 8, "3/4");
  CHECK(f.s->tm().sig(9).num == 3);
  for (const char* k : {"markers", "arranger", "chords", "tempo", "signature", "key", "lyrics"}) { const QString id = QString("view.global.") + k; CHECK(f.c->commands.contains(id)); if (!f.s->checks[id]()) f.c->run(id); }
  shot(&f.w, "globals");
  for (int i = 0; i < 4; ++i) f.run("edit.undo");

  where = "bounce";
  { const auto n = f.d->p()["pool"]["sources"].size(); f.c->select({}, {QString::fromStdString(a)}); f.run("event.bounce"); CHECK(waitFor([&] { return !f.s->busy() && f.d->p()["pool"]["sources"].size() > n; })); f.run("edit.undo"); }
  where = "freeze";
  { const std::string id = f.d->p()["tracks"][0]["id"]; f.c->select({QString::fromStdString(id)}, {}); f.run("track.freeze"); f.w.findChild<QDialog*>("freeze")->accept(); f.s->freeze(QString::fromStdString(id), true); CHECK(waitFor([&] { return !f.s->busy(); })); CHECK(!jx::at(jx::at(*Doc::track(f.d->p(), id), "extra"), "frozen").is_null());
    f.run("track.freeze"); CHECK(waitFor([&] { return !f.s->busy(); })); CHECK(jx::at(jx::at(*Doc::track(f.d->p(), id), "extra"), "frozen").is_null()); }

  where = "record";
  {
    f.run("track.addAudio");
    std::string id; for (const json& t : f.d->p()["tracks"]) if (f.c->tracks.contains(jx::q(t, "id"))) id = t["id"];
    CHECK(!id.empty() && jx::arr(*Doc::track(f.d->p(), id), "clips").empty());
    if (!jx::b(*Doc::track(f.d->p(), id), "armed") && !jx::b(*Doc::track(f.d->p(), id), "recArm")) f.run("track.arm");
    f.c->engine->engine().start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256,"inputChannels":2,"outputChannels":2})");
    for (int pass = 1; pass <= 2; ++pass) {
      f.s->setCursor(0); f.run("transport.record");
      if (!f.s->playing) waitFor([&] { return f.s->playing; }, 800);
      if (!f.s->playing) f.run("transport.play");
      CHECK(waitFor([&] { return f.s->recording && f.s->posQn > 1; }, 5000));
      if (pass == 1) shot(&f.w, "recording");
      f.run("transport.stop");
      CHECK(waitFor([&] { const json& t = *Doc::track(f.d->p(), id); return pass == 1 ? jx::arr(t, "clips").size() == 1 : jx::arr(t, "lanes").size() == 2; }, 5000));
    }
    CHECK(QFile::exists(f.s->absPath(jx::s(f.d->p()["pool"]["sources"].back(), "path"))));
    shot(&f.w, "takes");
    f.run("edit.undo"); CHECK(jx::arr(*Doc::track(f.d->p(), id), "lanes").empty() && jx::arr(*Doc::track(f.d->p(), id), "clips").size() == 1);
    f.run("edit.redo");
    f.d->edit("solo", [&](json& p) { ops::soloLayer(*Doc::track(p, id), 0); });  // a take recorded meanwhile is heard
    f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) waitFor([&] { return f.s->playing; }, 800); if (!f.s->playing) f.run("transport.play");
    CHECK(waitFor([&] { return f.s->recording && f.s->posQn > 1; }, 5000)); f.run("transport.stop");
    CHECK(waitFor([&] { return jx::arr(*Doc::track(f.d->p(), id), "lanes").size() == 3; }, 5000)); CHECK(!ops::layerSolo(*Doc::track(f.d->p(), id)));
    f.c->engine->engine().stop();
  }

  where = "drag and drop";
  { QMimeData m; m.setUrls({QUrl::fromLocalFile(dir + "/burst.wav")}); CHECK(f.v->acceptsDrop(&m)); const auto n = f.d->p()["pool"]["sources"].size(), k = clipCount(f.d->p(), 0); f.v->dropData(&m, f.d->p()["tracks"][0]["id"], 24); CHECK(waitFor([&] { return !f.s->busy() && clipCount(f.d->p(), 0) > k; })); CHECK(f.d->p()["pool"]["sources"].size() >= n); }

  where = "panels";
  for (const char* n : {"mixer", "editor"}) { emit f.c->showPanel(n, true); pump(); CHECK(f.s->checks[QString("view.") + n]()); shot(&f.w, n); }
  emit f.c->openEditor(QString::fromStdString(part)); pump(80); CHECK(f.s->checks["view.editor"]()); shot(&f.w, "editor_open");
  emit f.c->showPanel("editor", false); CHECK(!f.s->checks["view.editor"]());
  f.run("view.browser"); CHECK(!f.s->checks["view.browser"]()); f.run("view.browser");
  const auto trees = f.w.findChildren<QTreeWidget*>(); int items = 0; for (auto* t : trees) items += t->topLevelItemCount(); CHECK(items > 3);

  where = "pool cleanup";
  { const auto n = f.d->p()["pool"]["sources"].size(); f.d->edit("x", [](json& p) { p["pool"]["sources"].push_back({{"id", "unused1"}, {"path", "no.wav"}}); }); f.run("pool.removeUnused"); CHECK(f.d->p()["pool"]["sources"].size() <= n); bool gone = true; for (const json& s : f.d->p()["pool"]["sources"]) gone &= jx::s(s, "id") != "unused1"; CHECK(gone); for (const json& t : f.d->p()["tracks"]) for (const json& k : jx::arr(t, "clips")) if (!ops::isMidi(k)) CHECK(f.s->source(jx::s(jx::at(*ops::activeTake(k), "source"), "mediaId"))); }

  where = "keys";
  shell::setKey(f.c, "event.split", QKeySequence("Ctrl+Alt+K")); CHECK(f.c->commands["event.split"].key == QKeySequence("Ctrl+Alt+K"));
  shell::setKey(f.c, "event.glue", QKeySequence("Ctrl+Alt+K")); CHECK(f.c->commands["event.split"].key.isEmpty());
  shell::setKey(f.c, "event.split", shell::defaultKey(f.c, "event.split")); shell::setKey(f.c, "event.glue", shell::defaultKey(f.c, "event.glue")); CHECK(!QSettings().contains("keys/event.split"));
  // the focused console keeps its own keys, the arrangement gets the same key otherwise
  for (const Command& k : f.c->commands) if (k.id.startsWith("mixer.") && !k.key.isEmpty()) CHECK([&] { for (QAction* a : f.w.actions()) if (a->shortcut() == k.key && a->text() == k.title) return false; return true; }());
  where = "macros";
  shell::saveMacros(f.c, {{"t1", "Two markers", {"marker.add", "transport.barForward", "marker.add", "macro.t1"}}});
  { const auto n = jx::arr(f.d->p(), "markers").size(); f.run("macro.t1"); CHECK(jx::arr(f.d->p(), "markers").size() == n + 2); }
  CHECK(shell::loadMacros().size() == 1);
  where = "dialogs";
  for (const auto& [n, make] : std::initializer_list<std::pair<const char*, QDialog* (*)(ArrangeState*, QWidget*)>>{{"options", &shell::createOptions}, {"keys", &shell::createKeyEditor}, {"macros", &shell::createMacroEditor}, {"history", &shell::createHistory}}) {
    std::unique_ptr<QDialog> d(make(f.s, &f.w)); d->show(); shot(d.get(), (QByteArray("dialog_") + n).constData());
    if (!std::strcmp(n, "history")) { auto* l = d->findChild<QListWidget*>("history"); const int all = l->count(); CHECK(all > 5); emit l->itemClicked(l->item(2)); CHECK(f.d->undoNames().size() == 2 && l->count() == all); emit l->itemClicked(l->item(all - 1)); CHECK(f.d->undoNames().size() == all - 1); }
    if (!std::strcmp(n, "keys")) CHECK(d->findChild<QTableWidget*>()->rowCount() == f.c->commands.size());
  }
  shell::saveMacros(f.c, {});
  where = "export";
  { std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, dir + "/mix.wav", false)); d->show(); shot(d.get(), "dialog_export"); for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Export") b->click(); CHECK(waitFor([&] { return !f.s->busy(); }, 30000)); CHECK(QFile(dir + "/mix.wav").size() > 100000); }

  where = "save, open, recovery";
  { QString err; CHECK(f.w.session()->save(dir + "/s/one.tram", &err)); CHECK(!f.d->dirty()); const json was = f.d->p();
    f.run("track.addBus"); CHECK(f.d->dirty()); CHECK(f.w.session()->autosave());
    CHECK(f.w.session()->open(dir + "/s/one.tram", &err)); CHECK(f.d->p()["tracks"] == was["tracks"] && f.d->p()["pool"] == was["pool"]); CHECK(shell::Session::recent().first() == dir + "/s/one.tram");
    for (const json& x : f.d->p()["pool"]["sources"]) CHECK(QFile::exists(f.s->absPath(jx::s(x, "path"))));
    QFile bad(dir + "/bad.tram"); CHECK(bad.open(QIODevice::WriteOnly)); bad.write("{\"tracks\": 3"); bad.close(); const json keep = f.d->p(); CHECK(!f.w.openPath(dir + "/bad.tram")); CHECK(f.d->p() == keep); }
}

void testFormats(const QString& dir) {
  where = "formats";
  const QString data = TEST_DATA;
  Fix f; QString e;
  QFile::remove(dir + "/c.song");
  CHECK(QFile::copy(data + "/ccprobe.song", dir + "/c.song"));
  CHECK(f.w.openPath(dir + "/c.song")); CHECK(!f.d->p()["tracks"].empty());
  f.run("track.addInstrument");  // a built-in instrument cannot be written to .song: must warn and stay unsaved
  CHECK(f.w.session()->save(dir + "/c.song", &e)); const bool lossy = f.d->dirty(); CHECK(!jx::at(jx::at(f.d->p(), "extra"), "song").is_null());
  std::printf("song save: %s, notes: %d\n", lossy ? "kept unsaved" : "clean", int(f.w.lastProblems.size()));
  if (!e.isEmpty()) std::puts(qPrintable(e));
  f.d->edit("again", [](json& p) { p["tracks"][0]["name"] = "Second save"; });
  if (!f.w.session()->save(dir + "/c.song", &e)) { std::fprintf(stderr, "%s\n", qPrintable(e)); CHECK(false); }
  CHECK(f.w.session()->save(dir + "/own/c.tram", &e) && !f.d->dirty() && f.w.session()->path.endsWith(".tram"));
  f.run("marker.add"); CHECK(f.w.session()->save(dir + "/copy.song", &e)); CHECK(f.d->dirty() && f.w.session()->path.endsWith(".tram"));
  CHECK(f.w.openPath(data + "/canon.dawproject")); CHECK(!f.d->p()["tracks"].empty() && f.w.session()->path.isEmpty());
  // media with the same name but other content is renamed, never confused
  f.w.session()->create("empty"); const QString root = f.s->absPath("Media/x.wav"); QDir().mkpath(QFileInfo(root).path()); writeWav(root, .5, 300);
  f.d->edit("m", [](json& p) { p["pool"]["sources"].push_back({{"id", "x"}, {"path", "Media/x.wav"}}); });
  QDir().mkpath(dir + "/clash/Media"); writeWav(dir + "/clash/Media/x.wav", .5, 500);
  CHECK(f.w.session()->save(dir + "/clash/a.tram", &e)); CHECK(jx::s(f.d->p()["pool"]["sources"][0], "path") == "Media/x-2.wav"); CHECK(QFile::exists(dir + "/clash/Media/x-2.wav"));
}
// A controller is linked to parameters, moves them on screen, and what it does during playback becomes automation.
void testControl(const QString& dir) {
  where = "control";
  Fix f;
  f.run("track.addInstrument"); f.run("track.addFx");
  json& sent = const_cast<json&>(f.d->p());
  const std::string id = jx::s(sent["tracks"][0], "id"), aux = jx::s(sent["tracks"][1], "id");
  f.d->edit("setup", [&](json& p) {
    json& t = *Doc::track(p, id);
    t["sends"] = json::array({{{"id", "snd"}, {"targetTrackId", aux}, {"level", 1.0}, {"pan", 0.0}, {"point", "POST_FADER"}}});
    t["fx"]["slots"].push_back({{"id", "fil"}, {"pluginId", "sonora.filter"}, {"position", "PRE_FADER"}, {"params", json::object()}});
  });
  auto track = [&]() -> const json& { return *Doc::track(f.d->p(), id); };
  auto cc = [&](int n, int v) { json st = f.s->last.is_object() ? f.s->last : json::object(); st["events"] = json::array({{{"type", "MidiActivity"}, {"channel", 0}, {"status", 0xB0}, {"d1", n}, {"d2", v}}}); emit f.c->engine->polled(st); };
  const auto params = ui::pluginParams("sonora.filter");
  const auto cut = std::find_if(params.begin(), params.end(), [](const ui::Param& p) { return p.unit == "Hz"; });
  CHECK(cut != params.end());
  const std::string filter = "fx:fil:" + std::to_string(cut->id);
  int n = 20;
  for (const std::string& t : {std::string("volume"), std::string("pan"), std::string("send:snd:level"), filter}) { f.c->links->learn(id, t, "x"); cc(n++, 0); CHECK(!f.c->links->learning()); }
  cc(20, 127); CHECK(std::abs(jx::d(track(), "volume") - std::pow(10, .5)) < 1e-3);  // top of the fader, +10 dB
  cc(21, 127); CHECK(jx::d(track(), "pan") == 1);
  cc(23, 64);
  { const double v = ui::fxParam(track()["fx"]["slots"].back(), *cut); CHECK(v > cut->min * 5 && v < cut->max / 5); }  // middle of a logarithmic knob
  QString e; CHECK(f.w.session()->save(dir + "/links.tram", &e) && f.w.openPath(dir + "/links.tram"));
  CHECK(!f.c->links->controlOf(id, "pan").isEmpty());
  f.c->links->learn(id, "mute", "x"); cc(30, 127); CHECK(!f.c->links->learning()); cc(30, 0); CHECK(!jx::b(track(), "mute")); cc(30, 127); CHECK(jx::b(track(), "mute")); cc(30, 0);
  f.c->links->remove(id, "pan"); cc(21, 0); CHECK(jx::d(track(), "pan") == 1);

  // riding: no lanes exist, the engine runs offline, every moved parameter gets one
  f.d->edit("mode", [&](json& p) { (*Doc::track(p, id))["automationMode"] = "LATCH"; });
  auto& eng = f.c->engine->engine();
  f.c->engine->flush();
  eng.setOfflineMode(true);
  eng.play();
  std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  auto roll = [&](int blocks) { for (int i = 0; i < blocks; ++i) { eng.processBlock(nullptr, 0, out, 2, 512); if (i % 4 == 3) pump(1); } pump(50); };
  roll(8);
  CHECK(jx::arr(track(), "automation").empty());
  const size_t undo = size_t(f.d->undoNames().size());
  for (int v = 100; v >= 20; v -= 10) { cc(20, v); cc(22, v); cc(23, v); f.c->engine->flush(); roll(6); }
  roll(20);
  eng.stop(); roll(4);
  for (const std::string& t : {std::string("volume"), std::string("send:snd:level"), filter}) {
    const json* lane = nullptr;
    for (const json& a : jx::arr(track(), "automation")) if (jx::s(a, "target") == t) lane = &a;
    if (!lane) std::fprintf(stderr, "no lane for %s\n", t.c_str());
    CHECK(lane);
    const json& pts = jx::arr(*lane, "points");
    CHECK(pts.size() > 5 && jx::d(pts.front(), "value") > jx::d(pts.back(), "value"));
    for (size_t i = 1; i < pts.size(); ++i) CHECK(jx::d(pts[i], "value") <= jx::d(pts[i - 1], "value") + 1e-9);  // follows the ride, no leftovers
  }
  if (size_t(f.d->undoNames().size()) - undo >= 6) std::fprintf(stderr, "%s\n", qPrintable(f.d->undoNames().mid(qsizetype(undo)).join(" | ")));
  std::printf("ride: %d undo steps\n", int(size_t(f.d->undoNames().size()) - undo));
  CHECK(size_t(f.d->undoNames().size()) - undo < 6);
  eng.setOfflineMode(false);
}
void testEncoders(const QString& dir) {
  where = "encoders";
  if (shell::encoderPath().isEmpty()) { std::puts("ffmpeg missing: encoders not tested"); return; }
  Fix f;
  writeWav(dir + "/tone.wav", 2, 440);
  f.s->importAudio({dir + "/tone.wav"}, {}, 0);
  CHECK(waitFor([&] { return f.w.idle() && !f.d->p()["tracks"].empty(); }));
  f.c->engine->flush();
  QDir().mkpath(dir + "/enc");
  writeWav(dir + "/enc/mix.wav", .1, 100);  // a file of the user with the same name must survive
  const qint64 mine = QFileInfo(dir + "/enc/mix.wav").size();
  for (auto [fmt, ext] : {std::pair{"MP3", "mp3"}, {"OGG", "ogg"}, {"M4A", "m4a"}, {"AIFF", "aif"}}) {
    const QString to = dir + "/enc/mix." + ext;
    const json r = shell::exportAudio(f.c->engine->engine(), {{"settings", {{"bitDepth", 24}, {"channels", 2}, {"tailSeconds", 0.0}, {"source", "MASTER"}}}, {"startSeconds", 0.0}, {"endSeconds", 2.0}, {"outputPath", to.toStdString()}}, fmt, 192);
    if (r.contains("error")) std::fprintf(stderr, "%s\n", r.dump().c_str());
    CHECK(!r.contains("error") && r["files"].size() == 1);
    QProcess p; p.start(shell::encoderPath(), {"-nostdin", "-v", "error", "-i", to, "-f", "s16le", "-ac", "1", "-ar", "48000", "-"}); CHECK(p.waitForFinished(20000));
    const QByteArray pcm = p.readAllStandardOutput(); int peak = 0;
    for (qsizetype i = 0; i + 1 < pcm.size(); i += 2) peak = std::max(peak, std::abs(int(*reinterpret_cast<const qint16*>(pcm.constData() + i))));
    std::printf("%s: %.2f s, peak %d\n", fmt, pcm.size() / 96000.0, peak);
    CHECK(std::abs(pcm.size() / 96000.0 - 2) < .1 && peak > 1000);
  }
  CHECK(QFileInfo(dir + "/enc/mix.wav").size() == mine && QDir(dir + "/enc").entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
}
void testListen(const QString& dir) {
  where = "listen";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  writeWav(dir + "/loud.wav", 1, 330);
  auto& eng = f.c->engine->engine();
  eng.setOfflineMode(true);
  std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  auto peak = [&](int blocks) { float m = 0; for (int i = 0; i < blocks; ++i) { eng.processBlock(nullptr, 0, out, 2, 512); for (float x : l) m = std::max(m, std::abs(x)); } return m; };
  auto* tree = f.w.findChild<QTreeView*>(); QFileSystemModel* fs = nullptr;
  for (auto* t : f.w.findChildren<QTreeView*>()) if (auto* m = qobject_cast<QFileSystemModel*>(t->model())) { tree = t; fs = m; }
  auto* hear = f.w.findChild<QPushButton*>("listen"); CHECK(fs && hear);
  tree->setCurrentIndex(fs->index(dir + "/loud.wav"));
  const size_t tracks = f.d->p()["tracks"].size();
  hear->click(); QThreadPool::globalInstance()->waitForDone(); pump();
  CHECK(hear->isChecked() && peak(20) > .05f && f.d->p()["tracks"].size() == tracks);
  hear->click(); QThreadPool::globalInstance()->waitForDone(); pump();
  peak(4); CHECK(!hear->isChecked() && peak(4) == 0);
  eng.setOfflineMode(false);
}
void testRound2(const QString& dir) {
  where = "round 2";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  writeWav(dir + "/four.wav", 4, 220);
  f.s->importAudio({dir + "/four.wav"}, {}, 0);
  CHECK(waitFor([&] { return f.w.idle() && !f.d->p()["tracks"].empty(); }));
  const std::string id = f.d->p()["tracks"][0]["clips"][0]["id"], tr = f.d->p()["tracks"][0]["id"];
  const QString qid = QString::fromStdString(id), qtr = QString::fromStdString(tr);
  // fade curve: the handle sits on the curve and follows the mouse, one undo step
  f.d->edit("fade", [&](json& p) { p["tracks"][0]["height"] = 120.0; json& k = *Doc::clip(p, id); k["fadeIn"] = {{"length", 1.5}, {"shape", "LINEAR"}}; });
  f.c->select({qtr}, {qid}); pump();
  { const QRectF r = f.v->clipRect(qid); const double head = 16, x = r.x() + r.width() * 1.5 / 4 / 2; double y = 0;
    const size_t undo = size_t(f.d->undoNames().size());
    for (double t = r.top() + head; t < r.bottom() && !y; ++t) { QMouseEvent e(QEvent::MouseMove, QPointF(x, t), canvas->mapToGlobal(QPointF(x, t)), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(canvas, &e); if (canvas->cursor().shape() == Qt::SizeVerCursor) y = t + 5; }
    CHECK(y > 0);
    drag(canvas, {x, y}, {x, y - 14});
    const double c = jx::d(f.clip(id)["fadeIn"], "curve");
    CHECK(c > .1 && c < 1 && size_t(f.d->undoNames().size()) == undo + 1 && jx::d(f.clip(id)["fadeIn"], "length") == 1.5); }
  // second tool: Ctrl with the arrow borrows it, Alt gives the arrow back
  f.run("second.split"); f.run("tool.arrow");
  { const QPointF m = f.at(id, .5); press(canvas, m, Qt::ControlModifier); release(canvas, m, Qt::ControlModifier); }
  CHECK(f.d->p()["tracks"][0]["clips"].size() == 2); f.d->undo();
  f.run("tool.split"); f.c->select({qtr}, {});
  { const QPointF m = f.at(id, .5); press(canvas, m, Qt::AltModifier); release(canvas, m, Qt::AltModifier); }
  CHECK(f.d->p()["tracks"][0]["clips"].size() == 1 && f.c->clips.contains(qid));
  f.run("tool.arrow"); f.run("second.range");
  // automation written in the middle of a drag neither cancels it nor gets lost
  { const QPointF m = f.at(id, .5); const double was = f.q0(id);
    press(canvas, m); move(canvas, m + QPointF(60, 0));
    f.d->amend([&](json& p) { ops::addPoint(*ops::autoLane(p["tracks"][0], "volume"), 1, .5); }, "Write automation", "t");
    move(canvas, m + QPointF(200, 0)); release(canvas, m + QPointF(200, 0));
    CHECK(f.q0(id) > was + 1 && f.d->p()["tracks"][0]["automation"][0]["points"].size() == 1); }
  // inspector: turning a value lets go of it by itself
  { f.c->select({qtr}, {}); pump(); QDoubleSpinBox* vol = nullptr;
    for (auto* b : f.w.findChildren<QDoubleSpinBox*>()) if (b->accessibleName() == "Volume" && b->isVisible()) vol = b;
    CHECK(vol); vol->setValue(-6); CHECK(f.d->inGesture()); CHECK(waitFor([&] { return !f.d->inGesture(); }, 3000)); }
  where = "round 2, add tracks";
  // several tracks at once
  { const size_t undo = size_t(f.d->undoNames().size()), had = f.d->p()["tracks"].size();
    std::unique_ptr<QDialog> d(shell::createAddTracks(f.s, &f.w));
    d->findChild<QSpinBox*>("count")->setValue(4); d->findChild<QSpinBox*>("input")->setValue(3); d->findChild<QLineEdit*>("name")->setText("Drum");
    d->show(); shot(d.get(), "dialog_add_tracks");
    for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Add") b->click();
    const json& t = f.d->p()["tracks"]; CHECK(t.size() == had + 4 && size_t(f.d->undoNames().size()) == undo + 1);
    for (int i = 0; i < 4; ++i) { const json& k = t[had + size_t(i)]; CHECK(jx::s(k, "name") == "Drum " + std::to_string(i + 1) && k["input"]["hw"]["start"] == 2 + i && k["channels"] == 1); } }
  where = "round 2, template";
  // template: structure stays, material goes
  QString e; CHECK(f.w.session()->saveTemplate("My room 1/2", &e)); CHECK(shell::Session::userTemplates() == QStringList{"My room 1/2"});
  { const json was = f.d->p(); f.w.session()->create("user:My room 1/2"); const json& p = f.d->p();
    CHECK(p["tracks"].size() == was["tracks"].size() && p["pool"]["sources"].empty() && f.w.session()->path.isEmpty() && !f.d->dirty());
    for (const json& t : p["tracks"]) CHECK(jx::arr(t, "clips").empty() && jx::arr(t, "automation").empty()); CHECK(p["tracks"].back()["input"] == was["tracks"].back()["input"]); }
  f.w.showStart(true); shot(&f.w, "start_templates"); CHECK(f.w.findChild<QPushButton*>("userTemplate")); f.w.showStart(false);
  QFile::remove(shell::Session::userTemplateFile("My room 1/2"));
  where = "round 2, export question";
  f.s->importAudio({dir + "/four.wav"}, {}, 0); CHECK(waitFor([&] { return f.w.idle(); }));
  // export asks about the file it is going to write, not about what was typed
  if (!shell::encoderPath().isEmpty()) {
    QFile old(dir + "/keep.mp3"); CHECK(old.open(QIODevice::WriteOnly)); old.write("mine"); old.close();
    bool asked = false;
    std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, dir + "/keep.wav", false)); d->show();
    auto* fmt = d->findChild<QComboBox*>("format"); fmt->setCurrentIndex(fmt->findData("MP3")); d->findChild<QLineEdit*>("file")->setText(dir + "/keep.wav");
    const auto no = onBox([&](QMessageBox* m) { asked = m->text().contains("keep.mp3"); m->button(QMessageBox::No)->click(); });
    for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Export") b->click();
    pump(200); CHECK(asked); CHECK(old.open(QIODevice::ReadOnly) && old.readAll() == "mine");
  }
  where = "round 2, stems";
  // same name, and a name that is not a file name: still one file each
  f.d->edit("names", [](json& p) { for (json& t : p["tracks"]) t["name"] = "Gtr L/R"; });
  QString said; QObject::connect(f.s, &ArrangeState::message, &f.w, [&](const QString& m) { said = m; });
  // one file per track, from the dialog; a second run asks before replacing them
  for (const char* format : {"FLAC", "MP3"}) {
    if (std::string(format) == "MP3" && shell::encoderPath().isEmpty()) continue;
    const QString out = dir + "/stems_" + format, ext = QString(format).toLower(); QDir().mkpath(out);
    auto go = [&] {
      std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, out + "/song.wav", true)); d->show();
      auto* fmt = d->findChild<QComboBox*>("format"); fmt->setCurrentIndex(fmt->findData(format));
      for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Export") b->click();
      CHECK(waitFor([&] { return f.w.idle(); }, 20000)); pump(50);
    };
    go();
    const QFileInfoList made = QDir(out).entryInfoList(QDir::Files);
    if (made.size() != f.d->p()["tracks"].size()) { std::fprintf(stderr, "stems: %d of %d, %s\n", int(made.size()), int(f.d->p()["tracks"].size()), qPrintable(said)); CHECK(false); }
    for (const QFileInfo& i : made) { if (i.suffix() != ext) std::fprintf(stderr, "stem %s\n", qPrintable(i.fileName())); CHECK(i.suffix() == ext && i.size() > 0); }
    bool asked = false;
    const auto no = onBox([&](QMessageBox* m) { asked = true; m->button(QMessageBox::No)->click(); });
    go();
    CHECK(asked && QDir(out).entryInfoList(QDir::Files).size() == made.size());
  }
  where = "round 2, sections";
  // sections carry their events
  { f.w.session()->create("empty"); f.s->importAudio({dir + "/four.wav"}, {}, 0); CHECK(waitFor([&] { return f.w.idle() && !f.d->p()["tracks"].empty(); }));
    f.s->setRange(0, 8, {jx::q(f.d->p()["tracks"][0], "id")}); f.run("section.fromSelection"); f.s->globalId = jx::q(f.d->p()["regions"][0], "id");
    f.run("section.duplicate");
    const json& k = f.d->p()["tracks"][0]["clips"]; CHECK(f.d->p()["regions"].size() == 2 && k.size() == 2);
    CHECK(std::abs(ops::q0(k[1], f.s->tm()) - 8) < 1e-6);
    CHECK(jx::d(f.d->p()["regions"][0], "end") == 8 && jx::d(f.d->p()["regions"][1], "end") == 16);
    f.run("section.delete"); CHECK(f.d->p()["regions"].size() == 1 && f.d->p()["tracks"][0]["clips"].size() == 1); }
  where = "round 2, inspector drop";
  // effects dropped on the inspector go to the shown track, never to a VCA
  { f.run("track.addVca"); f.run("track.addAudio"); pump();
    QWidget* insp = nullptr;
    for (auto* b : f.w.findChildren<QDoubleSpinBox*>()) if (b->accessibleName() == "Volume") for (QWidget* w = b; w; w = w->parentWidget()) if (w->acceptDrops() && qobject_cast<QScrollArea*>(w)) insp = static_cast<QScrollArea*>(w)->viewport();
    CHECK(insp && insp->acceptDrops());
    QMimeData m; m.setData("application/x-openstudio-item", R"({"type":"plugin","id":"sonora.comp","name":"Comp"})");
    auto drop = [&](const char* kind) {
      const json* t = nullptr; for (const json& x : f.d->p()["tracks"]) if (jx::s(x, "kind") == kind) t = &x;
      const std::string id = jx::s(*t, "id"); f.c->select({QString::fromStdString(id)}, {}); pump();
      QDragEnterEvent in(QPoint(30, 30), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); in.ignore(); QApplication::sendEvent(insp, &in);
      if (in.isAccepted()) { QDropEvent e(QPointF(30, 30), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(insp, &e); }
      const json& s = jx::arr(jx::at(*Doc::track(f.d->p(), id), "fx"), "slots"); return !s.empty() && jx::s(s.back(), "pluginId") == "sonora.comp";
    };
    CHECK(drop("AUDIO")); CHECK(!drop("VCA")); }
}
void testRound3(const QString& dir) {
  where = "round 3";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  writeWav(dir + "/r3.wav", 4, 220);
  f.s->importAudio({dir + "/r3.wav"}, {}, 0);
  CHECK(waitFor([&] { return f.w.idle() && !f.d->p()["tracks"].empty(); }));
  const std::string id = f.d->p()["tracks"][0]["clips"][0]["id"], tr = f.d->p()["tracks"][0]["id"];
  const QString qid = QString::fromStdString(id), qtr = QString::fromStdString(tr);
  f.d->edit("tall", [&](json& p) { p["tracks"][0]["height"] = 120.0; }); pump();
  auto points = [&] { size_t n = 0; for (const json& l : jx::arr(f.d->p()["tracks"][0], "automation")) n += l["points"].size(); return n; };
  int at = 0;
  auto write = [&](const char* pass) { ++at; f.d->amend([&, k = at](json& p) { ops::addPoint(*ops::autoLane(p["tracks"][0], "volume"), k, .1 * k); }, "Write automation", pass); };
  auto esc = [&] { QKeyEvent e(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(canvas, &e); };
  // a pass before, during and after a move: undoing the move keeps every point
  write("a"); write("a");
  { const QPointF m = f.at(id, .5); press(canvas, m); move(canvas, m + QPointF(60, 0)); write("a"); move(canvas, m + QPointF(200, 0)); release(canvas, m + QPointF(200, 0)); }
  write("a"); CHECK(f.q0(id) > 1 && points() == 4);
  f.d->undo(); CHECK(f.q0(id) == 0 && points() == 4); f.d->undo(); CHECK(points() == 0);
  f.d->redo(); f.d->redo(); CHECK(points() == 4);
  // Escape during a drag, with a pass that began in the middle of it
  { const double was = f.q0(id); const QPointF m = f.at(id, .5); press(canvas, m); move(canvas, m + QPointF(80, 0)); write("b"); write("b"); move(canvas, m + QPointF(90, 0)); esc(); release(canvas, m + QPointF(90, 0));
    CHECK(f.q0(id) == was && points() == 6); f.d->undo(); CHECK(points() == 4 && f.q0(id) == was); }
  // the inspector's timer does not end somebody else's drag
  { f.c->select({qtr}, {}); pump(); QDoubleSpinBox* vol = nullptr;
    for (auto* b : f.w.findChildren<QDoubleSpinBox*>()) if (b->accessibleName() == "Volume" && b->isVisible()) vol = b;
    CHECK(vol); vol->setValue(vol->value() - 5);
    const double was = f.q0(id); const QPointF m = f.at(id, .5); press(canvas, m); move(canvas, m + QPointF(80, 0)); CHECK(f.d->inGesture("gesture")); pump(800); CHECK(f.d->inGesture("gesture"));
    move(canvas, m + QPointF(120, 0)); esc(); release(canvas, m + QPointF(120, 0)); CHECK(f.q0(id) == was); }
  // Alt with the range tool, a range being somewhere else
  { f.run("tool.range"); const double a = f.q1(id) + 4; f.s->setRange(a, a + 4, {qtr}); f.c->select({qtr}, {}); const QPointF m = f.at(id, .5); press(canvas, m, Qt::AltModifier); release(canvas, m, Qt::AltModifier); CHECK(f.c->clips.contains(qid)); f.run("tool.arrow"); f.s->clearRange(); }
  // arrow with range selection in the upper half
  { if (!f.c->smartArrow) f.run("arrow.smart");
    const double was = f.q0(id); QPointF a = f.at(id, .3, .3), b = f.at(id, .6, .3);
    drag(canvas, a, b); CHECK(f.s->range.valid() && f.q0(id) == was);
    const auto dbl = [&](QPointF p) { QMouseEvent e(QEvent::MouseButtonDblClick, p, canvas->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(canvas, &e); release(canvas, p); };
    dbl(f.at(id, .45, .3)); CHECK(f.d->p()["tracks"][0]["clips"].size() == 3); f.d->undo(); f.s->clearRange();
    dbl(f.at(id, .5, .3)); CHECK(f.d->p()["tracks"][0]["clips"].size() == 2); f.d->undo(); f.s->clearRange();
    const QPointF low = f.at(id, .5, .8); drag(canvas, low, low + QPointF(150, 0)); CHECK(f.q0(id) > was); f.d->undo();
    f.run("arrow.smart"); }
  // right click offers the tools
  for (bool onClip : {false, true}) {
    QStringList seen;
    QTimer::singleShot(50, [&] { if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) { for (QAction* a : m->actions()) { seen << a->text(); if (a->menu()) for (QAction* k : a->menu()->actions()) seen << k->text(); } m->close(); } });
    const QPoint p = onClip ? f.at(id, .5).toPoint() : QPoint(canvas->width() - 30, canvas->height() - 30);
    QContextMenuEvent e(QContextMenuEvent::Mouse, p, canvas->mapToGlobal(p)); QApplication::sendEvent(canvas, &e);
    CHECK(seen.indexOf("Split tool") >= 0 && seen.indexOf("Split tool") < 5);
  }
  // metronome settings
  { std::unique_ptr<QDialog> d(shell::createMetronome(f.s, &f.w)); d->show(); shot(d.get(), "dialog_metronome");
    d->findChild<QDoubleSpinBox*>("clickGain")->setValue(-20); d->findChild<QCheckBox*>("clickInPlayback")->setChecked(false); d->findChild<QSpinBox*>("countInBars")->setValue(2);
    const json& t = f.d->p()["transport"]; CHECK(std::abs(jx::d(t, "clickGain") - .1) < 1e-6 && jx::b(t, "clickDuringRecordOnly") && jx::i(t, "countInBars") == 2); }
  // a VCA takes no effect, whichever way it comes
  { f.run("track.addVca"); const QString vca = jx::q(f.d->p()["tracks"].back(), "id"); f.s->addPlugin("sonora.comp", "Comp", false, "", vca); CHECK(jx::arr(jx::at(*Doc::track(f.d->p(), vca.toStdString()), "fx"), "slots").empty()); }
  // versions: named copies, restoring can be undone and leaves the file alone
  { QString e; CHECK(!f.w.session()->saveVersion("x", &e)); CHECK(f.w.session()->save(dir + "/ver/song.tram", &e));
    f.d->edit("one", [](json& p) { p["tracks"][0]["name"] = "First"; }); CHECK(f.w.session()->saveVersion("Dry / loud", &e));
    f.d->edit("two", [](json& p) { p["tracks"][0]["name"] = "Second"; });
    const auto l = f.w.session()->versions(); CHECK(l.size() == 1 && l[0].name == "Dry / loud" && l[0].saved.isValid());
    std::unique_ptr<QDialog> d(shell::createVersions(f.w.session(), &f.w)); d->show(); d->findChild<QListWidget*>("versions")->setCurrentRow(0); shot(d.get(), "dialog_versions");
    for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Restore") b->click();
    CHECK(f.d->p()["tracks"][0]["name"] == "First" && f.w.session()->path.endsWith("song.tram") && f.d->dirty() && !jx::s(f.d->p(), "root").empty());
    CHECK(QFile::exists(f.s->absPath(jx::s(f.d->p()["pool"]["sources"][0], "path"))));
    f.d->undo(); CHECK(f.d->p()["tracks"][0]["name"] == "Second"); }
  // parts that share their notes
  { f.w.session()->create("empty"); f.run("track.addInstrument");
    json k = ops::newMidiClip(0, 4, "Riff"); k["takes"][0]["source"]["midi"]["notes"] = json::array({{{"id", "n1"}, {"pitch", 60}, {"velocity", 90}, {"startQn", 1.1}, {"lengthQn", .5}}});
    const QString a = jx::q(k, "id"); f.d->edit("part", [&](json& p) { p["tracks"][0]["clips"].push_back(k); });
    f.c->select({}, {a}); f.run("edit.duplicateShared");
    const json& c = f.d->p()["tracks"][0]["clips"]; CHECK(c.size() == 2 && ops::sharedContent(f.d->p()).size() == 1); const QString b = jx::q(c[1], "id");
    auto pitch = [&](int i) { return jx::i(jx::arr(*ops::midiOf(f.d->p(), *ops::activeTake(f.d->p()["tracks"][0]["clips"][i])), "notes")[0], "pitch"); };
    shot(&f.w, "shared_parts");
    f.c->select({}, {a, b}); f.run("event.transposeUp"); CHECK(pitch(0) == 61 && pitch(1) == 61);
    f.d->edit("q", [&](json& p) { ops::quantize(p, {a, b}, 1, 1, 0, TimeMap(p)); }); CHECK(jx::d(jx::arr(*ops::midiOf(f.d->p(), *ops::activeTake(f.d->p()["tracks"][0]["clips"][1])), "notes")[0], "startQn") == 1);
    f.c->select({}, {b}); f.run("edit.separateShared"); f.run("event.transposeUp"); CHECK(pitch(0) == 61 && pitch(1) == 62 && ops::sharedContent(f.d->p()).empty());
    f.d->undo(); f.d->undo(); f.c->select({}, {a, b}); f.run("event.glue"); const json& g = f.d->p()["tracks"][0]["clips"]; CHECK(g.size() == 1 && ops::midiOf(f.d->p(), *ops::activeTake(g[0]))->at("notes").size() == 2);  // the notes of shared parts are not lost
    f.d->undo(); f.c->select({}, {a}); f.run("edit.duplicate"); CHECK(ops::sharedContent(f.d->p()).size() == 1 && !jx::s(jx::at(ops::activeTake(f.d->p()["tracks"][0]["clips"].back())->at("source"), "midi"), "id").empty()); }
  // a template made from a frozen track gets the real track, and its name may start with a dot
  { f.w.session()->create("empty"); f.run("track.addInstrument"); json k = ops::newMidiClip(0, 4, "x"); f.d->edit("part", [&](json& p) { p["tracks"][0]["clips"].push_back(k); });
    const json fx = f.d->p()["tracks"][0]["fx"]; f.s->freeze(jx::q(f.d->p()["tracks"][0], "id"), true); CHECK(waitFor([&] { return jx::s(f.d->p()["tracks"][0], "kind") == "AUDIO"; }, 20000));
    QString e; CHECK(f.w.session()->saveTemplate(".live", &e) && shell::Session::userTemplates().contains(".live"));
    f.w.session()->create("user:.live"); const json& t = f.d->p()["tracks"][0]; CHECK(jx::s(t, "kind") == "INSTRUMENT" && t["fx"] == fx && t["clips"].empty() && !jx::at(jx::at(t, "extra"), "frozen").is_object());
    QFile::remove(shell::Session::userTemplateFile(".live")); }
  // a dot in the name is not an extension
  { std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, dir + "/x.wav", false)); d->show(); auto* file = d->findChild<QLineEdit*>("file"); auto* fmt = d->findChild<QComboBox*>("format");
    file->setText(dir + "/mix v1.2"); fmt->setCurrentIndex(fmt->findData("FLAC")); emit fmt->activated(fmt->currentIndex()); CHECK(file->text() == dir + "/mix v1.2.flac"); }
}
void testSmallTools(const QString& dir) {
  where = "small tools";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  writeWav(dir + "/hits.wav", 2, 220);  // a burst every half second
  f.s->importAudio({dir + "/hits.wav"}, {}, 0); CHECK(waitFor([&] { return f.w.idle() && !f.d->p()["tracks"].empty(); }));
  auto cursor = [&] { return f.s->tm().sec(f.c->cursorQn); };
  auto tab = [&](Qt::Key k) { const double was = cursor(); QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier); QApplication::sendEvent(canvas, &e); CHECK(e.isAccepted()); CHECK(waitFor([&] { return f.w.idle() && cursor() != was; }, 5000)); };
  f.s->setCursor(.2); tab(Qt::Key_Tab); CHECK(std::abs(cursor() - .5) < .02); tab(Qt::Key_Tab); CHECK(std::abs(cursor() - 1) < .02); f.run("cursor.previousTransient"); pump(); CHECK(std::abs(cursor() - .5) < .02);
  // strip silence: the bursts stay where they were, the tails between them go
  const QString id = jx::q(f.d->p()["tracks"][0]["clips"][0], "id"); f.c->select({}, {id});
  CHECK(waitFor([&] { return f.s->loudParts(*ops::findClip(f.d->p(), id.toStdString()), -30, .05, 0, 0).has_value(); }));
  { const size_t undo = size_t(f.d->undoNames().size());
    std::unique_ptr<QDialog> d(shell::createStripSilence(f.s, &f.w)); d->show();
    d->findChild<QDoubleSpinBox*>("level")->setValue(-20); d->findChild<QDoubleSpinBox*>("gap")->setValue(50); d->findChild<QDoubleSpinBox*>("before")->setValue(0); d->findChild<QDoubleSpinBox*>("after")->setValue(0);
    shot(d.get(), "dialog_strip"); CHECK(d->findChild<QLabel*>("info")->text().contains("4"));
    for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Strip") b->click();
    const json& c = f.d->p()["tracks"][0]["clips"]; CHECK(c.size() == 4 && size_t(f.d->undoNames().size()) == undo + 1);
    for (int i = 0; i < 4; ++i) { const double a = ops::secStart(c[i], f.s->tm()); CHECK(std::abs(a - .5 * i) < .01 && std::abs(jx::d(*ops::activeTake(c[i]), "startOffset") - a) < 1e-6 && ops::secLen(c[i], f.s->tm()) < .4); }
    f.d->undo(); CHECK(f.d->p()["tracks"][0]["clips"].size() == 1); }
  // notes land on the grid while recording, only where the track asks for it
  { f.run("track.addInstrument"); const std::string t = jx::s(f.d->p()["tracks"].back(), "id");
    auto rec = [&] { json st = f.s->last.is_object() ? f.s->last : json::object(); st["events"] = json::array({{{"type", "MidiRecorded"}, {"trackId", t}, {"startSeconds", 0.0}, {"startQn", 0.3}, {"notes", json::array({{{"pitch", 60}, {"velocity", 90}, {"startQn", .8}, {"lengthQn", .4}}})}, {"events", json::array()}}}); emit f.c->engine->polled(st);
      const json& c = Doc::track(f.d->p(), t)->at("clips").back(); return ops::q0(c, f.s->tm()) + jx::d(jx::arr(*ops::midiOf(f.d->p(), *ops::activeTake(c)), "notes")[0], "startQn"); };
    NEAR(rec(), 1.1, 1e-6);
    f.d->edit("q", [&](json& p) { jx::obj(*Doc::track(p, t), "extra")["recordQuantize"] = .5; }); NEAR(rec(), 1.0, 1e-6); }
  // the computer keyboard plays, records its note-off, and leaves text fields alone
  { json seen = json::array(); QObject::connect(f.c->engine, &EngineBridge::polled, &f.w, [&](const json& st) { for (const json& e : jx::arr(st, "events")) if (jx::s(e, "type") == "MidiActivity") seen.push_back(e); });
    auto key = [&](QEvent::Type ty, int k) { QWidget* w = QApplication::focusWidget() ? QApplication::focusWidget() : canvas; QKeyEvent e(ty, k, Qt::NoModifier, QString(QChar(k)).toLower()); QApplication::sendEvent(w, &e); };
    canvas->setFocus(); const bool snap = f.c->snap; f.run("midi.keyboard");
    key(QEvent::KeyPress, Qt::Key_D); key(QEvent::KeyRelease, Qt::Key_D); key(QEvent::KeyPress, Qt::Key_X); key(QEvent::KeyRelease, Qt::Key_X); key(QEvent::KeyPress, Qt::Key_A); key(QEvent::KeyRelease, Qt::Key_A);
    CHECK(waitFor([&] { return seen.size() >= 4; }, 3000)); CHECK(seen[0]["d1"] == 64 && seen[1]["status"] == 0x80 && seen[1]["d1"] == 64 && seen[2]["d1"] == 72 && f.c->snap == snap);
    f.run("midi.keyboard"); const size_t n = seen.size(); key(QEvent::KeyPress, Qt::Key_S); key(QEvent::KeyRelease, Qt::Key_S); pump(150); CHECK(seen.size() == n); }
}
void testRound4(const QString& dir) {
  where = "round 4";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto* ses = f.w.session(); QString err;
  auto cc = [&](int v) { json st = f.s->last.is_object() ? f.s->last : json::object(); st["events"] = json::array({{{"type", "MidiActivity"}, {"channel", 0}, {"status", 0xB0}, {"d1", 7}, {"d2", v}}}); emit f.c->engine->polled(st); };
  f.run("track.addInstrument");
  const std::string tr = f.d->p()["tracks"][0]["id"];
  json part = ops::newMidiClip(0, 4, "part"); part["takes"][0]["source"]["midi"]["notes"].push_back({{"id", "n1"}, {"pitch", 60}, {"velocity", 100}, {"startQn", 0.0}, {"lengthQn", 1.0}, {"channel", 0}});
  const std::string a = part["id"];
  f.d->edit("part", [&](json& p) { p["tracks"][0]["clips"].push_back(part); p["tracks"][0]["height"] = 100.0; }); pump();
  auto clips = [&]() -> const json& { return f.d->p()["tracks"][0]["clips"]; };
  auto linked = [&] { return ops::sharedContent(f.d->p()).size() == 1; };
  // E3: a controller between press and first move does not drop the drag; undo takes back the move only
  f.d->edit("link", [&](json& p) { p["extra"]["midiLinks"] = json::array({{{"channel", 0}, {"cc", 7}, {"track", tr}, {"target", "volume"}}}); });
  { const QPointF at = f.at(a); const double bar = 4 * f.s->pxQn, vol = jx::d(f.d->p()["tracks"][0], "volume");
    press(canvas, at); cc(20); for (int i = 1; i <= 4; ++i) move(canvas, at + QPointF(bar * i / 4, 0)); release(canvas, at + QPointF(bar, 0));
    NEAR(f.q0(a), 4, .3); CHECK(jx::d(f.d->p()["tracks"][0], "volume") != vol); f.d->undo(); NEAR(f.q0(a), 0, 1e-6); CHECK(jx::d(f.d->p()["tracks"][0], "volume") != vol); }
  // E2: what moves stays linked, what is copied does not
  f.c->select({}, {QString::fromStdString(a)}); f.run("edit.duplicateShared"); CHECK(clips().size() == 2 && linked());
  { const std::string b = clips()[1]["id"]; const json saved = f.d->p();
    f.c->select({}, {QString::fromStdString(b)}); f.run("edit.cut"); CHECK(clips().size() == 1); f.s->setCursor(16); f.run("edit.paste"); CHECK(clips().size() == 2 && linked());
    f.s->setCursor(24); f.run("edit.paste"); CHECK(clips().size() == 3 && ops::sharedContent(f.d->p()).size() == 1 && !jx::at(jx::at(*ops::activeTake(clips()[2]), "source"), "midi").is_null() && jx::at(jx::at(*ops::activeTake(clips()[2]), "source"), "midi").is_object());
    f.d->edit("back", [&](json& p) { p = saved; });
    f.s->setRange(4, 8, {QString::fromStdString(tr)}); f.c->tool = AppContext::Range; const QPointF at = f.at(b);
    drag(canvas, at, at + QPointF(8 * f.s->pxQn, 0)); CHECK(clips().size() == 2 && linked()); CHECK(ops::q0(clips()[1], f.s->tm()) > 8);
    f.d->edit("back", [&](json& p) { p = saved; }); f.s->setRange(4, 8, {QString::fromStdString(tr)});
    drag(canvas, f.at(b), f.at(b) + QPointF(8 * f.s->pxQn, 0), Qt::AltModifier); CHECK(clips().size() == 3 && linked());  // the copy is on its own
    f.d->edit("back", [&](json& p) { p = saved; }); f.s->clearRange(); f.c->tool = AppContext::Arrow; }
  // U10: one edge for two neighbours, one undo step
  { const std::string b = clips()[1]["id"]; pump(); const QRectF r = f.v->clipRect(QString::fromStdString(a)); const QPointF at(r.right() - 1, r.bottom() - 4); const size_t steps = size_t(f.d->undoNames().size());
    move(canvas, at); drag(canvas, at, at - QPointF(f.s->pxQn, 0)); NEAR(f.q1(a), 3, .26); NEAR(f.q1(a), f.q0(b), 1e-6); NEAR(f.q1(b), 8, 1e-6); CHECK(size_t(f.d->undoNames().size()) == steps + 1); f.d->undo(); NEAR(f.q0(b), 4, 1e-6);
    const QPointF up(r.right() - 1, r.center().y()); drag(canvas, up, up - QPointF(f.s->pxQn, 0)); CHECK(std::abs(f.q1(a) - f.q0(b)) > .5); f.d->undo(); }
  // U11: below the last track the event gets a track of its own kind, and dragging on does not make more
  { const std::string b = clips()[1]["id"]; const QPointF at = f.at(b); const size_t n = f.d->p()["tracks"].size(), steps = size_t(f.d->undoNames().size());
    press(canvas, at); for (int y : {300, 340, 200, 120, 125, 320}) move(canvas, {at.x(), at.y() + y}); release(canvas, {at.x(), at.y() + 320});
    CHECK(f.d->p()["tracks"].size() == n + 1); const json& t = f.d->p()["tracks"].back(); CHECK(t["kind"] == "INSTRUMENT" && t["clips"].size() == 1 && t["clips"][0]["id"] == b && t["id"] != tr && clips().size() == 1 && linked());
    CHECK(size_t(f.d->undoNames().size()) == steps + 1); f.d->undo(); CHECK(f.d->p()["tracks"].size() == n && clips().size() == 2); }
  // F12: with the switch off, Stop leaves the cursor where the music was
  { auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
    auto roll = [&](int blocks) { for (int i = 0; i < blocks; ++i) { eng.processBlock(nullptr, 0, out, 2, 512); if (i % 4 == 3) pump(1); } pump(80); };
    auto listen = [&] { f.run("transport.play"); roll(120); CHECK(f.s->playing && f.s->posQn > 1); const double at = f.s->posQn; f.run("transport.stop"); roll(8); CHECK(!f.s->playing); return at; };
    const bool was = f.s->returnToStart; if (!was) f.run("transport.returnToStart");
    f.s->setCursor(0); listen(); NEAR(f.c->cursorQn, 0, 1e-9);
    f.run("transport.returnToStart"); const double at = listen(); NEAR(f.c->cursorQn, at, .05); NEAR(f.s->posQn, at, .05);
    if (was) f.run("transport.returnToStart"); }
  // F10: the name of the file gives its tempo, and a stretching track fits it
  { CHECK(ops::tempoInName("x_100bpm") == 100 && ops::tempoInName("Drums 92.5 BPM") == 92.5 && ops::tempoInName("bpm 7") == 0 && ops::tempoInName("take 1999") == 0);
    writeWav(dir + "/x_100bpm.wav", 2.4, 220); f.run("track.addAudio"); const std::string t = f.d->p()["tracks"].back()["id"].get<std::string>() == tr ? f.d->p()["tracks"][0]["id"] : f.d->p()["tracks"].back()["id"];
    f.d->edit("mode", [&](json& p) { jx::obj(*Doc::track(p, t), "extra")["tempoMode"] = "stretch"; });
    f.s->importAudio({dir + "/x_100bpm.wav"}, QString::fromStdString(t), 0); CHECK(waitFor([&] { return f.w.idle() && !Doc::track(f.d->p(), t)->at("clips").empty(); }));
    const json& k = Doc::track(f.d->p(), t)->at("clips")[0]; NEAR(ops::secLen(k, f.s->tm()), 2.0, 1e-3); NEAR(ops::q1(k, f.s->tm()), 4, 1e-2); NEAR(jx::d(*ops::activeTake(k), "playRate"), 1.2, 1e-6); }
  // U12: hidden tracks leave the arrangement, not the project or the console
  { const size_t rows = f.v->rows.size(); f.c->select({QString::fromStdString(tr)}, {}); f.run("track.hide"); CHECK(f.v->rows.size() < rows && f.c->tracks.isEmpty()); f.run("edit.selectAll"); CHECK(!f.c->clips.contains(QString::fromStdString(a)));
    f.run("track.list"); pump(); QListWidget* l = nullptr; for (auto* x : f.w.findChildren<QListWidget*>("tracks")) if (x->isVisible()) l = x; CHECK(l && l->count() == int(f.d->p()["tracks"].size()) && l->item(0)->checkState() == Qt::Unchecked);
    shot(l->window(), "dialog_tracklist"); shot(&f.w, "round4"); l->item(0)->setCheckState(Qt::Checked); CHECK(f.v->rows.size() == rows || (pump(), f.v->rows.size() == rows)); f.run("track.hide"); f.run("track.showAll"); l->window()->close(); }
  // E6: the metronome dialog follows the session
  { std::unique_ptr<QDialog> d(shell::createMetronome(f.s, &f.w)); auto* b = d->findChild<QDoubleSpinBox*>("clickGain"); const size_t n = size_t(f.d->undoNames().size()); b->setValue(-12); CHECK(std::abs(b->value() + 12) < .01); f.d->undo(); CHECK(std::abs(b->value() + 6) < .1 && size_t(f.d->undoNames().size()) == n); }
  // E5 and E1: versions go along with Save as, and never end up in another session
  { QDir().mkpath(dir + "/v4/other"); CHECK(ses->save(dir + "/v4/a.tram", &err)); CHECK(ses->saveVersion("first", &err)); CHECK(ses->save(dir + "/v4/other/a2.tram", &err));
    CHECK(ses->versions().size() == 1 && ses->versions()[0].name == "first" && ses->versions()[0].file.contains("/other/"));
    f.run("file.restoreVersion"); pump(); const QString old = ses->versions()[0].file; auto* l = f.w.findChild<QListWidget*>("versions"); CHECK(l && l->isVisible()); QPointer<QListWidget> gone = l;
    ses->create("empty"); QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); pump(); CHECK(!gone || !gone->isVisible());
    CHECK(ses->save(dir + "/v4/b.tram", &err)); CHECK(!ses->restoreVersion(old, &err) && !err.isEmpty()); CHECK(f.d->p()["tracks"].empty()); }
}
void testRound5(const QString& dir) {
  where = "round 5";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto* ses = f.w.session(); QString err;
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto steps = [&] { return size_t(f.d->undoNames().size()); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd) { QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id")); f.run(cmd); for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) return jx::s(t, "id"); CHECK(false); return std::string(); };
  auto note = [](int pitch, double at, double len) { return json{{"id", newId("nt")}, {"pitch", pitch}, {"velocity", 100}, {"startQn", at}, {"lengthQn", len}, {"channel", 0}}; };
  auto render = [&](const char* name) {  // what the engine plays in the first four seconds
    f.c->engine->flush();
    const QString out = dir + "/" + name + ".wav"; QFile::remove(out);
    const json r = json::parse(f.c->engine->engine().render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}, {"tailSeconds", 0}}}, {"startSeconds", 0.0}, {"endSeconds", 4.0}, {"outputPath", out.toStdString()}}.dump()), nullptr, false);
    CHECK(r.is_object() && !r.contains("error")); sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(out.toStdString(), w)); std::vector<float> v(size_t(w.frames)); for (size_t i = 0; i < v.size(); ++i) v[i] = w.data[i * size_t(w.channels)]; return v; };
  auto differ = [](const std::vector<float>& a, const std::vector<float>& b) { CHECK(a.size() == b.size()); float d = 0; for (size_t i = 0; i < a.size(); ++i) d = std::max(d, std::fabs(a[i] - b[i])); return d; };
  auto peak = [](const std::vector<float>& a, double s0, double s1) { float d = 0; for (size_t i = size_t(s0 * 48000); i < size_t(s1 * 48000) && i < a.size(); ++i) d = std::max(d, std::fabs(a[i])); return d; };

  // N1: quantizing never makes the take longer nor erases past it; in a loop an early note is the downbeat
  const std::string inst = add("track.addInstrument");
  { json two = ops::newMidiClip(4, 4, "bar 2"); const std::string id = two["id"];
    f.d->edit("t", [&](json& p) { json& t = *Doc::track(p, inst); t["clips"].push_back(two); t["recMode"] = "MIDI_REPLACE"; t["extra"]["recordQuantize"] = 1.0; });
    auto rec = [&](double at) { json st = f.s->last.is_object() ? f.s->last : json::object(); st["events"] = json::array({{{"type", "MidiRecorded"}, {"trackId", inst}, {"startSeconds", 0.0}, {"startQn", 0.0}, {"notes", json::array({{{"pitch", 60}, {"velocity", 90}, {"startQn", at}, {"lengthQn", .1}}})}, {"events", json::array()}}}); emit f.c->engine->polled(st);
      const json c = track(inst)["clips"].back(); NEAR(ops::q0(c, f.s->tm()), 0, 1e-9); NEAR(ops::q1(c, f.s->tm()), 4, 1e-9); CHECK(ops::findClip(f.d->p(), id)); return jx::d(jx::arr(*ops::midiOf(f.d->p(), *ops::activeTake(c)), "notes")[0], "startQn"); };
    NEAR(rec(3.8), 3.8, 1e-9); NEAR(rec(1.2), 1, 1e-9);
    f.d->edit("loop", [](json& p) { p["loop"] = {{"start", 0.0}, {"end", 4.0}, {"enabled", true}, {"timeBase", "BEATS"}}; }); NEAR(rec(3.8), 0, 1e-9);
    const QString last = jx::q(track(inst)["clips"].back(), "id"); f.c->select({}, {last}); f.run("event.restoreTiming"); NEAR(jx::d(jx::arr(*ops::midiOf(f.d->p(), *ops::activeTake(clipOf(f.d->p(), last.toStdString()))), "notes")[0], "startQn"), 3.8, 1e-9);
    f.d->edit("clean", [&](json& p) { json& t = *Doc::track(p, inst); t["clips"] = json::array(); t.erase("recMode"); t.erase("extra"); p.erase("loop"); }); }

  // U15: loop fields
  { auto* a = f.w.findChild<QLineEdit*>("loopStart"); auto* b = f.w.findChild<QLineEdit*>("loopEnd"); CHECK(a && b && a->isVisible() && b->isVisible());
    auto type = [&](QLineEdit* e, const char* t) { e->setFocus(); e->selectAll(); for (const char* c = t; *c; ++c) { QKeyEvent k(QEvent::KeyPress, 0, Qt::NoModifier, QString(*c)); QApplication::sendEvent(e, &k); } QKeyEvent k(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); QApplication::sendEvent(e, &k); };
    f.d->edit("loop", [](json& p) { p["loop"] = {{"start", 0.0}, {"end", 4.0}, {"enabled", true}, {"timeBase", "TIME"}}; }); const size_t n = steps();
    type(b, "5.1"); CHECK(steps() == n + 1); const json& l = f.d->p()["loop"]; NEAR(jx::d(l, "end"), 16, 1e-6); NEAR(jx::d(l, "start"), 0, 1e-6); CHECK(l["timeBase"] == "BEATS" && l["enabled"] == true);
    type(a, "3.1"); NEAR(jx::d(f.d->p()["loop"], "start"), 8, 1e-6); type(a, "9.1"); CHECK(steps() == n + 2); NEAR(jx::d(f.d->p()["loop"], "start"), 8, 1e-6); type(a, "what"); CHECK(steps() == n + 2 && a->text() == f.s->tm().bars(8));
    f.d->undo(); f.d->undo(); f.d->edit("x", [](json& p) { p.erase("loop"); }); }

  // F14: transpose and velocity of one part, in one of two linked copies, heard and not written
  { json part = ops::newMidiClip(0, 4, "part"); part["takes"][0]["source"]["midi"]["notes"].push_back(note(60, 0, 1));
    f.d->edit("part", [&](json& p) { Doc::track(p, inst)->at("clips").push_back(part); }); pump();
    f.c->select({}, {jx::q(part, "id")}); f.run("edit.duplicateShared"); const std::string b = track(inst)["clips"][1]["id"]; const json notes = *ops::midiOf(f.d->p(), *ops::activeTake(f.clip(b)));
    f.c->select({}, {q(b)}); pump(); QDoubleSpinBox *tr = nullptr, *ve = nullptr; for (auto* x : f.w.findChildren<QDoubleSpinBox*>()) if (x->isVisible()) { if (x->accessibleName() == "Transpose") tr = x; if (x->accessibleName() == "Velocity") ve = x; } CHECK(tr && ve);
    tr->setValue(12); ve->setValue(-50); shot(&f.w, "part_inspector");
    CHECK(*ops::midiOf(f.d->p(), *ops::activeTake(f.clip(b))) == notes && ops::sharedContent(f.d->p()).size() == 1); CHECK(jx::d(*ops::activeTake(track(inst)["clips"][0]), "pitchSemis") == 0);
    json own = f.clip(b); ops::separate(f.d->p(), own); const json h = ops::heardNotes(own, f.s->tm()); CHECK(h.size() == 1 && h[0]["pitch"] == 72 && h[0]["velocity"] == 50);
    const auto soft = render("soft"); f.d->edit("loud", [&](json& p) { ops::activeTake(*Doc::clip(p, b))->erase("velocityOffset"); }); const auto loud = render("loud"); CHECK(peak(loud, 2, 2.5) > .01 && peak(soft, 2, 2.5) < peak(loud, 2, 2.5) * .9); f.d->undo(); }

  // U13: note fields, and the defaults of the pencil
  { const std::string part = track(inst)["clips"][0]["id"]; f.d->edit("n", [&](json& p) { json& c = *Doc::clip(p, part); ops::separate(p, c); json& m = *ops::midiOf(p, *ops::activeTake(c)); m["notes"] = json::array({note(60, 1, .5), note(64, 2, .5)}); });
    f.run("view.editor"); emit f.c->openEditor(q(part)); pump(); auto* bar = f.w.findChild<QWidget*>("noteBar"); CHECK(bar && bar->isVisible());
    auto* len = bar->findChild<QDoubleSpinBox*>("noteLength"); auto* pit = bar->findChild<QSpinBox*>("notePitch"); auto* vel = bar->findChild<QSpinBox*>("noteVelocity"); auto* st = bar->findChild<QLineEdit*>("noteStart"); auto* en = bar->findChild<QLineEdit*>("noteEnd"); auto* mu = bar->findChild<QCheckBox*>("noteMuted");
    auto notes = [&]() -> const json& { return jx::arr(*ops::midiOf(f.d->p(), *ops::activeTake(f.clip(part))), "notes"); };
    auto type = [&](QLineEdit* e, const QString& t) { e->setFocus(); e->setText(t); e->setModified(true); QKeyEvent k(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); QApplication::sendEvent(e, &k); };
    CHECK(!st->isEnabled() && vel->value() == 100); vel->setValue(40); CHECK(notes()[0]["velocity"] == 100);  // nothing selected: what the pencil will use
    f.run("note.select.all"); CHECK(st->isEnabled() && pit->value() == 60 && vel->value() == 100); const size_t n = steps();
    pit->setValue(62); CHECK(notes()[0]["pitch"] == 62 && notes()[1]["pitch"] == 66 && steps() == n + 1); vel->setValue(30); CHECK(notes()[0]["velocity"] == 30 && notes()[1]["velocity"] == 30);
    len->setValue(.25); NEAR(jx::d(notes()[1], "lengthQn"), .25, 1e-9); type(st, "1.3"); NEAR(jx::d(notes()[0], "startQn"), 2, 1e-6); NEAR(jx::d(notes()[1], "startQn"), 3, 1e-6); type(en, "1.4"); NEAR(jx::d(notes()[0], "lengthQn"), 1, 1e-6); NEAR(jx::d(notes()[1], "lengthQn"), 1, 1e-6);
    mu->setChecked(true); CHECK(notes()[1]["muted"] == true); mu->setChecked(false);
    auto pitch = pit->findChild<QLineEdit*>(); pitch->setText("c#" + pit->text().mid(pit->text().size() - 1)); pit->interpretText(); CHECK(notes()[0]["pitch"].get<int>() % 12 == 1);
    shot(&f.w, "note_fields");
    f.run("note.restoreTiming"); f.d->edit("off", [&](json& p) { jx::arr(*ops::midiOf(p, *ops::activeTake(*Doc::clip(p, part))), "notes")[0]["startQn"] = 1.9; }); f.c->gridQn = 1; f.run("note.quantizeHalf"); NEAR(jx::d(notes()[0], "startQn"), 1.95, 1e-6); f.run("note.quantize"); NEAR(jx::d(notes()[0], "startQn"), 2, 1e-6); f.run("note.restoreTiming"); NEAR(jx::d(notes()[0], "startQn"), 1.9, 1e-6);
    f.run("view.editor"); }

  // audio: a file with a hit every half second, starting off the grid
  writeWav(dir + "/hits_120bpm.wav", 2, 220); f.d->edit("quiet", [&](json& p) { (*Doc::track(p, inst))["mute"] = true; });
  const std::string au = add("track.addAudio"); f.s->importAudio({dir + "/hits_120bpm.wav"}, q(au), 0); CHECK(waitFor([&] { return f.w.idle() && !track(au)["clips"].empty(); }));
  const std::string wav = track(au)["clips"][0]["id"]; const std::string media = jx::s(jx::at(*ops::activeTake(f.clip(wav)), "source"), "mediaId");
  auto marks = [&](const std::string& id) -> const json& { return jx::arr(*ops::activeTake(f.clip(id)), "stretchMarkers"); };
  f.d->edit("move", [&](json& p) { (*Doc::clip(p, wav))["position"] = .1; }); f.c->gridQn = 1;
  // F13: the hits go to the grid, the event stays; at 50 % half way; restored in one step
  { f.c->select({}, {q(wav)}); const size_t n = steps(); f.run("event.quantize"); CHECK(waitFor([&] { return f.w.idle() && steps() == n + 1; })); NEAR(ops::secStart(f.clip(wav), f.s->tm()), .1, 1e-9);
    CHECK(marks(wav).size() == 3); for (int i = 0; i < 3; ++i) { NEAR(jx::d(marks(wav)[i], "dstPos"), .4 + .5 * i, 1e-6); NEAR(jx::d(marks(wav)[i], "srcPos"), .5 * (i + 1), .02); }
    const auto out = render("quantized"); const auto on = sonora::dsp::detectTransients(out.data(), int(out.size()), 48000).timesSec; for (double want : {.5, 1.0, 1.5}) { double d = 9; for (double t : on) d = std::min(d, std::fabs(t - want)); CHECK(d < .03); }
    f.run("event.quantize"); CHECK(waitFor([&] { return f.w.idle(); })); NEAR(jx::d(marks(wav)[2], "dstPos"), 1.4, 1e-6);  // doing it again changes nothing
    shot(&f.w, "audio_quantized"); f.run("event.restoreTiming"); CHECK(marks(wav).empty()); f.run("event.quantizeHalf"); CHECK(waitFor([&] { return f.w.idle() && !marks(wav).empty(); })); NEAR(jx::d(marks(wav)[0], "dstPos"), .45, .02); f.run("event.restoreTiming"); }
  // grouped events follow the hits of the first; markers keep their place in time through stretch, trim and slip
  { json twin = f.clip(wav); twin["id"] = "twin"; f.d->edit("twin", [&](json& p) { json& c = Doc::track(p, au)->at("clips"); c[0]["groupId"] = "g"; twin["groupId"] = "g"; twin["takes"][0]["startOffset"] = .05; c.push_back(twin); });
    f.c->select({}, {q(wav)}); f.run("event.quantize"); CHECK(waitFor([&] { return f.w.idle() && !marks(wav).empty(); })); CHECK(marks("twin").size() == 3); for (int i = 0; i < 3; ++i) { NEAR(jx::d(marks("twin")[i], "dstPos"), jx::d(marks(wav)[i], "dstPos"), 1e-9); NEAR(jx::d(marks("twin")[i], "srcPos"), jx::d(marks(wav)[i], "srcPos") + .05, 1e-6); }
    f.d->undo(); f.d->undo();
    json k = f.clip(wav); const TimeMap& m = f.s->tm(); k["takes"][0]["stretchMarkers"] = json::array({{{"srcPos", .5}, {"dstPos", .4}}}); const double len = ops::secLen(k, m); auto src = [&](const json& c, double at) { return ops::srcAt(*ops::activeTake(c), at - ops::secStart(c, m), ops::secLen(c, m)); };
    json s = k; ops::stretch(s, m.qn(.1 + 2 * len), m); NEAR(src(s, .1 + .8), .5, 1e-6); NEAR(ops::heardAt(*ops::activeTake(s), .5, 2 * len), .8, 1e-6);
    for (double cut : {.3, .9}) { json c = k; ops::setBounds(c, m.qn(cut), ops::q1(c, m), m); for (double t : {.95, 1.2, 1.7}) NEAR(src(c, t), src(k, t), 1e-6); ops::setBounds(c, m.qn(.1), ops::q1(c, m), m); NEAR(src(c, 1.2), src(k, 1.2), 1e-6); }
    json l = k; ops::slip(l, .2, m); NEAR(src(l, .1 + .4 + .1), .5, 1e-6); }

  // N2: every pass of a looped event is analysed
  { f.d->edit("loop", [&](json& p) { json& c = *Doc::clip(p, wav); c["position"] = 0.0; c["loopSource"] = true; c["length"] = 8.0; }); CHECK(waitFor([&] { return f.s->loudParts(f.clip(wav), -30, .05, 0, 0).has_value(); }));
    const auto l = *f.s->loudParts(f.clip(wav), -20, .05, 0, 0); CHECK(l.size() == 16); NEAR(l[15].first, 7.5, .02); const json before = f.d->p(); const auto a = render("looped");
    f.d->edit("strip", [&](json& p) { ops::keepParts(p, wav, l, 0, TimeMap(p)); }); CHECK(track(au)["clips"].size() == 16); const auto b = render("stripped"); CHECK(peak(b, 2.0, 2.2) > .3 && peak(b, 3.5, 3.7) > .3); for (double t : {0.0, 1.0, 2.5, 3.5}) NEAR(peak(a, t, t + .1), peak(b, t, t + .1), .01);
    f.d->edit("back", [&](json& p) { p = before; json& c = *Doc::clip(p, wav); c.erase("loopSource"); c["length"] = 2.0; }); }

  // F15: unrelated audio becomes one event without rendering, sounds the same, and comes apart as it was
  { f.d->edit("two", [&](json& p) { json& c = Doc::track(p, au)->at("clips"); c[0]["length"] = .8; c[0]["gain"] = .5; c[0]["fadeIn"] = {{"length", .1}, {"shape", "LINEAR"}}; json k = ops::newAudioClip(media, 1.2, .9, "second"); k["id"] = "sec"; k["fadeOut"] = {{"length", .3}, {"shape", "SMOOTH"}}; k["takes"][0]["startOffset"] = .5; k["takes"][0]["pitchSemis"] = 0.0; c.push_back(k); });
    const json before = f.d->p(); const size_t files = f.d->p()["pool"]["sources"].size(), n = steps(); const auto a = render("loose");
    f.c->select({}, {q(wav), "sec"}); f.run("event.glue"); const json& cs = track(au)["clips"]; CHECK(cs.size() == 1 && ops::isPart(cs[0]) && steps() == n + 1 && f.d->p()["pool"]["sources"].size() == files && f.w.idle()); const std::string part = cs[0]["id"];
    NEAR(ops::secStart(cs[0], f.s->tm()), 0, 1e-6); NEAR(ops::secLen(cs[0], f.s->tm()), 2.1, 1e-6); CHECK(differ(render("part"), a) < 1e-4); shot(&f.w, "audio_part");
    f.run("event.reverse"); CHECK(steps() == n + 1);  // says why, does nothing
    const json glued = f.d->p();
    f.run("event.dissolve"); { const json& d = track(au)["clips"]; CHECK(d.size() == 2); NEAR(jx::d(d[0], "gain"), .5, 1e-9); CHECK(d[0]["fadeIn"] == before["tracks"][0]["clips"].at(0).value("fadeIn", json()) || jx::d(d[0]["fadeIn"], "length") == .1); NEAR(jx::d(d[1]["fadeOut"], "length"), .3, 1e-9); CHECK(d[1]["fadeOut"]["shape"] == "SMOOTH"); CHECK(f.c->clips.size() == 2); } CHECK(differ(render("dissolved"), a) < 1e-4);
    // moved, copied, trimmed, faded and stretched as one
    f.d->edit("back", [&](json& p) { p = glued; }); f.c->select({}, {q(part)}); f.run("edit.duplicate"); CHECK(track(au)["clips"].size() == 2); const auto twice = render("twice"); CHECK(peak(twice, 2.1, 2.9) > .1); f.d->undo();
    f.d->edit("trim", [&](json& p) { const TimeMap m(p); ops::setBounds(*Doc::clip(p, part), m.qn(.6), m.qn(1.5), m); }); { const auto t = render("trimmed"); CHECK(peak(t, 0, .59) == 0 && peak(t, 1.51, 4) < 1e-3); std::vector<float> x(t.begin() + 30000, t.begin() + 70000), y(a.begin() + 30000, a.begin() + 70000); CHECK(differ(x, y) < 1e-3); } f.d->undo();
    f.d->edit("fade", [&](json& p) { json& c = *Doc::clip(p, part); c["gain"] = .5; c["fadeOut"] = {{"length", 1.5}, {"shape", "LINEAR"}}; }); { const auto t = render("faded"); NEAR(peak(t, 0, .3) / peak(a, 0, .3), .5, .02); NEAR(peak(t, 1.2, 1.24) / peak(a, 1.2, 1.24), .5 * .6, .02); } f.d->undo();
    f.d->edit("stretch", [&](json& p) { const TimeMap m(p); ops::stretch(*Doc::clip(p, part), m.qn(4.2), m); }); { const auto e = ops::partEvents(f.clip(part), f.s->tm()); CHECK(e.size() == 2); NEAR(ops::secStart(e[1], f.s->tm()), 2.4, 1e-6); NEAR(jx::d(*ops::activeTake(e[1]), "playRate"), .5, 1e-9); } f.d->undo();
    { const SongImport back = parseSong(writeSong(f.d->p()).archive, {}); const json* t = Doc::track(back.project, au); CHECK(t && (*t)["clips"].size() == 2); }
    f.d->edit("back", [&](json& p) { p = before; json& c = Doc::track(p, au)->at("clips"); c.erase(1); }); }

  // N7: with Alt the edge between two events stretches the left one
  { const std::string b = "right"; f.d->edit("next", [&](json& p) { json& c = Doc::track(p, au)->at("clips"); c[0]["position"] = 0.0; c[0]["length"] = 2.0; json k = c[0]; k["id"] = b; k["position"] = 2.0; c.push_back(k); (*Doc::track(p, au))["height"] = 100.0; }); f.s->pxQn = 40; emit f.s->viewChanged(); f.c->select({}, {}); pump();
    const QRectF r = f.v->clipRect(q(wav)); const QPointF at(r.right() - 1, r.bottom() - 4); drag(canvas, at, at - QPointF(40, 0), Qt::AltModifier); NEAR(f.q0(b), 4, 1e-6); CHECK(f.q1(wav) < 3.6 && jx::d(*ops::activeTake(f.clip(wav)), "playRate", 1) > 1.1); f.d->undo(); f.d->edit("x", [&](json& p) { Doc::track(p, au)->at("clips").erase(1); }); }

  // F10, by hand: the typed file tempo and the command
  { f.d->edit("mode", [&](json& p) { (*Doc::track(p, au))["extra"]["tempoMode"] = "stretch"; }); f.c->select({}, {q(wav)}); pump(); QDoubleSpinBox* t = nullptr; for (auto* x : f.w.findChildren<QDoubleSpinBox*>()) if (x->isVisible() && x->accessibleName() == "File tempo") t = x; CHECK(t); NEAR(t->value(), 120, 1e-9); t->setValue(100); NEAR(jx::d(*ops::activeTake(f.clip(wav)), "playRate"), 1.2, 1e-6);
    f.d->edit("plain", [&](json& p) { (*Doc::track(p, au))["extra"].erase("tempoMode"); ops::stretch(*Doc::clip(p, wav), 4, TimeMap(p)); }); f.run("event.fitTempo"); NEAR(jx::d(*ops::activeTake(f.clip(wav)), "playRate"), 1.2, 1e-6);
    const bool was = f.s->fitImports; if (!was) f.run("import.fitTempo"); writeWav(dir + "/y_60bpm.wav", 1, 220); const size_t nt = f.d->p()["tracks"].size(); f.s->importAudio({dir + "/y_60bpm.wav"}, {}, 0); CHECK(waitFor([&] { return f.w.idle() && f.d->p()["tracks"].size() > nt; }));
    const json* made = nullptr; for (const json& x : f.d->p()["tracks"]) if (jx::s(x, "name").find("60bpm") != std::string::npos) made = &x; CHECK(made); NEAR(ops::secLen((*made)["clips"][0], f.s->tm()), .5, 1e-3); if (!was) f.run("import.fitTempo"); f.d->undo(); }
  // N4 and F14: both survive a .song
  { f.d->edit("mode", [&](json& p) { (*Doc::track(p, au))["extra"]["tempoMode"] = "stretch"; }); const SongImport r = parseSong(writeSong(f.d->p()).archive, {}); const json* t = Doc::track(r.project, au); CHECK(t && jx::s(jx::at(*t, "extra"), "tempoMode") == "stretch");
    bool bpm = false; for (const json& s : r.project["pool"]["sources"]) bpm |= std::abs(jx::d(s, "bpm") - 100) < 1e-9; CHECK(bpm);
    const json* it = Doc::track(r.project, inst); CHECK(it); bool heard = false; for (const json& c : (*it)["clips"]) heard |= jx::d(*ops::activeTake(c), "pitchSemis") == 12 && std::abs(jx::d(*ops::activeTake(c), "velocityOffset") + .5) < 1e-9; CHECK(heard); }

  // U14: the input is on the track, one menu away
  { f.d->edit("h", [&](json& p) { (*Doc::track(p, au))["height"] = 100.0; }); pump(); auto* list = f.w.findChild<arrange::TrackList*>(); CHECK(list); const arrange::Row* row = nullptr; { bool usual = false; for (const auto& r : f.v->rows) if (r.track == inst && r.kind == arrange::Row::Track) usual = !list->input(r).isEmpty(); CHECK(usual); }  // also at the height tracks are made with
    for (const auto& r : f.v->rows) if (r.track == au && r.kind == arrange::Row::Track) row = &r; CHECK(row && !list->input(*row).isEmpty());
    press(list, list->input(*row).center()); auto* m = list->findChild<QMenu*>("inputMenu"); CHECK(m && m->actions().size() > 8); QAction* a = nullptr; for (QAction* x : m->actions()) if (x->text() == "Input 3") a = x; CHECK(a); a->trigger(); m->close(); CHECK(ops::inputCode(track(au)) == "hw:2:1" && jx::i(track(au), "channels") == 1); shot(&f.w, "track_input"); f.d->undo(); }

  // N3 and N6: nothing out of sight is selected, deleted or visited; a folder stands for its tracks
  { const std::string fo = add("track.addFolder"); f.d->edit("in", [&](json& p) { (*Doc::track(p, au))["parentId"] = fo; });
    f.c->select({q(fo)}, {}); f.s->setCursor(.4); f.run("cursor.nextTransient"); CHECK(waitFor([&] { return f.w.idle() && f.c->cursorQn > .41; }, 5000));
    f.c->select({}, {q(wav)}); f.run("track.list"); pump(); QListWidget* l = nullptr; for (auto* x : f.w.findChildren<QListWidget*>("tracks")) if (x->isVisible()) l = x; CHECK(l);
    for (int i = 0; i < l->count(); ++i) if (l->item(i)->data(Qt::UserRole).toString() == q(fo)) l->item(i)->setCheckState(Qt::Unchecked); l->window()->close();
    CHECK(!f.c->clips.contains(q(wav))); f.run("edit.selectAll"); CHECK(!f.c->clips.contains(q(wav)) && !f.c->clips.isEmpty()); f.c->select({}, {}); f.s->setCursor(0); f.run("edit.selectToEnd"); CHECK(!f.c->clips.contains(q(wav)));
    f.c->select({}, {}); f.s->setCursor(.4); f.run("cursor.nextTransient"); pump(200); NEAR(f.c->cursorQn, .4, 1e-6); }

  // N5: the versions of a session that is replaced are kept apart
  { QDir().mkpath(dir + "/v5"); CHECK(ses->save(dir + "/v5/b.tram", &err)); CHECK(ses->saveVersion("of b", &err)); CHECK(ses->save(dir + "/v5/a.tram", &err));
    for (const auto& v : ses->versions()) CHECK(QFile::remove(v.file)); CHECK(ses->saveVersion("of a", &err)); CHECK(ses->save(dir + "/v5/b.tram", &err));
    CHECK(ses->versions().size() == 1 && ses->versions()[0].name == "of a"); const QStringList apart = QDir(dir + "/v5/Versions").entryList({"b (replaced*"}, QDir::Dirs); CHECK(apart.size() == 1 && QDir(dir + "/v5/Versions/" + apart[0]).entryList({"*.tram"}).size() == 1);
    CHECK(ses->save(dir + "/v5/b.tram", &err)); CHECK(ses->versions().size() == 1); }
}
void testPanels() {
  where = "panels";
  Fix f;
  f.w.resize(1480, 900); f.w.show(); pump();
  f.run("track.addInstrument");
  // ruler: a vertical drag zooms around the pressed time, a click still places the cursor
  arrange::GlobalLanes* lanes = nullptr;
  for (QWidget* x : f.w.findChildren<QWidget*>()) if (auto* g = dynamic_cast<arrange::GlobalLanes*>(x); g && g->width() > 400) lanes = g;
  CHECK(lanes);
  const double was = f.s->pxQn, q = f.s->qAt(200);
  drag(lanes, {200, 24}, {200, 84});
  CHECK(f.s->pxQn > was * 1.5); CHECK(std::abs(f.s->x(q) - 200) < 2);
  drag(lanes, {200, 24}, {200, -60});
  CHECK(f.s->pxQn < was);
  press(lanes, {300, 24}); release(lanes, {300, 24});
  CHECK(std::abs(f.s->x(f.c->cursorQn) - 300) <= f.c->gridQn * f.s->pxQn);
  // both panels apart and visible at once; closing the window docks the panel again
  f.run("view.detachMixer"); f.run("view.detachEditor"); pump();
  auto* mw = f.w.findChild<QWidget*>("mixerWindow"); auto* ew = f.w.findChild<QWidget*>("editorWindow");
  CHECK(mw && ew && mw->isWindow() && ew->isWindow() && mw->isVisible() && ew->isVisible());
  CHECK(mw->findChild<QWidget*>("mixer") && mw->findChild<QWidget*>("mixer")->isVisible() && !mw->actions().isEmpty());
  f.run("view.mixer"); CHECK(!mw->isVisible());
  f.run("view.mixer"); CHECK(mw->isVisible());
  mw->close(); pump(); pump();
  CHECK(!f.w.findChild<QWidget*>("mixerWindow") && f.w.findChild<QWidget*>("mixer")->isVisible() && f.w.findChild<QWidget*>("mixer")->window() == &f.w);
  f.run("view.detachEditor"); QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); pump();
  CHECK(!f.w.findChild<QWidget*>("editorWindow"));
  f.run("view.detachEditor"); pump();  // and the main window goes away with a panel still apart
}
void testTemplates() {
  where = "templates";
  Fix f;
  for (const QString& t : shell::Session::templates()) { f.w.session()->create(t); CHECK(!f.d->dirty()); pump(); f.w.grab(); }
  CHECK(f.s->ruler == ArrangeState::Bars);
  f.w.session()->create("podcast"); CHECK(f.s->ruler == ArrangeState::Seconds);
  f.w.showStart(true); f.w.resize(1200, 760); f.w.show(); shot(&f.w, "start");
}

// A child process edits, autosaves and dies without cleaning up; the parent must find and restore the work.
int crash() { Fix f; f.run("track.addInstrument"); f.d->edit("n", [](json& p) { p["tracks"][0]["name"] = "Survivor"; }); if (!f.w.session()->autosave()) return 3; std::fflush(nullptr); std::_Exit(9); }
void testRecovery(const char* self) {
  where = "recovery";
  for (const auto& r : shell::Session::recoveries()) shell::Session::discard(r);
  QProcess p; p.start(self, {"--crash"}); CHECK(p.waitForFinished(20000)); CHECK(p.exitCode() == 9);
  const auto l = shell::Session::recoveries(); CHECK(l.size() == 1);
  Fix f; QString e; CHECK(f.w.session()->recover(l[0], &e)); CHECK(f.d->p()["tracks"][0]["name"] == "Survivor"); CHECK(f.d->dirty());
  for (const auto& r : shell::Session::recoveries()) shell::Session::discard(r);
}
void writeAudio(const QString& path, double seconds, int rate, const std::function<double(double)>& fn) {
  const quint32 n = quint32(seconds * rate), bytes = n * 2;
  QByteArray b; QDataStream d(&b, QIODevice::WriteOnly); d.setByteOrder(QDataStream::LittleEndian);
  d.writeRawData("RIFF", 4); d << quint32(36 + bytes); d.writeRawData("WAVEfmt ", 8);
  d << quint32(16) << quint16(1) << quint16(1) << quint32(rate) << quint32(rate * 2) << quint16(2) << quint16(16); d.writeRawData("data", 4); d << bytes;
  for (quint32 i = 0; i < n; ++i) d << qint16(32767 * std::clamp(fn(double(i) / rate), -1.0, 1.0));
  QFile f(path); CHECK(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
}

void testRound6(const QString& dir) {
  where = "round 6";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd) { QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id")); f.run(cmd); for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) return jx::s(t, "id"); CHECK(false); return std::string(); };
  auto note = [](int pitch, double at, double len) { return json{{"id", newId("nt")}, {"pitch", pitch}, {"velocity", 100}, {"startQn", at}, {"lengthQn", len}, {"channel", 0}}; };
  auto load = [&](const QString& file) { sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(file.toStdString(), w)); std::vector<float> v(size_t(w.frames)); for (size_t i = 0; i < v.size(); ++i) v[i] = w.data[i * size_t(w.channels)]; return v; };
  auto render = [&](double sec = 4) {
    f.c->engine->flush();
    const QString out = dir + "/r6.wav"; QFile::remove(out);
    const json r = json::parse(f.c->engine->engine().render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}, {"tailSeconds", 0}}}, {"startSeconds", 0.0}, {"endSeconds", sec}, {"outputPath", out.toStdString()}}.dump()), nullptr, false);
    CHECK(r.is_object() && !r.contains("error")); return load(out); };
  auto rms = [](const std::vector<float>& v, double s, double len) { double e = 0; const size_t a = size_t(s * 48000), n = size_t(len * 48000); CHECK(a + n <= v.size()); for (size_t i = a; i < a + n; ++i) e += double(v[i]) * v[i]; return std::sqrt(e / double(n)); };
  auto heard = [](const std::vector<float>& v, double at) { for (size_t i = size_t((at - .12) * 48000); i < v.size(); ++i) if (std::fabs(v[i]) > .1) return i / 48000.0; return -1.0; };  // plain first sound, no detector
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto source = [&](const char* id, const QString& file, int rate, double sec) { f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", file.toStdString()}, {"sampleRate", rate}, {"lengthFrames", qint64(rate * sec)}, {"channels", 1}, {"durationSeconds", sec}}); }); };
  auto hits = [](double t) { const double u = std::fmod(t, .5); return t < .01 ? 0 : .8 * std::exp(-14 * u) * std::cos(2 * M_PI * 700 * u); };
  auto tone = [](double t) { return .4 * std::sin(2 * M_PI * 440 * t); };
  writeAudio(dir + "/hits48.wav", 8, 48000, hits); writeAudio(dir + "/hits44.wav", 8, 44100, hits); writeAudio(dir + "/tone.wav", 12, 48000, tone);
  source("h48", dir + "/hits48.wav", 48000, 8); source("h44", dir + "/hits44.wav", 44100, 8); source("tone", dir + "/tone.wav", 48000, 12);
  const std::string a = add("track.addAudio");

  // R1: stretched and pitched sound is where it is drawn, whatever the file's sample rate and the algorithm
  for (const char* src : {"h48", "h44"})
    for (const char* algo : {"DEFAULT", "sonora.wsola", "sonora.granular", "REPITCH"})
      for (const auto& [speed, pitch, keep] : {std::tuple{1.0, 0.0, true}, {1.25, 0.0, false}, {1.25, 0.0, true}, {1.005, 0.0, true}, {.8, 0.0, true}, {1.0, 2.0, true}, {1.0, -5.0, true}}) {
        json c = ops::newAudioClip(src, 0, 4, "h"); json& t = c["takes"][0]; t["playRate"] = speed; t["pitchSemis"] = pitch; t["preservePitch"] = keep; t["stretchAlgo"] = algo; put(a, {c});
        const auto v = render();
        for (double at = .5; at < 3; at += .5) { const double want = at / speed, got = heard(v, want); if (std::fabs(got - want) > .014) std::fprintf(stderr, "%s %s speed %g pitch %g: want %g got %g\n", src, algo, speed, pitch, want, got); NEAR(got, want, !std::strcmp(algo, "sonora.wsola") ? .014 : std::strcmp(algo, "DEFAULT") ? .010 : pitch < 0 || speed < 1 ? .008 : .005); } }  // the vocoder smears an attack a little when it goes far down
  { json c = ops::newAudioClip("h48", .1, 3.5, "h"); const QString id = jx::q(c, "id"); put(a, {c}); f.d->edit("grid", [](json&) {}); f.c->select({}, {id}); f.c->gridQn = 1; f.run("event.quantize");  // Q as heard
    CHECK(waitFor([&] { return !jx::arr(*ops::activeTake(f.clip(id.toStdString())), "stretchMarkers").empty(); }));
    const auto v = render(); for (double at : {.5, 1.0, 1.5, 2.0}) NEAR(heard(v, at), at, .005); }
  { json c = ops::newAudioClip("tone", 0, 3.8, "t"); json& t = c["takes"][0]; t["startOffset"] = 2.0; t["playRate"] = 1.1; t["stretchMarkers"] = json::array({{{"srcPos", 3.2}, {"dstPos", 1.0}}, {{"srcPos", 4.1}, {"dstPos", 2.0}}}); put(a, {c});
    const std::string id = c["id"]; auto even = [&](const std::vector<float>& v) { const double want = .4 / std::sqrt(2.0); for (double s = .001; s < 3.7; s += .005) { const double x = rms(v, s, .010); if (std::fabs(20 * std::log10(x / want)) > 1.5) std::fprintf(stderr, "level %g dB at %g\n", 20 * std::log10(x / want), s); CHECK(20 * std::log10(x / want) > -1.0 && 20 * std::log10(x / want) < 1.0); } };
    even(render()); f.d->edit("cut", [&](json& p) { ops::splitAt(p, {q(id)}, 3, TimeMap(p)); }); CHECK(track(a)["clips"].size() == 2); even(render()); }

  // R2: a part crosses over exactly as its events would
  { auto three = [&](double l0, double l1) { std::vector<json> v; double at = 0; for (double l : {l0, l1, 1.5}) { json c = ops::newAudioClip("tone", at, l, "t"); c["takes"][0]["startOffset"] = 1 + at * 1.0; v.push_back(c); at += l; } return v; };
    auto ids = [](const std::vector<json>& v, size_t a0, size_t n) { ops::Ids s; for (size_t i = a0; i < a0 + n; ++i) s.insert(jx::q(v[i], "id")); return s; };
    auto same = [&](const std::vector<float>& x, const std::vector<float>& y) { CHECK(x.size() == y.size()); double d = 0; for (size_t i = 0; i < x.size(); ++i) d = std::max(d, double(std::fabs(x[i] - y[i]))); if (d > 2e-3) std::fprintf(stderr, "differ by %g\n", d); CHECK(d < 2e-3); };
    for (const bool right : {true, false}) {  // the part first, then the part last
      auto v = three(1, 1); v[1]["takes"][0]["startOffset"] = 5.0; put(a, v);
      const size_t g0 = right ? 0 : 1; QString part;
      f.d->edit("x", [&](json& p) { ops::crossfade(p, right ? ids(v, 1, 2) : ids(v, 0, 2), .2, TimeMap(p)); }); const auto loose = render();
      put(a, v); f.d->edit("g", [&](json& p) { CHECK(ops::glue(p, ids(v, g0, 2), TimeMap(p), &part)); }); CHECK(track(a)["clips"].size() == 2 && ops::hasParts(f.d->p()));
      f.d->edit("x", [&](json& p) { CHECK(ops::crossfade(p, right ? ops::Ids{part, jx::q(v[2], "id")} : ops::Ids{jx::q(v[0], "id"), part}, .2, TimeMap(p)) == 1); }); same(render(), loose); }
    // moved over the end of a part whose last event is shorter than the overlap and has a fade of its own
    auto v = three(1.8, .2); v[1]["fadeOut"] = {{"length", .005}, {"shape", "EQUAL_POWER"}}; v[1]["takes"][0]["startOffset"] = 2.8; v[2]["position"] = 1.6; v[2]["takes"][0]["startOffset"] = 2.6;
    put(a, v); QString part; f.d->edit("g", [&](json& p) { CHECK(ops::glue(p, ids(v, 0, 2), TimeMap(p), &part)); ops::resolveOverlaps(p, {jx::q(v[2], "id")}, true, TimeMap(p)); });
    const auto r = render(); double top = 0; for (double s = 1.5; s < 2.2; s += .01) top = std::max(top, rms(r, s, .02)); NEAR(top, .4, .012);  // equal power on the very same tone: +3 dB at most, not +6
    NEAR(rms(r, 1.3, .1), .283, .003); NEAR(rms(r, 2.3, .1), .283, .003); }

  // R3: a stretching track takes envelopes and fades with it when the tempo changes
  { json c = ops::newAudioClip("tone", 0, 4, "t"); c["fadeIn"] = {{"length", 2.0}}; c["envelopes"] = json::array({{{"id", "e"}, {"target", "clip:gain"}, {"points", json::array({{{"time", 0.0}, {"value", 1.0}}, {{"time", 2.0}, {"value", .1}}})}}}); put(a, {c});
    f.d->edit("s", [&](json& p) { jx::obj(*Doc::track(p, a), "extra")["tempoMode"] = "stretch"; }); f.d->edit("tempo", [](json& p) { ops::setTempoAt(p, 0, 240); });
    const json& k = track(a)["clips"][0]; NEAR(jx::d(k, "length"), 2, 1e-6); NEAR(jx::d(k["fadeIn"], "length"), 1, 1e-6); NEAR(jx::d(k["envelopes"][0]["points"][1], "time"), 1, 1e-6);
    f.d->undo(); f.d->edit("s", [&](json& p) { Doc::track(p, a)->at("extra").erase("tempoMode"); }); put(a, {}); }

  // R4: merging parts changes nothing that is heard
  const std::string inst = add("track.addInstrument");
  { json x = ops::newMidiClip(0, 4, "x"), y = ops::newMidiClip(4, 4, "y"), z = ops::newMidiClip(8, 8, "z"); y["mute"] = true; z["loopSource"] = true;
    x["takes"][0]["source"]["midi"]["notes"] = json::array({note(60, 0, 1)}); y["takes"][0]["source"]["midi"]["notes"] = json::array({note(62, 0, 1)});
    json& zm = z["takes"][0]["source"]["midi"]; zm["lengthQn"] = 2.0; zm["notes"] = json::array({note(64, 0, 1)}); zm["events"] = json::array({{{"id", "e1"}, {"kind", "CC"}, {"data1", 1}, {"value", 90}, {"positionQn", 1.0}, {"channel", 0}}});
    y["takes"][0]["source"]["midi"]["events"] = json::array({{{"id", "e2"}, {"kind", "CC"}, {"data1", 1}, {"value", 9}, {"positionQn", 1.0}, {"channel", 0}}});
    put(inst, {x, y, z}); f.d->edit("g", [&](json& p) { CHECK(ops::glue(p, {jx::q(x, "id"), jx::q(y, "id"), jx::q(z, "id")}, TimeMap(p))); });
    const json& g = track(inst)["clips"][0]; const json& m = *ops::midiOf(f.d->p(), *ops::activeTake(g)); CHECK(!jx::b(g, "mute") && m["notes"].size() == 6 && m["events"].size() == 5);
    for (const json& n : m["notes"]) CHECK(jx::b(n, "muted") == (n["pitch"] == 62)); int quiet = 0; std::set<double> at; for (const json& e : m["events"]) { quiet += jx::b(e, "muted"); if (!jx::b(e, "muted")) at.insert(jx::d(e, "positionQn")); } CHECK(quiet == 1 && at == (std::set<double>{9, 11, 13, 15}));
    x["mute"] = true; put(inst, {x, y}); f.d->edit("g", [&](json& p) { ops::glue(p, {jx::q(x, "id"), jx::q(y, "id")}, TimeMap(p)); }); const json& s = track(inst)["clips"][0]; CHECK(jx::b(s, "mute")); for (const json& n : ops::midiOf(f.d->p(), *ops::activeTake(s))->at("notes")) CHECK(!jx::b(n, "muted")); }

  // R5: what goes into a transposed part, recorded or stepped in, sounds as played
  json tp = ops::newMidiClip(0, 8, "tp"); tp["takes"][0]["pitchSemis"] = 12; tp["takes"][0]["velocityOffset"] = -.5; const std::string tid = tp["id"]; put(inst, {tp});
  { f.d->edit("o", [&](json& p) { (*Doc::track(p, inst))["recMode"] = "MIDI_OVERDUB"; });
    json st = f.s->last.is_object() ? f.s->last : json::object(); st["events"] = json::array({{{"type", "MidiRecorded"}, {"trackId", inst}, {"startSeconds", 0.0}, {"startQn", 0.0}, {"notes", json::array({{{"pitch", 60}, {"velocity", 50}, {"startQn", 1.0}, {"lengthQn", .5}}})}, {"events", json::array()}}}); emit f.c->engine->polled(st); pump();
    const json h = ops::heardNotes(f.clip(tid), f.s->tm()); CHECK(h.size() == 1 && h[0]["pitch"] == 60 && h[0]["velocity"] == 50);
    f.run("view.editor"); emit f.c->openEditor(q(tid)); pump(); f.run("editor.view.notes"); f.run("editor.step");
    json st2 = st; st2["events"] = json::array({{{"type", "MidiActivity"}, {"status", 0x90}, {"d1", 67}, {"d2", 40}}, {{"type", "MidiActivity"}, {"status", 0x80}, {"d1", 67}, {"d2", 0}}}); emit f.c->engine->polled(st2); pump(); f.run("editor.step");
    const json h2 = ops::heardNotes(f.clip(tid), f.s->tm()); CHECK(h2.size() == 2 && h2[1]["pitch"] == 67 && h2[1]["velocity"] == 40); }

  // F16: notes have their own cut, copy and paste, with the real keys
  { json c = ops::newMidiClip(0, 8, "n"); const std::string id = c["id"]; c["takes"][0]["source"]["midi"]["notes"] = json::array({note(60, 1, .5), note(64, 1.5, 1)}); put(inst, {c}); f.c->select({}, {q(id)}); emit f.c->openEditor(q(id)); pump();
    QWidget* ed = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (w->isVisible() && w->focusPolicy() == Qt::ClickFocus && w->parentWidget() && qobject_cast<QStackedWidget*>(w->parentWidget())) ed = w; CHECK(ed); ed->setFocus();
    auto key = [&](Qt::Key k) { QKeyEvent o(QEvent::ShortcutOverride, k, Qt::ControlModifier); QApplication::sendEvent(ed, &o); QKeyEvent e(QEvent::KeyPress, k, Qt::ControlModifier); QApplication::sendEvent(ed, &e); };
    auto notes = [&]() -> const json& { return ops::midiOf(f.d->p(), *ops::activeTake(f.clip(id)))->at("notes"); };
    key(Qt::Key_A); key(Qt::Key_C); f.c->cursorQn = 4; key(Qt::Key_V); CHECK(track(inst)["clips"].size() == 1 && notes().size() == 4); NEAR(jx::d(notes()[2], "startQn"), 4, 1e-9); NEAR(jx::d(notes()[3], "startQn"), 4.5, 1e-9); CHECK(notes()[2]["id"] != notes()[0]["id"]); NEAR(f.c->cursorQn, 5.5, 1e-9);
    key(Qt::Key_X); CHECK(track(inst)["clips"].size() == 1 && notes().size() == 2); f.c->cursorQn = 7.5; key(Qt::Key_V); CHECK(notes().size() == 4); NEAR(f.q1(id), 12, 1e-6);  // the part grows to a whole bar
    f.d->undo(); CHECK(notes().size() == 2); NEAR(f.q1(id), 8, 1e-6); f.run("view.editor"); pump(); }

  // R6: no input on a frozen track. R7: nothing out of sight is selected from the pool
  { arrange::TrackList* tl = f.w.findChild<arrange::TrackList*>(); CHECK(tl); auto row = [&]() -> const arrange::Row& { for (const auto& r : f.v->rows) if (r.track == inst && r.kind == arrange::Row::Track) return r; CHECK(false); return f.v->rows[0]; };
    CHECK(!tl->input(row()).isEmpty()); f.d->edit("fz", [&](json& p) { jx::obj(*Doc::track(p, inst), "extra")["frozen"] = json::object(); }); CHECK(tl->input(row()).isEmpty()); f.d->undo(); }

  // R8: each command once in the event menu, all of them in the menu bar
  { json c = ops::newAudioClip("tone", 0, 2, "t"); put(a, {c}); const std::string id = c["id"]; f.d->edit("top", [](json&) {}); f.s->scrollTo(0, 0); pump(); QStringList got;
    QTimer::singleShot(0, [&] { if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) { for (QAction* x : m->actions()) if (!x->isSeparator()) got << x->text(); m->close(); } });
    const QPoint at = f.at(id).toPoint(); QContextMenuEvent e(QContextMenuEvent::Mouse, at, canvas->mapToGlobal(at)); QApplication::sendEvent(canvas, &e); CHECK(got.size() > 20); QStringList once = got; once.removeDuplicates(); CHECK(once == got);
    QStringList bar; for (QAction* m : f.w.menuBar()->actions()) if (m->menu()) for (QAction* x : m->menu()->actions()) bar << x->text();
    for (const char* k : {"event.quantizeHalf", "event.restoreTiming", "event.dissolve", "event.color", "event.colorReset"}) { CHECK(got.contains(f.c->commands[k].title)); CHECK(bar.contains(f.c->commands[k].title)); }

    // U16: a colour for one event, there and back, in both file formats
    f.c->select({}, {q(id)}); f.d->edit("col", [&](json& p) { (*Doc::clip(p, id))["color"] = jx::toArgb(0xff2266aa); }); QString err; CHECK(f.w.session()->save(dir + "/col.song", &err)); { const json back = readSong(dir + "/col.song").project; bool ok = false; for (const json& t : back["tracks"]) for (const json& k : jx::arr(t, "clips")) ok |= (jx::argb(k) & 0xffffff) == 0x2266aa; CHECK(ok); }
    const QImage img = canvas->grab().toImage(); f.run("event.colorReset"); CHECK(!f.clip(id).contains("color")); pump(); CHECK(img != canvas->grab().toImage()); }

  // U17: Ctrl + wheel changes the heights, with Shift the time scale; the wheel over the list too
  { auto wheel = [&](QWidget* w, Qt::KeyboardModifiers m, int d) { const QPointF at(200, 60); QWheelEvent e(at, w->mapToGlobal(at), {}, {0, d}, Qt::NoButton, m, Qt::NoScrollPhase, false); QApplication::sendEvent(w, &e); };
    const double h = jx::d(track(a), "height"), px = f.s->pxQn; wheel(canvas, Qt::ControlModifier, 120); CHECK(jx::d(track(a), "height") > h && f.s->pxQn == px); const size_t n = f.d->undoNames().size(); wheel(canvas, Qt::ControlModifier, 120); CHECK(size_t(f.d->undoNames().size()) == n);
    wheel(f.w.findChild<arrange::TrackList*>(), Qt::ControlModifier, -240); NEAR(jx::d(track(a), "height"), h, .5); for (const auto& r : f.v->rows) if (r.track == a) CHECK(r.h == int(h)); wheel(canvas, Qt::ControlModifier | Qt::ShiftModifier, 120); CHECK(f.s->pxQn > px); NEAR(jx::d(track(a), "height"), h, .5); }

  // U18: marker buttons in the transport
  { f.d->edit("mk", [](json& p) { p["markers"] = json::array({{{"id", "k1"}, {"name", "Verse"}, {"position", 0.0}, {"timeBase", "BEATS"}}, {{"id", "k2"}, {"name", "Chorus/1"}, {"position", 2.0}, {"timeBase", "BEATS"}}}); });
    auto btn = [&](const char* id) { for (auto* b : f.w.findChildren<shell::CommandButton*>()) if (b->isVisible() && b->toolTip().startsWith(f.c->commands[id].title)) return b; CHECK(false); return (shell::CommandButton*)nullptr; };
    f.s->setCursor(0); btn("marker.next")->click(); NEAR(f.c->cursorQn, 2, 1e-9); btn("marker.previous")->click(); NEAR(f.c->cursorQn, 0, 1e-9); }

  // F17: stems of what is ticked, and one set per marker
  { const std::string b = add("track.addAudio"), c = add("track.addAudio"); f.d->edit("n", [&](json& p) { Doc::track(p, a)->at("name") = "One"; Doc::track(p, b)->at("name") = "Two"; json& t = *Doc::track(p, c); t["name"] = "Three"; t["mute"] = true; });
    json k = ops::newAudioClip("tone", 0, 2, "t"); put(b, {k}); QDir().mkpath(dir + "/st");
    auto go = [&](const char* range) { QDialog* x = shell::createExport(f.s, &f.w, dir + "/st/s.wav", true); auto* l = x->findChild<QListWidget*>("stems"); CHECK(l && l->count() == int(f.d->p()["tracks"].size()));
      for (int i = 0; i < l->count(); ++i) { const std::string id = l->item(i)->data(Qt::UserRole).toString().toStdString(); CHECK((l->item(i)->checkState() == Qt::Checked) == (id != c)); }
      auto* ok = x->findChild<QDialogButtonBox*>()->buttons().last(); for (auto* q2 : x->findChild<QDialogButtonBox*>()->buttons()) if (x->findChild<QDialogButtonBox*>()->buttonRole(q2) == QDialogButtonBox::AcceptRole) ok = q2;
      x->findChild<QPushButton*>("stemsNone")->click(); CHECK(!ok->isEnabled()); for (int i = 0; i < l->count(); ++i) if (const std::string id = l->item(i)->data(Qt::UserRole).toString().toStdString(); id == a || id == b) l->item(i)->setCheckState(Qt::Checked);
      auto* r = x->findChild<QComboBox*>("range"); r->setCurrentIndex(r->findData(range)); ok->click(); CHECK(waitFor([&] { return f.w.idle(); })); delete x; };
    { QDialog* x = shell::createExport(f.s, &f.w, dir + "/st/s.wav", true); shot(x, "export_stems"); delete x; } shot(&f.w, "round6");
    go("all"); CHECK(QDir(dir + "/st").entryList(QDir::Files) == (QStringList{"s_One.wav", "s_Two.wav"}));
    go("markers"); CHECK(QDir(dir + "/st").entryList(QDir::Dirs | QDir::NoDotAndDotDot) == (QStringList{"Chorus-1", "Verse"})); for (const char* m : {"Verse", "Chorus-1"}) { CHECK(QDir(dir + "/st/" + m).entryList(QDir::Files) == (QStringList{"s_One.wav", "s_Two.wav"})); NEAR(load(dir + "/st/" + m + "/s_Two.wav").size() / 48000.0, *m == 'V' ? 1 : 3, .001); CHECK(rms(load(dir + "/st/" + m + "/s_Two.wav"), .2, .5) > .2); } }

  // R7, with the menu of the pool itself
  { f.c->select({q(a)}, {}); f.run("track.hide"); auto* tree = f.w.findChild<QTreeWidget*>("pool"); CHECK(tree); QTreeWidgetItem* it = nullptr; for (int i = 0; i < tree->topLevelItemCount(); ++i) if (tree->topLevelItem(i)->data(0, Qt::UserRole + 1).toString() == "tone") it = tree->topLevelItem(i); CHECK(it);
    QTimer::singleShot(0, [&] { if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) { m->actions()[0]->trigger(); m->close(); } }); emit tree->customContextMenuRequested(tree->visualItemRect(it).center());
    CHECK(f.c->clips.size() == 1 && !f.c->clips.contains(jx::q(track(a)["clips"][0], "id"))); f.run("track.showAll"); }

  // F18: tracks from another session, with what they need and nothing that points nowhere
  { json from = emptyProject(); QDir().mkpath(dir + "/other/Media"); writeAudio(dir + "/other/Media/loop.wav", 2, 48000, tone); from["root"] = (dir + "/other").toStdString(); from["tempoMap"]["tempi"] = json::array({{{"id", "t"}, {"qn", 0.0}, {"positionQn", 0}, {"bpm", 60}, {"curve", "STEP"}}});
    from["pool"]["sources"] = json::array({{{"id", "sA"}, {"name", "loop"}, {"path", "Media/loop.wav"}, {"sampleRate", 48000}, {"lengthFrames", 96000}}}); from["markers"] = json::array({{{"id", "mm"}, {"name", "Bridge"}, {"position", 8.0}, {"timeBase", "BEATS"}}});
    json au = ops::newTrack("AUDIO", "Vox", 0), bus = ops::newTrack("BUS", "Verb", 1), other = ops::newTrack("BUS", "Not me", 2); au["id"] = "tA"; bus["id"] = "tB"; other["id"] = "tC"; json cl = ops::newAudioClip("sA", 4, 2, "loop"); cl["groupId"] = "gg"; json l2 = cl; l2["id"] = "l2"; l2["lane"] = 0; au["clips"] = {cl, l2}; ops::addLayer(au, "L");
    au["fx"]["slots"] = json::array({{{"id", "fxA"}, {"pluginId", "sonora.eq8"}, {"position", "PRE_FADER"}, {"enabled", true}, {"sidechainSource", "tC"}}}); au["sends"] = json::array({{{"id", "sn1"}, {"targetTrackId", "tB"}, {"level", .5}}, {{"id", "sn2"}, {"targetTrackId", "tC"}, {"level", .5}}}); au["output"] = {{"kind", "TRACK"}, {"targetTrackId", "tC"}};
    au["automation"] = json::array({{{"id", "au1"}, {"target", "fx:fxA:gain"}, {"timeBase", "BEATS"}, {"points", json::array({{{"time", 4.0}, {"value", .5}}})}}}); from["tracks"] = json::array({au, bus, other});
    json disk = from; disk.erase("root"); { QFile o(dir + "/other/o.tram"); CHECK(o.open(QIODevice::WriteOnly)); o.write(QByteArray::fromStdString(disk.dump())); }
    const size_t steps = f.d->undoNames().size(), n = f.d->p()["tracks"].size(); QDialog* x = f.w.importSession(dir + "/other/o.tram"); CHECK(x); auto* l = x->findChild<QListWidget*>("tracks"); CHECK(l->count() == 3); auto* ok = x->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok); CHECK(!ok->isEnabled());
    l->item(0)->setCheckState(Qt::Checked); l->item(1)->setCheckState(Qt::Checked); x->findChild<QCheckBox*>("markers")->setChecked(true); shot(x, "import_session"); ok->click(); CHECK(waitFor([&] { return f.w.idle() && f.d->p()["tracks"].size() == n + 2; })); CHECK(size_t(f.d->undoNames().size()) == steps + 1);
    const json& v = f.d->p()["tracks"][n]; const std::string bid = f.d->p()["tracks"][n + 1]["id"]; CHECK(v["name"] == "Vox" && v["id"] != "tA" && v["sends"].size() == 1 && v["sends"][0]["targetTrackId"] == bid && v["output"]["kind"] == "PARENT" && !v["fx"]["slots"][0].contains("sidechainSource"));
    CHECK(v["automation"][0]["target"] == "fx:" + jx::s(v["fx"]["slots"][0], "id") + ":gain" && v["fx"]["slots"][0]["id"] != "fxA"); CHECK(v["clips"].size() == 2 && v["clips"][0]["groupId"] == v["clips"][1]["groupId"] && v["clips"][0]["groupId"] != "gg");
    NEAR(ops::q0(v["clips"][0], f.s->tm()), 4, 1e-6);  // bar 2 there, bar 2 here, at another tempo
    const json* src = nullptr; for (const json& k : f.d->p()["pool"]["sources"]) if (jx::s(k, "id") == jx::s(ops::activeTake(v["clips"][0])->at("source"), "mediaId")) src = &k; CHECK(src); const QString file = f.s->absPath(jx::s(*src, "path")); CHECK(QFile::exists(file) && !file.startsWith(dir + "/other")); CHECK(f.d->p()["markers"].size() == 3);
    f.d->undo(); CHECK(f.d->p()["tracks"].size() == n && f.d->p()["markers"].size() == 2);
    { const QString real = QFileInfo(QString::fromUtf8(__FILE__)).path() + "/data/ccprobe.song"; if (QFile::exists(real)) {  // a file of the reference program
      QDialog* y = f.w.importSession(real); CHECK(y); auto* k = y->findChild<QListWidget*>("tracks"); CHECK(k->count() > 0); for (int i = 0; i < k->count(); ++i) k->item(i)->setCheckState(Qt::Checked);
      const size_t extra = size_t(k->count()); y->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); CHECK(waitFor([&] { return f.w.idle() && f.d->p()["tracks"].size() == n + extra; })); f.d->undo(); } }
    json p = f.d->p(); ops::ImportWhat bare; bare.tracks = {"tA"}; bare.events = bare.inserts = bare.sends = false; bare.tempo = true; ops::importTracks(p, from, bare); const json& t = p["tracks"].back(); CHECK(t["clips"].size() == 1 && jx::i(t["clips"][0], "lane", -1) == 0 && t["fx"]["slots"].empty() && t["sends"].empty() && t["automation"].empty()); NEAR(TimeMap(p).bpm(0), 60, 1e-9);
  }
}

#ifdef Q_OS_WIN
unsigned userId() { return 0; }
#else
unsigned userId() { return ::getuid(); }
#endif
void testRound7(const QString& dir) {
  where = "round 7";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd) { QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id")); f.run(cmd); for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) return jx::s(t, "id"); CHECK(false); return std::string(); };
  auto note = [](int pitch, double at, double len) { return json{{"id", newId("nt")}, {"pitch", pitch}, {"velocity", 100}, {"startQn", at}, {"lengthQn", len}, {"channel", 0}}; };
  auto load = [&](const QString& file) { sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(file.toStdString(), w)); std::vector<float> v(size_t(w.frames)); for (size_t i = 0; i < v.size(); ++i) v[i] = w.data[i * size_t(w.channels)]; return v; };
  auto rms = [](const std::vector<float>& v, double s, double len) { double e = 0; const size_t a = size_t(s * 48000), n = size_t(len * 48000); CHECK(a + n <= v.size()); for (size_t i = a; i < a + n; ++i) e += double(v[i]) * v[i]; return std::sqrt(e / double(n)); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto frozen = [&](const std::string& t) { return jx::at(jx::at(track(t), "extra"), "frozen").is_object(); };
  auto media = [&](const std::string& clip) { return jx::s(ops::activeTake(f.clip(clip))->at("source"), "mediaId"); };
  auto source = [&](const char* id, const QString& file, double sec) { f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", file.toStdString()}, {"sampleRate", 48000}, {"lengthFrames", qint64(48000 * sec)}, {"channels", 1}, {"durationSeconds", sec}}); }); };
  writeAudio(dir + "/one.wav", 6, 48000, [](double t) { return .4 * std::sin(2 * M_PI * 440 * t); });
  writeAudio(dir + "/two.wav", 6, 48000, [](double t) { return .2 * std::sin(2 * M_PI * 660 * t); });
  source("one", dir + "/one.wav", 6); source("two", dir + "/two.wav", 6);

  // D1: a rendering that an edit of tempo or time would put out of place goes back to its events, which follow
  const std::string inst = add("track.addInstrument"), a = add("track.addAudio"), b = add("track.addAudio");
  json part = ops::newMidiClip(4, 4, "p"); jx::obj(part["takes"][0]["source"], "midi")["notes"] = json::array({note(60, 0, 1)}); put(inst, {part});
  const std::string pid = part["id"]; const json fx = track(inst)["fx"];
  auto freeze = [&] { f.s->freeze(q(inst), true, {true, false, 1}); CHECK(waitFor([&] { return !f.s->busy() && frozen(inst); }, 20000)); };
  freeze(); const json cold = f.d->p();
  auto after = [&](const char* what, const std::function<void(json&)>& fn, double start) {
    f.d->edit(what, fn); if (frozen(inst)) { std::fprintf(stderr, "still frozen after %s\n", what); CHECK(false); }
    CHECK(jx::s(track(inst), "kind") == "INSTRUMENT" && track(inst)["fx"] == fx && track(inst)["clips"].size() == 1); NEAR(ops::q0(track(inst)["clips"][0], TimeMap(f.d->p())), start, 1e-6);
    f.d->undo(); CHECK(f.d->p() == cold); };
  after("tempo", [](json& p) { ops::setTempoAt(p, 0, 90); }, 4);
  after("insert", [](json& p) { ops::insertTime(p, 0, 4); }, 8);
  after("remove", [](json& p) { ops::removeTime(p, 0, 4); }, 0);
  { json p = f.d->p(); ops::insertTime(p, 40, 4); ops::editTempo(p, [](json& t) { t["tempi"].push_back({{"qn", 60.0}, {"bpm", 90.0}}); }); CHECK(jx::at(jx::at(*Doc::track(p, inst), "extra"), "frozen").is_object()); }  // beyond it nothing changes
  f.d->edit("sec", [](json& p) { jx::arr(p, "regions").push_back({{"id", "rg7"}, {"name", "S"}, {"start", 4.0}, {"end", 12.0}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}); });
  for (const char* cmd : {"section.duplicate", "section.moveToCursor"}) {  // the section holds the whole rendering
    const json was = f.d->p(); f.s->globalId = "rg7"; f.c->cursorQn = 16; f.run(cmd); CHECK(!frozen(inst) && jx::s(track(inst), "kind") == "INSTRUMENT");
    const auto& k = track(inst)["clips"]; CHECK(k.size() == (std::strcmp(cmd, "section.duplicate") ? 1u : 2u)); for (const json& c : k) CHECK(ops::isMidi(c)); f.d->undo(); CHECK(f.d->p() == was); }
  { json p = json::object(); p["tracks"] = json::array(); ops::ImportWhat w; w.tracks.insert(q(inst)); json from = f.d->p(); ops::setTempoAt(p, 0, 77); ops::importTracks(p, from, w); CHECK(p["tracks"].size() == 1 && !jx::at(jx::at(p["tracks"][0], "extra"), "frozen").is_object() && jx::s(p["tracks"][0], "kind") == "INSTRUMENT"); }

  // D2: the inspector offers no input on a frozen track
  { auto inputs = [&] { int n = 0; for (QLabel* l : f.w.findChildren<QLabel*>()) if (l->isVisible() && l->text() == "Input") ++n; return n; };
    f.c->select({q(inst)}, {}); pump(); const int cool = inputs(); f.s->freeze(q(inst), false); pump(); CHECK(!frozen(inst) && inputs() == cool + 1); }

  // U21: the dialog; for good, and an automatic tail
  { auto dialog = [&] { f.c->select({q(inst)}, {}); f.run("track.freeze"); auto* x = f.w.findChild<QDialog*>("freeze"); CHECK(x); return x; };
    auto ok = [](QDialog* x) { x->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); };
    auto* x = dialog(); shot(x, "freeze"); x->findChild<QCheckBox*>("keep")->setChecked(false); x->findChild<QCheckBox*>("autoTail")->setChecked(true); x->findChild<QDoubleSpinBox*>("tail")->setValue(8); ok(x);
    CHECK(waitFor([&] { return !f.s->busy() && jx::s(track(inst), "kind") == "AUDIO"; }, 20000)); CHECK(!frozen(inst) && !jx::b(track(inst)["clips"][0], "locked")); const double len = ops::secLen(track(inst)["clips"][0], f.s->tm()); CHECK(len >= 2 && len < 9.9); f.d->undo(); pump();
    x = f.w.findChild<QDialog*>("freeze"); if (x) { delete x; } x = dialog(); x->findChild<QCheckBox*>("keep")->setChecked(true); x->findChild<QCheckBox*>("autoTail")->setChecked(false); x->findChild<QDoubleSpinBox*>("tail")->setValue(3); ok(x);
    CHECK(waitFor([&] { return !f.s->busy() && frozen(inst); }, 20000)); NEAR(ops::secLen(track(inst)["clips"][0], f.s->tm()), 5, 1e-6); f.run("track.freeze"); CHECK(!frozen(inst)); }

  // D3: notes pasted in a later pass of a looped part land in the content
  { json c = ops::newMidiClip(0, 16, "l"); c["loopSource"] = true; json& s = c["takes"][0]["source"]; jx::obj(s, "midi")["lengthQn"] = 4.0; jx::obj(s, "midi")["notes"] = json::array({note(60, 0, 1)}); put(inst, {c}); const std::string id = c["id"];
    f.c->select({q(inst)}, {q(id)}); emit f.c->openEditor(q(id)); pump();
    f.run("note.select.all"); f.run("note.copy"); f.c->cursorQn = 9; f.run("note.paste"); pump();
    const json& n = ops::midiOf(f.d->p(), *ops::activeTake(f.clip(id)))->at("notes"); CHECK(n.size() == 2); NEAR(jx::d(n[1], "startQn"), 1, 1e-6); put(inst, {}); }

  // D4, F19: stems do not hang on what is soloed; "as when soloed" goes through sends, buses and master
  const std::string bus = add("track.addBus"), ret = add("track.addFx");
  { json x = ops::newAudioClip("one", 0, 2, "x"), y = ops::newAudioClip("two", 0, 2, "y"); put(a, {x}); put(b, {y});
    f.d->edit("route", [&](json& p) { json& t = *Doc::track(p, a); t["output"] = {{"kind", "TRACK"}, {"targetTrackId", bus}}; t["sends"] = json::array({{{"id", "sd7"}, {"targetTrackId", ret}, {"gain", 1.0}, {"level", 1.0}, {"enabled", true}, {"mode", "POST_FADER"}}}); (*Doc::track(p, bus))["volume"] = .5; (*Doc::track(p, b))["solo"] = true; });
    auto stems = [&](bool solo) { const QString out = dir + (solo ? "/ss" : "/sp"); QDir().mkpath(out); QDialog* x = shell::createExport(f.s, &f.w, out + "/s.wav", true); auto* l = x->findChild<QListWidget*>("stems"); auto* s = x->findChild<QCheckBox*>("stemsSolo"); CHECK(l && s); s->setChecked(solo);
      if (solo) shot(x, "export_stems7");
      for (int i = 0; i < l->count(); ++i) { const std::string id = l->item(i)->data(Qt::UserRole).toString().toStdString(); l->item(i)->setCheckState(id == a || id == b || id == bus ? Qt::Checked : Qt::Unchecked); }
      for (QComboBox* c : x->findChildren<QComboBox*>()) if (const int i = c->findText("WAV", Qt::MatchContains); i >= 0) c->setCurrentIndex(i);
      auto* bb = x->findChild<QDialogButtonBox*>(); for (auto* k : bb->buttons()) if (bb->buttonRole(k) == QDialogButtonBox::AcceptRole) { k->click(); break; } CHECK(waitFor([&] { return !f.s->busy() && f.w.idle(); }, 30000)); delete x; return QDir(out).entryInfoList({"*.wav"}, QDir::Files, QDir::Name); };
    auto level = [&](const QFileInfoList& l, const std::string& id) { for (const QFileInfo& i : l) if (i.completeBaseName().endsWith("_" + q(jx::s(track(id), "name")))) return rms(load(i.filePath()), .5, 1); for (const auto& i : l) std::fprintf(stderr, "file %s\n", qPrintable(i.fileName())); CHECK(false); return 0.0; };
    const auto plain = stems(false), solo = stems(true); CHECK(plain.size() == 3 && solo.size() == 3);
    const double one = .4 / std::sqrt(2.0), two = .2 / std::sqrt(2.0);
    std::fprintf(stderr, "note: plain %g %g %g, solo %g %g %g\n", level(plain, a) / one, level(plain, b) / two, level(plain, bus) / one, level(solo, a) / one, level(solo, b) / two, level(solo, bus) / one);
    NEAR(level(plain, a) / one, 1, .02); NEAR(level(plain, b) / two, 1, .02); NEAR(level(plain, bus) / one, .5, .02);
    NEAR(level(solo, a) / one, 1.5, .03); NEAR(level(solo, b) / two, 1, .02); NEAR(level(solo, bus) / one, .5, .02); }  // half through the bus, all of it through the send

  // F20: Alt over an event gives it other audio; Ctrl as well, all events that use the same file
  { json x = ops::newAudioClip("one", 0, 2, "x"), y = ops::newAudioClip("one", 3, 2, "y"), z = ops::newAudioClip("two", 0, 2, "z"); x["fadeIn"] = {{"length", .3}}; x["gain"] = .7; put(a, {x, y}); put(b, {z});
    const std::string ix = x["id"], iy = y["id"], iz = z["id"]; f.c->select({}, {}); pump();
    auto* v = f.w.findChild<arrange::ArrangeView*>(); CHECK(v);
    auto drop = [&](const std::string& id, const char* src, Qt::KeyboardModifiers m) { QMimeData d; d.setData("application/x-openstudio-item", QByteArray::fromStdString(json{{"type", "source"}, {"id", src}}.dump()));
      int row = -1; for (int i = 0; i < int(v->rows.size()); ++i) for (const json& c : track(v->rows[i].track)["clips"]) if (jx::s(c, "id") == id && row < 0) row = i; CHECK(row >= 0);
      const QPointF at(f.s->x(ops::q0(f.clip(id), f.s->tm()) + .5), v->rows[row].y + v->rows[row].h * .6 - f.s->y0); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &d, Qt::LeftButton, m); QApplication::sendEvent(canvas, &in); QDropEvent e(at, Qt::CopyAction, &d, Qt::LeftButton, m); QApplication::sendEvent(canvas, &e); pump(); };
    const size_t n = track(a)["clips"].size(); const json before = f.clip(ix);
    drop(ix, "two", Qt::AltModifier); CHECK(media(ix) == "two" && media(iy) == "one" && track(a)["clips"].size() == n); { json w = f.clip(ix); w["takes"] = before["takes"]; json o = before; w.erase("name"); o.erase("name"); CHECK(w == o); } f.d->undo(); CHECK(media(ix) == "one");
    drop(ix, "two", Qt::AltModifier | Qt::ControlModifier); CHECK(media(ix) == "two" && media(iy) == "two"); f.d->undo();
    f.c->select({}, {q(ix), q(iz)}); drop(iz, "one", Qt::AltModifier); CHECK(media(iz) == "one" && media(ix) == "one"); f.d->undo(); drop(ix, "two", {}); { bool fresh = false; for (const json& c : track(a)["clips"]) fresh |= jx::s(c, "id") != ix && jx::s(c, "id") != iy; CHECK(fresh); } f.d->undo();
    const size_t src = f.d->p()["pool"]["sources"].size(); f.s->replaceAudio({q(ix)}, dir + "/two.wav"); CHECK(waitFor([&] { return !f.s->busy() && f.d->p()["pool"]["sources"].size() == src + 1; }, 20000)); CHECK(media(ix) == jx::s(f.d->p()["pool"]["sources"].back(), "id")); f.d->undo(); CHECK(f.d->p()["pool"]["sources"].size() == src && media(ix) == "one");
    f.d->edit("lock", [&](json& p) { (*Doc::clip(p, ix))["locked"] = true; }); f.s->replaceAudio({q(ix)}, {}, "two"); CHECK(media(ix) == "one"); }

  // F21: a duplicate without events keeps the settings
  { f.d->edit("set", [&](json& p) { json& t = *Doc::track(p, a); t["volume"] = .33; mix::addInsert(p, a, "x.y", "Fx", false); }); f.c->select({q(a)}, {}); const size_t n = f.d->p()["tracks"].size();
    f.run("track.duplicateEmpty"); CHECK(f.d->p()["tracks"].size() == n + 1 && f.c->tracks.size() == 1); { const json& t = track(f.c->tracks.begin()->toStdString()); CHECK(t["clips"].empty() && t["fx"]["slots"].size() == track(a)["fx"]["slots"].size() && t["sends"].size() == 1); NEAR(jx::d(t, "volume"), .33, 1e-9); } f.d->undo();
    f.c->select({q(a)}, {}); f.run("track.duplicate"); CHECK(track(f.c->tracks.begin()->toStdString())["clips"].size() == track(a)["clips"].size()); f.d->undo(); }

  // U19: an insert dropped on a track of the arrangement is copied to it
  { auto* v = f.w.findChild<arrange::ArrangeView*>(); const size_t n = track(b)["fx"]["slots"].size(); QMimeData d; d.setData("application/x-openstudio-item", QByteArray::fromStdString(json{{"type", "insert"}, {"track", a}, {"fx", track(a)["fx"]["slots"].back()["id"]}}.dump()));
    v->dropData(&d, b, 0); CHECK(track(b)["fx"]["slots"].size() == n + 1 && track(b)["fx"]["slots"].back()["id"] != track(a)["fx"]["slots"].back()["id"] && jx::s(track(b)["fx"]["slots"].back(), "name") == "Fx"); f.d->undo(); }
  // U20: the pool menu
  { auto* pool = f.w.findChild<QTreeWidget*>("pool"); CHECK(pool); for (QWidget* w = pool; w; w = w->parentWidget()) if (auto* tabs = qobject_cast<QTabWidget*>(w)) for (int i = 0; i < tabs->count(); ++i) if (tabs->widget(i)->isAncestorOf(pool)) tabs->setCurrentIndex(i);
    const QString mine = "tram-r7-" + QString::number(QCoreApplication::applicationPid()); writeAudio(dir + "/" + mine + ".wav", 1, 48000, [](double) { return .1; }); source("mine", dir + "/" + mine + ".wav", 1); pump();
    auto path = [&](const char* id) { const json* s = f.s->source(id); return s ? jx::q(*s, "path") : QString(); };
    auto pick = [&](const char* id, const QString& entry, const std::function<void(QWidget*)>& answer) { bool enabled = false; QTreeWidgetItem* it = nullptr; for (QTreeWidgetItemIterator i(pool); *i; ++i) if ((*i)->data(0, Qt::UserRole + 1).toString() == id) it = *i; CHECK(it); pool->scrollToItem(it);
      QTimer::singleShot(30, qApp, [&] { auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget()); CHECK(m); QAction* x = nullptr; for (QAction* k : m->actions()) if (k->text() == entry) x = k; CHECK(x); enabled = x->isEnabled(); if (!enabled || !answer) { if (enabled) x->trigger(); m->close(); return; }
        QTimer::singleShot(60, qApp, [&] { QWidget* w = QApplication::activeModalWidget(); CHECK(w); answer(w); }); m->setActiveAction(x); QKeyEvent e(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier); QApplication::sendEvent(m, &e); });
      emit pool->customContextMenuRequested(pool->visualItemRect(it).center()); pump(); return enabled; };
    CHECK(!pick("one", "Remove from the pool", {}));  // events use it
    const QString was = path("one"); CHECK(pick("one", "Rename file...", [](QWidget* w) { auto* d = qobject_cast<QInputDialog*>(w); CHECK(d); d->setTextValue("Other name"); d->accept(); }));
    CHECK(path("one") == dir + "/Other name.wav" && QFile::exists(path("one")) && jx::s(*f.s->source("one"), "name") == "Other name" && jx::arr(track(a), "clips").size() > 0); f.d->undo(); CHECK(path("one") == was && QFile::exists(was));
    CHECK(pick("two", "Rename file...", [](QWidget* w) { auto* d = qobject_cast<QInputDialog*>(w); d->setTextValue("one"); d->accept(); QTimer::singleShot(40, qApp, [] { if (QWidget* b = QApplication::activeModalWidget()) b->close(); }); })); CHECK(path("two") == dir + "/two.wav");  // the name is taken
    const QString file = path("mine"); CHECK(pick("mine", "Delete file...", [](QWidget* w) { qobject_cast<QMessageBox*>(w)->button(QMessageBox::Cancel)->click(); })); CHECK(QFile::exists(file) && f.s->source("mine"));
    CHECK(pick("mine", "Delete file...", [&](QWidget* w) { auto* m = qobject_cast<QMessageBox*>(w); CHECK(m->text().contains(mine) && !m->text().contains("silent")); m->button(QMessageBox::Yes)->click(); })); CHECK(!QFile::exists(file) && !f.s->source("mine"));
    for (const QString& bin : {QDir::tempPath() + "/.Trash-" + QString::number(userId()), QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/Trash", QDir::homePath() + "/.local/share/Trash"}) { QFile::remove(bin + "/files/" + mine + ".wav"); QFile::remove(bin + "/info/" + mine + ".wav.trashinfo"); } }
  { emit f.c->showPanel("mixer", true); f.c->select({q(a)}, {}); pump(80); auto* v = f.w.findChild<arrange::ArrangeView*>(); const size_t n = track(b)["fx"]["slots"].size(); QWidget* list = nullptr;  // the same with the mouse, from the console
    for (QWidget* w : f.w.findChildren<QWidget*>("inserts")) if (w->isVisible() && w->property("track").toString() == q(a)) list = w; CHECK(list);
    int row = -1; for (int i = 0; i < int(v->rows.size()); ++i) if (v->rows[i].track == b && row < 0) row = i; CHECK(row >= 0);
    f.s->y0 = v->rows[row].y;  // scrolled to it
    const QPoint from(30, 24), to = list->mapFromGlobal(canvas->mapToGlobal(QPoint(300, v->rows[row].y + 10 - f.s->y0)));
    for (const auto& [type, at] : {std::pair{QEvent::MouseButtonPress, from}, {QEvent::MouseMove, to}, {QEvent::MouseButtonRelease, to}}) { QMouseEvent e(type, QPointF(at), QPointF(list->mapToGlobal(at)), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(list, &e); }
    pump(); CHECK(track(b)["fx"]["slots"].size() == n + 1 && track(a)["fx"]["slots"].size() >= 1); f.d->undo(); }
  f.c->select({q(a)}, {}); pump(); shot(&f.w, "round7");
}

void testRound8(const QString& dir) {
  where = "round 8";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) { QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id")); f.run(cmd); for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; } CHECK(false); return std::string(); };
  auto note = [](int pitch, double at, double len) { return json{{"id", newId("nt")}, {"pitch", pitch}, {"velocity", 100}, {"startQn", at}, {"lengthQn", len}, {"channel", 0}}; };
  auto load = [&](const QString& file) { sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(file.toStdString(), w)); std::vector<float> v(size_t(w.frames)); for (size_t i = 0; i < v.size(); ++i) v[i] = w.data[i * size_t(w.channels)]; return v; };
  auto rms = [](const std::vector<float>& v, double s, double len) { double e = 0; const size_t a = size_t(s * 48000), n = size_t(len * 48000); CHECK(a + n <= v.size()); for (size_t i = a; i < a + n; ++i) e += double(v[i]) * v[i]; return std::sqrt(e / double(n)); };
  auto render = [&](double sec) { f.c->engine->flush(); const QString out = dir + "/r8.wav"; QFile::remove(out);
    const json r = json::parse(f.c->engine->engine().render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}, {"tailSeconds", 0}}}, {"startSeconds", 0.0}, {"endSeconds", sec}, {"outputPath", out.toStdString()}}.dump()), nullptr, false); CHECK(r.is_object() && !r.contains("error")); return load(out); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto source = [&](const char* id, const QString& file, double sec) { f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", file.toStdString()}, {"sampleRate", 48000}, {"lengthFrames", qint64(48000 * sec)}, {"channels", 1}, {"durationSeconds", sec}}); }); };
  writeAudio(dir + "/pad.wav", 3, 48000, [](double t) { return .4 * std::sin(2 * M_PI * 440 * t); });
  writeAudio(dir + "/kick.wav", 3, 48000, [](double t) { return t > 1 && t < 1.6 ? .5 * std::sin(2 * M_PI * 880 * t) : 0.; });
  source("pad", dir + "/pad.wav", 3); source("kick", dir + "/kick.wav", 3);

  // D2, D3: a sidechain key keeps working when the keyed track is soloed, frozen, bounced or exported, and is not heard
  const std::string pad = add("track.addAudio", "Pad"), kick = add("track.addAudio", "Kick"), bus = add("track.addBus", "Drums"), hall = add("track.addFx", "Hall");
  put(pad, {ops::newAudioClip("pad", 0, 3, "pad")}); put(kick, {ops::newAudioClip("kick", 0, 3, "kick")});
  f.d->edit("route", [&](json& p) { CHECK(mix::setOutput(p, kick, "TRACK", bus)); CHECK(!mix::addSend(p, bus, hall).empty()); CHECK(!mix::addSend(p, pad, hall).empty()); const std::string fx = mix::addInsert(p, pad, "sonora.ducker", "Ducker", false); json& s = *mix::slot(*Doc::track(p, pad), fx); s["params"]["2"] = 60.0; CHECK(mix::setSidechain(p, pad, fx, bus)); });
  auto ducked = [&](const std::vector<float>& v, double loud, const char* what) { const double before = rms(v, .3, .5), hit = rms(v, 1.2, .3); if (hit > .01 || std::fabs(before - loud) > .02) std::fprintf(stderr, "%s: before %g, during the hit %g\n", what, before, hit); NEAR(before, loud, .02); CHECK(hit < .01); };
  const double one = .4 / std::sqrt(2.0);
  { const auto v = render(3); CHECK(rms(v, 1.2, .3) > .3); }  // together the kick is heard
  f.d->edit("solo", [&](json& p) { (*Doc::track(p, pad))["solo"] = true; }); ducked(render(3), 2 * one, "solo"); f.d->undo();  // twice: once dry, once through the hall
  f.d->edit("solo", [&](json& p) { (*Doc::track(p, kick))["solo"] = true; }); { const auto v = render(3); CHECK(rms(v, .3, .5) < 1e-4 && rms(v, 1.2, .3) > .3); } f.d->undo();  // the other way round the pad is silent
  { QDialog* x = shell::createExport(f.s, &f.w, dir + "/k.wav", true); auto* l = x->findChild<QListWidget*>("stems"); for (int i = 0; i < l->count(); ++i) l->item(i)->setCheckState(l->item(i)->data(Qt::UserRole).toString() == q(pad) ? Qt::Checked : Qt::Unchecked); x->findChild<QCheckBox*>("stemsSolo")->setChecked(true);
    auto* bb = x->findChild<QDialogButtonBox*>(); for (auto* k : bb->buttons()) if (bb->buttonRole(k) == QDialogButtonBox::AcceptRole) { k->click(); break; } CHECK(waitFor([&] { return !f.s->busy() && f.w.idle(); }, 30000)); delete x; ducked(load(dir + "/k_Pad.wav"), 2 * one, "stem"); }
  auto printed = [&](const std::string& t) { const json* s = f.s->source(jx::s(ops::activeTake(track(t)["clips"][0])->at("source"), "mediaId")); CHECK(s); return load(f.s->absPath(jx::s(*s, "path"))); };
  { f.c->select({q(pad)}, {}); const size_t n = f.d->p()["tracks"].size(); f.run("track.bounce"); CHECK(waitFor([&] { return !f.s->busy() && f.d->p()["tracks"].size() == n + 1; }, 20000)); std::string made; for (const json& t : f.d->p()["tracks"]) if (jx::s(t, "name") == "Pad print") made = t["id"]; ducked(printed(made), one, "bounce"); f.d->undo(); CHECK(f.d->p()["tracks"].size() == n); }
  auto freeze = [&](const std::string& t) { f.s->freeze(q(t), true, {true, false, 1}); CHECK(waitFor([&] { return !f.s->busy() && ops::isFrozen(track(t)); }, 20000)); };
  freeze(pad); ducked(printed(pad), one, "freeze");

  // D1: what is put on a frozen track survives, by hand and by an edit of the tempo
  { const std::string old = track(pad)["extra"]["frozen"]["clips"][0]["id"], fx = track(pad)["extra"]["frozen"]["fx"]["slots"][0]["id"]; json c = ops::newAudioClip("kick", 6, 2, "late"); const std::string late = c["id"];
    f.d->edit("add", [&](json& p) { json& t = *Doc::track(p, pad); jx::arr(t, "clips").push_back(c); mix::addInsert(p, pad, "sonora.delay", "Delay", false); }); const json cold = f.d->p();
    auto good = [&] { const json& t = track(pad); CHECK(!ops::isFrozen(t) && t["clips"].size() == 2 && t["clips"][0]["id"] == old && t["clips"][1]["id"] == late); CHECK(t["fx"]["slots"].size() == 2 && t["fx"]["slots"][0]["id"] == fx && jx::s(t["fx"]["slots"][1], "name") == "Delay"); };
    f.s->freeze(q(pad), false); good(); f.d->undo(); CHECK(f.d->p() == cold); f.d->edit("tempo", [](json& p) { ops::setTempoAt(p, 0, 90); }); good(); NEAR(ops::q0(track(pad)["clips"][1], f.s->tm()), 12, 1e-6); f.d->undo(); f.d->undo(); f.s->freeze(q(pad), false); }
  const std::string inst = add("track.addInstrument", "Keys"); json part = ops::newMidiClip(4, 4, "p"); jx::obj(part["takes"][0]["source"], "midi")["notes"] = json::array({note(60, 1, 1), note(64, 2, 1)}); const std::string pid = part["id"]; put(inst, {part});
  { freeze(inst); f.d->edit("add", [&](json& p) { jx::arr(*Doc::track(p, inst), "clips").push_back(ops::newAudioClip("kick", 6, 2, "late")); }); const size_t n = f.d->p()["tracks"].size(); f.s->freeze(q(inst), false); CHECK(f.d->p()["tracks"].size() == n + 1);
    const auto& ts = f.d->p()["tracks"]; size_t i = 0; while (ts[i]["id"] != inst) ++i; CHECK(jx::s(ts[i], "kind") == "INSTRUMENT" && ts[i]["clips"].size() == 1 && jx::s(ts[i + 1], "kind") == "AUDIO" && jx::s(ts[i + 1], "name") == "Keys audio" && ts[i + 1]["clips"].size() == 1); f.d->undo(); f.d->undo(); f.s->freeze(q(inst), false); CHECK(f.d->p()["tracks"].size() == n); }

  // F22: the nudge keys move notes while the note editor has the keys, never the part
  { f.c->select({q(inst)}, {q(pid)}); emit f.c->openEditor(q(pid)); pump(); f.c->gridQn = .5; auto start = [&](int i) { return jx::d(ops::midiOf(f.d->p(), *ops::activeTake(f.clip(pid)))->at("notes")[size_t(i)], "startQn"); }; auto at = [&] { return ops::q0(f.clip(pid), f.s->tm()); };
    auto* panel = f.w.findChild<QWidget*>("editorPanel"); CHECK(panel); auto key = [&](int k, Qt::KeyboardModifiers m) { QKeyEvent o(QEvent::ShortcutOverride, k, m); o.ignore(); QApplication::sendEvent(panel, &o); CHECK(o.isAccepted()); QKeyEvent e(QEvent::KeyPress, k, m); QApplication::sendEvent(panel, &e); pump(); };
    key(Qt::Key_Right, Qt::AltModifier); NEAR(start(0), 1, 1e-9); NEAR(at(), 4, 1e-6);  // none selected: nothing moves
    f.run("note.select.all"); const double g = [&] { key(Qt::Key_Right, Qt::AltModifier); return start(0) - 1; }(); CHECK(g > 0); NEAR(start(1), 2 + g, 1e-9); NEAR(at(), 4, 1e-6); key(Qt::Key_Left, Qt::AltModifier); NEAR(start(0), 1, 1e-9);
    key(Qt::Key_Right, Qt::AltModifier | Qt::ControlModifier); NEAR(start(0), 5, 1e-9); NEAR(at(), 4, 1e-6); CHECK(ops::q1(f.clip(pid), f.s->tm()) >= 11 - 1e-6); key(Qt::Key_Left, Qt::AltModifier | Qt::ControlModifier); key(Qt::Key_Left, Qt::AltModifier | Qt::ControlModifier); NEAR(start(0), 0, 1e-9); NEAR(start(1), 1, 1e-9); }  // stops at the start, together

  // F23: duplicate and insert makes room
  { json a = ops::newMidiClip(0, 3.5, "a"), b = ops::newMidiClip(4, 4, "b"); const std::string ia = a["id"], ib = b["id"]; put(inst, {a, b}); f.c->gridQn = 1; f.c->snap = true; f.c->select({}, {q(ia)}); CHECK(f.c->commands.value("edit.duplicateInsert").key == QKeySequence("Alt+D")); f.run("edit.duplicateInsert");
    CHECK(track(inst)["clips"].size() == 3); NEAR(ops::q0(f.clip(ib), f.s->tm()), 8, 1e-6); CHECK(f.c->clips.size() == 1); NEAR(ops::q0(f.clip(f.c->clips.begin()->toStdString()), f.s->tm()), 4, 1e-6); f.d->undo(); NEAR(ops::q0(f.clip(ib), f.s->tm()), 4, 1e-6); }

  // The console
  emit f.c->showPanel("mixer", true); pump(80);
  auto strip = [&](const std::string& id) { auto* w = f.w.findChild<QWidget*>("strip." + q(id)); CHECK(w); return w; };
  auto choose = [&](const std::string& id, const char* button, const QString& entry) { auto* b = strip(id)->findChild<QToolButton*>(button); CHECK(b && b->isVisible()); b->click(); QAction* hit = nullptr; QMenu* m = nullptr; for (QMenu* x : f.w.findChildren<QMenu*>()) if (x->isVisible()) m = x; CHECK(m); for (QMenu* x : m->findChildren<QMenu*>() + QList<QMenu*>{m}) for (QAction* k : x->actions()) if (k->text() == entry) hit = k; if (!hit) std::fprintf(stderr, "no entry %s\n", qPrintable(entry)); CHECK(hit); hit->trigger(); m->close(); pump(); };
  // F24: channel settings
  { f.d->edit("set", [&](json& p) { json& t = *Doc::track(p, pad); t["volume"] = .4; t["pan"] = -.3; mix::addInsert(p, kick, "sonora.delay", "Old", false); mix::addInsert(p, inst, "sonora.delay", "Old", false); }); const json was = f.d->p(); const size_t instr = track(inst)["fx"]["slots"].size();
    auto click = [&](const std::string& id, Qt::KeyboardModifiers m) { QWidget* w = strip(id); const QPointF at(w->width() / 2., w->height() - 8); QMouseEvent e(QEvent::MouseButtonPress, at, QPointF(w->mapToGlobal(at.toPoint())), Qt::LeftButton, Qt::LeftButton, m); QApplication::sendEvent(w, &e); pump(); };
    click(pad, {}); f.run("mixer.insert.copy"); click(kick, {}); click(inst, Qt::ControlModifier); CHECK(f.c->tracks.size() == 2); f.run("mixer.insert.paste");
    for (const std::string& id : {kick, inst}) { const json& t = track(id); NEAR(jx::d(t, "volume"), .4, 1e-9); NEAR(jx::d(t, "pan"), -.3, 1e-9); CHECK(t["sends"].size() == 1 && t["sends"][0]["targetTrackId"] == hall && t["sends"][0]["id"] != track(pad)["sends"][0]["id"]); const json& s = t["fx"]["slots"].back(); CHECK(jx::s(s, "name") == "Ducker" && s["id"] != track(pad)["fx"]["slots"][0]["id"]); }
    CHECK(track(kick)["fx"]["slots"].size() == 1 && track(inst)["fx"]["slots"].size() == instr && !track(kick)["fx"]["slots"][0].contains("sidechainSource") && jx::s(track(inst)["fx"]["slots"].back(), "sidechainSource") == bus); CHECK(track(kick)["output"] == Doc::track(was, kick)->at("output") && track(kick)["name"] == "Kick");  // the kick feeds the key: no loop
    f.d->undo(); CHECK(f.d->p() == was); }
  // U24: a bus says what feeds it. U22: a choice on one of the selected channels is for all of them
  CHECK(strip(bus)->findChild<QToolButton*>("input")->text() == "1 source" && strip(hall)->findChild<QToolButton*>("input")->text() == "2 sources"); choose(bus, "input", "Kick"); CHECK(f.c->tracks == QSet<QString>{q(kick)}); choose(hall, "input", "Select all"); CHECK((f.c->tracks == QSet<QString>{q(pad), q(bus)}));
  f.c->select({q(pad), q(kick), q(inst)}, {}); pump(); { const json was = f.d->p(); choose(pad, "output", "Hall"); for (const std::string& id : {pad, kick, inst}) CHECK(jx::s(track(id)["output"], "targetTrackId") == hall); CHECK(strip(hall)->findChild<QToolButton*>("input")->text() == "4 sources"); f.d->undo(); CHECK(f.d->p() == was);
    choose(pad, "input", "Input 3"); CHECK(track(pad)["input"] == track(kick)["input"] && track(pad)["input"]["hw"]["start"] == 2 && track(inst)["input"] == Doc::track(was, inst)->at("input")); f.d->undo(); f.c->select({q(kick)}, {}); choose(pad, "output", "Hall"); CHECK(track(kick)["output"] == Doc::track(was, kick)->at("output") && jx::s(track(pad)["output"], "targetTrackId") == hall); f.d->undo(); }
  // U23: an effect dropped on the sends makes a return and a send; on the inserts, an insert
  for (const bool sends : {true, false}) { QWidget* w = strip(kick); auto* rack = w->findChild<QWidget*>(sends ? "sends" : "inserts"); const size_t n = f.d->p()["tracks"].size(), s = track(kick)["sends"].size(), i = track(kick)["fx"]["slots"].size(); QMimeData d; d.setData("application/x-openstudio-item", QByteArray::fromStdString(json{{"type", "plugin"}, {"id", "sonora.reverb"}, {"name", "Room"}, {"instrument", false}}.dump()));
    const QPoint at = rack->geometry().center(); QDragEnterEvent in(at, Qt::CopyAction, &d, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &in); QDropEvent e(at, Qt::CopyAction, &d, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); pump();
    CHECK(f.d->p()["tracks"].size() == n + (sends ? 1 : 0) && track(kick)["sends"].size() == s + (sends ? 1 : 0) && track(kick)["fx"]["slots"].size() == i + (sends ? 0 : 1)); if (sends) { const json& t = f.d->p()["tracks"].back(); CHECK(jx::s(t, "name") == "Room" && mix::kindOf(t) == "FX" && jx::s(t["fx"]["slots"][0], "pluginId") == "sonora.reverb" && track(kick)["sends"].back()["targetTrackId"] == t["id"]); shot(&f.w, "round8"); } f.d->undo(); }
  // the inspector takes a dragged insert
  { f.c->select({q(kick)}, {}); pump(80); QWidget* in = nullptr; for (QLabel* l : f.w.findChildren<QLabel*>()) if (l->isVisible() && l->text() == "Automation") in = l; CHECK(in); while (in && !in->acceptDrops()) in = in->parentWidget(); CHECK(in); const size_t n = track(kick)["fx"]["slots"].size(); QMimeData d; d.setData("application/x-openstudio-item", QByteArray::fromStdString(json{{"type", "insert"}, {"track", pad}, {"fx", track(pad)["fx"]["slots"][0]["id"]}}.dump()));
    QDragEnterEvent en(QPoint(5, 5), Qt::CopyAction, &d, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(in, &en); QDropEvent e(QPoint(5, 5), Qt::CopyAction, &d, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(in, &e); CHECK(track(kick)["fx"]["slots"].size() == n + 1); }
}

void testRound9(const QString& dir) {
  where = "round 9";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); auto* list = f.w.findChild<arrange::TrackList*>(); CHECK(canvas && list);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto source = [&](const char* id, const QString& file, double sec) { f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", file.toStdString()}, {"sampleRate", 48000}, {"lengthFrames", qint64(48000 * sec)}, {"channels", 1}, {"durationSeconds", sec}}); }); };
  auto render = [&](double sec) {
    f.c->engine->flush(); const QString out = dir + "/r9.wav"; QFile::remove(out);
    const json r = json::parse(f.c->engine->engine().render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}, {"tailSeconds", 0}}}, {"startSeconds", 0.0}, {"endSeconds", sec}, {"outputPath", out.toStdString()}}.dump()), nullptr, false);
    CHECK(r.is_object() && !r.contains("error")); sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(out.toStdString(), w)); std::vector<float> v(size_t(w.frames)); for (size_t i = 0; i < v.size(); ++i) v[i] = w.data[i * size_t(w.channels)]; return v; };
  auto rms = [](const std::vector<float>& v, double s, double len) { double e = 0; const size_t a = size_t(s * 48000), n = size_t(len * 48000); CHECK(a + n <= v.size()); for (size_t i = a; i < a + n; ++i) e += double(v[i]) * v[i]; return std::sqrt(e / double(n)); };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<std::pair<double, double>> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (auto [at, v] : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), v); }); };
  auto same = [&](const std::vector<double>& a, std::vector<double> b) { if (a.size() != b.size()) { std::fprintf(stderr, "points:"); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(a.size() == b.size()); for (size_t i = 0; i < a.size(); ++i) NEAR(a[i], b[i], 1e-3); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  const double px = f.s->pxQn;

  // D1: a key that comes through a sidechain send is not a way to be heard
  writeAudio(dir + "/pad.wav", 3, 48000, [](double t) { return .4 * std::sin(2 * M_PI * 440 * t); });
  writeAudio(dir + "/kick.wav", 3, 48000, [](double t) { return t > 1 && t < 1.6 ? .5 * std::sin(2 * M_PI * 880 * t) : 0.; });
  source("pad", dir + "/pad.wav", 3); source("kick", dir + "/kick.wav", 3);
  const std::string pad = add("track.addAudio", "Pad"), kick = add("track.addAudio", "Kick");
  put(pad, {ops::newAudioClip("pad", 0, 3, "pad")}); put(kick, {ops::newAudioClip("kick", 0, 3, "kick")});
  f.d->edit("key", [&](json& p) { const std::string fx = mix::addInsert(p, pad, "sonora.ducker", "Ducker", false); (*mix::slot(*Doc::track(p, pad), fx))["params"]["2"] = 60.0; Doc::track(p, kick)->at("sends").push_back({{"id", newId("snd")}, {"targetTrackId", pad}, {"level", 1.0}, {"sidechain", true}, {"preFader", false}}); });
  { const auto v = render(3); CHECK(rms(v, 1.2, .3) > .3); }
  for (const bool onPad : {true, false}) {
    f.d->edit("solo", [&](json& p) { (*Doc::track(p, onPad ? pad : kick))["solo"] = true; }); const auto v = render(3); f.d->undo();
    if (onPad) { CHECK(rms(v, .3, .5) > .25); CHECK(rms(v, 1.2, .3) < .02); } else { CHECK(rms(v, .3, .5) < 1e-4); CHECK(rms(v, 1.2, .3) > .3); }
  }

  // U26: meters before the fader
  { auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
    auto level = [&] { f.c->engine->flush(); f.run("transport.play"); double top = 0; for (int i = 0; i < 160; ++i) { eng.processBlock(nullptr, 0, out, 2, 512); if (i % 10 == 9) { pump(50); const json& k = jx::arr(jx::at(jx::at(f.s->last, "meters"), pad.c_str()), "peak"); if (i > 30 && !k.empty()) top = std::max(top, k[0].get<double>()); } } pump(60); f.run("transport.stop"); for (int i = 0; i < 40; ++i) eng.processBlock(nullptr, 0, out, 2, 512); pump(60); return top; };
    eng.setOfflineMode(true); emit f.c->showPanel("mixer", true); pump(80);
    NEAR(level(), .4 / std::sqrt(2.0), .12);
    f.d->edit("down", [&](json& p) { (*Doc::track(p, pad))["volume"] = 0.0; }); CHECK(level() < .01);
    auto* m = f.w.findChild<QWidget*>("strip." + q(pad))->findChild<QWidget*>("meter"); CHECK(m);
    QMouseEvent e(QEvent::MouseButtonPress, QPointF(4, 40), m->mapToGlobal(QPointF(4, 40)), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(m, &e);
    auto* menu = f.w.findChild<QMenu*>("meterMenu"); CHECK(menu && menu->isVisible()); QAction* pre = nullptr; for (QAction* a : menu->actions()) if (a->text() == "Pre-fader metering") pre = a; CHECK(pre && !pre->isChecked()); pre->trigger(); menu->close(); pump();
    NEAR(level(), .4, .02); CHECK(QSettings().value("mixer/preFader").toBool()); CHECK(f.w.findChild<QToolButton*>("meterMode")->text() == "Peak pre");
    f.run("mixer.meter.pre"); CHECK(level() < .01); f.d->undo(); emit f.c->showPanel("mixer", false); pump(); }

  // D3: a copy of the rendering, and an event the user locked, stay when the track is unfrozen
  { const json was = track(pad)["clips"]; f.s->freeze(q(pad), true, {true, false, 1}); CHECK(waitFor([&] { return !f.s->busy() && ops::isFrozen(track(pad)); }, 20000));
    const std::string print = track(pad)["clips"][0]["id"]; f.c->select({q(pad)}, {q(print)}); f.run("edit.duplicate"); CHECK(track(pad)["clips"].size() == 2); const std::string copy = track(pad)["clips"][1]["id"];
    f.d->edit("lock", [&](json& p) { json c = ops::newAudioClip("kick", 9, 1, "mine"); c["locked"] = true; jx::arr(*Doc::track(p, pad), "clips").push_back(c); (*Doc::clip(p, copy))["locked"] = true; });
    const json cold = f.d->p(); auto good = [&] { const json& c = track(pad)["clips"]; CHECK(!ops::isFrozen(track(pad)) && c.size() == 3 && c[0]["id"] == was[0]["id"] && c[1]["id"] == copy && c[2]["name"] == "mine"); };
    f.s->freeze(q(pad), false); good(); f.d->undo(); CHECK(f.d->p() == cold);
    f.d->edit("old", [&](json& p) { json& z = Doc::track(p, pad)->at("extra")["frozen"]; z.erase("clipId"); z.erase("mediaId"); }); f.s->freeze(q(pad), false); good();  // frozen by an earlier version
    put(pad, was.get<std::vector<json>>()); }

  // D2: duplicate and insert makes room inside events, on layers and in the automation
  const std::string keys = add("track.addInstrument", "Keys"); f.c->gridQn = 1; f.c->snap = true;
  { put(keys, {ops::newMidiClip(0, 6, "long")}); f.c->select({q(keys)}, {}); f.s->setRange(2, 4, {q(keys)}); f.run("edit.duplicateInsert"); same(places(keys, -1), {0, 4, 4, 6, 6, 8}); f.s->clearRange(); f.d->undo(); same(places(keys, -1), {0, 6}); }
  { json a = ops::newMidiClip(0, 2, "a"), b = ops::newMidiClip(2, 2, "b"), u = ops::newMidiClip(0, 4, "take"); u["lane"] = 0; const std::string ia = a["id"]; f.d->edit("lane", [&](json& p) { ops::addLayer(*Doc::track(p, keys), "Take 1"); }); put(keys, {a, b, u}); ride(keys, {{1, .5}, {3, .8}});
    f.c->select({q(keys)}, {q(ia)}); f.run("edit.duplicateInsert"); same(places(keys, -1), {0, 2, 2, 4, 4, 6}); same(places(keys, 0), {0, 2, 4, 6}); same(points(keys), {1, 3, 5}); f.d->undo(); same(points(keys), {1, 3}); }

  // F25: automation follows events, or stays, as chosen
  { json a = ops::newMidiClip(4, 4, "a"), z = ops::newMidiClip(20, 4, "z"); const std::string id = a["id"]; put(keys, {a, z}); ride(keys, {{2, 1}, {5, .5}, {8, .7}, {13, .9}, {18, .2}}); CHECK(f.s->autoFollow); f.run("snap.toggle");
    f.c->select({}, {}); const QPointF at = f.at(id, .5, .8); const size_t steps = size_t(f.d->undoNames().size()); drag(canvas, at, at + QPointF(px * 8, 0)); NEAR(f.q0(id), 12, .05); same(points(keys), {2, 13, 16, 18}); CHECK(size_t(f.d->undoNames().size()) == steps + 1); f.d->undo(); same(points(keys), {2, 5, 8, 13, 18});
    f.run("snap.toggle"); f.c->select({}, {q(id)}); f.run("edit.duplicate"); same(points(keys), {2, 5, 8, 9, 12, 13, 18}); f.d->undo(); f.c->select({}, {q(id)}); f.run("event.nudgeRight"); same(points(keys), {2, 6, 9, 13, 18}); f.d->undo();
    const std::string other = add("track.addInstrument", "Other"); f.d->edit("bus", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, keys), "fx:none:x"); ops::addPoint(l, ops::laneT(l, 5, TimeMap(p)), .5); });
    { const QPointF from = f.at(id, .5, .8); double y = 0; for (const auto& r : f.v->rows) if (r.track == other) y = r.y - f.s->y0 + r.h * .8; CHECK(y > 0); drag(canvas, from, {from.x(), y}); CHECK(track(other)["clips"].size() == 1); same(points(other), {5, 8}); same(points(keys), {2, 13, 18}); CHECK(track(other)["automation"].size() == 1); f.d->undo(); }
    f.run("edit.automationFollows"); f.c->select({}, {q(id)}); f.run("event.nudgeRight"); same(points(keys), {2, 5, 8, 13, 18}); f.d->undo(); f.run("edit.automationFollows"); CHECK(f.s->checks["edit.automationFollows"]()); f.d->edit("rm", [&](json& p) { ops::removeTracks(p, {q(other)}); Doc::track(p, keys)->at("automation") = json::array(); }); }

  // F26: layers follow the event on top, when the track says so; a longer take is cut where the event is
  { json a = ops::newMidiClip(0, 4, "a"), u = ops::newMidiClip(0, 8, "take"); u["lane"] = 0; const std::string id = a["id"]; put(keys, {a, u}); f.c->select({q(keys)}, {q(id)}); const json was = f.d->p();
    f.run("event.nudgeBarRight"); same(places(keys, 0), {0, 8}); f.d->undo();
    f.c->select({q(keys)}, {}); pump(80); QCheckBox* box = nullptr; for (QCheckBox* b : f.w.findChildren<QCheckBox*>()) if (b->text() == "Layers follow events") box = b; CHECK(box && !box->isChecked()); box->setChecked(true); CHECK(jx::b(track(keys)["extra"], "layersFollow"));
    f.c->select({q(keys)}, {q(id)}); f.c->gridQn = 8; f.run("event.nudgeRight"); same(places(keys, -1), {8, 12}); same(places(keys, 0), {4, 8, 8, 12}); f.d->undo(); f.run("edit.duplicateInsert"); same(places(keys, 0), {0, 8, 8, 12}); f.d->undo(); f.c->gridQn = 1; }

  // F27, U25: a closed folder is edited as a whole, and arms and monitors what is in it
  const std::string snare = add("track.addAudio", "Snare"); f.c->select({q(kick), q(snare)}, {}); f.run("track.packFolder"); const std::string drums = track(kick)["parentId"]; CHECK(!drums.empty());
  f.d->edit("name", [&](json& p) { (*Doc::track(p, drums))["name"] = "Drums"; (*Doc::track(p, drums))["folderCompact"] = "COLLAPSED"; });
  json k1 = ops::newAudioClip("kick", 0, 1, "k1"), k2 = ops::newAudioClip("kick", 3, .5, "k2"), s1 = ops::newAudioClip("kick", .5, 1, "s1"); put(kick, {k1, k2}); put(snare, {s1});
  const std::string i1 = k1["id"], i2 = k2["id"], is = s1["id"]; { const auto b = ops::passages(f.d->p(), drums, f.s->tm()); CHECK(b.size() == 2 && b[0].clips.size() == 2); NEAR(b[0].b, 3, 1e-6); }
  auto row = [&](const std::string& id) { for (const auto& r : f.v->rows) if (r.track == id && r.kind == arrange::Row::Track) return r; CHECK(false); return f.v->rows[0]; };
  auto spot = [&](double qn) { const auto r = row(drums); return QPointF(f.s->x(qn), r.y - f.s->y0 + r.h * .8); };
  f.c->select({}, {}); { const size_t steps = size_t(f.d->undoNames().size()); click(canvas, spot(1)); CHECK((f.c->clips == QSet<QString>{q(i1), q(is)})); shot(&f.w, "r9_folder"); drag(canvas, spot(1.5), spot(1.5) + QPointF(px * 8, 0)); NEAR(f.q0(i1), 8, 1e-6); NEAR(f.q0(is), 9, 1e-6); NEAR(f.q0(i2), 6, 1e-6); CHECK(track(kick)["clips"].size() == 2 && size_t(f.d->undoNames().size()) == steps + 1); f.d->undo(); }
  { f.c->select({}, {}); drag(canvas, spot(3) - QPointF(2, 0), spot(2) - QPointF(2, 0)); NEAR(f.q1(is), 2, .05); NEAR(f.q1(i1), 2, 1e-6); NEAR(f.q0(is), 1, 1e-6); f.d->undo(); }  // the edge belongs to the snare alone
  { f.c->select({}, {}); click(canvas, spot(1)); f.run("edit.duplicate"); CHECK(track(kick)["clips"].size() == 3 && track(snare)["clips"].size() == 2); f.d->undo(); const size_t n = f.d->p()["tracks"].size(); click(canvas, spot(1)); drag(canvas, spot(1), QPointF(spot(1).x() + px * 4, canvas->height() - 4)); CHECK(f.d->p()["tracks"].size() == n && track(kick)["clips"].size() == 2); f.d->undo(); }
  { f.c->select({q(drums)}, {}); f.run("track.arm"); CHECK(jx::b(track(kick), "recArm") && jx::b(track(snare), "recArm") && !jx::b(track(drums), "recArm")); f.run("track.monitor"); CHECK(jx::s(track(kick), "monitor") == "ON" && jx::s(track(snare), "monitor") == "ON"); f.run("track.arm"); f.run("track.monitor"); CHECK(!jx::b(track(kick), "recArm") && jx::s(track(snare), "monitor") == "AUTO");
    const auto r = row(drums); auto at = [&](int nth) { return QPointF(24 + nth * 22, r.y - f.s->y0 + 32); }; click(list, at(2)); CHECK(jx::b(track(kick), "recArm") && jx::b(track(snare), "recArm") && !jx::b(track(drums), "recArm")); click(list, at(2)); CHECK(!jx::b(track(kick), "recArm")); click(list, at(3)); CHECK(jx::s(track(kick), "monitor") == "ON"); click(list, at(3)); CHECK(jx::s(track(kick), "monitor") == "AUTO"); }

  // U27: the track list filters by name, without touching the session, and has ready filters
  { f.run("track.list"); pump(); QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QLineEdit*>("filter")) d = x; CHECK(d); auto* find = d->findChild<QLineEdit*>("filter"); auto shown = [&] { QStringList l; for (const auto& r : f.v->rows) if (r.kind == arrange::Row::Track) l << jx::q(track(r.track), "name"); l.sort(); return l; };
    const json was = f.d->p(); const QStringList all = shown(); f.c->select({q(keys)}, {}); find->setText("SNA, pad"); CHECK((shown() == QStringList{"Drums", "Pad", "Snare"})); CHECK(!f.c->tracks.contains(q(keys))); int seen = 0; auto* l = d->findChild<QListWidget*>("tracks"); for (int i = 0; i < l->count(); ++i) seen += !l->item(i)->isHidden(); CHECK(seen == 3); shot(d, "r9_tracklist"); CHECK(f.d->p() == was);
    find->clear(); CHECK(shown() == all); find->setText("keys"); d->close(); pump(); CHECK(f.s->trackFilter().isEmpty() && shown() == all);
    const std::string none = add("track.addAudio", "Empty"); f.run("track.hideEmpty"); CHECK(!shown().contains("Empty") && shown() == all && !none.empty()); f.run("track.showAll"); CHECK(shown().contains("Empty"));
    f.d->edit("open", [&](json& p) { (*Doc::track(p, drums))["folderCompact"] = "OPEN"; (*Doc::track(p, kick))["solo"] = true; }); f.run("track.showSoloed"); CHECK((shown() == QStringList{"Drums", "Kick"})); f.run("track.showAll");
    f.s->setCursor(6.5); f.run("track.showAtCursor"); CHECK((shown() == QStringList{"Drums", "Kick"})); f.run("track.showAll"); f.c->select({q(drums)}, {}); f.run("track.showSelected"); CHECK((shown() == QStringList{"Drums", "Kick", "Snare"})); f.run("track.showAll");
    f.d->edit("loop", [&](json& p) { p["loop"] = {{"start", 100.0}, {"end", 101.0}, {"enabled", true}}; }); const json before = f.d->p(); f.run("track.showInLoop"); CHECK(f.d->p() == before); }  // nothing there: nothing changes

  // D4: a note that is heard is not nudged out of a trimmed part
  { json part = ops::newMidiClip(0, 8, "p"); const std::string id = part["id"]; jx::obj(part["takes"][0]["source"], "midi")["notes"] = json::array({{{"id", "a"}, {"pitch", 60}, {"velocity", 100}, {"startQn", 2.0}, {"lengthQn", 1.0}, {"channel", 0}}, {{"id", "b"}, {"pitch", 62}, {"velocity", 100}, {"startQn", 1.0}, {"lengthQn", .5}, {"channel", 0}}}); ops::setBounds(part, 2, 8, f.s->tm()); put(keys, {part});
    f.c->select({q(keys)}, {q(id)}); emit f.c->openEditor(q(id)); pump(); auto start = [&](int i) { return jx::d(ops::midiOf(f.d->p(), *ops::activeTake(f.clip(id)))->at("notes")[size_t(i)], "startQn"); };
    f.run("note.select.all"); f.run("note.nudgeLeft"); NEAR(start(0), 2, 1e-9); NEAR(start(1), 1, 1e-9); f.run("note.nudgeRight"); NEAR(start(0), 3, 1e-9); NEAR(start(1), 2, 1e-9); f.run("note.nudgeBarLeft"); NEAR(start(0), 3, 1e-9); CHECK(ops::heardNotes(f.clip(id), f.s->tm()).size() == 2); }  // the second is now heard too, right at the edge
}

void testRound10(const QString& dir) {
  where = "round 10";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };

  // D1: takes that find their place taken wait in an extra layer, and go back when there is room
  const std::string keys = add("track.addInstrument", "Keys"), other = add("track.addInstrument", "Other"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  { json a = note(0, 4, "a"), b = note(8, 4, "b"), u = note(0, 4, "first", 0), w = note(8, 4, "second", 0); const std::string ia = a["id"], iw = w["id"]; layered(keys, {a, b, u, w}); f.c->select({}, {q(ia)}); f.c->gridQn = 8;
    f.run("event.nudgeRight"); same("home", places(keys, 0), {8, 12}); same("waiting", places(keys, 1), {8, 12}); CHECK(jx::i(f.clip(iw), "lane") == 0); CHECK(track(keys)["lanes"][1]["name"] == "Take 1 (moved)");
    f.run("event.nudgeRight"); CHECK(track(keys)["lanes"].size() == 1); same("back", places(keys, 0), {8, 12, 16, 20});
    f.run("event.nudgeLeft"); f.run("event.nudgeLeft"); same("home again", places(keys, 0), {0, 4, 8, 12}); CHECK(track(keys)["lanes"].size() == 1); f.c->gridQn = 1; }

  // D2: ripple takes automation and takes along
  { f.s->ripple = true; json a = note(0, 4, "a"), b = note(4, 4, "b"), u = note(0, 4, "ta", 0), w = note(4, 4, "tb", 0); const std::string ia = a["id"]; layered(keys, {a, b, u, w}); ride(keys, {5, 7});
    f.c->select({}, {q(ia)}); f.run("edit.delete"); same("events", places(keys, -1), {0, 4}); same("points", points(keys), {1, 3}); same("its take", places(keys, 0), {0, 4}); CHECK(jx::i(f.clip(w["id"]), "lane") == 0 && ops::q0(f.clip(w["id"]), f.s->tm()) == 0); f.d->undo(); same("undone", points(keys), {5, 7});
    f.c->select({q(keys)}, {}); f.s->setRange(0, 4, {q(keys)}); f.run("edit.delete"); same("range", places(keys, -1), {0, 4}); same("range points", points(keys), {1, 3}); f.d->undo(); same("range undone", places(keys, -1), {0, 4, 4, 8});
    f.c->select({q(keys)}, {}); f.s->setRange(0, 4, {q(keys)}); f.run("edit.duplicate"); same("pushed", places(keys, -1), {0, 4, 4, 8, 8, 12}); same("pushed points", points(keys), {9, 11}); same("pushed takes", places(keys, 0), {0, 4, 4, 8, 8, 12}); f.d->undo(); f.s->clearRange(); f.s->ripple = false; }

  // D3: across a change of tempo an audio event keeps its seconds, and so does its automation
  writeAudio(dir + "/tone.wav", 4, 48000, [](double t) { return .4 * std::sin(2 * M_PI * 440 * t); });
  f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "tone"}, {"name", "tone"}, {"path", (dir + "/tone.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); });
  const std::string wave = add("track.addAudio", "Wave");
  { f.d->edit("tempo", [](json& p) { p["tempoMap"]["tempi"] = json::array({{{"qn", 0.0}, {"bpm", 120.0}}, {{"qn", 16.0}, {"bpm", 60.0}}}); }); json a = ops::newAudioClip("tone", 0, 4, "a"); const std::string id = a["id"]; put(wave, {a}); ride(wave, {2, 6}); f.c->select({}, {q(id)}); f.c->gridQn = 16; f.run("event.nudgeRight");
    NEAR(f.q0(id), 16, 1e-6); NEAR(f.q1(id), 20, 1e-6); same("in seconds", points(wave), {17, 19}); f.c->gridQn = 1; f.d->edit("tempo", [](json& p) { p["tempoMap"]["tempi"] = json::array({{{"qn", 0.0}, {"bpm", 120.0}}}); }); put(wave, {}); }

  // D4, D5: a range takes its takes along only when layers follow; they arrive in a layer even where there was none
  { json a = note(0, 4, "a"), u = note(0, 4, "t", 0); layered(keys, {a, u}); ride(keys, {}); f.s->setRange(0, 4, {q(keys)}); f.run("edit.copy"); f.s->clearRange(); f.c->select({q(other)}, {}); f.s->setCursor(8); f.run("edit.paste"); same("event", places(other, -1), {8, 12}); same("take", places(other, 0), {8, 12}); CHECK(track(other)["lanes"].size() == 1 && track(other)["lanes"][0]["name"] == "Take 1"); f.d->undo();
    f.d->edit("off", [&](json& p) { (*Doc::track(p, keys))["extra"]["layersFollow"] = false; }); f.s->setRange(0, 4, {q(keys)}); f.run("edit.copy"); CHECK(f.s->clipboard["clips"].size() == 1); f.s->clearRange();
    for (const bool on : {false, true}) { f.d->edit("set", [&](json& p) { (*Doc::track(p, keys))["extra"]["layersFollow"] = on; ops::moveRange(p, {q(keys)}, 1, 3, 8, false, false, TimeMap(p)); }); same("rest", places(keys, -1), {0, 1, 3, 4, 9, 11}); same("layer", places(keys, 0), on ? std::vector<double>{0, 1, 3, 4, 9, 11} : std::vector<double>{0, 4}); f.d->undo(); } }

  // D6: a new track is seen even when the list was being searched
  { f.run("track.list"); pump(); auto* d = dialog("filter"); auto* find = d->findChild<QLineEdit*>("filter"); find->setText("keys"); CHECK(f.s->trackFilter() == "keys"); const std::string made = add("track.addAudio", "Late"); CHECK(f.s->trackFilter().isEmpty() && find->text().isEmpty()); bool seen = false; for (const auto& r : f.v->rows) seen |= r.track == made; CHECK(seen); d->close(); f.d->edit("rm", [&](json& p) { ops::removeTracks(p, {q(made)}); }); }

  // A locked event keeps what is over it when room is made
  { json a = note(0, 2, "a"), k = note(4, 2, "k"); k["locked"] = true; const std::string ia = a["id"]; put(keys, {a, k}); ride(keys, {3, 5}); f.c->select({}, {q(ia)}); f.run("edit.duplicateInsert"); const auto at = points(keys); CHECK(std::count_if(at.begin(), at.end(), [](double x) { return std::abs(x - 5) < 1e-3; }) >= 1); f.d->undo(); }

  // F29: markers by number, that stop playback, in a list
  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  auto roll = [&](int n) { std::vector<float> got; for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); if (i % 40 == 39) pump(40); } return got; };
  eng.setOfflineMode(true);
  { for (double at : {12.0, 4.0, 8.0}) { f.s->setCursor(at); f.run("marker.add"); } f.run("marker.recall1"); NEAR(f.c->cursorQn, 4, 1e-6); f.run("marker.recall3"); NEAR(f.c->cursorQn, 12, 1e-6); f.run("marker.recall9"); NEAR(f.c->cursorQn, 12, 1e-6);
    f.run("marker.list"); pump(); auto* d = dialog("markers"); auto* t = d->findChild<QTableWidget*>("markers"); CHECK(t->rowCount() == 3 && t->item(1, 1)->text() == "Marker 3"); t->item(1, 3)->setCheckState(Qt::Checked); CHECK(jx::b(f.d->p()["markers"][2], "stop")); t->item(1, 1)->setText("Verse"); CHECK(f.d->p()["markers"][2]["name"] == "Verse"); shot(d, "r10_markers");
    emit t->cellDoubleClicked(0, 2); NEAR(f.c->cursorQn, 4, 1e-6); d->close();
    f.c->engine->flush(); pump(80); f.run("transport.play"); roll(280); pump(80); CHECK(!f.s->playing); NEAR(f.s->posQn, 8, .01); NEAR(f.c->cursorQn, 8, .01);  // it stopped there
    f.run("transport.play"); roll(120); pump(80); CHECK(f.s->playing && f.s->posQn > 9); f.run("transport.stop"); roll(4); pump(80); }  // and goes on from there

  // F30: the input follows the selection, outside the undo history
  { f.c->select({}, {}); f.run("input.instrumentFollows"); const size_t steps = size_t(f.d->undoNames().size()); f.d->markSaved(); f.c->select({q(keys)}, {}); CHECK(jx::b(track(keys), "recArm") && jx::s(track(keys), "monitor") == "ON"); f.c->select({q(other)}, {}); CHECK(!jx::b(track(keys), "recArm") && jx::b(track(other), "recArm"));
    f.c->select({q(wave)}, {}); CHECK(jx::b(track(other), "recArm") && !jx::b(track(wave), "recArm")); CHECK(size_t(f.d->undoNames().size()) == steps && !f.d->dirty()); f.run("input.audioFollows"); CHECK(jx::b(track(wave), "recArm")); f.run("input.audioFollows"); f.run("input.instrumentFollows"); }

  // U29, U30: all inserts off and back; what each one takes
  { std::string on, off; f.d->edit("fx", [&](json& p) { on = mix::addInsert(p, wave, "sonora.ducker", "Ducker", false); off = mix::addInsert(p, wave, "sonora.ducker", "Second", false); (*mix::slot(*Doc::track(p, wave), off))["bypass"] = true; });
    auto by = [&](const std::string& id) { for (const json& x : track(wave)["fx"]["slots"]) if (x["id"] == id) return jx::b(x, "bypass"); CHECK(false); return false; }; auto* b = f.w.findChild<QPushButton*>("allInserts"); CHECK(b && b->isVisible() && b->isChecked());
    b->click(); CHECK(by(on) && by(off) && !b->isChecked()); f.run("inserts.toggle"); CHECK(!by(on) && by(off) && b->isChecked());
    put(wave, {ops::newAudioClip("tone", 0, 4, "a")}); f.c->engine->flush(); f.run("view.performance"); pump(); auto* d = dialog("loads"); auto* t = d->findChild<QTableWidget*>("loads"); f.s->setCursor(0); f.run("transport.play"); roll(200); pump(600);
    int row = -1; for (int i = 0; i < t->rowCount(); ++i) if (t->item(i, 0)->data(Qt::UserRole).toString() == q(on)) row = i; CHECK(row >= 0); const json loads = f.c->engine->command({{"op", "fxLoad"}, {"enabled", true}})["loads"]; CHECK(loads[on].get<double>() > 0 && loads[off].get<double>() == 0); shot(d, "r10_load");
    t->item(row, 0)->setCheckState(Qt::Unchecked); CHECK(by(on)); f.d->undo(); f.run("transport.stop"); roll(4); d->close(); pump(80); put(wave, {}); }

  // F28: listening at the tempo of the song, round and round, and in step with it
  { writeAudio(dir + "/beat_100bpm.wav", 2.4, 48000, [](double t) { return std::fmod(t, .6) < .02 ? .8 * std::sin(2 * M_PI * 1000 * t) : 0.; });  // four beats at 100
    auto ask = [&](json more) { json j = {{"op", "preview"}, {"path", (dir + "/beat_100bpm.wav").toStdString()}, {"gain", 1.0}, {"loop", true}, {"bpm", 120.0}, {"fileBpm", 100.0}}; if (more.is_object()) j.update(more); return f.c->engine->command(j); };
    auto hits = [](const std::vector<float>& v) { std::vector<double> at; for (size_t i = 0; i < v.size(); ++i) if (std::abs(v[i]) > .2 && (at.empty() || i / 48000. - at.back() > .1)) at.push_back(double(i) / 48000); return at; };
    f.c->engine->flush(); CHECK(jx::b(ask({}), "ok")); auto at = hits(roll(400)); CHECK(at.size() >= 7); for (size_t i = 1; i < at.size(); ++i) NEAR(at[i] - at[i - 1], .5, .03);
    ask({{"loop", false}, {"fileBpm", 0.0}}); at = hits(roll(400)); CHECK(at.size() == 4); NEAR(at[1] - at[0], .6, .01);
    ask({}); f.c->engine->command({{"op", "previewGain"}, {"gain", 0.0}}); roll(20); CHECK(hits(roll(100)).empty());
    f.s->setCursor(.5); f.run("transport.play"); roll(40); ask({}); pump(40); const double from = f.s->posSec; (void)from; roll(2); auto v = roll(200); pump(60); const double end = f.s->posSec; f.run("transport.stop"); at = hits(v); CHECK(!at.empty()); const double beat = std::fmod((end - (double(v.size()) / 48000 - at.back())) * 2 + .5, 1.0) - .5; NEAR(beat, 0, .15);
    f.c->engine->command({{"op", "preview"}, {"path", ""}}); roll(20);
    for (const char* n : {"listenTempo", "listenLoop"}) { auto* c = f.w.findChild<QCheckBox*>(n); CHECK(c && c->isChecked()); } CHECK(f.w.findChild<QSlider*>("listenLevel") && f.w.findChild<QSlider*>("listenAt")); }

  // U28: favourites and the last ones used, on top
  { auto* tree = f.w.findChild<QTreeWidget*>("effects"); CHECK(tree); CHECK(tree->topLevelItem(0)->text(0) == "Favourites" && tree->topLevelItem(0)->isHidden()); CHECK(tree->topLevelItem(1)->text(0) == "Recent" && !tree->topLevelItem(1)->isHidden() && tree->topLevelItem(1)->childCount() == 1);
    f.w.findChild<QTabWidget*>(); for (QTabWidget* tabs : f.w.findChildren<QTabWidget*>()) if (tabs->indexOf(tree) >= 0) tabs->setCurrentWidget(tree); pump(); auto* item = tree->topLevelItem(1)->child(0); tree->scrollToItem(item); emit tree->customContextMenuRequested(tree->visualItemRect(item).center());
    auto* m = f.w.findChild<QMenu*>("pluginMenu"); CHECK(m && !m->actions()[0]->isChecked()); m->actions()[0]->trigger(); m->close(); pump(); CHECK(!tree->topLevelItem(0)->isHidden() && tree->topLevelItem(0)->childCount() == 1); shot(&f.w, "r10_browser"); }
}

void testRound11(const QString& dir) {
  where = "round 11";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  where = "round 11, D1";  // ripple: a take goes with its event, the others keep theirs
  f.s->ripple = true;
  three(); f.c->select({}, {id(keys, "a")}); f.run("edit.delete"); is("events", named(keys, -1), {{0, "b"}, {4, "c"}}); is("takes", named(keys, 0), {{0, "tb"}, {4, "tc"}}); CHECK(track(keys)["lanes"].size() == 1);
  f.d->undo(); is("undone", named(keys, 0), {{0, "ta"}, {4, "tb"}, {8, "tc"}});
  f.s->setRange(0, 4, {q(keys)}); f.run("edit.delete"); is("range", named(keys, 0), {{0, "tb"}, {4, "tc"}}); f.d->undo(); f.s->clearRange(); f.s->ripple = false;
  f.c->select({}, {id(keys, "a")}); f.run("edit.delete"); is("without ripple they stay", named(keys, 0), {{0, "ta"}, {4, "tb"}, {8, "tc"}}); f.d->undo();
  { f.s->ripple = true; f.d->edit("lock", [&](json& p) { for (json& c : Doc::track(p, keys)->at("clips")) if (c["name"] == "b") c["locked"] = true; }); f.c->select({}, {id(keys, "a")}); f.run("edit.delete"); const auto left = named(keys, 0); CHECK(std::count(left.begin(), left.end(), Two{4, "tb"}) == 1); f.d->undo(); f.s->ripple = false; }

  where = "round 11, D2";  // a waiting take belongs to its event only
  layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(0, 4, "ta", 0), note(4, 4, "tb", 0)});
  f.c->select({}, {id(keys, "a")}); f.run("event.nudgeRight"); is("waits", named(keys, 1), {{1, "ta"}});
  { const json cb = ops::copyRange(f.d->p(), {q(keys)}, 4, 8, f.s->tm(), false); double tb = 0; for (const json& e : cb["clips"]) if (jx::s(e["clip"], "name") == "tb") tb += ops::q1(e["clip"], f.s->tm()) - ops::q0(e["clip"], f.s->tm()); NEAR(tb, 4, 1e-6); }
  f.c->select({}, {id(keys, "b")}); f.run("event.nudgeRight"); { double tb = 0; int n = 0; for (const json& c : track(keys)["clips"]) if (jx::s(c, "name") == "tb") { ++n; tb = ops::q0(c, f.s->tm()); NEAR(ops::q1(c, f.s->tm()), 9, 1e-6); } CHECK(n == 1); NEAR(tb, 5, 1e-6); }
  { int n = 0; for (const json& c : track(keys)["clips"]) if (jx::s(c, "name") == "ta") { ++n; NEAR(ops::q0(c, f.s->tm()), 1, 1e-6); NEAR(ops::q1(c, f.s->tm()), 5, 1e-6); } CHECK(n == 1); }

  where = "round 11, D3";  // room made across a change of tempo
  writeAudio(dir + "/tone.wav", 4, 48000, [](double t) { return .4 * std::sin(2 * M_PI * 440 * t); });
  f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "tone"}, {"name", "tone"}, {"path", (dir + "/tone.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); });
  auto tempo = [&](bool slow) { f.d->edit("tempo", [&](json& p) { p["tempoMap"]["tempi"] = json::array({{{"qn", 0.0}, {"bpm", 120.0}}}); if (slow) p["tempoMap"]["tempi"].push_back({{"qn", 8.0}, {"bpm", 60.0}}); }); };
  tempo(true);
  { json a = ops::newAudioClip("tone", 0, 2, "a"), b = ops::newAudioClip("tone", 2, 2, "b"), u = ops::newAudioClip("tone", 3, 1, "tb"); u["lane"] = 0; layered(wave, {a, b, u}); ride(wave, {5, 7}); f.c->select({}, {id(wave, "a")}); f.run("edit.duplicateInsert");
    is("events", named(wave, -1), {{0, "a"}, {4, "a"}, {8, "b"}}); same("points in seconds", points(wave), {8.5, 9.5}); is("take in seconds", named(wave, 0), {{9, "tb"}}); }
  put(wave, {}); ride(wave, {}); tempo(false);

  where = "round 11, D4";  // a locked event stays, with what is over it
  { json k = note(0, 4, "k"); k["locked"] = true; layered(keys, {k, note(4, 2, "free"), note(0, 4, "tk", 0)}); ride(keys, {1, 3, 5}); f.d->edit("move", [&](json& p) { ops::moveRange(p, {q(keys)}, 0, 6, 8, false, true, TimeMap(p)); });
    is("events", named(keys, -1), {{0, "k"}, {12, "free"}}); same("points", points(keys), {1, 3, 13}); is("take", named(keys, 0), {{0, "tk"}}); put(keys, {}); ride(keys, {}); }

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  where = "round 11, D5";  // a loop that is already sounding falls into step when playback begins
  { writeAudio(dir + "/beat_120bpm.wav", 2, 48000, [](double t) { return std::fmod(t, .5) < .02 ? .8 * std::sin(2 * M_PI * 1000 * t) : 0.; });
    f.c->engine->flush(); f.c->engine->command({{"op", "preview"}, {"path", (dir + "/beat_120bpm.wav").toStdString()}, {"gain", 1.0}, {"loop", true}, {"bpm", 120.0}, {"fileBpm", 120.0}});
    for (int k : {31, 17}) { roll(k); f.s->setCursor(0); f.run("transport.play"); const auto v = roll(120); f.run("transport.stop"); roll(6); pump(60); std::vector<double> at; for (size_t i = 0; i < v.size(); ++i) if (std::abs(v[i]) > .2 && (at.empty() || i / 48000. - at.back() > .1)) at.push_back(double(i) / 48000); CHECK(at.size() >= 2); NEAR(std::remainder(at[1], .5), 0, .012); }
    f.c->engine->command({{"op", "preview"}, {"path", ""}}); roll(20); }

  where = "round 11, D6";  // "stop here" with the loop on: outside it yes, inside it no
  { f.d->edit("marks", [](json& p) { p["markers"] = json::array({{{"id", "m"}, {"name", "m"}, {"position", 8.0}, {"timeBase", "BEATS"}, {"stop", true}}}); p["loop"] = {{"start", 0.0}, {"end", 2.0}, {"enabled", true}, {"timeBase", "BEATS"}}; });
    f.c->engine->flush(); f.s->setCursor(6); pump(80); f.run("transport.play"); roll(40); pump(80); roll(200); pump(80); CHECK(!f.s->playing); NEAR(f.s->posQn, 8, .01);
    f.d->edit("inside", [](json& p) { p["markers"][0]["position"] = 1.0; }); f.c->engine->flush(); f.s->setCursor(0); pump(80); f.run("transport.play"); roll(40); pump(80); roll(160); pump(80); CHECK(f.s->playing); f.run("transport.stop"); roll(8); pump(60);
    f.d->edit("clear", [](json& p) { p["markers"] = json::array(); p["loop"]["enabled"] = false; }); }

  where = "round 11, F31";  // a layer on its own
  { writeAudio(dir + "/flat.wav", 4, 48000, [](double) { return .25; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "flat"}, {"name", "flat"}, {"path", (dir + "/flat.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); });
    json a = ops::newAudioClip("flat", 0, 4, "main"), u = ops::newAudioClip("flat", 0, 4, "take"), w = u; u["lane"] = 0; u["gain"] = .5; w["id"] = "w"; w["lane"] = 1; w["gain"] = .25; layered(wave, {a, u, w}); f.d->edit("two", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); k["lanes"][0]["muted"] = k["lanes"][1]["muted"] = true; jx::obj(k, "extra")["layersOpen"] = true; }); pump();
    const double all = peak(play(60)); CHECK(all > .05); auto solo = [&](int lane) { f.d->edit("solo", [&](json& p) { ops::soloLayer(*Doc::track(p, wave), lane); }); };
    arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list); const auto rows = f.v->rows; int y = -1; for (const auto& x : rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == 0) y = x.y - f.s->y0 + x.h / 2; CHECK(y > 0);
    press(list, {12 + 36, double(y)}); release(list, {12 + 36, double(y)}); CHECK(jx::b(track(wave)["lanes"][0], "solo")); NEAR(peak(play(60)) / all, .5, .02); solo(1); CHECK(!jx::b(track(wave)["lanes"][0], "solo")); NEAR(peak(play(60)) / all, .25, .02); solo(1); NEAR(peak(play(60)) / all, 1, .02); }

  where = "round 11, F32 and U33";  // loop and cursor follow the selection
  { put(keys, {note(4, 4, "one"), note(12, 4, "two")}); const size_t steps = size_t(f.d->undoNames().size()); f.c->select({}, {}); f.s->setCursor(0); f.c->select({}, {id(keys, "one")}); NEAR(f.c->cursorQn, 0, 1e-9); f.c->select({}, {});
    f.run("transport.loopFollows"); f.run("edit.cursorFollows"); f.c->select({}, {id(keys, "two")}); pump(); NEAR(f.c->cursorQn, 12, 1e-6); NEAR(jx::d(f.d->p()["loop"], "start"), 12, 1e-6); NEAR(jx::d(f.d->p()["loop"], "end"), 16, 1e-6); CHECK(!jx::b(f.d->p()["loop"], "enabled", true));
    f.c->select({}, {id(keys, "one"), id(keys, "two")}); pump(); NEAR(jx::d(f.d->p()["loop"], "start"), 4, 1e-6); NEAR(f.c->cursorQn, 4, 1e-6); f.s->setRange(5, 7, {q(keys)}); pump(); NEAR(jx::d(f.d->p()["loop"], "start"), 5, 1e-6); NEAR(jx::d(f.d->p()["loop"], "end"), 7, 1e-6);
    CHECK(size_t(f.d->undoNames().size()) == steps); f.s->clearRange(); f.run("transport.loopFollows"); f.run("edit.cursorFollows"); f.c->select({}, {}); f.c->select({}, {id(keys, "two")}); pump(); NEAR(jx::d(f.d->p()["loop"], "start"), 5, 1e-6); }

  where = "round 11, F33";  // disabled: silent, no plug-ins, back as it was
  { std::string fx; f.d->edit("fx", [&](json& p) { fx = mix::addInsert(p, wave, "sonora.ducker", "Ducker", false); }); f.c->engine->flush(); CHECK(eng.processor(wave, fx)); const double was = peak(play(60)); CHECK(was > .05); const json before = track(wave);
    f.c->select({q(wave)}, {}); f.run("track.disable"); CHECK(ops::isDisabled(track(wave))); CHECK(peak(play(60)) < 1e-4); CHECK(!eng.processor(wave, fx)); shot(&f.w, "r11_disabled"); f.run("track.disable"); CHECK(track(wave) == before); NEAR(peak(play(60)), was, .01); CHECK(eng.processor(wave, fx));
    const std::string dirT = add("track.addFolder", "Dir"); f.d->edit("in", [&](json& p) { (*Doc::track(p, wave))["parentId"] = dirT; (*Doc::track(p, wave))["recArm"] = true; }); f.c->select({q(dirT)}, {}); f.run("track.disable"); CHECK(ops::isDisabled(track(wave)) && !jx::b(track(wave), "recArm")); f.d->undo(); CHECK(!ops::isDisabled(track(wave))); f.d->undo(); }

  where = "round 11, U31";  // pan beside the level
  { f.c->select({}, {}); pump(); arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); int y = -1; for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == wave) { y = x.y - f.s->y0 + 52; CHECK(x.h >= 62); } CHECK(y > 0);
    f.d->edit("p", [&](json& p) { (*Doc::track(p, wave))["pan"] = 0.0; }); const size_t steps = size_t(f.d->undoNames().size()); double px = -1; for (int x = 40; x < list->width() - 20 && px < 0; ++x) { press(list, {double(x), double(y)}); release(list, {double(x), double(y)}); if (jx::d(track(wave), "pan") < -.5) px = x; else while (size_t(f.d->undoNames().size()) > steps) f.d->undo(); }
    CHECK(px > 0); while (size_t(f.d->undoNames().size()) > steps) f.d->undo(); drag(list, {px, double(y)}, {px + 34, double(y)}); CHECK(jx::d(track(wave), "pan") > .5); CHECK(size_t(f.d->undoNames().size()) == steps + 1); shot(&f.w, "r11_pan");
    QMouseEvent two(QEvent::MouseButtonDblClick, QPointF(px + 10, y), list->mapToGlobal(QPointF(px + 10, y)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(list, &two); NEAR(jx::d(track(wave), "pan"), 0, 1e-9); }

  where = "round 11, U32";  // mono, only for listening
  { f.d->edit("p", [&](json& p) { (*Doc::track(p, wave))["pan"] = -1.0; }); play(60); const double left = peak(play(60)), r0 = peak(right); CHECK(left > .05 && r0 < left / 50); const size_t steps = size_t(f.d->undoNames().size()); f.run("mixer.mono"); const double m = peak(play(60)); NEAR(m, left / 2, left / 50); NEAR(peak(right), m, 1e-6);
    CHECK(size_t(f.d->undoNames().size()) == steps); const QString file = dir + "/mix.wav"; const json done = json::parse(eng.render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}}}, {"startSeconds", 0.0}, {"endSeconds", 1.0}, {"outputPath", file.toStdString()}}.dump())); CHECK(!done.contains("error"));
    sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(file.toStdString(), w) && w.channels == 2); float a = 0, b = 0; for (size_t i = 0; i < size_t(w.frames); ++i) { a = std::max(a, std::abs(w.data[i * 2])); b = std::max(b, std::abs(w.data[i * 2 + 1])); } CHECK(a > .05f && b < a / 50); f.run("mixer.mono"); play(20); CHECK(peak(right) < left / 50); }
}

void testRound12(const QString& dir) {
  where = "round 12";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };

  where = "round 12, D1";  // printing is not silenced by what is heard
  for (int how : {0, 1, 2}) {
    stack(); f.d->edit("main", [&](json& p) { json& k = *Doc::track(p, wave); k["clips"].push_back(part("one", 0, 2)); if (how) ops::soloLayer(k, 1); else ops::disableTracks(p, {q(wave)}, true); });
    QString pick; for (const json& c : track(wave)["clips"]) if (jx::i(c, "lane", -1) == (how == 2 ? 1 : -1)) pick = jx::q(c, "id");
    f.c->select({}, {pick}); f.run("event.bounce"); wait(); CHECK(f.c->clips.size() == 1 && !f.c->clips.contains(pick));
    const json made = *ops::findClip(f.d->p(), f.c->clips.values()[0].toStdString()); const json* src = f.s->source(jx::s(ops::activeTake(made)->at("source"), "mediaId")); CHECK(src);
    sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(QDir(jx::q(f.d->p(), "root")).absoluteFilePath(jx::q(*src, "path")).toStdString(), w)); float top = 0; for (float x : w.data) top = std::max(top, std::abs(x)); CHECK(top > (how == 2 ? .1f : .2f));
  }
  f.d->edit("on", [&](json& p) { ops::disableTracks(p, {q(wave)}, false); });

  where = "round 12, D2";  // cut with ripple and paste: the take comes along
  f.s->ripple = true; layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(0, 4, "ta", 0), note(4, 4, "tb", 0)});
  f.c->select({}, {id(keys, "a")}); f.run("edit.cut"); is("closed", named(keys, 0), {{0, "tb"}}); f.c->select({q(keys)}, {}); f.s->setCursor(4); f.run("edit.paste"); is("events", named(keys, -1), {{0, "b"}, {4, "a"}}); is("takes", named(keys, 0), {{0, "tb"}, {4, "ta"}});
  f.s->setCursor(8); f.run("edit.paste"); is("again", named(keys, 0), {{0, "tb"}, {4, "ta"}, {8, "ta"}}); f.d->undo(); f.d->undo(); f.d->undo(); is("undone", named(keys, 0), {{0, "ta"}, {4, "tb"}});
  f.s->setCursor(8); f.run("edit.paste"); is("the cut undone", named(keys, 0), {{0, "ta"}, {4, "tb"}, {8, "ta"}}); CHECK(track(keys)["lanes"].size() == 1); f.s->ripple = false;

  where = "round 12, D3";  // a recording ends the solo of a layer
  { stack(); f.d->edit("solo", [&](json& p) { ops::soloLayer(*Doc::track(p, wave), 1); }); CHECK(ops::layerSolo(track(wave))); f.d->edit("end", [&](json& p) { ops::endLayerSolo(*Doc::track(p, wave)); }); CHECK(!ops::layerSolo(track(wave))); }

  where = "round 12, D4";  // a disabled track cannot be armed or soloed
  { put(keys, {}); stack(); f.d->edit("main", [&](json& p) { json& k = *Doc::track(p, wave); k["clips"].push_back(part("one", 0, 4)); k["mute"] = false; (*Doc::track(p, keys))["solo"] = true; }); f.c->select({q(keys)}, {}); f.run("track.disable"); CHECK(!jx::b(track(keys), "solo"));
    f.run("track.solo"); f.run("track.arm"); f.run("track.monitor"); f.run("mixer.solo"); f.run("mixer.record"); CHECK(!jx::b(track(keys), "solo") && !jx::b(track(keys), "recArm") && jx::s(track(keys), "monitor", "AUTO") != "ON");
    f.d->edit("old", [&](json& p) { (*Doc::track(p, keys))["solo"] = true; }); CHECK(peak(play(60)) > .1);
    std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, dir + "/s.wav", true)); auto* stems = d->findChild<QListWidget*>("stems"); int off = 0; for (int i = 0; i < stems->count(); ++i) if (stems->item(i)->text().contains("(disabled)")) { ++off; CHECK(stems->item(i)->checkState() == Qt::Unchecked); } CHECK(off == 1); f.run("track.disable"); f.d->edit("old", [&](json& p) { (*Doc::track(p, keys))["solo"] = false; }); }

  where = "round 12, D5";  // the cursor goes with notes and events moved by keyboard
  { put(keys, {note(4, 4, "n")}); f.d->edit("notes", [&](json& p) { for (json& c : Doc::track(p, keys)->at("clips")) { json& n = ops::midiOf(p, *ops::activeTake(c))->at("notes"); n = json::array({{{"id", "n1"}, {"pitch", 60}, {"velocity", 100}, {"startQn", 2.0}, {"lengthQn", 1.0}}}); } }); f.c->gridQn = 1; f.run("edit.cursorFollows");
    emit f.c->openEditor(id(keys, "n")); pump(); f.s->setCursor(0); f.run("note.select.all"); NEAR(f.c->cursorQn, 6, 1e-6); f.run("note.nudgeRight"); NEAR(f.c->cursorQn, 7, 1e-6); f.c->select({}, {id(keys, "n")}); NEAR(f.c->cursorQn, 4, 1e-6); f.run("event.nudgeRight"); NEAR(f.c->cursorQn, 5, 1e-6); f.run("edit.cursorFollows"); }

  where = "round 12, D6";  // the loop waits for the end of playback
  { put(keys, {note(4, 4, "x"), note(12, 4, "y")}); f.c->select({}, {}); f.run("transport.loopFollows"); f.c->select({}, {id(keys, "x")}); pump(); same("stopped", loop(), {4, 8}); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(40); pump(80); CHECK(f.s->playing); f.c->select({}, {id(keys, "y")}); pump(80); same("playing", loop(), {4, 8}); f.run("transport.stop"); roll(8); pump(120); CHECK(!f.s->playing); same("after", loop(), {12, 16}); f.run("transport.loopFollows"); }

  where = "round 12, F34";  // "use all" keeps the comp
  { stack(); f.d->edit("comp", [&](json& p) { const TimeMap m(p); json& k = *Doc::track(p, wave); ops::compFromLayer(k, 0, 0, 4, m); ops::compFromLayer(k, 1, 4, 8, m); }); pump(); const size_t steps = size_t(f.d->undoNames().size()); const double y = layerY(0);
    press(list, {list->width() - 30., y}); release(list, {list->width() - 30., y}); CHECK(track(wave)["lanes"].size() == 4); is("track", named(wave, -1), {{0, "one"}, {4, "one"}}); is("kept", named(wave, 3), {{0, "one"}, {4, "two"}}); CHECK(size_t(f.d->undoNames().size()) == steps + 1);
    pump(); press(list, {list->width() - 30., layerY(1)}); release(list, {list->width() - 30., layerY(1)}); CHECK(track(wave)["lanes"].size() == 4); is("a take as it is needs no copy", named(wave, -1), {{0, "two"}}); }

  where = "round 12, F35";  // another take in the same place
  { stack(); f.d->edit("comp", [&](json& p) { const TimeMap m(p); json& k = *Doc::track(p, wave); ops::compFromLayer(k, 0, 0, 3, m); ops::compFromLayer(k, 1, 3, 8, m); for (json& c : k["clips"]) if (jx::i(c, "lane", -1) < 0 && c["name"] == "one") c["fadeIn"] = {{"length", .2}, {"shape", "LINEAR"}}; }); pump();
    f.c->select({}, {}); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); const double y = trackY(wave) + 30; auto wheel = [&](int d) { const QPointF at(f.s->x(1), y); QWheelEvent e(at, canvas->mapToGlobal(at), {}, {0, d}, Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false); QApplication::sendEvent(canvas, &e); pump(); };
    auto first = [&] { for (const json& c : track(wave)["clips"]) if (jx::i(c, "lane", -1) < 0 && ops::q0(c, f.s->tm()) < .01) return c; CHECK(false); return json(); };
    wheel(-120); { const json c = first(); CHECK(c["name"] == "two"); NEAR(ops::q1(c, f.s->tm()), 3, 1e-4); NEAR(jx::d(c["fadeIn"], "length"), .2, 1e-9); CHECK(f.c->clips.contains(jx::q(c, "id"))); } wheel(-60); wheel(-60); CHECK(first()["name"] == "three"); wheel(120); wheel(120); CHECK(first()["name"] == "one"); CHECK(track(wave)["lanes"].size() == 3); is("the rest stays", {named(wave, -1).back()}, {{3, "two"}});
    layered(keys, {note(0, 4, "mine"), note(0, 2, "short", 0)}); f.c->select({}, {id(keys, "mine")}); const size_t steps = size_t(f.d->undoNames().size()); f.run("event.nextTake"); CHECK(size_t(f.d->undoNames().size()) == steps); is("too short", named(keys, -1), {{0, "mine"}});
    layered(keys, {note(0, 4, "mine"), note(0, 4, "other", 0)}); f.c->select({}, {id(keys, "mine")}); f.run("event.nextTake"); is("swapped", named(keys, -1), {{0, "other"}}); is("not lost", named(keys, 1), {{0, "mine"}}); }

  where = "round 12, F36";  // the mix comes back on a muted track
  { layered(keys, {}); stack(); f.d->edit("main", [&](json& p) { Doc::track(p, wave)->at("clips").push_back(part("one", 1, 2)); p["loop"] = {{"start", 2.0}, {"end", 6.0}, {"enabled", false}, {"timeBase", "BEATS"}}; }); const size_t before = f.d->p()["tracks"].size();
    std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, dir + "/back.wav", false)); d->show(); auto* box = d->findChild<QCheckBox*>("importMix"); CHECK(box && !box->isChecked()); auto* range = d->findChild<QComboBox*>("range"); range->setCurrentIndex(3); CHECK(!box->isEnabled()); range->setCurrentIndex(1); box->setChecked(true); shot(d.get(), "r12_export");
    for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Export") b->click(); QElapsedTimer t; t.start(); while (f.d->p()["tracks"].size() == before && t.elapsed() < 20000) pump(40); CHECK(f.d->p()["tracks"].size() == before + 1);
    int found = 0; for (const json& k : f.d->p()["tracks"]) if (jx::s(k, "name") == "back") { ++found; CHECK(jx::b(k, "mute") && k["clips"].size() == 1); NEAR(ops::q0(k["clips"][0], f.s->tm()), 2, 1e-6); } CHECK(found == 1); f.d->undo(); }

  where = "round 12, U34";  // to the mouse pointer
  { f.c->select({}, {}); f.s->scrollTo(0, 0); pump(); f.s->setCursor(0); const QPoint at(int(f.s->x(6)), int(trackY(wave)) + 20); CHECK(f.c->timeAt.contains(canvas)); NEAR(f.c->timeAt[canvas](at), 6, .1); QCursor::setPos(canvas->mapToGlobal(at)); pump();
    if (QApplication::widgetAt(QCursor::pos()) == canvas) { f.run("transport.locateMouse"); NEAR(f.c->cursorQn, 6, .1); } else std::fprintf(stderr, "note: this screen does not place the pointer\n"); }

  where = "round 12, U35";  // listening to a layer changes nothing on the track
  { stack(); f.d->edit("comp", [&](json& p) { const TimeMap m(p); ops::compFromLayer(*Doc::track(p, wave), 0, 0, 8, m); }); f.c->select({}, {}); f.s->clearRange(); f.s->scrollTo(0, 0); pump(); const auto main = named(wave, -1); const QPointF at(f.s->x(3), layerY(1));
    press(canvas, at, Qt::ShiftModifier); release(canvas, at, Qt::ShiftModifier); CHECK(jx::b(track(wave)["lanes"][1], "solo")); same("loop", loop(), {0, 8}); is("track", named(wave, -1), main); f.s->setRange(2, 4, {q(wave)}); press(canvas, at, Qt::ShiftModifier); release(canvas, at, Qt::ShiftModifier); same("range", loop(), {2, 4}); CHECK(jx::b(track(wave)["lanes"][1], "solo")); f.s->clearRange(); shot(&f.w, "r12_layer");
    f.d->edit("off", [](json& p) { p["loop"]["enabled"] = false; }); press(canvas, at); release(canvas, at); is("track", named(wave, -1), main); NEAR(f.c->cursorQn, 3, .1); roll(20); pump(80); CHECK(f.s->playing); f.run("transport.stop"); roll(8); pump(80);
    f.d->edit("end", [&](json& p) { ops::endLayerSolo(*Doc::track(p, wave)); }); press(canvas, at); release(canvas, at); is("not alone: used", named(wave, -1), {{0, "two"}}); }

  where = "round 12, U36";  // Ctrl+click on a solo button
  { f.d->edit("two", [&](json& p) { (*Doc::track(p, wave))["solo"] = true; (*Doc::track(p, keys))["solo"] = false; }); f.c->select({}, {}); pump(); const double y = trackY(keys) + 32; double x = -1;
    for (int k = 12; k < 120 && x < 0; ++k) { press(list, {double(k), y}); release(list, {double(k), y}); if (jx::b(track(keys), "solo")) x = k + 6; else if (jx::b(track(keys), "mute")) { f.d->undo(); k += 3; } } CHECK(x > 0); auto flip = [&] { press(list, {x, y}, Qt::ControlModifier); release(list, {x, y}, Qt::ControlModifier); };
    flip(); CHECK(!jx::b(track(keys), "solo") && !jx::b(track(wave), "solo")); flip(); CHECK(jx::b(track(keys), "solo") && jx::b(track(wave), "solo"));
    ui::Toggle t("S", Qt::yellow); int hits = 0; t.ctrl = [&] { ++hits; }; t.resize(24, 20); press(&t, {5, 5}, Qt::ControlModifier); release(&t, {5, 5}, Qt::ControlModifier); CHECK(hits == 1 && !t.isChecked()); }
}

void testRound13(const QString& dir) {
  where = "round 13";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto wheelless = [&](const char* cmd) { f.run(cmd); pump(); };
  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };
  auto useAll = [&](int n) { const double y = layerY(n); press(list, {list->width() - 30., y}); release(list, {list->width() - 30., y}); pump(); };

  where = "round 13, D1";  // a locked event in the cut does not cost the others their takes
  f.s->ripple = true; { json k = note(8, 4, "c"); k["locked"] = true; layered(keys, {note(0, 4, "a"), note(4, 4, "b"), k, note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); }
  f.c->select({}, {id(keys, "a"), id(keys, "c")}); f.run("edit.cut"); f.c->select({q(keys)}, {}); f.s->setCursor(16); f.run("edit.paste"); { const auto t = named(keys, 0); CHECK(std::count(t.begin(), t.end(), Two{16, "ta"}) == 1 && std::count(t.begin(), t.end(), Two{8, "tc"}) == 1); } f.s->ripple = false;

  where = "round 13, D2";  // what was edited since is kept before the take is swapped
  { layered(keys, {note(0, 4, "one", 0), note(0, 4, "two", 1)}); f.d->edit("l", [&](json& p) { json& k = *Doc::track(p, keys); ops::addLayer(k, "Take 2"); ops::compFromLayer(k, 0, 0, 4, TimeMap(p)); });
    auto pitch = [&](const json& c) { return jx::i(ops::midiOf(f.d->p(), *ops::activeTake(c))->at("notes")[0], "pitch"); }; auto main = [&] { return jx::q(onTrack(keys).at(0), "id"); };
    f.d->edit("notes", [&](json& p) { int n = 50; for (json& c : Doc::track(p, keys)->at("clips")) ops::midiOf(p, *ops::activeTake(c))->at("notes") = json::array({{{"id", "x"}, {"pitch", jx::i(c, "lane", -1) == 1 ? n + 10 : n}, {"velocity", 100}, {"startQn", 0.0}, {"lengthQn", 1.0}}}); });
    f.c->select({}, {main()}); wheelless("event.nextTake"); CHECK(track(keys)["lanes"].size() == 2 && pitch(onTrack(keys)[0]) == 60); wheelless("event.previousTake"); CHECK(track(keys)["lanes"].size() == 2 && pitch(onTrack(keys)[0]) == 50);
    f.d->edit("edit", [&](json& p) { json& c = *Doc::clip(p, main().toStdString()); ops::midiOf(p, *ops::activeTake(c))->at("notes")[0]["pitch"] = 72; }); wheelless("event.nextTake"); CHECK(track(keys)["lanes"].size() == 3); bool found = false; for (const json& c : track(keys)["clips"]) found |= jx::i(c, "lane", -1) == 2 && pitch(c) == 72; CHECK(found);
    stack(); f.d->edit("comp", [&](json& p) { json& k = *Doc::track(p, wave); ops::compFromLayer(k, 0, 0, 4, TimeMap(p)); ops::compFromLayer(k, 2, 4, 8, TimeMap(p)); ops::removeLayer(k, 0); }); CHECK(!onTrack(wave)[0].at("extra").contains("fromLayer") && onTrack(wave)[1]["extra"]["fromLayer"] == 1);
    f.c->select({}, {jx::q(onTrack(wave)[0], "id")}); wheelless("event.nextTake"); CHECK(track(wave)["lanes"].size() == 3); is("not skipped", named(wave, -1), {{0, "two"}, {4, "three"}}); is("not lost", named(wave, 2), {{0, "one"}}); }

  where = "round 13, D3";  // the kept comp comes back as it was
  { stack(); f.d->edit("comp", [&](json& p) { json& k = *Doc::track(p, wave); json a = part("one", 0, 2.5), b = part("one", 1.5, 2); a["fadeOut"] = b["fadeIn"] = {{"length", 1.0}, {"shape", "LINEAR"}}; k["clips"].push_back(a); k["clips"].push_back(b); k["mute"] = false; }); pump(); const double was = peak(play(300)); const json before = onTrack(wave);
    useAll(1); CHECK(onTrack(wave).size() == 1 && track(wave)["lanes"].size() == 4); useAll(3); CHECK(track(wave)["lanes"].size() == 4); const auto now = onTrack(wave); CHECK(now.size() == 2); NEAR(jx::d(now[0]["fadeOut"], "length"), 1, 1e-9); NEAR(jx::d(now[1]["fadeIn"], "length"), 1, 1e-9); NEAR(peak(play(300)), was, .01); }

  where = "round 13, D4";  // nothing goes over a locked event
  { stack(); f.d->edit("main", [&](json& p) { json k = part("one", 1, 1); k["name"] = "held"; k["locked"] = true; Doc::track(p, wave)->at("clips").push_back(k); }); pump(); useAll(1); is("around it", named(wave, -1), {{0, "two"}, {2, "held"}, {4, "two"}}); NEAR(ops::q1(onTrack(wave)[1], f.s->tm()), 2, 1e-4); }

  where = "round 13, D5";  // a loop set by hand while it plays stays
  { put(keys, {note(4, 4, "x")}); f.c->select({}, {}); f.run("transport.loopFollows"); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(40); pump(80); CHECK(f.s->playing); f.c->select({}, {id(keys, "x")}); pump(60); f.d->quiet([](json& p) { p["loop"] = {{"start", 16.0}, {"end", 24.0}, {"enabled", false}, {"timeBase", "BEATS"}}; }); f.run("transport.stop"); roll(8); pump(120); CHECK(!f.s->playing); same("by hand", loop(), {16, 24}); f.run("transport.loopFollows"); }

  where = "round 13, D6";  // the group stays
  { stack(); f.d->edit("comp", [&](json& p) { json& k = *Doc::track(p, wave); ops::compFromLayer(k, 0, 0, 4, TimeMap(p)); for (json& c : k["clips"]) if (jx::i(c, "lane", -1) < 0) c["groupId"] = "g1"; }); f.c->select({}, {jx::q(onTrack(wave)[0], "id")}); wheelless("event.nextTake"); CHECK(onTrack(wave)[0]["name"] == "two" && onTrack(wave)[0]["groupId"] == "g1" && track(wave)["lanes"].size() == 3); }

  where = "round 13, D7";  // M4A comes in through ffmpeg
  if (!QStandardPaths::findExecutable("ffmpeg").isEmpty()) { QProcess p; p.start("ffmpeg", {"-nostdin", "-y", "-v", "error", "-i", dir + "/one.wav", "-c:a", "aac", dir + "/packed.m4a"}); CHECK(p.waitForFinished(20000)); if (p.exitCode() == 0) { const size_t n = f.d->p()["tracks"].size(); f.s->importAudio({dir + "/packed.m4a"}, {}, 0, true); wait(); CHECK(f.d->p()["tracks"].size() == n + 1); f.d->undo(); } }

  where = "round 13, D8";  // anywhere on the row of a layer
  { layered(wave, {part("two", 0, 2, 0)}); f.d->edit("open", [&](json& p) { jx::obj(*Doc::track(p, wave), "extra")["layersOpen"] = true; }); f.c->select({}, {}); f.s->clearRange(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); const QPointF at(f.s->x(7), layerY(0)); press(canvas, at, Qt::ShiftModifier); release(canvas, at, Qt::ShiftModifier); CHECK(ops::layerSolo(track(wave))); same("loop", loop(), {0, 4});
    f.d->edit("off", [](json& p) { p["loop"]["enabled"] = false; }); press(canvas, at); release(canvas, at); NEAR(f.c->cursorQn, 7, .1); roll(20); pump(80); CHECK(f.s->playing); f.run("transport.stop"); roll(8); pump(80); f.d->edit("end", [&](json& p) { ops::endLayerSolo(*Doc::track(p, wave)); }); }

  where = "round 13, F37 and U37";  // several automation points
  { put(wave, {}); ride(wave, {2, 4, 6}); f.d->edit("show", [&](json& p) { json& l = Doc::track(p, wave)->at("automation")[0]; l["visible"] = true; for (json& k : l["points"]) k["value"] = .5; l["points"][1]["value"] = .8; }); f.c->gridQn = 1; f.s->pxQn = 40; f.s->scrollTo(0, 0); pump();
    double top = -1, h = 0; for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Auto && x.track == wave) { top = x.y - f.s->y0; h = x.h; } CHECK(top > 0); auto value = [&](size_t i) { return jx::d(track(wave)["automation"][0]["points"][i], "value"); };
    const double hi = jx::d(track(wave)["automation"][0], "max", 2); CHECK(hi > 0); auto Y = [&](double v) { return top + 4 + (1 - std::cbrt(v / hi)) * (h - 9); };
    drag(canvas, {f.s->x(1.2), top + h - 4}, {f.s->x(4.6), top + 2}); CHECK(f.s->points.times.size() == 2); same("untouched", points(wave), {2, 4, 6}); const size_t steps = size_t(f.d->undoNames().size()); shot(&f.w, "r13_points");
    drag(canvas, {f.s->x(2), Y(.5)}, {f.s->x(3), Y(.5)}); same("two moved", points(wave), {3, 5, 6}); NEAR(value(0), .5, .03); NEAR(value(1), .8, .03); CHECK(size_t(f.d->undoNames().size()) == steps + 1); drag(canvas, {f.s->x(3), Y(value(0))}, {f.s->x(9), Y(value(0))}); { const auto p = points(wave); CHECK(p.size() == 3 && p[1] < 6 && std::abs(p[1] - p[0] - 2) < 1e-3); } f.d->undo(); f.d->undo(); same("undone", points(wave), {2, 4, 6});
    press(canvas, {f.s->x(4), Y(.8)}, Qt::AltModifier); release(canvas, {f.s->x(4), Y(.8)}, Qt::AltModifier); CHECK(f.s->points.times.size() == 2); f.run("edit.delete"); same("deleted", points(wave), {2}); f.d->undo();
    press(canvas, {f.s->x(5), top + h - 4}); release(canvas, {f.s->x(5), top + h - 4}); same("a click still adds", points(wave), {2, 4, 5, 6}); f.d->undo();
    const QPoint at(int(f.s->x(4)), int(Y(.8))); QContextMenuEvent e(QContextMenuEvent::Mouse, at, canvas->mapToGlobal(at)); QApplication::sendEvent(canvas, &e); QPointer<QMenu> menu = canvas->findChild<QMenu*>("pointMenu"); CHECK(menu); CHECK(menu->actions().size() == 2); menu->actions()[0]->trigger(); pump(); auto* ask = canvas->findChild<QInputDialog*>("pointValue"); CHECK(ask); ask->setTextValue("-6 dB"); ask->accept(); pump(); NEAR(value(1), std::pow(10, -.3), 1e-6); NEAR(value(0), .5, 1e-9); if (menu) menu->close(); pump(); f.d->undo(); ride(wave, {}); }

  where = "round 13, F38";  // markers on the clipboard
  { f.c->select({}, {}); f.d->edit("m", [](json& p) { p["markers"] = json::array({{{"id", "m1"}, {"name", "Verse"}, {"position", 4.0}, {"timeBase", "BEATS"}, {"stop", true}}}); }); auto marks = [&] { std::vector<Two> o; for (const json& k : f.d->p()["markers"]) o.push_back({jx::d(k, "position"), jx::s(k, "name")}); return o; }; f.s->globalKind = "markers"; f.s->globalId = "m1";
    f.run("edit.copy"); f.s->setCursor(16); f.run("edit.paste"); is("copied", marks(), {{4, "Verse"}, {16, "Verse"}}); CHECK(jx::b(f.d->p()["markers"][1], "stop")); f.run("edit.cut"); is("cut", marks(), {{4, "Verse"}}); f.s->setCursor(20); f.run("edit.paste"); is("pasted", marks(), {{4, "Verse"}, {20, "Verse"}}); CHECK(f.d->p()["markers"][0]["id"] != f.d->p()["markers"][1]["id"]); f.s->globalId.clear(); f.d->edit("m", [](json& p) { p["markers"] = json::array(); }); }

  where = "round 13, F39";  // events dropped on a folder of the browser
  { put(wave, {part("one", 1, 1)}); layered(keys, {note(4, 4, "riff")}); f.d->edit("n", [&](json& p) { for (json& c : Doc::track(p, keys)->at("clips")) ops::midiOf(p, *ops::activeTake(c))->at("notes") = json::array({{{"id", "x"}, {"pitch", 64}, {"velocity", 90}, {"startQn", 1.0}, {"lengthQn", 1.0}}}); }); const QString out = dir + "/drop"; QDir().mkpath(out); CHECK(f.c->folderAt); auto was = f.c->folderAt;
    f.c->folderAt = [&](QPoint) { return out; }; f.s->pxQn = 40; f.s->scrollTo(0, 0); f.c->select({}, {}); pump(); const json before = f.d->p(); const QPointF from(f.s->x(3), trackY(wave) + 40); drag(canvas, from, {canvas->width() + 60., from.y()}); wait(); CHECK(f.d->p() == before); CHECK(QFile::exists(out + "/one.wav"));
    sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile((out + "/one.wav").toStdString(), w)); NEAR(double(w.frames) / w.sampleRate, 1, .01); float top = 0; for (float x : w.data) top = std::max(top, std::abs(x)); CHECK(top > .3f); f.s->exportEvents({id(wave, "one"), id(keys, "riff")}, out); wait(); CHECK(QFile::exists(out + "/one-2.wav")); QFile mid(out + "/riff.mid"); CHECK(mid.open(QIODevice::ReadOnly)); const json in = parseMidi(mid.readAll(), "riff").project; bool ok = false; for (const json& t : in["tracks"]) for (const json& c : t["clips"]) { const json* x = ops::midiOf(in, *ops::activeTake(c)); if (x) for (const json& n : x->at("notes")) ok |= jx::i(n, "pitch") == 64 && std::abs(jx::d(c, "position") + jx::d(n, "startQn") - 1) < 1e-3; } CHECK(ok); f.c->folderAt = was;
    if (!f.s->checks["view.browser"]()) f.run("view.browser"); QTreeView* files = nullptr; for (auto* x : f.w.findChildren<QTreeView*>()) if (qobject_cast<QFileSystemModel*>(x->model())) files = x; CHECK(files); for (QWidget* w = files; w; w = w->parentWidget()) if (auto* tabs = qobject_cast<QTabWidget*>(w)) for (int i = 0; i < tabs->count(); ++i) if (tabs->widget(i)->isAncestorOf(files)) tabs->setCurrentIndex(i);
    pump(80); CHECK(files->isVisible()); const QPoint low(20, files->viewport()->height() - 3); if (!files->indexAt(low).isValid()) CHECK(f.c->folderAt(files->viewport()->mapToGlobal(low)) == qobject_cast<QFileSystemModel*>(files->model())->rootPath()); else CHECK(!f.c->folderAt(files->viewport()->mapToGlobal(low)).isEmpty()); CHECK(f.c->folderAt(canvas->mapToGlobal(QPoint(50, 50))).isEmpty()); }

  where = "round 13, U38 and U39";  // on the note itself
  { put(keys, {note(0, 8, "n")}); f.d->edit("n", [&](json& p) { json& c = Doc::track(p, keys)->at("clips")[0]; ops::midiOf(p, *ops::activeTake(c))->at("notes") = json::array({{{"id", "p1"}, {"pitch", 60}, {"velocity", 80}, {"startQn", 1.0}, {"lengthQn", 2.0}}, {{"id", "p2"}, {"pitch", 64}, {"velocity", 100}, {"startQn", 1.0}, {"lengthQn", 2.0}}}); }); auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
    emit f.c->openEditor(id(keys, "n")); pump(80); auto* nv = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("noteView")); CHECK(nv && nv->isVisible()); const QPointF at = nv->pointAt(2, 60); drag(nv, at, at - QPointF(0, 20), Qt::ControlModifier | Qt::AltModifier); CHECK(notes().size() == 2); NEAR(jx::d(notes()[0], "velocity"), 100, .1); NEAR(jx::d(notes()[1], "velocity"), 100, .1); NEAR(jx::d(notes()[0], "startQn"), 1, 1e-9);
    f.run("note.select.all"); drag(nv, at, at + QPointF(0, 30), Qt::ControlModifier | Qt::AltModifier); NEAR(jx::d(notes()[1], "velocity"), 70, .1); const size_t steps = size_t(f.d->undoNames().size()); press(nv, at); release(nv, at); QMouseEvent two(QEvent::MouseButtonDblClick, at, nv->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(nv, &two); release(nv, at); CHECK(notes().size() == 1 && notes()[0]["id"] == "p2"); CHECK(size_t(f.d->undoNames().size()) == steps + 1); }
}

void testRound14(const QString& dir) {
  where = "round 14";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };

  where = "round 14, D1";  // points are let go with everything else, and never deleted unseen
  { put(wave, {}); ride(wave, {2, 3, 9}); f.d->edit("show", [&](json& p) { json& l = Doc::track(p, wave)->at("automation")[0]; l["visible"] = true; for (json& k : l["points"]) k["value"] = .5; }); view();
    double top = -1, h = 0; for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Auto && x.track == wave) { top = x.y - f.s->y0; h = x.h; } CHECK(top > 0);
    auto box = [&] { drag(canvas, {f.s->x(1.2), top + h - 4}, {f.s->x(3.6), top + 2}); CHECK(f.s->points.times.size() == 2); };
    box(); f.run("edit.selectNone"); CHECK(f.s->points.times.empty()); f.run("edit.delete"); same("deselected", points(wave), {2, 3, 9});
    box(); f.d->edit("hide", [&](json& p) { Doc::track(p, wave)->at("automation")[0]["visible"] = false; }); f.run("edit.delete"); same("hidden", points(wave), {2, 3, 9}); f.d->undo(); pump();
    box(); f.d->edit("away", [&](json& p) { (*Doc::track(p, wave))["hidden"] = true; }); f.run("edit.delete"); same("track hidden", points(wave), {2, 3, 9}); f.d->undo(); pump();
    f.d->edit("m", [](json& p) { p["markers"] = json::array({{{"id", "m1"}, {"name", "A"}, {"position", 4.0}, {"timeBase", "BEATS"}}}); }); box(); f.s->globalKind = "markers"; f.s->globalId = "m1"; emit f.s->flagsChanged(); f.run("edit.delete"); f.run("edit.delete"); CHECK(f.d->p()["markers"].empty()); same("after a marker", points(wave), {2, 3, 9});
    put(keys, {note(0, 2, "n")}); box(); f.c->select({}, {id(keys, "n")}); CHECK(f.s->points.times.empty()); view();
    where = "round 14, D3";  const double y = top + 4 + (1 - std::cbrt(.5 / jx::d(track(wave)["automation"][0], "max", 2))) * (h - 9);
    box(); drag(canvas, {f.s->x(2), y}, {f.s->x(3), y}); same("moved", points(wave), {3, 4, 9}); CHECK(f.s->points.times.size() == 2); f.d->undo(); same("back", points(wave), {2, 3, 9}); CHECK(f.s->points.times.empty()); f.run("edit.delete"); same("none", points(wave), {2, 3, 9}); ride(wave, {}); f.d->edit("hide", [&](json& p) { Doc::track(p, wave)->at("automation")[0]["visible"] = false; }); }

  where = "round 14, D2";  // a drag that was given up is not there to redo
  { put(wave, {part("one", 1, 1)}); put(keys, {}); view(); const QPointF from(f.s->x(3), trackY(wave) + 40); press(canvas, from); move(canvas, from + QPointF(90, 0)); CHECK(ops::q0(onTrack(wave)[0], f.s->tm()) > 3); escape(canvas); release(canvas, from + QPointF(90, 0)); NEAR(ops::q0(onTrack(wave)[0], f.s->tm()), 2, 1e-6); CHECK(!f.d->canRedo());
    const QString out = dir + "/given"; QDir().mkpath(out); auto was = f.c->folderAt; f.c->folderAt = [&](QPoint) { return out; }; view(); drag(canvas, from, {canvas->width() + 60., from.y()}); wait(); f.c->folderAt = was; CHECK(QFile::exists(out + "/one.wav") && !f.d->canRedo()); f.run("edit.redo"); NEAR(ops::q0(onTrack(wave)[0], f.s->tm()), 2, 1e-6); }

  where = "round 14, D4";  // the colour given to an event stays; that of a take goes with it
  { auto colour = [&] { return jx::s(onTrack(wave).at(0), "color"); }; auto paint = [&](int lane, const char* c) { f.d->edit("paint", [&](json& p) { for (json& k : Doc::track(p, wave)->at("clips")) if (jx::i(k, "lane", -1) == lane) k["color"] = c; }); }; auto comp = [&] { f.d->edit("comp", [&](json& p) { ops::compFromLayer(*Doc::track(p, wave), 1, 0, 4, TimeMap(p)); }); }; auto turn = [&](const char* c) { f.c->select({}, {jx::q(onTrack(wave).at(0), "id")}); f.run(c); pump(); };
    stack(); comp(); paint(-1, "#ff0000"); turn("event.nextTake"); CHECK(onTrack(wave)[0]["name"] == "three" && colour() == "#ff0000"); turn("event.previousTake"); CHECK(onTrack(wave)[0]["name"] == "two" && colour() == "#ff0000"); CHECK(track(wave)["lanes"].size() == 3);
    stack(); paint(2, "#00ff00"); comp(); CHECK(colour().empty()); turn("event.nextTake"); CHECK(colour() == "#00ff00"); turn("event.previousTake"); CHECK(onTrack(wave)[0]["name"] == "two" && colour().empty()); }

  where = "round 14, F40";  // Alt: one event of the selection
  { layered(wave, {part("one", 1, 1), part("two", 2.5, 1)}); f.d->edit("tall", [&](json& p) { json& t = *Doc::track(p, wave); t["height"] = 120; jx::obj(t, "extra")["layersOpen"] = false; for (json& c : t["clips"]) for (const char* k : {"fadeIn", "fadeOut"}) c[k] = {{"length", .1}, {"shape", "LINEAR"}}; }); view(); auto of = [&](const char* n) { for (const json& c : onTrack(wave)) if (c["name"] == n) return c; CHECK(false); return json(); }; auto all = [&] { f.c->select({}, {id(wave, "one"), id(wave, "two")}); pump(); };
    const double top = trackY(wave), mid = (f.s->x(ops::q0(of("one"), f.s->tm())) + f.s->x(ops::q1(of("one"), f.s->tm()))) / 2; all(); const double hy = top + 113; drag(canvas, {mid, hy}, {mid, hy - 20}, Qt::AltModifier);
    CHECK(jx::d(of("one"), "gain", 1) > 1.01); NEAR(jx::d(of("two"), "gain", 1), 1, 1e-9); CHECK(f.c->clips.size() == 2); f.d->undo(); all(); drag(canvas, {mid, hy}, {mid, hy - 20}); CHECK(jx::d(of("one"), "gain", 1) > 1.01); NEAR(jx::d(of("two"), "gain", 1), jx::d(of("one"), "gain", 1), 1e-9); f.d->undo(); }

  where = "round 14, F41";  // a range from transient to transient
  { writeAudio(dir + "/hits.wav", 4, 48000, [](double t) { const double u = std::fmod(t, 1.); return t > .9 ? .8 * std::exp(-u * 30) * std::sin(t * 6000) : 0.; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "hits"}, {"name", "hits"}, {"path", (dir + "/hits.wav").toStdString()}, {"sampleRate", 48000}, {"channels", 1}, {"durationSec", 4.0}}); }); put(wave, {part("hits", 0, 4)}); view(); f.c->select({q(wave)}, {}); f.s->setCursor(1);
    auto tab = [&] { QKeyEvent k(QEvent::KeyPress, Qt::Key_Backtab, Qt::ShiftModifier); QApplication::sendEvent(canvas, &k); wait(); }; auto rng = [&] { return std::vector<double>{f.s->range.a, std::round(f.s->range.b * 10) / 10}; };
    tab(); CHECK(f.s->range.valid()); same("first", rng(), {1, 2}); CHECK(f.s->range.tracks == QSet<QString>{q(wave)}); tab(); same("wider", rng(), {1, 4}); NEAR(f.c->cursorQn, 1, 1e-6); f.run("range.previousTransient"); pump(); same("shorter", rng(), {1, 2}); f.run("range.previousTransient"); pump(); CHECK(!f.s->range.valid());
    CHECK(f.c->commands["cursor.previousTransient"].key == QKeySequence("Ctrl+Backspace")); tab(); f.run("edit.delete"); CHECK(onTrack(wave).size() == 2); f.d->undo(); f.s->clearRange(); }

  where = "round 14, F42";  // a mix without what is on Main
  { put(wave, {part("one", 0, 4)}); f.d->edit("main", [&](json& p) { p["master"]["fx"]["slots"] = json::array({{{"id", "g"}, {"pluginId", "sonora.utility"}, {"enabled", true}, {"params", {{"0", -12.0}}}}}); (*Doc::track(p, wave))["mute"] = false; });
    auto mix = [&](bool bare, const char* n) { std::unique_ptr<QDialog> d(shell::createExport(f.s, &f.w, dir + "/" + n, false)); d->show(); auto* box = d->findChild<QCheckBox*>("bypassMain"); CHECK(box && !box->isChecked()); box->setChecked(bare); if (bare) shot(d.get(), "r14_export"); for (auto* b : d->findChildren<QPushButton*>()) if (b->text() == "Export") b->click(); wait(); sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile((dir + "/" + n).toStdString(), w)); return peak(w.data); };
    const double with = mix(false, "with.wav"), bare = mix(true, "bare.wav"); std::fprintf(stderr, "with %g without %g\n", with, bare); CHECK(bare > with * 1.5); f.d->edit("p", [&](json& p) { p["master"]["fx"]["slots"] = json::array(); }); NEAR(mix(false, "none.wav"), bare, 1e-3); }

  where = "round 14, U41";  // beats left of the count-in
  { f.d->edit("t", [](json& p) { jx::obj(p, "transport")["countInBars"] = 1; }); f.d->edit("arm", [&](json& p) { (*Doc::track(p, keys))["recArm"] = true; }); f.c->engine->flush(); pump(60); f.s->setCursor(8); f.run("transport.record"); std::vector<int> seen; bool drawn = false; for (int i = 0; i < 400; ++i) { roll(1); const json s = json::parse(eng.pollEvents())["transport"]; const int n = jx::i(s, "countInBeats"); if (jx::b(s, "countingIn") && (seen.empty() || seen.back() != n)) { seen.push_back(n); if (n == 3) { pump(120); shot(&f.w, "r14_count"); drawn = true; } } if (!seen.empty() && !jx::b(s, "countingIn")) { CHECK(n == 0); break; } }
    CHECK((seen == std::vector<int>{4, 3, 2, 1})); CHECK(drawn); f.run("transport.stop"); roll(8); pump(120); f.d->edit("t", [](json& p) { p["transport"]["countInBars"] = 0; }); }

  where = "round 14, U42 and D6";  // the macro bar; one key, one command
  { auto* bar = f.w.findChild<QToolBar*>("macroBar"); CHECK(bar && !bar->isVisible() && bar->actions().size() == 1); f.run("view.macroBar"); CHECK(bar->isVisible() && f.s->checks["view.macroBar"]()); shell::saveMacros(f.c, {{"t1", "Two markers", {"marker.add", "transport.barForward", "marker.add"}}, {"t2", "To start", {"transport.toStart"}}}); pump(80); CHECK(bar->actions().size() == 3 && bar->actions()[0]->text() == "Two markers"); f.d->edit("m", [](json& p) { p["markers"] = json::array(); }); shot(&f.w, "r14_macros"); bar->actions()[0]->trigger(); pump(); CHECK(f.d->p()["markers"].size() == 2); shell::saveMacros(f.c, {}); pump(80); CHECK(bar->actions().size() == 1); f.run("view.macroBar"); CHECK(!bar->isVisible());
    CHECK(f.c->commands["event.mute"].key == QKeySequence("Shift+M") && f.c->commands["transport.metronomeSetup"].key == QKeySequence("Ctrl+Shift+M")); QHash<QString, QString> own; int twice = 0; for (const Command& c : f.c->commands) { if (c.key.isEmpty() || !shell::keyScope(c.id).isEmpty()) continue; const QString k = c.key.toString(); if (own.contains(k)) { ++twice; std::fprintf(stderr, "%s: %s and %s\n", qPrintable(k), qPrintable(own[k]), qPrintable(c.id)); } own[k] = c.id; } CHECK(!twice); }

  where = "round 14, D5";  // Escape gives a drag up in the editors too
  { put(keys, {note(0, 8, "n")}); f.d->edit("n", [&](json& p) { json& c = Doc::track(p, keys)->at("clips")[0]; ops::midiOf(p, *ops::activeTake(c))->at("notes") = json::array({{{"id", "p1"}, {"pitch", 60}, {"velocity", 80}, {"startQn", 1.0}, {"lengthQn", 2.0}}}); }); auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
    emit f.c->openEditor(id(keys, "n")); pump(80); auto* nv = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("noteView")); CHECK(nv && nv->isVisible()); const QPointF at = nv->pointAt(2, 60); const json was = notes(); const auto steps = f.d->undoNames().size();
    for (const auto& [by, mods] : {std::pair{QPointF(0, -20), Qt::KeyboardModifiers(Qt::ControlModifier | Qt::AltModifier)}, {QPointF(80, -30), Qt::KeyboardModifiers()}}) { press(nv, at, mods); move(nv, at + by, mods); CHECK(notes() != was); escape(nv); CHECK(notes() == was); move(nv, at + by * 1.5, mods); release(nv, at + by * 1.5, mods); CHECK(notes() == was && !f.d->canRedo() && f.d->undoNames().size() == steps); } }

  where = "round 14, U40";  // the waveform magnified, and nothing else
  { writeAudio(dir + "/quiet.wav", 4, 48000, [](double t) { return .05 * std::sin(t * 2000); }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "quiet"}, {"name", "quiet"}, {"path", (dir + "/quiet.wav").toStdString()}, {"sampleRate", 48000}, {"channels", 1}, {"durationSec", 4.0}}); }); put(wave, {part("quiet", 0, 4)}); emit f.c->openEditor(id(wave, "quiet")); pump(200); auto* av = f.w.findChild<QWidget*>("audioView"); CHECK(av && av->isVisible()); auto* tall = av->findChild<QSlider*>("waveHeight"); CHECK(tall && tall->isVisible()); wait(); auto ink = [&] { const QImage i = av->grab().toImage(); const QRgb bg = i.pixel(i.width() / 3, 40), mid = i.pixel(i.width() / 3, 26 + (i.height() - 48) / 2); (void)bg; int n = 0; for (int y = 26; y < i.height() - 24; ++y) n += i.pixel(i.width() / 3, y) == mid; return n; };
    const json before = f.d->p(); const int low = ink(); tall->setValue(18); pump(); const int high = ink(); std::fprintf(stderr, "wave %d %d\n", low, high); CHECK(high > low * 3); CHECK(f.d->p() == before); shot(&f.w, "r14_wave"); const QPointF c(av->width() / 2., av->height() / 2.); QWheelEvent w(c, av->mapToGlobal(c), {}, {120, 0}, Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false); QApplication::sendEvent(av, &w); CHECK(tall->value() == 21); }
}

void testRound15(const QString& dir) {
  where = "round 15";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };

  where = "round 15, D1 and D4";  // Escape takes back this drag and no more
  { put(keys, {note(0, 16, "n")}); f.d->edit("n", [&](json& p) { json& c = Doc::track(p, keys)->at("clips")[0]; ops::midiOf(p, *ops::activeTake(c))->at("notes") = json::array({{{"id", "p1"}, {"pitch", 60}, {"velocity", 80}, {"startQn", 1.0}, {"lengthQn", 1.0}}}); });
    emit f.c->openEditor(id(keys, "n")); pump(80); auto* nv = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("noteView")); CHECK(nv && nv->isVisible()); press(nv, nv->pointAt(1.5, 60)); release(nv, nv->pointAt(1.5, 60)); nv->setFocus();
    for (int i = 0; i < 3; ++i) f.run("note.nudgeRight"); const json moved = notes(); CHECK(jx::d(moved[0], "startQn") > 1.5); const auto steps = undos(); const double at = jx::d(moved[0], "startQn");
    press(nv, nv->pointAt(at + 3, 66)); move(nv, nv->pointAt(at + 4, 64)); escape(nv); release(nv, nv->pointAt(at + 4, 64)); CHECK(notes() == moved && undos() == steps); press(nv, nv->pointAt(at + .5, 60)); escape(nv); release(nv, nv->pointAt(at + .5, 60)); CHECK(notes() == moved && undos() == steps);
    press(nv, nv->pointAt(at + .5, 60)); release(nv, nv->pointAt(at + .5, 60)); auto* vel = f.w.findChild<QSpinBox*>("noteVelocity"); CHECK(vel); vel->setValue(90); const json typed = notes(); CHECK(jx::i(typed[0], "velocity") == 90); const auto n = undos(); press(nv, nv->pointAt(at + .5, 60)); move(nv, nv->pointAt(at + 1.5, 60)); pump(700); move(nv, nv->pointAt(at + 3.5, 60)); CHECK(undos() == n + 1); escape(nv); release(nv, nv->pointAt(at + 3.5, 60)); CHECK(notes() == typed && undos() == n); }

  where = "round 15, D2";  // points in a closed folder are out of sight
  { put(wave, {}); ride(wave, {2, 3, 9}); f.d->edit("show", [&](json& p) { json& l = Doc::track(p, wave)->at("automation")[0]; l["visible"] = true; }); f.s->points = {wave, 0, {}}; for (const json& k : track(wave)["automation"][0]["points"]) f.s->points.times.insert(jx::d(k, "time")); const std::string box = add("track.addFolder", "Box"); CHECK(f.s->points.times.size() == 3);
    f.d->edit("in", [&](json& p) { (*Doc::track(p, wave))["parentId"] = box; }); CHECK(f.s->points.times.size() == 3); f.d->edit("close", [&](json& p) { (*Doc::track(p, box))["folderCompact"] = "COLLAPSED"; }); CHECK(f.s->points.times.empty()); f.c->select({}, {}); f.run("edit.delete"); same("kept", points(wave), {2, 3, 9}); f.d->undo(); f.d->undo(); f.d->undo(); ride(wave, {}); }

  where = "round 15, D3";  // each time round of a looped event
  { writeAudio(dir + "/turn.wav", 1, 48000, [](double t) { const double u = t - .25; return u > 0 ? .8 * std::exp(-u * 30) * std::sin(t * 6000) : 0.; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "turn"}, {"name", "turn"}, {"path", (dir + "/turn.wav").toStdString()}, {"sampleRate", 48000}, {"channels", 1}, {"lengthFrames", 48000}, {"durationSec", 1.0}}); }); put(wave, {part("turn", 0, 3)}); f.d->edit("loop", [&](json& p) { Doc::track(p, wave)->at("clips")[0]["loopSource"] = true; }); view(); f.c->select({q(wave)}, {}); f.s->setCursor(0);
    std::vector<double> at; for (int i = 0; i < 3; ++i) { f.run("cursor.nextTransient"); wait(); at.push_back(std::round(f.c->cursorQn * 20) / 20); } same("forwards", at, {.5, 2.5, 4.5}); f.run("cursor.previousTransient"); wait(); NEAR(f.c->cursorQn, 2.5, .03); }

  // a track that takes in another channel
  put(wave, {part("one", 0, 4)}); const std::string into = add("track.addAudio", "Print"), fx = add("track.addFx", "Room"); f.d->edit("name", [&](json& p) { (*Doc::track(p, wave))["name"] = "Wave & co"; });
  where = "round 15, U43";
  { bool there = false, self = false; for (const auto& [n, c] : f.s->inputChoices("AUDIO", into)) { there |= c == "ch:" + q(wave) && n == "From Wave & co"; self |= c == "ch:" + q(into); } CHECK(there && !self); f.d->edit("in", [&](json& p) { ops::setInput(*Doc::track(p, into), "ch:" + q(wave)); }); CHECK(ops::inputCode(track(into)) == "ch:" + q(wave)); CHECK(!f.s->canTake(wave, "ch:" + q(into))); CHECK(f.s->canTake(into, "hw:0:2"));
    f.c->select({q(into)}, {}); f.run("view.mixer"); pump(150); bool said = false; for (auto* b : f.w.findChildren<QAbstractButton*>("input")) said |= b->text().contains("Wave"); CHECK(said); bool shown = false; for (auto* b : f.w.findChildren<QComboBox*>()) if (b->accessibleName() == "Input" && b->isVisible()) shown |= b->currentText() == "From Wave & co"; CHECK(shown); shot(&f.w, "r15_input"); }
  where = "round 15, F43";
  { auto arm = [&](bool on, const char* mon) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, into); t["recArm"] = on; t["monitor"] = mon; }); f.c->engine->flush(); pump(60); };
    arm(true, "ON"); f.s->setCursor(0); f.run("transport.play"); roll(40); const auto [l0, r0] = levels(into); const auto [l1, r1] = levels(wave); f.run("transport.stop"); roll(8); pump(60); std::fprintf(stderr, "in %g %g from %g %g\n", l0, r0, l1, r1); CHECK(l1 > .1); NEAR(l0, l1, .01); NEAR(r0, r1, .01);
    // the take: a click, through a plug-in that delays it, lands where it was
    writeAudio(dir + "/click.wav", 4, 48000, [](double t) { return std::abs(t - 1) < .5 / 48000 ? .9 : 0.; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "click"}, {"name", "click"}, {"path", (dir + "/click.wav").toStdString()}, {"sampleRate", 48000}, {"channels", 1}, {"lengthFrames", 192000}, {"durationSec", 4.0}}); (*Doc::track(p, wave))["fx"]["slots"] = json::array({{{"id", "lim"}, {"pluginId", "sonora.limiter"}, {"enabled", true}, {"params", json::object()}}}); p["master"]["fx"]["slots"] = (*Doc::track(p, wave))["fx"]["slots"]; }); put(wave, {part("click", 0, 4)}); put(into, {}); arm(true, "OFF");
    f.s->setCursor(0); f.run("transport.record"); roll(200); f.run("transport.stop"); roll(8); for (int i = 0; i < 40 && onTrack(into).empty(); ++i) pump(50); CHECK(onTrack(into).size() == 1); const json c = onTrack(into)[0], tk = *ops::activeTake(c); std::string path; for (const json& s : f.d->p()["pool"]["sources"]) if (s["id"] == tk["source"]["mediaId"]) path = s["path"]; sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(path, w)); size_t top = 0; float m = 0; for (size_t i = 0; i < size_t(w.frames); ++i) if (std::abs(w.data[i * w.channels]) > m) { m = std::abs(w.data[i * w.channels]); top = i; }
    const double heard = ops::secStart(c, f.s->tm()) + double(top) / w.sampleRate - jx::d(tk, "startOffset"); std::fprintf(stderr, "take peak %g at %.6f\n", m, heard); CHECK(m > .2); NEAR(heard, 1, 3. / 48000); f.d->edit("solo", [&](json& p) { (*Doc::track(p, into))["solo"] = true; (*Doc::track(p, wave))["fx"]["slots"] = p["master"]["fx"]["slots"] = json::array(); }); put(wave, {part("one", 0, 4)}); put(into, {}); arm(true, "ON"); f.s->setCursor(0); f.run("transport.play"); roll(40); CHECK(levels(into).first > .1); const double sum = levels("master").first; CHECK(sum < levels(into).first * 1.1); f.run("transport.stop"); roll(8); pump(60);
    f.d->edit("off", [&](json& p) { json& t = *Doc::track(p, into); t["solo"] = false; ops::setInput(t, "NONE"); }); arm(false, "AUTO"); }

  where = "round 15, F44";  // a punch is crossfaded at both ends
  { const std::string file = (dir + "/two.wav").toStdString(); auto punch = [&](double a, double len, int take) { f.s->takeRecorded({{"trackId", wave}, {"path", file}, {"frames", len * 48000}, {"startSeconds", a}, {"take", take}}); }; put(keys, {}); put(wave, {part("one", 0, 4)}); punch(1, 1, 1);
    auto look = [&] { std::vector<json> v = onTrack(wave); std::sort(v.begin(), v.end(), [&](const json& x, const json& y) { return ops::q0(x, f.s->tm()) < ops::q0(y, f.s->tm()); }); return v; }; auto v = look(); CHECK(v.size() == 3); const TimeMap m = f.s->tm(); NEAR(ops::secStart(v[0], m) + ops::secLen(v[0], m), 1.01, 1e-4); NEAR(ops::secStart(v[1], m), 1, 1e-6); NEAR(ops::secLen(v[1], m), 1, 1e-6); NEAR(ops::secStart(v[2], m), 1.99, 1e-4); CHECK(jx::b(v[0]["fadeOut"], "auto") && jx::b(v[1]["fadeIn"], "auto") && jx::b(v[1]["fadeOut"], "auto") && jx::b(v[2]["fadeIn"], "auto"));
    punch(1, 1, 2); v = look(); CHECK(v.size() == 3); CHECK(jx::s(v[1], "name").back() == '2'); NEAR(ops::secStart(v[2], m), 1.99, 1e-4); const auto heard = play(330); double jump = 0; for (size_t i = 9000; i + 1 < heard.size(); ++i) jump = std::max(jump, double(std::abs(heard[i + 1] - heard[i]))); std::fprintf(stderr, "jump %g peak %g\n", jump, peak(heard)); CHECK(jump < .01);
    put(wave, {part("one", 0, 1)}); punch(2, 1, 1); v = look(); CHECK(v.size() == 2 && !v[1].contains("fadeIn") && !v[1].contains("fadeOut")); put(wave, {part("one", 1.2, .4)}); punch(1, 1, 1); CHECK(look().size() == 1); }

  where = "round 15, F45";  // a send panned like its channel
  { put(wave, {part("one", 0, 4)}); f.d->edit("send", [&](json& p) { json& t = *Doc::track(p, wave); t["sends"] = json::array(); t["pan"] = -1.0; t["volume"] = 0.0; mix::addSend(p, wave, fx, "PRE_FADER"); }); CHECK(jx::b(send(wave), "followPan")); auto hear = [&] { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(40); const auto x = levels(fx); f.run("transport.stop"); roll(8); pump(60); std::fprintf(stderr, "send %g %g\n", x.first, x.second); return x; };
    auto x = hear(); CHECK(x.first > .1 && x.second < 1e-3); f.d->edit("free", [&](json& p) { Doc::track(p, wave)->at("sends")[0].erase("followPan"); }); x = hear(); CHECK(x.first > .1 && x.second > .1); f.d->edit("post", [&](json& p) { json& t = *Doc::track(p, wave); t["volume"] = 1.0; t["sends"][0]["point"] = "POST_FADER"; t["sends"][0]["followPan"] = true; t["sends"][0]["pan"] = .5; t["pan"] = 1.0; }); x = hear(); CHECK(x.second > .1 && x.first < 1e-3);
    f.d->edit("mono", [&](json& p) { json& t = *Doc::track(p, wave); t["sends"][0]["point"] = "PRE_FADER"; t["panMode"] = "MONO"; t["pan"] = 0.0; }); x = hear(); NEAR(x.first, x.second, 1e-3); f.d->edit("cue", [&](json& p) { mix::addCue(p, "Cue", 2); Doc::track(p, wave)->erase("panMode"); }); for (const json& s : track(wave)["sends"]) if (jx::b(jx::at(s, "extra"), "cue")) CHECK(!s.contains("followPan")); f.d->undo(); }

  where = "round 15, U45";  // how many times Main went over
  { f.run("view.mixer"); pump(60); if (!f.w.findChild<QToolButton*>("overs") || !f.w.findChild<QToolButton*>("overs")->isVisible()) f.run("view.mixer"); pump(150); auto* n = f.w.findChild<QToolButton*>("overs"); CHECK(n && n->isVisible()); n->click(); CHECK(n->text() == "0 clips"); f.d->edit("hot", [&](json& p) { json& t = *Doc::track(p, wave); t["pan"] = 0.0; t["volume"] = 1.0; t["trim"] = 8.0; }); f.c->engine->flush();
    for (int i = 0; i < 2; ++i) { f.s->setCursor(0); f.run("transport.play"); for (int k = 0; k < 8; ++k) { roll(4); pump(30); } f.run("transport.stop"); roll(8); pump(60); roll(60); pump(300); } std::fprintf(stderr, "%s\n", qPrintable(n->text())); CHECK(n->text() == "2 clips"); shot(&f.w, "r15_clips"); n->click(); CHECK(n->text() == "0 clips"); f.d->edit("cool", [&](json& p) { (*Doc::track(p, wave))["trim"] = 1.0; }); }

  where = "round 15, U44";  // Ctrl+K
  { CHECK(f.c->commands["tools.find"].key == QKeySequence("Ctrl+K")); f.run("tools.find"); pump(60); auto* words = f.w.findChild<QLineEdit*>("words"); auto* found = f.w.findChild<QListWidget*>("found"); CHECK(words && found && found->count() > 100); words->setText("metronome sett"); CHECK(found->count() == 1 && found->item(0)->text().contains(QKeySequence("Ctrl+Shift+M").toString(QKeySequence::NativeText))); words->setText("tempo"); CHECK(found->count() > 1); shot(words->window(), "r15_find"); QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier); QApplication::sendEvent(words, &down); CHECK(found->currentRow() == 1);
    words->setText("add marker"); CHECK(found->count() >= 1); int k = -1; for (int i = 0; i < found->count(); ++i) if (found->item(i)->data(Qt::UserRole) == "marker.add") k = i; CHECK(k >= 0); found->setCurrentRow(k); f.d->edit("m", [](json& p) { p["markers"] = json::array(); }); emit words->returnPressed(); pump(80); CHECK(f.d->p()["markers"].size() == 1); CHECK(!f.w.findChild<QLineEdit*>("words")); }

  where = "round 15, D5";  // names as they were typed
  { auto* bar = f.w.findChild<QToolBar*>("macroBar"); f.run("view.macroBar"); QList<shell::Macro> many; for (int i = 0; i < 40; ++i) many << shell::Macro{QString("t%1").arg(i), QString("number %1 & more").arg(i), {"transport.toStart"}}; shell::saveMacros(f.c, many); pump(120); CHECK(bar->actions()[0]->text() == "number 0 && more"); auto* more = bar->findChild<QToolButton*>("qt_toolbar_ext_button"); { QElapsedTimer t; t.start(); while (more && !more->isVisible() && t.elapsed() < 5000) pump(30); } CHECK(more && more->isVisible() && !more->icon().isNull()); shot(&f.w, "r15_macros"); shell::saveMacros(f.c, {}); pump(60); f.run("view.macroBar"); }
}

// a sound card that is late by 10 ms in and 10 ms out
struct Lag : sonora::IAudioDriver {
  bool on = false;
  std::string name() const override { return "lag"; }
  std::vector<sonora::AudioDeviceInfo> listDevices() override { return {}; }
  bool open(const sonora::AudioDeviceConfig&, sonora::AudioCallback*) override { return true; }
  bool start() override { on = true; return true; }
  void stop() override { on = false; }
  void close() override {}
  bool isRunning() const override { return on; }
  int sampleRate() const override { return 48000; }
  int bufferSize() const override { return 512; }
  int inputChannels() const override { return 2; }
  int outputChannels() const override { return 2; }
  int inputLatencyFrames() const override { return 480; }
  int outputLatencyFrames() const override { return 480; }
};
void testRound16(const QString& dir) {
  where = "round 16";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };

  where = "round 16, F46";  // a section takes its content along
  { f.d->edit("song", [&](json& p) { Doc::track(p, keys)->at("clips") = {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c")}; p["regions"] = json::array(); int i = 0; for (const char* n : {"A", "B", "C"}) { p["regions"].push_back({{"id", std::string("r") + n}, {"name", n}, {"start", i * 4.0}, {"end", i * 4.0 + 4}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}); ++i; }
      p["markers"] = {{{"id", "m1"}, {"name", "one"}, {"position", 1.0}, {"timeBase", "BEATS"}}, {{"id", "m2"}, {"name", "six"}, {"position", 6.0}, {"timeBase", "BEATS"}}}; p["chords"] = {{{"id", "c1"}, {"text", "Am"}, {"position", 2.0}, {"timeBase", "BEATS"}}}; });
    f.s->globals["arranger"] = f.s->globals["tempo"] = true; emit f.s->flagsChanged(); view(); auto* g = lanes(); const json before = f.d->p(); auto n = undos();
    press(g, spot("arranger", 2)); move(g, spot("arranger", 5)); move(g, spot("arranger", 7.5)); shot(&f.w, "r16_section"); CHECK(f.d->p() == before); release(g, spot("arranger", 7.5)); CHECK(undos() == n + 1);
    is("regions", regions(), {{0, "B"}, {4, "A"}, {8, "C"}}); is("events", named(keys, -1), {{0, "b"}, {4, "a"}, {8, "c"}}); same("markers", places2("markers"), {2, 5}); same("chords", places2("chords"), {6}); f.d->undo(); CHECK(f.d->p() == before);
    drag(g, spot("arranger", 10), spot("arranger", .5), {}); is("to the front", named(keys, -1), {{0, "c"}, {4, "a"}, {8, "b"}}); f.d->undo(); drag(g, spot("arranger", 2), spot("arranger", 5), {}); CHECK(f.d->p() == before);  // dropped on the near half of its neighbour
    drag(g, spot("arranger", 2), spot("arranger", 11.5), Qt::AltModifier); is("copy", regions(), {{0, "A"}, {4, "B"}, {8, "C"}, {12, "A"}}); is("copied events", named(keys, -1), {{0, "a"}, {4, "b"}, {8, "c"}, {12, "a"}}); same("copied markers", places2("markers"), {1, 6, 13}); std::set<std::string> ids; for (const json& r : f.d->p()["regions"]) ids.insert(r["id"]); CHECK(ids.size() == 4); f.d->undo();
    drag(g, spot("arranger", 2), spot("arranger", 18), Qt::ControlModifier | Qt::AltModifier); is("alone", named(keys, -1), {{0, "a"}, {4, "b"}, {8, "c"}}); CHECK(regions().back() == Two(16, "A")); f.d->undo(); drag(g, spot("arranger", 2), spot("arranger", 22), {}); is("far away", named(keys, -1), {{0, "b"}, {4, "c"}, {20, "a"}}); f.d->undo();
    f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [](json& t) { t["tempi"] = {{{"qn", 0.0}, {"bpm", 120.0}}, {{"qn", 4.0}, {"bpm", 90.0}}, {{"qn", 8.0}, {"bpm", 150.0}}}; }); }); drag(g, spot("arranger", 6), spot("arranger", 11.5), {}); is("with its tempo", regions(), {{0, "A"}, {4, "C"}, {8, "B"}}); const TimeMap m = f.s->tm(); NEAR(m.bpm(1), 120, 1e-6); NEAR(m.bpm(5), 150, 1e-6); NEAR(m.bpm(9), 90, 1e-6); f.d->undo(); f.d->undo(); }

  where = "round 16, U48";
  { f.s->globalKind = "arranger"; f.s->globalId = "rB"; QTimer::singleShot(80, [] { if (auto* d = qobject_cast<QColorDialog*>(QApplication::activeModalWidget())) { d->setCurrentColor(QColor(10, 200, 30)); d->accept(); } }); f.run("section.color"); CHECK(jx::argb(f.d->p()["regions"][1]) == QColor(10, 200, 30).rgb()); drag(lanes(), spot("arranger", 6), spot("arranger", 11.5), {}); for (const json& r : f.d->p()["regions"]) if (r["id"] == "rB") CHECK(jx::argb(r) == QColor(10, 200, 30).rgb() && r["start"] == 8.0); f.run("section.colorReset"); for (const json& r : f.d->p()["regions"]) CHECK(!r.contains("color")); }

  where = "round 16, F48";  // a bar line goes to where the bar is played
  { put(wave, {part("one", 0, 4), part("two", 6, 1)}); f.d->edit("t", [](json& p) { ops::editTempo(p, [](json& t) { t["tempi"] = {{{"qn", 0.0}, {"bpm", 120.0}}}; }); }); const auto n = undos(); auto y = [&](double at) { return QPointF(f.s->x(at), lanes()->laneY("tempo") + 6); }; drag(lanes(), y(8), y(10), Qt::ControlModifier); CHECK(undos() == n + 1); const TimeMap m = f.s->tm(); NEAR(m.sec(8), 5, 1e-6); NEAR(m.bpm(1), 96, 1e-6); NEAR(m.bpm(9), 120, 1e-6); CHECK(f.d->p()["tempoMap"]["tempi"].size() == 2); for (const json& c : onTrack(wave)) NEAR(ops::secStart(c, m), jx::s(c, "name") == "two" ? 6 : 0, 1e-6);
    drag(lanes(), y(4), y(4.5), Qt::ControlModifier); CHECK(f.d->p()["tempoMap"]["tempi"].size() == 3); NEAR(f.s->tm().sec(4), m.sec(4.5), 1e-6); f.d->undo(); said.clear(); const json now = f.d->p(); drag(lanes(), y(8), y(.01), Qt::ControlModifier); CHECK(f.d->p() == now && said.size() == 1); f.d->undo(); CHECK(undos() == n); }

  where = "round 16, F47";  // chords from notes
  { json c = note(0, 16, "song"); json l = json::array(); int k = 0; auto chord = [&](double at, double len, std::vector<int> p, double step = 0) { for (int x : p) { l.push_back({{"id", "n" + std::to_string(k++)}, {"pitch", x}, {"velocity", 90}, {"startQn", at}, {"lengthQn", len}}); at += step; } };
    chord(.02, 1.9, {60, 64, 67}); chord(1.95, 2, {57, 60, 64}); chord(4, .9, {53, 57, 60, 65}, 1); chord(8, 4, {55, 59, 62, 65}); chord(12, 4, {64, 67, 72}); put(keys, {c}); f.d->edit("n", [&](json& p) { ops::midiOf(p, *ops::activeTake(Doc::track(p, keys)->at("clips")[0]))->at("notes") = l; p["chords"] = {{{"id", "old"}, {"text", "Bm"}, {"position", 3.0}, {"timeBase", "BEATS"}}, {{"id", "far"}, {"text", "D"}, {"position", 20.0}, {"timeBase", "BEATS"}}}; });
    f.c->select({q(keys)}, {id(keys, "song")}); const auto n = undos(); f.run("chords.extract"); CHECK(undos() == n + 1); std::vector<Two> got; for (const json& e : f.d->p()["chords"]) got.push_back({jx::d(e, "position"), jx::s(e, "text")}); is("chords", got, {{0, "C"}, {2, "Am"}, {4, "F"}, {8, "G7"}, {12, "C/E"}, {20, "D"}}); CHECK(jx::i(f.d->p()["chords"][4], "bass", -1) == 4 && f.s->globals.value("chords")); shot(&f.w, "r16_chords"); f.c->select({}, {}); said.clear(); f.run("chords.extract"); CHECK(said.size() == 1 && undos() == n + 1); }

  where = "round 16, U46";
  { std::vector<std::pair<QString, QString>> opened; QObject::connect(f.c, &AppContext::openPlugin, [&](const QString& t, const QString& x) { opened.push_back({t, x}); }); f.d->edit("tall", [&](json& p) { mix::setInstrument(p, keys, "sonora.drums", "Drums"); }); const std::string fx = mix::instrumentOf(track(keys)); CHECK(!fx.empty()); CHECK(f.c->commands["track.openInstrument"].key == QKeySequence("F11")); f.c->select({q(keys)}, {}); f.run("track.openInstrument"); CHECK(opened.size() == 1 && opened[0].first == q(keys) && opened[0].second == q(fx));
    for (const auto& r : f.v->rows) if (r.kind == arrange::Row::Track && r.track == keys) { const QRect i = list->instrument(r); CHECK(i.width() > 40); press(list, i.center() - QPoint(8, 0)); release(list, i.center() - QPoint(8, 0)); CHECK(opened.size() == 2); press(list, QPoint(i.right() - 6, i.center().y())); auto* m = f.w.findChild<QMenu*>("instrumentMenu"); CHECK(m && m->isVisible()); QAction* piano = nullptr; for (QAction* a : m->actions()) if (a->menu()) for (QAction* b : a->menu()->actions()) if (b->text().startsWith("Piano")) piano = b; CHECK(piano); piano->trigger(); m->close(); pump(40); break; }
    CHECK(opened.size() == 2); json slot; for (const json& x : track(keys)["fx"]["slots"]) if (jx::s(x, "id") == mix::instrumentOf(track(keys))) slot = x; CHECK(jx::s(slot, "pluginId") == "sonora.piano"); CHECK(track(keys)["fx"]["slots"].size() == 1); shot(&f.w, "r16_track"); for (QDialog* d : f.w.findChildren<QDialog*>()) d->close(); said.clear(); f.c->select({q(wave)}, {}); f.run("track.openInstrument"); CHECK(said.size() == 1); pump(); }

  where = "round 16, U47 and D1";
  { f.d->edit("clean", [&](json& p) { p["extra"].erase("mixerScenes"); }); const std::string print = add("track.addAudio", "Print"), box = add("track.addFolder", "Box"), drums = add("track.addBus", "Drums"); f.d->edit("s", [&](json& p) { CHECK(!mix::addSend(p, print, drums, "POST_FADER").empty()); }); f.run("mixer.scene.store"); f.run("view.mixer"); pump(150); if (!f.w.findChild<QWidget*>("overs") || !f.w.findChild<QWidget*>("overs")->isVisible()) { f.run("view.mixer"); pump(150); }
    f.run("mixer.scene.menu"); pump(60); QAction* ren = nullptr; for (QMenu* m : f.w.findChildren<QMenu*>()) if (m->isVisible()) for (QAction* a : m->actions()) if (a->menu()) for (QAction* b : a->menu()->actions()) if (b->text() == "Rename...") ren = b; CHECK(ren); answer("Verse & chorus"); ren->trigger(); pump(60); const json& sc = f.d->p()["extra"]["mixerScenes"][0]; CHECK(sc["name"] == "Verse & chorus"); if (QWidget* w = QApplication::activePopupWidget()) w->close(); const std::string sid = sc["id"]; f.d->edit("up", [&](json& p) { mix::storeScene(p, "", sid); }); CHECK(f.d->p()["extra"]["mixerScenes"][0]["name"] == "Verse & chorus");
    f.d->edit("turn", [&](json& p) { (*Doc::track(p, print))["sends"] = json::array(); ops::setInput(*Doc::track(p, print), "ch:" + q(drums)); }); said.clear(); f.run("mixer.scene.recall.1"); CHECK(track(print)["sends"].empty() && ops::inputCode(track(print)) == "ch:" + q(drums) && !mix::inLoop(f.d->p(), print)); CHECK(said.size() == 1);
    put(wave, {part("one", 0, 4)}); f.d->edit("in", [&](json& p) { ops::moveTrack(p, wave, "", box); ops::setInput(*Doc::track(p, print), "ch:" + q(box)); json& w = *Doc::track(p, wave); w["volume"] = 1.0; w["height"] = 60; }); view(); f.w.resize(1480, 1300); pump(80); auto yOf = [&](const std::string& t) { return trackY(t); }; said.clear(); const json was = f.d->p(); QPointF from(60, yOf(print) + 8), to(60, yOf(box) + 22); press(list, from); move(list, from + QPointF(0, 12)); move(list, to); release(list, to); std::fprintf(stderr, "drop said %d\n", int(said.size())); CHECK(said.size() == 1 && f.d->p() == was); from = QPointF(60, yOf(drums) + 8); press(list, from); move(list, from + QPointF(0, 12)); move(list, to); release(list, to); CHECK(jx::s(track(drums), "parentId") == box); }

  where = "round 16, D3";  // the editor is closed: its notes are left alone
  { put(keys, {note(0, 4, "n")}); f.d->edit("n", [&](json& p) { ops::midiOf(p, *ops::activeTake(Doc::track(p, keys)->at("clips")[0]))->at("notes") = json::array({{{"id", "p1"}, {"pitch", 60}, {"velocity", 80}, {"startQn", 1.0}, {"lengthQn", 1.0}}}); }); emit f.c->openEditor(id(keys, "n")); pump(80); auto* ep = f.w.findChild<QWidget*>("editorPanel"); CHECK(ep && ep->isVisible()); f.run("note.select.all");
    auto offered = [&] { f.run("tools.find"); pump(60); f.w.findChild<QLineEdit*>("words")->setText("delete notes"); auto* l = f.w.findChild<QListWidget*>("found"); const QString t = l->count() ? l->item(0)->text() : QString(); shot(l->window(), "r16_find"); l->window()->close(); pump(60); return t; }; CHECK(offered().startsWith("Note: Delete notes")); emit f.c->showPanel("editor", false); pump(80); CHECK(!ep->isVisible()); CHECK(offered().isEmpty()); said.clear(); f.run("note.delete"); CHECK(notes().size() == 1 && said.size() == 1); emit f.c->showPanel("editor", true); pump(80); f.run("note.delete"); CHECK(notes().empty()); }

  where = "round 16, D4";  // the count outlives the strip and a hidden mixer
  { auto over = [&] { f.s->setCursor(0); f.run("transport.play"); for (int k = 0; k < 8; ++k) { roll(4); pump(30); } f.run("transport.stop"); roll(8); pump(60); roll(60); pump(300); }; auto shown = [&] { auto* n = f.w.findChild<QToolButton*>("overs"); CHECK(n); return n->text(); }; f.d->edit("hot", [&](json& p) { json& t = *Doc::track(p, wave); t["trim"] = 8.0; }); f.c->engine->flush(); emit f.c->showPanel("mixer", true); pump(100); f.w.findChild<QToolButton*>("overs")->click(); over(); CHECK(shown() == "1 clip"); add("track.addAudio", "More"); pump(100); CHECK(shown() == "1 clip"); emit f.c->showPanel("mixer", false); pump(60); over(); emit f.c->showPanel("mixer", true); pump(200); roll(20); pump(100); std::fprintf(stderr, "%s\n", qPrintable(shown())); CHECK(shown() == "2 clips"); f.w.findChild<QToolButton*>("overs")->click(); CHECK(shown() == "0 clips"); }

  where = "round 16, D2";  // what is being played is late by the sound card, printed through a channel too
  { sonora::DriverRegistry::add({"lag", [] { return std::unique_ptr<sonora::IAudioDriver>(new Lag); }}); CHECK(eng.start(R"({"driver":"lag"})")); eng.setOfflineMode(true); const std::string mic = add("track.addAudio", "Mic"), amp = add("track.addBus", "Amp"), tape = add("track.addAudio", "Tape"), direct = add("track.addAudio", "Direct"); put(wave, {}); put(keys, {});
    f.d->edit("live", [&](json& p) { json& m = *Doc::track(p, mic); ops::setInput(m, "hw:0:1"); m["monitor"] = "ON"; m["fx"]["slots"] = json::array({{{"id", "lim"}, {"pluginId", "sonora.limiter"}, {"enabled", true}, {"params", json::object()}}}); mix::setOutput(p, mic, "TRACK", amp, 0); ops::setInput(*Doc::track(p, tape), "ch:" + q(amp)); for (auto* x : {&tape, &direct}) { json& t = *Doc::track(p, *x); t["recArm"] = true; t["monitor"] = "OFF"; } ops::setInput(*Doc::track(p, direct), "hw:0:1"); });
    f.c->engine->flush(); pump(80); std::vector<float> a(512), b(512); const float* in[2] = {a.data(), b.data()}; f.s->setCursor(0); f.run("transport.record"); for (int i = 0; i < 300; ++i) { a[0] = i == 200 ? .9f : 0; eng.processBlock(in, 2, out, 2, 512); if (i % 40 == 39) pump(40); } f.run("transport.stop"); roll(8); pump(500); std::vector<double> at;
    for (const std::string& x : {tape, direct}) { CHECK(onTrack(x).size() == 1); const json c = onTrack(x)[0], tk = *ops::activeTake(c); std::string path; for (const json& s : f.d->p()["pool"]["sources"]) if (s["id"] == tk["source"]["mediaId"]) path = s["path"]; sonora::dsp::WavData w; CHECK(sonora::dsp::loadWavFile(path, w)); size_t top = 0; float m = 0; for (size_t i = 0; i < size_t(w.frames); ++i) if (std::abs(w.data[i * w.channels]) > m) { m = std::abs(w.data[i * w.channels]); top = i; } CHECK(m > .2); at.push_back(ops::secStart(c, f.s->tm()) + double(top) / w.sampleRate - jx::d(tk, "startOffset")); }
    std::fprintf(stderr, "tape %.6f direct %.6f\n", at[0], at[1]); NEAR(at[0], at[1], 3. / 48000); eng.stop(); }
}

void testRound17(const QString& dir) {
  where = "round 17";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };

  where = "round 17, D1 and D2";  // what is locked goes along, and so does what Main does
  { json lock = note(2, 2, "lock"); lock["locked"] = true; put(keys, {note(0, 2, "a"), lock, note(8, 8, "b")}); f.d->edit("s", [&](json& p) { p["regions"] = {section("A", 0, 8), section("B", 8, 16)}; json& l = *ops::autoLane(p["master"], "volume"); l["points"] = json::array(); for (auto [q, v] : {std::pair{1., .2}, {3., .5}, {10., .9}}) ops::addPoint(l, ops::laneT(l, q, TimeMap(p)), v); });
    auto main = [&] { std::vector<double> out; for (const json& l : f.d->p()["master"]["automation"]) if (l["target"] == "volume") for (const json& k : l["points"]) out.push_back(ops::laneQ(l, k["time"], f.s->tm())); return out; }; const json before = f.d->p();
    f.d->edit("m", [&](json& p) { ops::moveSection(p, "A", 8, false); }); is("moved", named(keys, -1), {{0, "b"}, {8, "a"}, {10, "lock"}}); for (const json& c : track(keys)["clips"]) CHECK(jx::b(c, "locked") == (c["name"] == "lock") && !c.contains("_locked")); same("main", main(), {2, 9, 11}); f.d->undo(); CHECK(f.d->p() == before);
    f.d->edit("c", [&](json& p) { ops::moveSection(p, "A", 16, true); }); is("copied", named(keys, -1), {{0, "a"}, {2, "lock"}, {8, "b"}, {16, "a"}, {18, "lock"}}); same("main copied", main(), {1, 3, 10, 17, 19}); f.d->undo(); f.d->edit("x", [&](json& p) { p["master"].erase("automation"); }); }

  where = "round 17, D3";  // every bar keeps its meter
  { put(keys, {note(25, 3, "six")}); f.d->edit("s", [&](json& p) { p["regions"] = {section("A", 0, 8), section("B", 8, 17), section("C", 17, 25)}; p["tempoMap"]["timeSigs"] = {{{"bar", 0}, {"num", 4}, {"den", 4}}, {{"bar", 2}, {"num", 3}, {"den", 4}}, {{"bar", 5}, {"num", 4}, {"den", 4}}, {{"bar", 7}, {"num", 6}, {"den", 8}}}; }); auto meters = [&] { std::vector<double> out; const TimeMap m = f.s->tm(); for (const json& s : f.d->p()["tempoMap"]["timeSigs"]) { out.push_back(m.barQn(s["bar"])); out.push_back(s["num"]); } return out; };
    same("at first", meters(), {0, 4, 8, 3, 17, 4, 25, 6}); f.d->edit("m", [&](json& p) { ops::moveSection(p, "B", 0, false); }); same("to the front", meters(), {0, 3, 9, 4, 25, 6}); is("note", named(keys, -1), {{25, "six"}}); f.d->undo(); f.d->edit("c", [&](json& p) { ops::moveSection(p, "B", 25, true); }); same("copy", meters(), {0, 4, 8, 3, 17, 4, 25, 3, 34, 6}); f.d->undo(); f.d->edit("x", [&](json& p) { p["tempoMap"]["timeSigs"] = {{{"bar", 0}, {"num", 4}, {"den", 4}}}; }); }

  where = "round 17, D4";  // a glide goes to where it went
  { put(keys, {}); put(wave, {part("one", 2, 1)}); f.d->edit("s", [&](json& p) { p["regions"] = {section("A", 0, 8), section("B", 8, 16)}; }); speed({{{"qn", 0.0}, {"bpm", 120.0}, {"shape", "LINEAR"}}, {{"qn", 8.0}, {"bpm", 60.0}}, {{"qn", 16.0}, {"bpm", 200.0}}}); const TimeMap was = f.s->tm(); std::map<double, double> had; for (double q = 0; q < 24; q += .5) had[q] = tempoAt(q); f.d->edit("m", [&](json& p) { ops::moveSection(p, "A", 8, false); }); for (double q = 0; q < 8; q += .5) { NEAR(tempoAt(q), had[q + 8], 1e-6); NEAR(tempoAt(q + 8), had[q], 1e-6); NEAR(tempoAt(q + 16), had[q + 16], 1e-6); } NEAR(f.s->tm().sec(16), was.sec(16), 1e-3); f.d->undo(); f.d->edit("c", [&](json& p) { ops::moveSection(p, "A", 16, true); }); for (double q = 0; q < 8; q += .5) { NEAR(tempoAt(q + 16), had[q], 1e-6); NEAR(tempoAt(q), had[q], 1e-6); } NEAR(tempoAt(25), 200, 1e-6); f.d->undo(); }

  where = "round 17, D6 and D7";  // the bar line lands where it was let go, and what is heard stays in time
  { f.d->edit("s", [&](json& p) { p["regions"] = json::array(); }); speed({{{"qn", 0.0}, {"bpm", 120.0}, {"shape", "LINEAR"}}, {{"qn", 8.0}, {"bpm", 100.0}}}); { json p = f.d->p(); const double to = f.s->tm().sec(16) + 1; CHECK(ops::fitBar(p, 16, to)); NEAR(TimeMap(p).sec(16), to, 1e-6); NEAR(TimeMap(p).sec(7.9), f.s->tm().sec(7.9), 1e-6); }
    speed({{{"qn", 0.0}, {"bpm", 120.0}}}); put(wave, {part("one", 4, 1)}); ride(wave, {8, 10}); f.d->edit("fit", [&](json& p) { CHECK(ops::fitBar(p, 8, 5)); }); NEAR(ops::secStart(onTrack(wave)[0], f.s->tm()), 4, 1e-6); std::vector<double> at; for (double q : points(wave)) at.push_back(f.s->tm().sec(q)); same("points", at, {4, 5}); f.d->undo(); ride(wave, {}); f.s->freeze(q(wave), true, {true, false, 1}); CHECK(waitFor([&] { return !f.s->busy(); }, 20000)); CHECK(jx::at(jx::at(track(wave), "extra"), "frozen").is_object()); f.d->edit("fit", [&](json& p) { CHECK(ops::fitBar(p, 8, 5)); }); CHECK(onTrack(wave).size() == 1); NEAR(ops::secStart(onTrack(wave)[0], f.s->tm()), 4, 1e-6); CHECK(!jx::at(jx::at(track(wave), "extra"), "frozen").is_object()); f.d->undo(); f.s->freeze(q(wave), false); pump(); speed({{{"qn", 0.0}, {"bpm", 120.0}}}); }

  where = "round 17, D5";
  { const std::string box = add("track.addFolder", "Box"), print = add("track.addAudio", "Print"); f.d->edit("in", [&](json& p) { ops::moveTrack(p, wave, "", box); ops::moveTrack(p, print, "", ""); ops::setInput(*Doc::track(p, print), "ch:" + q(box)); }); const json was = f.d->p(); f.c->select({q(wave), q(print)}, {}); said.clear(); f.run("track.packFolder"); CHECK(f.d->p() == was && said.size() == 1); f.c->select({q(wave)}, {}); f.run("track.packFolder"); CHECK(f.d->p() != was && !mix::inLoop(f.d->p(), wave)); }

  where = "round 17, D8";  // chords on the beats, of what is heard, and only where the parts are
  { auto fill = [&](const char* name, std::vector<std::pair<double, std::vector<int>>> l) { f.d->edit("n", [&](json& p) { for (json& c : Doc::track(p, keys)->at("clips")) if (c["name"] == name) { json n = json::array(); int k = 0; for (auto& [at, ps] : l) for (int x : ps) n.push_back({{"id", std::string(name) + std::to_string(k++)}, {"pitch", x}, {"velocity", 90}, {"startQn", at}, {"lengthQn", 1.0}}); ops::midiOf(p, *ops::activeTake(c))->at("notes") = n; } }); };
    json quiet = note(4, 4, "quiet"); quiet["mute"] = true; put(keys, {note(.5, 3.5, "one"), quiet, note(12, 4, "two")}); fill("one", {{1.5, {60, 64, 67}}}); fill("quiet", {{0, {62, 65, 69}}}); fill("two", {{0, {60, 64, 67}}}); f.d->edit("c", [](json& p) { p["chords"] = {{{"id", "g"}, {"text", "G"}, {"position", 8.0}, {"timeBase", "BEATS"}}, {{"id", "x"}, {"text", "E"}, {"position", 13.0}, {"timeBase", "BEATS"}}}; });
    f.c->select({q(keys)}, {id(keys, "one"), id(keys, "quiet"), id(keys, "two")}); f.run("chords.extract"); std::vector<Two> got; for (const json& e : f.d->p()["chords"]) got.push_back({jx::d(e, "position"), jx::s(e, "text")}); is("chords", got, {{2, "C"}, {8, "G"}, {12, "C"}}); }

  where = "round 17, F49";  // all that is missing, at once
  { QDir().mkpath(dir + "/new/deep/Drums"); QDir().mkpath(dir + "/new/other"); writeAudio(dir + "/new/deep/Drums/Kick.wav", .1, 48000, [](double) { return .3; }); writeAudio(dir + "/new/other/kick.wav", .1, 48000, [](double) { return .3; }); writeAudio(dir + "/new/other/snare.wav", .1, 48000, [](double) { return .3; }); const auto had = f.s->missingMedia().size(); CHECK(had == 0); f.d->edit("gone", [](json& p) { for (auto [id, file] : {std::pair{"g1", "C:\\Songs\\Drums\\Kick.wav"}, {"g2", "/gone/snare.wav"}, {"g3", "/gone/never.wav"}}) p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", file}, {"sampleRate", 48000}, {"channels", 1}, {"durationSec", .1}}); }); CHECK(f.s->missingMedia().size() == 3); const auto n = undos();
    CHECK(f.s->locateMissing(dir + "/new") == 2 && undos() == n + 1); auto path = [&](const char* id) { for (const json& s : f.d->p()["pool"]["sources"]) if (s["id"] == id) return jx::q(s, "path"); return QString(); }; CHECK(path("g1").endsWith("/deep/Drums/Kick.wav") && path("g2").endsWith("/other/snare.wav") && path("g3") == "/gone/never.wav"); CHECK(f.s->missingMedia().size() == 1); CHECK(f.s->locateMissing(dir + "/new") == 0 && undos() == n + 1); f.d->undo(); f.d->undo(); }

  where = "round 17, F50, U49 and U50";  // a window for the chain, its settings and its default
  { auto slots_ = [&]() -> const json& { return track(wave)["fx"]["slots"]; }; std::string one, two, eq; f.d->edit("fx", [&](json& p) { one = mix::addInsert(p, wave, "sonora.comp", "Compressor", false); eq = mix::addInsert(p, wave, "sonora.eq8", "EQ", false); two = mix::addInsert(p, wave, "sonora.comp", "Compressor", false); }); const auto& ps = ui::pluginParams("sonora.comp"); const ui::Param knob = ps[0]; const double odd = knob.min + (knob.max - knob.min) * .37; f.d->edit("k", [&](json& p) { ui::setFxParam(*mix::slot(*Doc::track(p, wave), one), knob, odd); });
    emit f.c->openPlugin(q(wave), q(one)); pump(80); auto window = [&] { QList<QWidget*> l; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) l << w; CHECK(l.size() == 1); return l[0]; }; QPointer<QWidget> top = window()->window(); shot(top, "r17_window"); auto tab = [&](const std::string& id) { auto* b = window()->findChild<QToolButton*>("chain." + q(id)); CHECK(b); return b; }; CHECK(tab(one)->isChecked() && !tab(two)->isChecked()); auto* more = window()->findChild<QToolButton*>("more"); CHECK(more); auto item = [&](const char* id) { QMenu* m = window()->findChild<QToolButton*>("more")->menu(); emit m->aboutToShow(); auto* a = m->findChild<QAction*>(id); CHECK(a); return a; };
    CHECK(!item("plugin.settings.paste")->isEnabled()); item("plugin.settings.copy")->trigger(); tab(eq)->click(); pump(80); CHECK(window()->window() == top && tab(eq)->isChecked() && top->windowTitle().endsWith("EQ")); CHECK(!item("plugin.settings.paste")->isEnabled()); tab(two)->click(); pump(80); const auto n = undos(); item("plugin.settings.paste")->trigger(); CHECK(undos() == n + 1); NEAR(ui::fxParam(*mix::slot(*Doc::track(f.d->p(), wave), two), knob), odd, 1e-9);
    CHECK(!item("plugin.preset.clearDefault")->isEnabled()); item("plugin.preset.default")->trigger(); CHECK(item("plugin.preset.clearDefault")->isEnabled()); std::string fresh; f.d->edit("new", [&](json& p) { fresh = mix::addInsert(p, keys, "sonora.comp", "Compressor", false); }); NEAR(ui::fxParam(*mix::slot(*Doc::track(f.d->p(), keys), fresh), knob), odd, 1e-9); f.s->addPlugin("sonora.comp", "Compressor", false, "BUILTIN", q(keys)); NEAR(ui::fxParam(track(keys)["fx"]["slots"].back(), knob), odd, 1e-9); item("plugin.preset.clearDefault")->trigger(); f.s->addPlugin("sonora.comp", "Compressor", false, "BUILTIN", q(keys)); NEAR(ui::fxParam(track(keys)["fx"]["slots"].back(), knob), knob.def, 1e-9); NEAR(ui::fxParam(slots_()[0], knob), odd, 1e-9); f.d->edit("rm", [&](json& p) { mix::removeInsert(p, wave, two); }); pump(80); CHECK(!top || !top->isVisible()); }

  where = "round 17, U51";
  { auto* tree = f.w.findChild<QTreeWidget*>("effects"); CHECK(tree); auto listed = [&](const char* id) { int n = 0; for (QTreeWidgetItemIterator i(tree); *i; ++i) n += (*i)->data(0, Qt::UserRole).toString().contains(QString("\"%1\"").arg(id)); return n; }; auto pick = [&](const char* id, const char* what) { QTreeWidgetItem* at = nullptr; for (QTreeWidgetItemIterator i(tree); *i; ++i) if (!id || (*i)->data(0, Qt::UserRole).toString().contains(QString("\"%1\"").arg(id))) at = *i; CHECK(at); if (at->parent()) at->parent()->setExpanded(true); tree->scrollToItem(at); emit tree->customContextMenuRequested(tree->visualItemRect(at).center()); QMenu* m = nullptr; for (QMenu* x : f.w.findChildren<QMenu*>("pluginMenu")) if (x->isVisible()) m = x; CHECK(m); for (QAction* a : m->actions()) if (a->text() == what) { a->trigger(); m->close(); pump(40); return; } CHECK(false); };
    emit f.c->showPanel("browser", true); pump(60); const int was = listed("sonora.gate"); CHECK(was > 0); pick("sonora.gate", "Hide"); CHECK(listed("sonora.gate") == 0); for (const auto& i : ui::pluginList(f.c)) CHECK(i.id != "sonora.gate"); pick("sonora.eq8", "Show hidden"); CHECK(listed("sonora.gate") > 0); pick("sonora.gate", "Hide"); pick("sonora.eq8", "Show hidden"); CHECK(listed("sonora.gate") == was && ui::hiddenPlugins().isEmpty()); }

  where = "round 17, F51";  // a count, and then silence
  { put(wave, {}); put(keys, {}); f.d->edit("m", [](json& p) { p["transport"]["metronome"] = true; p["transport"]["countInBars"] = 1; }); f.run("transport.metronomeSetup"); pump(40); auto* box = f.w.findChild<QCheckBox*>("clickCountInOnly"); CHECK(box && !box->isChecked()); auto take = [&] { f.c->engine->flush(); pump(60); f.d->edit("arm", [&](json& p) { (*Doc::track(p, wave))["recArm"] = true; }); f.s->setCursor(0); f.run("transport.record"); const auto v = roll(330); f.run("transport.stop"); roll(8); pump(300); put(wave, {}); const size_t bar = 96000; std::vector<float> a(v.begin(), v.begin() + bar - 4800), b(v.begin() + bar + 14400, v.end()); return std::pair{peak(a), peak(b)}; }; auto x = take(); std::fprintf(stderr, "count %g then %g\n", x.first, x.second); CHECK(x.first > .05 && x.second > .05); box->setChecked(true); CHECK(!f.w.findChild<QCheckBox*>("clickInPlayback")->isEnabled()); x = take(); std::fprintf(stderr, "count %g then %g\n", x.first, x.second); CHECK(x.first > .05 && x.second < 1e-4); }

  where = "round 17, D9";
  { emit f.c->showPanel("mixer", true); pump(80); flat("loud", 1); put(wave, {part("loud", 0, 2)}); f.d->edit("hot", [&](json& p) { json& t = *Doc::track(p, wave); t["trim"] = 4.0; t["recArm"] = false; p["transport"]["metronome"] = false; }); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); for (int k = 0; k < 8; ++k) { roll(4); pump(30); } f.run("transport.stop"); roll(8); pump(100); CHECK(f.w.findChild<QToolButton*>("overs")->text() == "1 clip"); f.d->undo(); CHECK(f.w.findChild<QToolButton*>("overs")->text() == "1 clip"); f.d->reset(emptyProject()); pump(80); CHECK(f.w.findChild<QToolButton*>("overs")->text() == "0 clips"); }
}

void testRound18(const QString& dir) {
  where = "round 18";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  where = "round 18, F52";  // a sampler with a sound in it, and a pad with one of its own
  { writeAudio(dir + "/snd.wav", 2, 48000, [](double x) { return .5 * std::sin(x * 2 * M_PI * 440); });
    QFile z(dir + "/kit.sfz"); CHECK(z.open(QIODevice::WriteOnly)); z.write("<region> sample=snd.wav key=60"); z.close();
    QFile no(dir + "/broken.sfz"); CHECK(no.open(QIODevice::WriteOnly)); no.write("nothing"); no.close();
    f.d->edit("s", [&](json& p) { mix::setInstrument(p, keys, "sonora.sampler", "Sampler"); }); hit(keys, 60); CHECK(peak(play(60)) < 1e-6);
    emit f.c->openPlugin(q(keys), q(fxOf(keys))); pump(80); auto* name = window()->findChild<QLabel*>("sound"); CHECK(name && name->text().startsWith("No sound") && !window()->findChild<QToolButton*>("unloadSound")->isEnabled());
    drop({20, 20}, dir + "/snd.wav");
    CHECK(name->text() == "snd"); shot(window()->window(), "r18_sampler"); CHECK(peak(play(60)) > .1); f.d->undo(); CHECK(peak(play(60)) < 1e-6 && name->text().startsWith("No sound")); f.d->redo(); CHECK(peak(play(60)) > .1);
    const std::string media = *ops::mediaOf(track(keys)["fx"]).begin(); f.run("pool.removeUnused"); CHECK(f.s->source(media)); CHECK(f.s->missingMedia().empty());
    QString err; CHECK(f.w.session()->saveTemplate("r18", &err)); { const json tpl = shell::Session::templateProject("user:r18"); CHECK(tpl["pool"]["sources"].size() == 1 && tpl["pool"]["sources"][0]["id"] == media && QFile::exists(jx::q(tpl["pool"]["sources"][0], "path"))); } QFile::remove(shell::Session::userTemplateFile("r18"));
    { json other = emptyProject(); ops::ImportWhat w; w.tracks = {q(keys)}; ops::importTracks(other, f.d->p(), w); const auto got = ops::mediaOf(other["tracks"][0]["fx"]); CHECK(got.size() == 1 && other["pool"]["sources"].size() == 1 && other["pool"]["sources"][0]["id"] == *got.begin()); }
    f.s->loadSound(q(keys), q(fxOf(keys)), 0, dir + "/kit.sfz"); wait(); CHECK(peak(play(60)) > .1); hit(keys, 61); CHECK(peak(play(60)) < 1e-6);
    said.clear(); { const json was = f.d->p(); f.s->loadSound(q(keys), q(fxOf(keys)), 0, dir + "/broken.sfz"); wait(); CHECK(f.d->p() == was && said.size() == 1); }
    window()->findChild<QToolButton*>("unloadSound")->click(); hit(keys, 60); CHECK(peak(play(60)) < 1e-6); closeAll();
    writeAudio(dir + "/flat.wav", 1, 48000, [](double) { return .25; }); f.d->edit("d", [&](json& p) { mix::setInstrument(p, keys, "sonora.drums", "Drums"); }); hit(keys, 38); const auto plain = play(60);
    emit f.c->openPlugin(q(keys), q(fxOf(keys))); pump(80); { auto* tab = window()->findChild<QToolButton*>("tab.P3"); CHECK(tab); drop(tab->mapTo(window(), tab->rect().center()), dir + "/flat.wav"); }
    CHECK(window()->findChild<QLabel*>("sound")->text() == "Pad 3: flat"); shot(window()->window(), "r18_pads"); const auto own = play(60); auto mean = [](const std::vector<float>& v) { double s = 0; for (float x : v) s += x; return std::abs(s / double(v.size())); }; std::fprintf(stderr, "mean %g then %g\n", mean(plain), mean(own)); CHECK(mean(own) > .02 && mean(plain) < .005);
    window()->findChild<QToolButton*>("unloadSound")->click(); CHECK(mean(play(60)) < .005); f.d->undo(); CHECK(mean(play(60)) > .02);
    CHECK(f.w.session()->save(dir + "/pads.tram", &err)); CHECK(f.w.openPath(dir + "/pads.tram")); pump(80); CHECK(mean(play(60)) > .02); closeAll(); }

  where = "round 18, F53";  // hits painted in one go
  { put(keys, {note(0, 8, "n")}); f.c->gridQn = .25; emit f.c->showPanel("editor", true); emit f.c->openEditor(id(keys, "n")); pump(80); f.run("editor.view.drums"); f.run("editor.tool.draw"); pump(60); ed::View* nv = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (auto* x = dynamic_cast<ed::View*>(w); x && w->isVisible()) nv = x; CHECK(nv);
    auto starts = [&](int pitch) { std::vector<double> o; for (const json& n : notes()) if (n["pitch"] == pitch) o.push_back(n["startQn"]); std::sort(o.begin(), o.end()); return o; }; const auto n = undos();
    press(nv, nv->pointAt(1.1, 42)); for (double x : {1.3, 1.8, 2.6}) move(nv, nv->pointAt(x, 42)); move(nv, nv->pointAt(2.1, 38)); release(nv, nv->pointAt(2.1, 38)); same("painted", starts(42), {1, 1.25, 1.5, 1.75, 2}); CHECK(starts(38).empty() && undos() == n + 1);
    press(nv, nv->pointAt(2.6, 42)); move(nv, nv->pointAt(.6, 42)); release(nv, nv->pointAt(.6, 42)); same("back", starts(42), {.5, .75, 1, 1.25, 1.5, 1.75, 2, 2.25, 2.5}); f.d->undo(); f.d->undo(); CHECK(starts(42).empty()); shot(&f.w, "r18_drums");
    f.run("editor.tool.select"); f.c->gridQn = 1; }

  where = "round 18, F54";
  { f.d->edit("map", [&](json& p) { p["drumMaps"] = json::array({json{{"id", "drm_1"}, {"name", "My kit"}, {"entries", json::array({json{{"note", 42}, {"name", "Hat"}, {"mute", true}}})}}}); (*Doc::track(p, keys))["drumMapId"] = "drm_1"; }); json other = emptyProject(); ops::ImportWhat w; w.tracks = {q(keys)}; ops::importTracks(other, f.d->p(), w); CHECK(other["drumMaps"].size() == 1 && other["drumMaps"][0]["name"] == "My kit" && other["tracks"][0]["drumMapId"] == other["drumMaps"][0]["id"] && other["drumMaps"][0]["id"] != "drm_1");
    ed::View* nv = nullptr; for (QWidget* x : f.w.findChildren<QWidget*>()) if (auto* y = dynamic_cast<ed::View*>(x); y && x->isVisible()) nv = y; CHECK(nv);
    auto menu = [&](const QString& what) { const QPointF at(20, nv->pointAt(0, 42).y()); QMouseEvent e(QEvent::MouseButtonPress, at, nv->mapToGlobal(at), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(nv, &e); pump(40); QMenu* top = nullptr; for (QMenu* m : nv->findChildren<QMenu*>()) if (m->isVisible()) top = m; CHECK(top); QAction* got = nullptr; for (QMenu* m : top->findChildren<QMenu*>()) for (QAction* a : m->actions()) if (a->text() == what) got = a; if (got) got->trigger(); top->close(); pump(60); return got != nullptr; };
    CHECK(menu("Store map...")); { QInputDialog* d = nullptr; for (auto* x : nv->findChildren<QInputDialog*>()) if (x->isVisible()) d = x; CHECK(d); d->setTextValue("Kept"); d->accept(); pump(40); } f.d->edit("none", [&](json& p) { p["drumMaps"] = json::array(); Doc::track(p, keys)->erase("drumMapId"); }); CHECK(menu("Stored: Kept")); CHECK(f.d->p()["drumMaps"].size() == 1 && f.d->p()["drumMaps"][0]["entries"][0]["name"] == "Hat" && !f.d->p()["drumMaps"][0]["entries"][0].contains("mute") && track(keys)["drumMapId"] == f.d->p()["drumMaps"][0]["id"]); CHECK(menu("Kept")); CHECK(!menu("Stored: Kept")); emit f.c->showPanel("editor", false); }

  where = "round 18, U52";
  { std::string one, two; f.d->edit("g", [&](json& p) { one = mix::addGroup(p, {wave}, "Band"); two = mix::addGroup(p, {keys}, "Rhythm"); }); emit f.c->showPanel("inspector", true); f.c->select({q(wave)}, {}); pump(60); auto box = [&] { QComboBox* b = nullptr; for (auto* x : f.w.findChildren<QComboBox*>()) if (x->accessibleName() == "Group" && x->isVisible()) b = x; CHECK(b); return b; }; CHECK(box()->currentText() == "Band" && box()->count() == 3); const auto n = undos(); box()->setCurrentIndex(2); emit box()->activated(2); pump(40); CHECK((track(wave)["groupIds"] == json::array({two})) && undos() == n + 1); emit box()->activated(0); pump(40); CHECK(track(wave)["groupIds"].empty() && box()->currentText() == "None");
    f.d->edit("both", [&](json& p) { (*Doc::track(p, wave))["groupIds"] = {one, two}; }); pump(40); CHECK(box()->currentText() == "Several"); f.d->undo(); }

  where = "round 18, U53";
  { const QKeySequence a = shell::defaultKey(f.c, "file.save"), b = shell::defaultKey(f.c, "file.open"); shell::setKey(f.c, "file.save", b); shell::setKey(f.c, "file.open", a); shell::setKey(f.c, "file.new", {}); const QByteArray file = shell::keysFile(f.c); shell::resetKeys(f.c); CHECK(f.c->commands["file.save"].key == a); CHECK(!shell::loadKeys(f.c, "{\"keys\": 3}") && !shell::loadKeys(f.c, "x")); shell::setKey(f.c, "file.saveAs", QKeySequence("Ctrl+Alt+F9")); CHECK(shell::loadKeys(f.c, file)); CHECK(f.c->commands["file.save"].key == b && f.c->commands["file.open"].key == a && f.c->commands["file.new"].key.isEmpty() && f.c->commands["file.saveAs"].key == shell::defaultKey(f.c, "file.saveAs"));
    CHECK(shell::keysFile(f.c) == file); shell::applyKeys(f.c); CHECK(f.c->commands["file.save"].key == b); CHECK(shell::keysText(f.c).contains(b.toString(QKeySequence::NativeText))); shell::resetKeys(f.c); auto* d = shell::createKeyEditor(f.s, &f.w); d->show(); pump(60); shot(d, "r18_keys"); CHECK(d->findChild<QPushButton*>("exportKeys") && d->findChild<QPushButton*>("importKeys") && d->findChild<QPushButton*>("textKeys")); delete d; }

  where = "round 18, U54";
  { QStringList l; for (int i = 0; i < 25; ++i) { l << dir + QString("/s%1.tram").arg(i); QFile o(l.last()); CHECK(o.open(QIODevice::WriteOnly)); } const QStringList was = QSettings().value("recent").toStringList(); QSettings().setValue("recent", QStringList{}); shell::Session::remember(l[0]); shell::StartPage page(nullptr); page.refresh(); page.show(); pump(40); auto pins = [&] { QList<QPushButton*> o; for (auto* b : page.findChildren<QPushButton*>("pin")) if (b->isVisible()) o << b; return o; }; CHECK(pins().size() == 1 && pins()[0]->text() == "Pin"); pins()[0]->click(); pump(40); for (int i = 1; i < 25; ++i) shell::Session::remember(l[i]); page.refresh(); pump(40); CHECK(shell::Session::recent().first() == l[0]); CHECK(pins().size() == 10 && pins()[0]->text() == "Unpin"); page.resize(900, 700); pump(40); shot(&page, "r18_start"); pins()[0]->click(); pump(40); CHECK(!shell::Session::recent().contains(l[0]) && shell::Session::pinned().isEmpty()); QSettings().setValue("recent", was); }

  where = "round 18, D1";
  { std::string fx; f.d->edit("c", [&](json& p) { fx = mix::addInsert(p, wave, "sonora.comp", "Compressor", false); }); const ui::Param knob = ui::pluginParams("sonora.comp")[0]; const double odd = knob.min + (knob.max - knob.min) * .37; f.d->edit("k", [&](json& p) { ui::setFxParam(*mix::slot(*Doc::track(p, wave), fx), knob, odd); }); CHECK(ui::setDefaultPreset("sonora.comp", *mix::slot(track(wave), fx), nullptr)); json tpl = shell::Session::templateProject("podcast"); NEAR(ui::fxParam(tpl["tracks"][0]["fx"]["slots"][0], knob), odd, 1e-9); CHECK(ui::setDefaultPreset("sonora.comp", json(), nullptr)); tpl = shell::Session::templateProject("podcast"); NEAR(ui::fxParam(tpl["tracks"][0]["fx"]["slots"][0], knob), knob.def, 1e-9);
    const ui::Param key = ui::pluginParams("sonora.piano")[0]; const double other = key.min + (key.max - key.min) * .23; json piano = {{"id", "x"}, {"pluginId", "sonora.piano"}}; ui::setFxParam(piano, key, other); CHECK(ui::setDefaultPreset("sonora.piano", piano, nullptr)); QFile m(dir + "/one.mid"); CHECK(m.open(QIODevice::WriteOnly)); m.write(QByteArray::fromHex("4d546864000000060000000101e0" "4d54726b0000000d" "00903c64" "8360803c40" "00ff2f00")); m.close(); const size_t had = f.d->p()["tracks"].size(); CHECK(f.w.openPath(dir + "/one.mid")); CHECK(f.d->p()["tracks"].size() == had + 1); NEAR(ui::fxParam(f.d->p()["tracks"].back()["fx"]["slots"][0], key), other, 1e-9); CHECK(ui::setDefaultPreset("sonora.piano", json(), nullptr)); }

  where = "round 18, D2 and D5";
  { f.d->edit("many", [&](json& p) { for (int i = 0; i < 20; ++i) mix::addInsert(p, wave, "sonora.comp", "A compressor with a long name", false); }); const auto slots_ = track(wave)["fx"]["slots"]; closeAll(); emit f.c->openPlugin(q(wave), jx::q(slots_[0], "id")); pump(80); QWidget* top = window()->window(); std::fprintf(stderr, "window at least %d wide\n", top->minimumSizeHint().width()); CHECK(top->minimumSizeHint().width() < 1300);  /* whole names took over 3000; fonts differ between systems */ top->resize(900, 400); pump(40); shot(top, "r18_many"); top->activateWindow(); auto* b = window()->findChild<QToolButton*>("chain." + jx::q(slots_[1], "id")); CHECK(b); b->setFocus(); QKeyEvent d(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier), u(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier); QApplication::sendEvent(b, &d); QApplication::sendEvent(b, &u); pump(80); CHECK(top->focusWidget() && top->focusWidget()->objectName() == "chain." + jx::q(slots_[1], "id")); CHECK(static_cast<QToolButton*>(top->focusWidget())->isChecked()); closeAll(); }

  where = "round 18, D3 and D4";
  { QDir().mkpath(dir + "/far/Media"); QDir().mkpath(dir + "/look/copy"); writeAudio(dir + "/far/Media/lost.wav", .1, 48000, [](double) { return .3; }); auto lose = [&](const char* file) { f.d->edit("gone", [&](json& p) { p["pool"]["sources"].push_back({{"id", "lost"}, {"name", "lost"}, {"path", file}, {"sampleRate", 48000}, {"lengthFrames", 4800}}); }); };
#ifndef Q_OS_WIN
    CHECK(QFile::link(dir + "/far", dir + "/look/Audio")); CHECK(QFile::link(dir + "/look", dir + "/look/round")); lose("/gone/Media/lost.wav"); CHECK(f.s->locateMissing(dir + "/look") == 1 && f.s->missingMedia().empty()); f.d->undo(); f.d->undo();
#endif
    writeAudio(dir + "/look/copy/lost.wav", .1, 48000, [](double) { return .3; }); QFile shut(dir + "/far/Media/lost.wav"); shut.setPermissions(QFileDevice::Permissions{}); lose("/gone/Media/lost.wav"); if (!QFileInfo(shut).isReadable()) { CHECK(f.s->locateMissing(dir + "/look") == 1); CHECK(jx::q(*f.s->source("lost"), "path").endsWith("/copy/lost.wav")); f.d->undo(); f.d->edit("shut", [&](json& p) { for (json& x : p["pool"]["sources"]) if (x["id"] == "lost") x["path"] = (dir + "/far/Media/lost.wav").toStdString(); }); CHECK(f.s->missingMedia().size() == 1); } shut.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner); }
}

// Two keyboards and a synthesizer that nobody has plugged in.
struct FakeMidi : sonora::IMidiDriver {
  static inline std::mutex mx; static inline std::vector<std::pair<std::string, std::vector<uint8_t>>> sent; static inline InputFn in; static inline QStringList opened; static inline std::vector<int64_t> when;
  std::vector<sonora::MidiPortInfo> listPorts() override { return {{"in:Keys", "Keys", true, false}, {"in:Pads & co", "Pads & co", true, false}, {"out:Synth", "Synth", false, true}, {"in:OpenStudio out", "OpenStudio out", true, false}}; }
  bool openInput(const std::string& id) override { opened << QString::fromStdString(id); return true; }
  bool openOutput(const std::string&) override { return true; }
  void closePort(const std::string&) override {}
  void setInputCallback(InputFn fn) override { in = std::move(fn); }
  bool send(const std::string& id, const uint8_t* d, size_t n, int64_t at) override { std::lock_guard<std::mutex> l(mx); sent.push_back({id, {d, d + n}}); when.push_back(at); return true; }
};
void testRound19(const QString& dir) {
  where = "round 19";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  where = "round 19, D1";
  { std::string pad; f.d->edit("d", [&](json& p) { mix::setInstrument(p, keys, "sonora.drums", "Drums"); }); hit(keys, 36); CHECK(peak(play(60)) > .3);
    f.s->loadSound(q(keys), q(fxOf(keys)), 0, dir + "/one.wav"); wait(); CHECK(peak(play(60)) > .1); emit f.c->openPlugin(q(keys), q(fxOf(keys))); pump(80); auto* name = window()->findChild<QLabel*>("sound"); { auto* tab = window()->findChild<QToolButton*>("tab.P1"); CHECK(tab); tab->click(); pump(); } CHECK(name->text() == "Pad 1: one");
    QString err; CHECK(f.w.session()->save(dir + "/gone.tram", &err)); const std::string media = *ops::mediaOf(track(keys)["fx"]).begin(); const QString file = f.s->absPath(jx::s(*f.s->source(media), "path")); closeAll(); CHECK(QFile::rename(file, file + ".away"));
    Fix g; g.w.resize(1200, 800); g.w.show(); CHECK(g.w.openPath(dir + "/gone.tram")); pump(80); auto& e2 = g.c->engine->engine(); e2.setOfflineMode(true); auto listen = [&] { std::vector<float> got; g.c->engine->flush(); g.s->setCursor(0); g.run("transport.play"); for (int i = 0; i < 80; ++i) { std::fill(l.begin(), l.end(), 0.f); e2.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); if (i % 40 == 39) pump(40); } g.run("transport.stop"); e2.processBlock(nullptr, 0, out, 2, 512); pump(60); return peak(got); };
    const double none = listen(); std::fprintf(stderr, "missing pad %g\n", none); CHECK(none < 1e-6);
    emit g.c->openPlugin(q(keys), q(fxOf(keys))); pump(80); { QWidget* w = nullptr; for (QWidget* x : g.w.findChildren<QWidget*>("pluginEditor")) if (x->isVisible()) w = x; CHECK(w); w->findChild<QToolButton*>("tab.P1")->click(); pump(); CHECK(w->findChild<QLabel*>("sound")->text() == "Pad 1: one (file missing)"); w->window()->close(); }
    CHECK(QFile::rename(file + ".away", file)); g.d->edit("again", [](json& p) { p["name"] = "x"; }); CHECK(listen() > .1); f.d->edit("none", [&](json& p) { mix::setInstrument(p, keys, "sonora.piano", "Piano"); }); }

  where = "round 19, D2";
  { const QStringList was = QSettings().value("recent").toStringList(), pins = QSettings().value("pinned").toStringList(); auto least = [] { Fix g; g.w.resize(1280, 720); g.w.show(); g.run("file.startPage"); pump(60); return std::pair{g.w.minimumSizeHint().height(), g.w.height()}; };
    const auto few = least(); for (int i = 0; i < 30; ++i) { const QString n = dir + QString("/pin%1.tram").arg(i); QFile o(n); CHECK(o.open(QIODevice::WriteOnly)); o.close(); shell::Session::remember(n); shell::Session::pin(n, true); }
    const auto many = least(); std::fprintf(stderr, "least height %d then %d\n", few.first, many.first); CHECK(many.first <= few.first + 2 && many.second == few.second); for (int i = 0; i < 30; ++i) shell::Session::pin(dir + QString("/pin%1.tram").arg(i), false); QSettings().setValue("recent", was); (void)pins; }

  where = "round 19, D3";
  { put(keys, {note(.3, 8, "n")}); f.c->gridQn = .25; emit f.c->showPanel("editor", true); emit f.c->openEditor(id(keys, "n")); pump(80); f.run("editor.view.drums"); f.run("editor.tool.draw"); pump(60); ed::View* nv = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (auto* x = dynamic_cast<ed::View*>(w); x && w->isVisible()) nv = x; CHECK(nv);
    auto starts = [&](int pitch) { std::vector<double> o; for (const json& n : notes()) if (n["pitch"] == pitch) o.push_back(double(n["startQn"]) + .3); std::sort(o.begin(), o.end()); return o; };
    press(nv, nv->pointAt(.4, 42)); for (double x : {.6, 1.4}) move(nv, nv->pointAt(x, 42)); release(nv, nv->pointAt(1.4, 42)); same("off the grid", starts(42), {.3, .5, .75, 1, 1.25}); f.d->undo();
    press(nv, nv->pointAt(.6, 42)); move(nv, nv->pointAt(1.4, 42)); release(nv, nv->pointAt(1.4, 42)); same("on the grid", starts(42), {.5, .75, 1, 1.25}); f.d->undo(); f.run("editor.tool.select"); f.c->gridQn = 1;

  where = "round 19, D4";
    CHECK(ui::storePresetLibrary("drum maps", json::array({json{{"name", "R&B kit"}, {"entries", json::array({json{{"note", 42}, {"name", "Hat"}}})}}}), nullptr));
    auto menu = [&](const QString& what) { const QPointF at(20, nv->pointAt(0, 42).y()); QMouseEvent e(QEvent::MouseButtonPress, at, nv->mapToGlobal(at), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(nv, &e); pump(40); QMenu* top = nullptr; for (QMenu* m : nv->findChildren<QMenu*>()) if (m->isVisible()) top = m; CHECK(top); QAction* got = nullptr; int n = 0; for (QMenu* m : top->findChildren<QMenu*>()) for (QAction* a : m->actions()) if (a->text() == what) { got = a; ++n; } if (got) got->trigger(); top->close(); pump(60); return n; };
    for (int i = 0; i < 3; ++i) CHECK(menu("Stored: R&&B kit") == 1); CHECK(f.d->p()["drumMaps"].size() == 1 && track(keys)["drumMapId"] == f.d->p()["drumMaps"][0]["id"]);
    f.d->edit("own", [](json& p) { p["drumMaps"][0]["entries"][0]["name"] = "Mine"; }); CHECK(menu("Stored: R&&B kit") == 1); CHECK(f.d->p()["drumMaps"].size() == 2 && f.d->p()["drumMaps"][0]["entries"][0]["name"] == "Mine"); ui::storePresetLibrary("drum maps", json::array(), nullptr); }

  where = "round 19, U57";
  { json many = json::array(); for (int i = 0; i < 480; ++i) many.push_back({{"id", "s" + std::to_string(i)}, {"pitch", 60 + i % 12}, {"velocity", 90}, {"startQn", i * .5}, {"lengthQn", .5}}); put(keys, {note(0, 240, "Long part")}); f.d->edit("n", [&](json& p) { ops::midiOf(p, *ops::activeTake(Doc::track(p, keys)->at("clips")[0]))->at("notes") = many; });
    emit f.c->openEditor(id(keys, "Long part")); pump(60); auto* b = f.w.findChild<QToolButton*>("editor.score.pdf"); CHECK(b && !b->isVisible()); f.run("editor.view.score"); pump(60); CHECK(b->isVisible()); auto* sv = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("scoreView")); CHECK(sv); const QPointF before = sv->pointAt(1, 62); CHECK(!before.isNull());
    b->click(); pump(60); QFileDialog* d = f.w.findChild<QFileDialog*>(); CHECK(d); d->setDirectory(dir); d->selectFile(dir + "/score.pdf"); emit d->fileSelected(dir + "/score.pdf"); d->close(); QFile pdf(dir + "/score.pdf"); CHECK(pdf.open(QIODevice::ReadOnly)); const QByteArray bytes = pdf.readAll(); const auto pages = bytes.count("/Type /Page\n"); std::fprintf(stderr, "pdf %lld bytes, %lld pages\n", (long long)bytes.size(), (long long)pages); CHECK(bytes.startsWith("%PDF") && pages >= 2 && pages < 12);
    if (const QString to = qEnvironmentVariable("TRAM_SHOTS"); !to.isEmpty()) { QFile::remove(to + "/r19.pdf"); QFile::copy(dir + "/score.pdf", to + "/r19.pdf"); } pump(60); CHECK(sv->pointAt(1, 62) == before); CHECK(!sv->savePdf(dir + "/no/such/folder.pdf").isEmpty()); shot(&f.w, "r19_score"); emit f.c->showPanel("editor", false); }

  where = "round 19, F56";
  { const std::string other = add("track.addAudio", "Other"), bus = add("mixer.add.bus", "Bus"); put(keys, {}); put(wave, {part("one", 0, 4)}); put(other, {part("one", 0, 4)}); auto level = [&] { play(40); const auto v = play(90); return double(v[v.size() / 2]); }; auto solo = [&](const std::string& t, bool on) { f.d->edit("solo", [&](json& p) { (*Doc::track(p, t))["solo"] = on; }); };
    const double all = level(), each = all / 2; CHECK(each > .1); solo(wave, true); NEAR(level(), each, .002); f.run("mixer.solo.dim"); const double low = std::pow(10, -12 / 20.0); NEAR(level(), each * (1 + low), .002);
    f.d->edit("route", [&](json& p) { mix::setOutput(p, other, "TRACK", bus); }); NEAR(level(), each * (1 + low), .002);  // through a bus: turned down once
    f.d->edit("dB", [](json& p) { p["extra"]["mixer"]["dimSoloDb"] = -6; }); NEAR(level(), each * (1 + std::pow(10, -6 / 20.0)), .002);
    f.c->engine->flush(); { const json r = json::parse(eng.render(json{{"startSeconds", 0.0}, {"endSeconds", 1.0}, {"outputPath", (dir + "/dim.wav").toStdString()}, {"settings", {{"source", "MASTER"}, {"format", "WAV"}, {"bitDepth", 24}}}}.dump())); CHECK(r.is_object() && !r.contains("error")); sonora::dsp::WavData x; CHECK(sonora::dsp::loadWavFile((dir + "/dim.wav").toStdString(), x)); float m = 0; for (float y : x.data) m = std::max(m, y); NEAR(m, each, .002); }  // an export is not dimmed
    f.run("mixer.solo.dim"); NEAR(level(), each, .002); f.run("mixer.solo.dim"); solo(wave, false); NEAR(level(), all, .002); f.run("mixer.solo.dim"); put(wave, {}); put(other, {}); }

  where = "round 19, F57";
  { MidiLinks* k = f.c->links; auto say = [&](int status, int ch, int d1, int d2, const char* dev = "in:Keys") { json st = f.s->last.is_object() ? f.s->last : json::object(); st["events"] = json::array({json{{"type", "MidiActivity"}, {"deviceId", dev}, {"channel", ch}, {"status", status}, {"d1", d1}, {"d2", d2}}}); emit f.c->engine->polled(st); pump(20); };
    int ran = 0; f.c->add({"test.count", "Test", "Count", {}, [&] { ++ran; }}); f.run("tools.keys"); pump(60); auto* table = f.w.findChild<QTableWidget*>("keyTable"); CHECK(table); auto row = [&] { for (int r = 0; r < table->rowCount(); ++r) if (table->item(r, 0)->data(Qt::UserRole) == "test.count") return r; CHECK(false); return 0; };
    table->setCurrentCell(row(), 0); auto* learn = f.w.findChild<QPushButton*>("learnMidi"); CHECK(learn); learn->click(); say(0xB0, 0, 20, 0); say(0x90, 0, 60, 90, "keyboard"); CHECK(k->controlOf("test.count").isEmpty()); say(0xB0, 0, 20, 127); CHECK(ran == 0 && k->controlOf("test.count") == "CC 20, channel 1" && table->item(row(), 3)->text() == "CC 20, channel 1"); shot(table->window(), "r19_keys");
    say(0xB0, 0, 20, 127); CHECK(ran == 0); say(0xB0, 0, 20, 0); say(0xB0, 0, 20, 127); say(0xB0, 0, 20, 100); CHECK(ran == 1); say(0xB0, 1, 20, 0); say(0xB0, 1, 20, 127); CHECK(ran == 1); say(0xB0, 0, 20, 0);
    table->setCurrentCell(row(), 0); learn->click(); say(0x90, 9, 36, 80); CHECK(k->controlOf("test.count") == "Note 36, channel 10"); say(0x80, 9, 36, 0); say(0x90, 9, 36, 80); CHECK(ran == 2); say(0xB0, 0, 20, 127); CHECK(ran == 2);
    { AppContext bare(f.d, f.c->engine); MidiLinks again(&bare); CHECK(again.controlOf("test.count") == "Note 36, channel 10"); }
    table->setCurrentCell(row(), 0); learn->click(); table->window()->close(); pump(); say(0xB0, 0, 21, 0); say(0xB0, 0, 21, 127); CHECK(k->controlOf("test.count") == "Note 36, channel 10"); k->forget("test.count"); say(0x80, 9, 36, 0); say(0x90, 9, 36, 80); CHECK(ran == 2 && QSettings().value("midiCommands").toMap().isEmpty());

  where = "round 19, U56";
    auto* light = f.w.findChild<QWidget*>("midiLight"); CHECK(light && light->isVisible()); QElapsedTimer w; w.start(); while (w.elapsed() < 300) pump(20); const QImage dark = light->grab().toImage(); say(0x90, 2, 60, 100); CHECK(light->grab().toImage() != dark && light->accessibleDescription() == "Last MIDI: note 60, velocity 100, channel 3, from Keys"); shot(&f.w, "r19_light"); w.restart(); while (w.elapsed() < 300) pump(20); CHECK(light->grab().toImage() == dark); say(0xF8, 0, 0, 0); say(0x80, 2, 60, 0); CHECK(light->grab().toImage() == dark); }

  where = "round 19, U55";
  { f.d->edit("arm", [&](json& p) { mix::setInstrument(p, keys, "sonora.piano", "Piano"); (*Doc::track(p, keys))["monitor"] = "ON"; }); f.c->links->inputs = {{"Computer keyboard", "keyboard"}, {"Keys", "in:Keys"}}; auto names = [&] { QStringList o; for (const auto& [n, c] : f.s->inputChoices("INSTRUMENT", keys)) o << n; return o; }; CHECK(names() == QStringList({"None", "All MIDI inputs", "Computer keyboard", "Keys"}));
    auto heard = [&](int ch) { f.c->engine->flush(); roll(4); f.c->engine->command({{"op", "midiInput"}, {"status", 0x90 | ch}, {"d1", 60}, {"d2", 120}}); const double v = peak(roll(20)); f.c->engine->command({{"op", "midiInput"}, {"status", 0x80 | ch}, {"d1", 60}, {"d2", 0}}); roll(200); return v > 1e-3; };
    auto input = [&](const char* code, int ch) { f.d->edit("in", [&](json& p) { ops::setInput(*Doc::track(p, keys), code); ops::setMidiChannel(*Doc::track(p, keys), ch); }); };
    input("MIDI_ALL", 0); CHECK(heard(0) && heard(4)); input("midi:in:Keys", 0); CHECK(!heard(0)); input("midi:keyboard", 0); CHECK(heard(0) && heard(4)); input("midi:keyboard", 5); CHECK(!heard(0) && heard(4)); input("MIDI_ALL", 5); CHECK(!heard(0) && heard(4));
    f.d->edit("keep", [&](json& p) { ops::setInput(*Doc::track(p, keys), "midi:in:Gone"); }); CHECK(track(keys)["input"]["midiChannel"] == 5 && ops::inputCode(track(keys)) == "midi:in:Gone" && names().last() == "Gone (not connected)"); f.d->edit("off", [&](json& p) { ops::setInput(*Doc::track(p, keys), "NONE"); ops::setMidiChannel(*Doc::track(p, keys), 3); }); CHECK(track(keys)["input"] == json({{"kind", "NONE"}})); }

  where = "round 19, F55";  // with ports that are only pretended
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); { Fix g; g.w.resize(1200, 800); g.w.show(); g.run("tools.options"); pump(80); auto* port = g.w.findChild<QComboBox*>("clockPort"); CHECK(port && port->count() == 2 && port->itemText(1) == "Synth"); port->setCurrentIndex(1); QDialog* d = qobject_cast<QDialog*>(port->window()); CHECK(d); for (auto* b : d->findChildren<QCheckBox*>()) if (b->text().contains("time code")) b->setChecked(true); { auto* tabs = d->findChild<QTabWidget*>(); tabs->setCurrentIndex(1); } shot(d, "r19_options"); d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); pump(60); CHECK(QSettings().value("midi/clockPort") == "out:Synth"); }
    Fix g; CHECK(g.c->engine->engine().start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})")); g.c->links->refreshInputs(); CHECK(g.c->links->inputs.size() == 3 && g.c->links->inputs[2].first == "Pads & co" && !FakeMidi::opened.contains("in:OpenStudio out")); g.run("transport.play"); QElapsedTimer t; t.start(); while (t.elapsed() < 1200) pump(20); g.run("transport.stop"); while (t.elapsed() < 1500) pump(20);
    int clock = 0, start = 0, stop = 0, code = 0; { std::lock_guard<std::mutex> l2(FakeMidi::mx); for (const auto& [to, m] : FakeMidi::sent) { CHECK(to == "out:Synth"); clock += m[0] == 0xF8; start += m[0] == 0xFA; stop += m[0] == 0xFC; code += m[0] == 0xF1; } } std::fprintf(stderr, "clock %d start %d stop %d code %d\n", clock, start, stop, code); CHECK(clock > 20 && clock < 100 && start == 1 && stop == 1 && code > 40);
    g.c->engine->engine().stop(); for (const char* k : {"midi/clockPort", "midi/clock", "midi/mtc", "midi/fps"}) QSettings().remove(k); sonora::DriverRegistry::midi() = real; }
}
// The engine alone, with a steady level on each input.
struct Steady {
  sonora::Engine e; float level[8] = {}; std::vector<float> out[4];
  Steady() { e.prepare(48000, 512, 8, 4); e.setOfflineMode(true); }
  static json track(const char* id, int hw = -1, const char* kind = "AUDIO") { json t = {{"id", id}, {"name", id}, {"kind", kind}, {"channels", 2}}; if (hw >= 0) { t["input"] = {{"kind", "AUDIO_HW"}, {"hw", {{"start", hw}, {"count", 2}}}}; t["monitor"] = "ON"; } return t; }
  static json send(const char* to, const char* point) { return {{"id", std::string("s") + to}, {"targetTrackId", to}, {"level", 1.0}, {"point", point}}; }
  static json session(const std::vector<json>& tracks, bool dim = false) { json p = {{"master", {{"id", "master"}, {"kind", "MASTER"}, {"name", "Main"}}}}; p["tracks"] = json::array(); for (const json& t : tracks) p["tracks"].push_back(t); if (dim) p["extra"]["mixer"]["dimSolo"] = true; return p; }
  void load(const json& p) { std::string err; CHECK(e.loadProjectJson(p.dump(), &err)); }
  void run(int blocks = 60) {
    std::vector<float> in(8 * 512), o(4 * 512); const float* ip[8]; float* op[4];
    for (int c = 0; c < 8; ++c) { ip[c] = &in[c * 512]; std::fill_n(&in[c * 512], 512, level[c]); }
    for (int c = 0; c < 4; ++c) { op[c] = &o[c * 512]; out[c].clear(); }
    for (int b = 0; b < blocks; ++b) { e.processBlock(ip, 8, op, 4, 512); for (int c = 0; c < 4; ++c) out[c].insert(out[c].end(), op[c], op[c] + 512); }
  }
  double last(int c = 0) const { return out[c].back(); }
  double peak(int c = 0) const { float m = 0; for (float x : out[c]) m = std::max(m, std::abs(x)); return m; }
};
void testRound20(const QString& dir) {
  where = "round 20";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  where = "round 20, D1";  // what solo cuts does not come back through a send before the fader
  for (const char* point : {"PRE_FX", "PRE_FADER", "POST_FADER"}) {
    json a = Steady::track("A", 0), b = Steady::track("B", 2), fx = Steady::track("R", -1, "BUS"); a["sends"] = json::array({Steady::send("R", point)}); b["sends"] = json::array({Steady::send("R", "POST_FADER")});
    Steady s; s.level[0] = .4f; s.load(Steady::session({a, b, fx})); s.run(); CHECK(s.last() > .5); b["solo"] = true; s.load(Steady::session({a, b, fx})); s.run(); if (s.last() > 1e-4) std::fprintf(stderr, "%s: %g\n", point, s.last()); CHECK(s.last() < 1e-4);
    Steady first; first.level[0] = .4f; first.load(Steady::session({a, b, fx})); first.run(4); if (first.peak() > 1e-4 && std::strcmp(point, "POST_FADER")) { std::fprintf(stderr, "%s at the start: %g\n", point, first.peak()); CHECK(false); }
    b["solo"] = false; s.load(Steady::session({a, b, fx})); s.run(); CHECK(s.last() > .5); }
  where = "round 20, D2";  // the headphones do not follow the solo of the console
  { json a = Steady::track("A", 0), b = Steady::track("B", 2), cue = Steady::track("Q", -1, "BUS"); cue["extra"]["cue"] = true; cue["output"] = {{"kind", "HARDWARE"}, {"hw", {{"start", 2}, {"count", 2}}}}; a["sends"] = json::array({Steady::send("Q", "PRE_FADER")});
    Steady s; s.level[0] = .4f; s.load(Steady::session({a, b, cue})); s.run(); const double before = s.last(2); CHECK(before > .3); b["solo"] = true;
    for (bool on : {false, true}) { s.load(Steady::session({a, b, cue}, on)); s.run(); std::fprintf(stderr, "cue %g, was %g; main %g\n", s.last(2), before, s.last()); CHECK(std::abs(s.last(2) - before) < 1e-4 && s.last() < .15); }
    b["sends"] = json::array({Steady::send("Q", "PRE_FADER")}); s.load(Steady::session({a, b, cue}, true)); s.run(); CHECK(std::abs(s.last(2) - before) < 1e-4); }
  where = "round 20, D8";
  { json a = Steady::track("A", 0), b = Steady::track("B", 2), v = Steady::track("V", -1, "VCA"), over = Steady::track("W", -1, "VCA"); a["vcaIds"] = json::array({"V"}); v["vcaIds"] = json::array({"W"});
    Steady s; s.level[0] = .4f; s.level[2] = .2f; s.load(Steady::session({a, b, v, over})); s.run(); const double both = s.last(); v["solo"] = true; s.load(Steady::session({a, b, v, over})); s.run(); const double one = s.last(); CHECK(one > .3 && one < both - .1);
    v["solo"] = false; over["solo"] = true; s.load(Steady::session({a, b, v, over})); s.run(); CHECK(std::abs(s.last() - one) < 1e-4); a["vcaIds"] = json::array(); s.load(Steady::session({a, b, v, over})); s.run(); CHECK(std::abs(s.last() - both) < 1e-4); }
  where = "round 20, D10";
  { json a = Steady::track("A", 0), b = Steady::track("B", 2); b["solo"] = true; Steady s; s.level[0] = .4f; s.load(Steady::session({a, b})); s.run(); CHECK(s.last() < 1e-4); s.load(Steady::session({a, b}, true)); s.run(); std::fprintf(stderr, "bump: %g, ends at %g\n", s.peak(), s.last()); CHECK(s.last() > .05 && s.peak() < s.last() * 1.02); }

  where = "round 20, D3, D6, D7";
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}});
    sonora::Engine e; e.loadProjectJson(R"({"tracks":[],"master":{"id":"master","kind":"MASTER"}})"); e.command(R"({"op":"setMidiClock","port":"out:Synth","enabled":true,"mtc":true,"fps":30})"); CHECK(e.start(R"({"driver":"null","sampleRate":48000,"bufferFrames":512})"));
    auto ms = [](int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); };
    using Sent = std::vector<std::pair<std::vector<uint8_t>, int64_t>>;
    auto heard = [&](double qn, int time) { e.seekQn(qn); ms(150); { std::lock_guard<std::mutex> l2(FakeMidi::mx); FakeMidi::sent.clear(); FakeMidi::when.clear(); } e.play(); ms(time); e.pause(); ms(150); Sent v; std::lock_guard<std::mutex> l2(FakeMidi::mx); for (size_t i = 0; i < FakeMidi::sent.size(); ++i) v.push_back({FakeMidi::sent[i].second, FakeMidi::when[i]}); return v; };
    // The times are those of the clock on the wall: a busy machine may spoil one measure, a fault spoils them all.
    e.setLoop(0, .5, true); for (int go = 0;; ++go) { std::vector<int64_t> at; for (const auto& [m, t] : heard(0, 4000)) if (m[0] == 0xF8) at.push_back(t); CHECK(at.size() > 100); const double due = double(at.back() - at.front()) / 1e9 * 48; std::fprintf(stderr, "loop: %zu clocks, %.1f due\n", at.size() - 1, due); const bool good = std::abs(double(at.size() - 1) - due) < 2.5; CHECK(good || go < 4); if (good) break; }
    e.setLoop(0, .5, false);
    for (int go = 0;; ++go) { int spp = -1; int64_t start = 0, first = 0; for (const auto& [m, t] : heard(1.1, 400)) { if (m[0] == 0xF2) spp = m[1] | m[2] << 7; if (m[0] == 0xFB) start = t; if (m[0] == 0xF8 && !first) first = t; } const double wait = double(first - start) / 1e9; std::fprintf(stderr, "position %d, first clock after %g s\n", spp, wait); CHECK(spp == 5); const bool good = wait > .06 && wait < .09; CHECK(good || go < 4); if (good) break; }
    for (double at : {10 + 7. / 120, 10 + 6. / 120, 10.}) { int n[8] = {}, have = 0, codes = 0, piece = -1; double prev = -1; for (const auto& [m, t] : heard(at * 2, 1200)) if (m[0] == 0xF1) { const int k = m[1] >> 4; CHECK(piece < 0 ? k == 0 : k == (piece + 1) % 8); piece = k; n[k] = m[1] & 15; have |= 1 << k; if (k < 7 || have != 255) continue;
        const double sec = (n[4] | n[5] << 4) * 60 + (n[2] | n[3] << 4) + (n[0] | n[1] << 4) / 30.; CHECK(prev < 0 ? sec >= at - 1e-6 && sec < at + 1 / 30. + 1e-6 : std::abs(sec - prev - 2 / 30.) < 1e-6); CHECK(n[7] >> 1 == 3); prev = sec; ++codes; have = 0; } CHECK(codes > 10); }
    e.stop(); sonora::DriverRegistry::midi() = real; }

  where = "round 20, D4";
  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto open = [&](json c) { put(keys, {c}); emit f.c->openEditor(q(jx::s(track(keys)["clips"][0], "id"))); pump(80); f.run("editor.view.score"); pump(80); auto* v = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("scoreView")); CHECK(v); return v; };
  { json c = note(0, 160, "Changes"); for (int i = 0; i < 160; ++i) c["takes"][0]["source"]["midi"]["notes"].push_back(tune(i, 1, 66)); auto* sv = open(c); auto gap = [&](double a, double b) { return sv->pointAt(b, 66).x() - sv->pointAt(a, 66).x(); }; const double plain = gap(3, 4) / gap(2, 3);
    f.d->edit("key", [&](json& p) { p["keyEvents"] = json::array({json{{"position", 0.0}, {"root", 0}, {"scale", "major"}}, json{{"position", 4.0}, {"root", 7}, {"scale", "major"}}, json{{"position", 12.0}, {"root", 0}, {"scale", "major"}}}); }); pump(60); sv->grab(); const double keyed = gap(3, 4) / gap(2, 3); std::fprintf(stderr, "room at the key: %g, was %g\n", keyed, plain); CHECK(keyed > plain + .15 && gap(11, 12) / gap(10, 11) > plain + .15); shot(&f.w, "r20_key");
    int second = 0; for (int i = 4; i < 160; i += 4) if (sv->pointAt(i, 66).y() > sv->pointAt(0, 66).y() + 20) { second = i; break; } CHECK(second > 0); const double x0 = sv->pointAt(second, 66).x();
    f.d->edit("metre", [&](json& p) { ops::editTempo(p, [&](json& t) { t["timeSigs"] = json::array({json{{"bar", 0}, {"num", 4}, {"den", 4}}, json{{"bar", second / 4}, {"num", 3}, {"den", 4}}}); }); }); pump(60); sv->grab(); shot(&f.w, "r20_metre"); std::fprintf(stderr, "line two from bar %d: %g, was %g\n", second / 4 + 1, sv->pointAt(second, 66).x(), x0); CHECK(sv->pointAt(second, 66).x() > x0 + 10); f.d->undo(); f.d->undo(); }
  where = "round 20, D5";
  { json c = note(0, 4, "Riff"); for (int i = 0; i < 4; ++i) c["takes"][0]["source"]["midi"]["notes"].push_back(tune(i, 1, 60 + i)); c["loopSource"] = true; c["length"] = 14; auto* sv = open(c); for (int i = 0; i < 14; ++i) CHECK(!sv->pointAt(i, 60 + i % 4).isNull()); shot(&f.w, "r20_loop"); const json m = c["takes"][0]["source"]["midi"]; CHECK(ed::engrave(f.d->p(), m, 0, 0, 14, 4).measures.size() == 4 && ed::engrave(f.d->p(), m, 0, 0, 14).measures[1].staff[0].size() == 1); emit f.c->showPanel("editor", false); }
  where = "round 20, F58";
  { json c = note(0, 16, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, 8, 60)); put(keys, {c}); f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); }); f.c->engine->flush();
    auto from = [&](double at) { f.s->setCursor(at); f.run("transport.play"); auto v = roll(60); return peak(v); }; auto halt = [&] { f.run("transport.stop"); auto v = roll(200); pump(60); return v; };
    CHECK(from(4) > .02); { f.d->edit("name", [&](json& p) { (*Doc::track(p, keys))["name"] = "Still"; }); f.c->engine->flush(); CHECK(peak(roll(40)) > .02); } { roll(180); CHECK(peak(roll(20)) < .01); } halt();
    CHECK(from(4) > .02); { put(keys, {}); f.c->engine->flush(); put(keys, {c}); } halt(); CHECK(from(9) < 1e-3); halt();
    f.c->engine->command({{"op", "setChase"}, {"enabled", false}}); CHECK(from(4) < 1e-3); halt(); f.c->engine->command({{"op", "setChase"}, {"enabled", true}});
    json edge = note(0, 16, "edge"); edge["takes"][0]["source"]["midi"]["notes"].push_back(tune(2, 4, 60)); put(keys, {edge}); f.d->edit("loop", [](json& p) { p["loop"] = {{"start", 0.0}, {"end", 4.0}, {"enabled", true}, {"timeBase", "BEATS"}}; }); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); { roll(200); auto v = roll(60); CHECK(peak(std::vector<float>(v.end() - 512 * 20, v.end())) < .01); } halt(); f.d->edit("loop", [](json& p) { p.erase("loop"); }); }
  where = "round 20, F59";
  { auto now = [&](double a, double b) { same("loop", loop(), {a, b}); }; const auto steps = undos(); f.s->setCursor(6); f.run("transport.setLoopStart"); now(6, 22); CHECK(undos() == steps + 1); f.s->setCursor(10); f.run("transport.setLoopEnd"); now(6, 10); f.run("transport.loopForward"); now(10, 14); f.run("transport.loopBack"); f.run("transport.loopBack"); now(2, 6); f.run("transport.loopBack"); now(0, 4); const auto still = undos(); f.run("transport.loopBack"); now(0, 4); CHECK(undos() == still);
    f.s->setCursor(8); f.run("transport.setLoopStart"); now(8, 12); f.s->setCursor(4); f.run("transport.setLoopEnd"); now(0, 4); f.s->setCursor(0); f.run("transport.setLoopEnd"); now(0, 4); f.run("transport.loop"); f.run("transport.loopForward"); now(4, 8); CHECK(!jx::b(f.d->p()["loop"], "enabled", true)); f.d->edit("loop", [](json& p) { p.erase("loop"); }); }
  where = "round 20, F60";
  { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["clips"] = json::array(); t["recArm"] = true; t["input"] = {{"kind", "MIDI_ALL"}}; jx::obj(p, "transport")["countInBars"] = 1; }); f.c->engine->flush();
    auto key = [&](int st, int n) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", 90}}.dump()); roll(4); };
    auto take = [&](double at) { f.s->setCursor(at); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(40); key(0x90, 50); key(0x80, 50); roll(100); key(0x90, 60); roll(90); key(0x80, 60); key(0x90, 64); roll(10); f.run("transport.stop"); roll(20); QElapsedTimer t; t.start(); while (track(keys)["clips"].empty() && t.elapsed() < 4000) pump(30); CHECK(!track(keys)["clips"].empty());
      std::vector<std::array<double, 3>> v; const json& c = track(keys)["clips"][0]; for (const json& n : ops::midiOf(f.d->p(), *ops::activeTake(c))->at("notes")) { CHECK(!n.contains("early")); v.push_back({jx::d(n, "pitch"), ops::q0(c, f.s->tm()) + jx::d(n, "startQn"), jx::d(n, "lengthQn")}); } std::sort(v.begin(), v.end()); for (const auto& x : v) std::fprintf(stderr, "%g@%.3f for %.3f\n", x[0], x[1], x[2]); return v; };
    auto v = take(8); CHECK(v.size() == 2 && v[0][0] == 60 && std::abs(v[0][1] - 8) < 1e-3 && v[0][2] > .3 && v[1][0] == 64 && v[1][1] > 8 && v[1][2] > .1);
    f.d->edit("clear", [&](json& p) { (*Doc::track(p, keys))["clips"] = json::array(); }); f.s->keepCountIn = true; v = take(8); CHECK(v.size() == 3 && v[0][0] == 50 && v[0][1] > 4 && v[0][1] < 6 && v[1][1] < 8 && v[1][1] > 6 && v[1][1] + v[1][2] > 8.3 && v[2][1] > 8.3 && jx::d(track(keys)["clips"][0], "position") < 8);
    f.d->edit("clear", [&](json& p) { (*Doc::track(p, keys))["clips"] = json::array(); }); v = take(0); CHECK(v.size() == 2 && std::abs(v[0][1]) < 1e-3); f.s->keepCountIn = false;
    f.d->edit("clear", [&](json& p) { (*Doc::track(p, keys))["clips"] = json::array(); }); f.s->setCursor(8); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(30); key(0x90, 72); f.run("transport.stop"); roll(20); pump(200); v = take(8); CHECK(v.size() == 2 && v[0][0] == 60);  // left during the count-in: nothing of it in the next take
    f.d->edit("off", [&](json& p) { json& t = *Doc::track(p, keys); t["clips"] = json::array(); t["recArm"] = false; jx::obj(p, "transport")["countInBars"] = 0; }); }
  where = "round 20, D9";
  { json map = ed::drumMap("gm"); map.erase("id"); map["name"] = "Mine"; for (auto& e : map["entries"]) e.erase("mute"); CHECK(ui::storePresetLibrary("drum maps", json::array({map}), nullptr)); json c = note(0, 4, "Beat"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, .25, 42));
    f.d->edit("drums", [&](json& p) { mix::setInstrument(p, keys, "sonora.drums", "Drums"); json song = map; song["id"] = "drm1"; song["entries"][0]["mute"] = false; song["entries"][1]["mute"] = true; p["drumMaps"] = json::array(); p["drumMaps"].push_back(song); (*Doc::track(p, keys)).erase("drumMapId"); });
    put(keys, {c}); emit f.c->openEditor(q(jx::s(track(keys)["clips"][0], "id"))); pump(80); f.run("editor.view.drums"); pump(80); ed::View* nv = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (auto* v = dynamic_cast<ed::View*>(w); v && w->isVisible()) nv = v; CHECK(nv);
    const QPointF at(20, nv->pointAt(0, 42).y()); QMouseEvent e(QEvent::MouseButtonPress, at, nv->mapToGlobal(at), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(nv, &e); pump(40); QMenu* top = nullptr; for (QMenu* m : nv->findChildren<QMenu*>()) if (m->isVisible()) top = m; CHECK(top); QAction* stored = nullptr; for (QMenu* m : top->findChildren<QMenu*>()) for (QAction* x : m->actions()) if (x->text() == "Stored: Mine") stored = x; CHECK(stored); stored->trigger(); top->close(); pump(60);
    CHECK(f.d->p()["drumMaps"].size() == 1 && jx::s(track(keys), "drumMapId") == "drm1"); ui::storePresetLibrary("drum maps", json::array(), nullptr); emit f.c->showPanel("editor", false); }
  where = "round 20, U58";
  { const QString top = dir + "/files"; QDir().mkpath(top + "/sub"); QFile::copy(dir + "/one.wav", top + "/kick.wav"); QFile::copy(dir + "/one.wav", top + "/sub/snare.wav"); QSettings().setValue("browserDir", top); Fix g; g.w.resize(1400, 850); g.w.show(); pump(200); QTabWidget* tabs = nullptr; for (auto* x : g.w.findChildren<QTabWidget*>()) for (int i = 0; i < x->count(); ++i) if (x->tabText(i) == "Files") { tabs = x; x->setCurrentIndex(i); } CHECK(tabs); pump(300);
    QTreeView* tree = nullptr; for (auto* x : g.w.findChildren<QTreeView*>()) if (qobject_cast<QFileSystemModel*>(x->model())) tree = x; CHECK(tree); auto* fs = qobject_cast<QFileSystemModel*>(tree->model());
    auto pick = [&](const QString& file, const char* what, std::function<void(QWidget*)> then = {}) { for (int i = 0; i < 40 && !file.isEmpty() && tree->visualRect(fs->index(file)).isEmpty(); ++i) pump(50); const QPoint at = file.isEmpty() ? QPoint(20, tree->viewport()->height() - 5) : tree->visualRect(fs->index(file)).center(); emit tree->customContextMenuRequested(at); pump(60); QPointer<QMenu> m = g.w.findChild<QMenu*>("fileMenu"); CHECK(m); if (!file.isEmpty() && !std::strcmp(what, "Rename...")) shot(m, "r20_files"); QAction* a = nullptr; for (QAction* x : m->actions()) if (x->text() == what) a = x; bool done = !then; if (then) QTimer::singleShot(80, &g.w, [&] { if (QWidget* w = QApplication::activeModalWidget()) { done = true; then(w); } }); const bool there = a && a->isEnabled(); if (there) a->trigger(); if (m) m->close(); pump(120); return there && done; };
    auto type = [](const QString& s) { return [s](QWidget* w) { auto* d = qobject_cast<QInputDialog*>(w); CHECK(d); d->setTextValue(s); d->accept(); }; }; auto push = [](QMessageBox::StandardButton b) { return [b](QWidget* w) { auto* m = qobject_cast<QMessageBox*>(w); CHECK(m && m->button(b)); m->button(b)->click(); }; };
    CHECK(pick({}, "New folder...", type("Takes/1")) && QFileInfo(top + "/Takes-1").isDir()); CHECK(!pick({}, "Rename...")); CHECK(pick(top + "/kick.wav", "Rename...", type("boom")) && QFile::exists(top + "/boom.wav") && !QFile::exists(top + "/kick.wav"));
    CHECK(pick(top + "/boom.wav", "Import to the pool")); { QElapsedTimer t; t.start(); while (g.d->p()["pool"]["sources"].empty() && t.elapsed() < 8000) pump(40); } CHECK(g.d->p()["pool"]["sources"].size() == 1 && jx::s(g.d->p()["pool"]["sources"][0], "name") == "boom");
    CHECK(pick(top + "/boom.wav", "Move to the trash...", push(QMessageBox::Cancel)) && QFile::exists(top + "/boom.wav")); CHECK(pick(top + "/Takes-1", "Move to the trash...", push(QMessageBox::Yes)) && !QFile::exists(top + "/Takes-1"));
    g.d->edit("use", [&](json& p) { json x = p["pool"]["sources"][0]; x["id"] = "deep"; x["path"] = (top + "/sub/snare.wav").toStdString(); p["pool"]["sources"].push_back(x); }); CHECK(pick(top + "/sub", "Rename...", push(QMessageBox::Ok)) && QFile::exists(top + "/sub/snare.wav"));
    CHECK(pick(top + "/sub", "Open as the top folder") && fs->rootPath() == top + "/sub"); CHECK(pick(top + "/sub/snare.wav", "Rename...", type("clap")) && QFile::exists(top + "/sub/snare.wav") && QFile::exists(top + "/sub/clap.wav") && jx::q(g.d->p()["pool"]["sources"][1], "path").endsWith("sub/clap.wav")); CHECK(pick({}, "Go up") && fs->rootPath() == top); QSettings().remove("browserDir"); }
  where = "round 20, U59";
  { f.c->select({q(wave)}, {}); pump(60); QCheckBox* show = nullptr; auto find = [&] { show = nullptr; for (auto* x : f.w.findChildren<QCheckBox*>()) if (x->text() == "Show the fader" && x->isVisible()) show = x; CHECK(show); }; find(); CHECK(!static_cast<ui::Fader*>(f.w.findChild<QWidget*>("inspectorFader"))); show->click(); pump(60); auto* fader = static_cast<ui::Fader*>(f.w.findChild<QWidget*>("inspectorFader")); auto* meter = static_cast<ui::Meter*>(f.w.findChild<QWidget*>("inspectorMeter")); CHECK(fader && meter && fader->isVisible());
    const auto steps = undos(); fader->pressed(); fader->changed(.5); fader->changed(.25); fader->done(); CHECK(std::abs(jx::d(track(wave), "volume") - .25) < 1e-6 && undos() == steps + 1 && std::abs(fader->gain() - .25) < 1e-6); fader->pressed(); fader->changed(1); fader->done(); CHECK(undos() == steps + 2);
    put(wave, {part("one", 0, 8)}); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); double top = -200; for (int i = 0; i < 10; ++i) { roll(10); pump(40); top = std::max(top, meter->shownDb(0)); } f.run("transport.stop"); roll(10); std::fprintf(stderr, "meter %g dB\n", top); CHECK(top > -20 && top < 0); shot(&f.w, "r20_fader"); find(); show->click(); pump(60); CHECK(!static_cast<ui::Fader*>(f.w.findChild<QWidget*>("inspectorFader")) || !static_cast<ui::Fader*>(f.w.findChild<QWidget*>("inspectorFader"))->isVisible()); }
  where = "round 20, U60";
  { view(); f.s->follow = false; auto at = [&](double qn) { f.s->playing = true; f.s->posQn = qn; emit f.s->ticked(); return f.s->x(qn) / canvas->width(); }; f.run("transport.follow.centre"); CHECK(f.s->follow && f.s->followMode == 1 && QSettings().value("edit/followMode").toInt() == 1); CHECK(std::abs(at(60) - .5) < .01 && std::abs(at(61) - .5) < .01); CHECK(at(1) < .2 && f.s->x0 == 0); f.run("transport.follow.left"); CHECK(std::abs(at(60) - .08) < .01 && std::abs(at(75) - .08) < .01); f.run("transport.follow.turn"); const double x0 = f.s->x0; at(76); CHECK(f.s->x0 == x0); f.s->playing = false; QSettings().remove("edit/followMode"); }
}
void testRound21(const QString& dir) {
  where = "round 21";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  where = "round 21, D1";  // what sounds is let go when its notes go away
  put(keys, {lone(30)}); CHECK(from(0) > .02); put(keys, {}); f.c->engine->flush(); CHECK(quiet()); halt();
  { json c = lone(30); put(keys, {c}); CHECK(from(0) > .02); c["mute"] = true; put(keys, {c}); f.c->engine->flush(); CHECK(quiet()); halt(); }
  where = "round 21, D3";  // and when a take goes over it
  put(keys, {lone(30)}); keyTrack("MIDI_REPLACE", true); CHECK(from(0) > .02); f.run("transport.record"); CHECK(quiet()); halt(); pump(200); keyTrack("MIDI_NEW", false);
  where = "round 21, D4";  // the release goes where the note went
  { put(keys, {lone(4)}); CHECK(from(0) > .02); auto by = [&](int n) { f.d->edit("t", [&](json& p) { (*Doc::track(p, keys))["midiTranspose"] = n; }); f.c->engine->flush(); }; by(3); CHECK(peak(roll(20)) > .01); CHECK(quiet()); halt();
    put(keys, {}); keyTrack("MIDI_NEW", true); f.c->engine->flush(); key(0x90, 60); CHECK(peak(roll(20)) > .01); by(0); key(0x80, 60, 0); CHECK(quiet()); keyTrack("MIDI_NEW", false); }
  where = "round 21, D6";  // a pedal that was down before the take is down in it
  auto take = [&](double at, const std::function<void()>& before, const std::function<void()>& in) { const size_t had = track(keys)["clips"].size(); f.c->engine->flush(); f.s->setCursor(at); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(40); before(); roll(180); in(); roll(10); f.run("transport.stop"); roll(20); QElapsedTimer t; t.start(); while (track(keys)["clips"].size() == had && t.elapsed() < 1500) pump(30); pump(60); };
  { f.d->edit("count", [&](json& p) { jx::obj(p, "transport")["countInBars"] = 1; }); keyTrack("MIDI_NEW", true); take(8, [&] { key(0xB0, 1, 50); key(0xB0, 1, 0); key(0xB0, 64, 127); }, [&] { key(0x90, 60); key(0x80, 60); key(0xB0, 64, 0); }); CHECK(track(keys)["clips"].size() == 1);
    const json ev = ops::midiOf(f.d->p(), *ops::activeTake(track(keys)["clips"][0]))->at("events"); std::fprintf(stderr, "%s\n", ev.dump().c_str()); CHECK(ev.size() == 2 && jx::i(ev[0], "data1") == 64 && jx::i(ev[0], "value") == 127 && std::abs(jx::d(ev[0], "positionQn")) < 1e-3 && jx::i(ev[1], "value") == 0); }
  where = "round 21, D5";  // overdub with the count-in kept
  { put(keys, {note(8, 8, "there")}); keyTrack("MIDI_OVERDUB", true); f.s->keepCountIn = true; said.clear(); take(8, [&] { key(0x90, 50); key(0x80, 50); }, [&] { key(0x90, 60); key(0x80, 60); }); f.s->keepCountIn = false; const auto now = onTrack(keys); CHECK(now.size() == 1 && ops::midiOf(f.d->p(), *ops::activeTake(now[0]))->at("notes").size() == 1); CHECK(said.join("|").contains("count-in"));
    f.d->edit("count", [&](json& p) { jx::obj(p, "transport")["countInBars"] = 0; }); keyTrack("MIDI_NEW", false); }
  where = "round 21, D2";  // written into a later pass of a looped part
  { json c = note(0, 4, "Riff"); c["loopSource"] = true; c["length"] = 16; c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, 1, 60)); f.c->gridQn = 1;
    for (const char* kind : {"notes", "drums", "score"}) { put(keys, {c}); emit f.c->openEditor(q(jx::s(track(keys)["clips"][0], "id"))); pump(80); f.run((std::string("editor.view.") + kind).c_str()); pump(80); f.run("editor.tool.draw"); ed::View* v = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (auto* x = dynamic_cast<ed::View*>(w); x && w->isVisible()) v = x; CHECK(v);
      QPointF at = v->pointAt(9, 60) + QPointF(4, 0); if (!std::strcmp(kind, "score")) { at = v->pointAt(8, 60); at.rx() += (v->pointAt(12, 60).x() - at.x()) / 4 + 4; } press(v, at); release(v, at); pump(40); const json m = *ops::midiOf(f.d->p(), *ops::activeTake(track(keys)["clips"][0])); std::fprintf(stderr, "%s: %s\n", kind, m["notes"].dump().c_str()); CHECK(m["notes"].size() == 2); const double s = jx::d(m["notes"][1], "startQn"); CHECK(s >= 1 - 1e-6 && s < 4 && jx::d(m["notes"][1], "lengthQn") <= 1.01 && jx::d(track(keys)["clips"][0], "length") == 16); if (std::strcmp(kind, "score")) CHECK(s == 1); }
    f.run("editor.tool.select"); }
  where = "round 21, F61";  // a range in the audio editor
  { put(wave, {part("one", 0, 4)}); emit f.c->openEditor(q(jx::s(onTrack(wave)[0], "id"))); pump(300); auto* av = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("audioView")); CHECK(av && av->isVisible()); auto at = [&](double qn) { return av->pointAt(qn, -12); }; auto markRange = [&](double a, double b) { press(av, at(a)); move(av, at((a + b) / 2)); move(av, at(b)); release(av, at(b)); }; auto pieces = [&] { std::vector<double> v; for (const json& c : onTrack(wave)) { v.push_back(ops::q0(c, f.s->tm())); v.push_back(ops::q1(c, f.s->tm())); } std::sort(v.begin(), v.end()); return v; };
    said.clear(); f.run("audio.range.delete"); CHECK(onTrack(wave).size() == 1); auto steps = undos(); markRange(2, 4); shot(&f.w, "r21_range"); f.run("audio.range.louder"); f.run("audio.range.louder"); CHECK(undos() == steps + 2); { const json c = onTrack(wave)[0]; CHECK(std::abs(ui::toDb(ed::gainAt(c, 1.5)) - 2) < .01 && std::abs(ed::gainAt(c, .9) - 1) < 1e-6 && std::abs(ed::gainAt(c, 2.1) - 1) < 1e-6); } f.run("edit.undo"); f.run("edit.undo");
    markRange(4, 2); steps = undos(); QKeyEvent del(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier), claim(QEvent::ShortcutOverride, Qt::Key_Delete, Qt::NoModifier); QApplication::sendEvent(av, &claim); QApplication::sendEvent(av, &del); pump(40); same("cut", pieces(), {0, 2, 4, 8}); CHECK(undos() == steps + 1); f.run("edit.undo"); pump(40);
    emit f.c->openEditor(q(jx::s(onTrack(wave)[0], "id"))); pump(60); markRange(0, 2); f.run("audio.range.delete"); same("start", pieces(), {2, 8}); CHECK(av->isVisible()); markRange(4, 6); f.run("audio.range.mute"); same("mute", pieces(), {2, 4, 4, 6, 6, 8}); int off = 0; for (const json& c : onTrack(wave)) if (jx::b(c, "mute")) { ++off; NEAR(ops::q0(c, f.s->tm()), 4, 1e-6); } CHECK(off == 1);
    put(wave, {part("one", 0, 4)}); emit f.c->openEditor(q(jx::s(onTrack(wave)[0], "id"))); pump(60); markRange(2, 4); f.run("audio.range.split"); same("split", pieces(), {0, 2, 2, 4, 4, 8}); put(wave, {part("one", 0, 4)}); emit f.c->openEditor(q(jx::s(onTrack(wave)[0], "id"))); pump(60); markRange(2, 4); escape(av); f.run("audio.range.delete"); CHECK(onTrack(wave).size() == 1); emit f.c->showPanel("editor", false); }
  where = "round 21, F62";  // the tempo track from a performance
  { std::vector<double> hits; double at = .1; for (int i = 0; i < 33; ++i) { hits.push_back(at); at += .5 + .003 * i; } unsigned seed = 1; std::vector<float> noise(48000); for (float& x : noise) { seed = seed * 1103515245u + 12345u; x = float(int(seed >> 16 & 0x7fff) - 16384) / 16384; }
    writeAudio(dir + "/played.wav", at + .5, 48000, [&](double t) { double v = 0; for (double h : hits) if (t >= h && t < h + .06) v = noise[size_t((t - h) * 48000)] * std::exp(-(t - h) * 60) * .8; return v; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "played"}, {"name", "played"}, {"path", (dir + "/played.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", int((at + .5) * 48000)}}); });
    for (bool each : {false, true}) { speed({{{"qn", 0.0}, {"bpm", 120.0}}}); put(wave, {part("played", 2, at + .4)}); f.c->select({q(wave)}, {id(wave, "played")}); const double was = ops::secStart(onTrack(wave)[0], f.s->tm()), len = ops::secLen(onTrack(wave)[0], f.s->tm()); const auto steps = undos(); f.run(each ? "event.tempoTrackBeats" : "event.tempoTrack"); wait(); CHECK(undos() == steps + 1);
      double worst = 0; for (int i = 0; i < 33; i += each ? 1 : 4) worst = std::max(worst, std::abs(f.s->tm().sec(4 + i) - (2 + hits[size_t(i)]))); std::fprintf(stderr, "beats off by %g s, %d tempos\n", worst, int(f.d->p()["tempoMap"]["tempi"].size())); CHECK(worst < .012); NEAR(ops::secStart(onTrack(wave)[0], f.s->tm()), was, 1e-4); NEAR(ops::secLen(onTrack(wave)[0], f.s->tm()), len, 1e-3); std::fprintf(stderr, "@ %s\n", f.d->p()["tempoMap"]["tempi"].dump().c_str()); CHECK(int(f.d->p()["tempoMap"]["tempi"].size()) == (each ? 34 : 10)); f.run("edit.undo"); CHECK(f.d->p()["tempoMap"]["tempi"].size() == 1); }
    put(wave, {part("one", 0, 4)}); f.c->select({q(wave)}, {id(wave, "one")}); const auto steps = undos(); f.run("event.tempoTrack"); wait(); CHECK(undos() == steps); speed({{{"qn", 0.0}, {"bpm", 120.0}}}); }
  where = "round 21, U63";  // frames and samples
  { QSettings().setValue("view/ruler", 0); f.run("view.ruler.next"); CHECK(f.s->ruler == ArrangeState::Seconds && f.s->checks["view.ruler.seconds"]()); f.run("view.ruler.frames"); f.s->fps = 25; CHECK(f.s->clock(3661.48) == "01:01:01:12" && f.s->clock(0) == "00:00:00:00" && f.s->clock(.04) == "00:00:00:01"); bool ok = false; NEAR(f.s->tm().sec(f.s->parseClock("00:00:02:05", &ok)), 2.2, 1e-6); CHECK(ok); f.s->parseClock("00:00:xx:05", &ok); CHECK(!ok); NEAR(f.s->parseClock("3.1", &ok), 8, 1e-6);
    view(); auto* lane = lanes(); shot(&f.w, "r21_frames"); f.s->pxQn = 4000; f.s->scrollTo(8, 0); pump(); lane->grab(); f.run("view.ruler.samples"); CHECK(f.s->clock(1.5) == "72000" && QSettings().value("view/ruler").toInt() == 3); NEAR(f.s->tm().sec(f.s->parseClock("96000", &ok)), 2, 1e-6); lane->grab(); view(); shot(&f.w, "r21_samples"); f.run("view.ruler.next"); CHECK(f.s->ruler == ArrangeState::Bars); }
  where = "round 21, D8";  // the page holds still under a drag in the ruler
  { view(); f.s->follow = true; f.s->followMode = 1; auto tick = [&](double qn) { f.s->playing = true; f.s->posQn = qn; emit f.s->ticked(); return f.s->x0; }; tick(60); const double x0 = f.s->x0; auto* g = lanes(); press(g, {300, 5}); CHECK(tick(70) == x0); move(g, {360, 5}); CHECK(tick(80) == x0); release(g, {360, 5}); CHECK(tick(90) > x0 + 5); f.s->playing = false; f.s->followMode = 0; f.d->edit("loop", [](json& p) { p.erase("loop"); }); view(); }
  where = "round 21, D10";  // the box goes as far as the fader
  { f.d->edit("loud", [&](json& p) { (*Doc::track(p, wave))["volume"] = std::pow(10, 9 / 20.); }); f.c->select({q(wave)}, {}); pump(80); QDoubleSpinBox* box = nullptr; for (auto* b : f.w.findChildren<QDoubleSpinBox*>()) if (b->isVisible() && b->accessibleName() == "Volume") box = b; CHECK(box); NEAR(box->value(), 9, .06); f.d->edit("back", [&](json& p) { (*Doc::track(p, wave))["volume"] = 1.0; }); }
  where = "round 21, F63";  // a send dragged onto another channel
  { const std::string bus = add("track.addBus", "Room"); std::string sid; f.d->edit("send", [&](json& p) { sid = mix::addSend(p, wave, bus, "PRE_FADER"); json& x = *mix::send(*Doc::track(p, wave), sid); x["level"] = .3; x["pan"] = -.5; x["followPan"] = false; (*Doc::track(p, keys))["sends"] = json::array(); }); f.run("view.mixer"); pump(150);
    auto rack = [&](const std::string& t) { QWidget* r = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("sends")) if (w->isVisible() && w->parentWidget()->objectName() == q("strip." + t)) r = w; CHECK(r); return r; };
    auto carry = [&](const std::string& a, const std::string& b, Qt::KeyboardModifiers m) { QWidget *x = rack(a), *y = rack(b); const QPointF p(30, 24); press(x, p); move(x, p + QPointF(1, 12)); const QPointF to = x->mapFromGlobal(y->mapToGlobal(QPointF(30, 24))); move(x, to); QMouseEvent e(QEvent::MouseButtonRelease, to, x->mapToGlobal(to), Qt::LeftButton, Qt::NoButton, m); QApplication::sendEvent(x, &e); pump(80); };
    const auto steps = undos(); carry(wave, keys, Qt::NoModifier); CHECK(undos() == steps + 1 && track(keys)["sends"].size() == 1 && track(wave)["sends"].size() == 1); { json a = track(wave)["sends"][0], b = track(keys)["sends"][0]; CHECK(a["id"] != b["id"]); a.erase("id"); b.erase("id"); CHECK(a == b); }
    said.clear(); carry(wave, bus, Qt::NoModifier); CHECK(track(bus).value("sends", json::array()).empty() && undos() == steps + 1); f.run("edit.undo"); pump(80); carry(wave, keys, Qt::AltModifier); CHECK(track(keys)["sends"].size() == 1 && track(wave)["sends"].empty() && undos() == steps + 1); f.run("edit.undo"); pump(80);
    { QWidget* x = rack(wave); press(x, {30, 24}); move(x, {50, 24}); release(x, {50, 24}); CHECK(jx::d(track(wave)["sends"][0], "level") > .31 && track(keys)["sends"].empty()); } }
  where = "round 21, U61";  // K scales on Main
  { auto main = [&] { ui::Meter* m = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("meter")) if (w->isVisible() && w->parentWidget()->objectName() == "strip.master") m = static_cast<ui::Meter*>(w); CHECK(m); return m; };
    auto choose = [&](QWidget* w, const char* what) { QMouseEvent e(QEvent::MouseButtonPress, QPointF(5, 40), w->mapToGlobal(QPointF(5, 40)), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(w, &e); pump(40); QPointer<QMenu> m; for (QMenu* x : f.w.findChildren<QMenu*>("meterMenu")) if (x->isVisible()) m = x; CHECK(m); QAction* a = nullptr; for (QAction* x : m->actions()) if (x->text() == what) a = x; if (a) a->trigger(); if (m) m->close(); pump(40); return a != nullptr; };
    auto* m = main(); CHECK(choose(m, "K-14") && QSettings().value("mixer/kScale").toInt() == 14); json in = {{"peak", {.5, .5}}, {"rms", {.1, .1}}}; m->setK(14); CHECK(m->toolTip().contains("K-14")); m->feed(in); NEAR(m->shownDb(0), -16.99, .02); NEAR(m->markDb(), -6.02, .02); shot(&f.w, "r21_k"); { Fix g; g.w.show(); g.run("view.mixer"); pump(200); bool kept = false; for (QWidget* w : g.w.findChildren<QWidget*>("meter")) kept |= static_cast<ui::Meter*>(w)->k() == 14; CHECK(kept); }
    ui::Meter* other = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("meter")) if (w->isVisible() && w->parentWidget()->objectName() == q("strip." + wave)) other = static_cast<ui::Meter*>(w); CHECK(other && !other->k() && !choose(other, "K-14")); CHECK(choose(main(), "Peak") && QSettings().value("mixer/kScale").toInt() == 0);
  where = "round 21, U62";  // peak hold
    CHECK(ui::peakHold() == -1 && choose(other, "Hold peaks for 2 seconds") && ui::peakHold() == 2 && QSettings().value("mixer/peakHold").toInt() == 2); ui::Meter own; const json loud = {{"peak", {.5, .5}}}, soft = {{"peak", {.05, .05}}}; ui::setPeakHold(1); own.feed(loud); own.feed(soft); NEAR(own.markDb(), -6.02, .02); { QElapsedTimer t; t.start(); while (t.elapsed() < 1100) pump(50); } own.feed(soft); NEAR(own.markDb(), -26.02, .02); NEAR(own.holdDb(), -6.02, .02);
    ui::setPeakHold(0); own.feed(loud); own.feed(soft); NEAR(own.markDb(), -26.02, .02); ui::setPeakHold(-1); own.feed(loud); own.feed(soft); NEAR(own.markDb(), -6.02, .02); for (const char* k : {"mixer/peakHold", "mixer/kScale", "view/ruler"}) QSettings().remove(k); f.run("view.mixer"); }
  where = "round 21, D7";  // a used file seen through a link
  { const QString top = dir + "/linked"; QDir().mkpath(top + "/real"); QFile::copy(dir + "/one.wav", top + "/real/snare.wav"); std::error_code ec; std::filesystem::create_directory_symlink((top + "/real").toStdString(), (top + "/link").toStdString(), ec);
    if (!ec) { QSettings().setValue("browserDir", top + "/link"); Fix g; g.w.resize(1400, 850); g.w.show(); pump(200); for (auto* x : g.w.findChildren<QTabWidget*>()) for (int i = 0; i < x->count(); ++i) if (x->tabText(i) == "Files") x->setCurrentIndex(i); pump(300); QTreeView* tree = nullptr; for (auto* x : g.w.findChildren<QTreeView*>()) if (qobject_cast<QFileSystemModel*>(x->model())) tree = x; CHECK(tree); auto* fs = qobject_cast<QFileSystemModel*>(tree->model());
      g.d->edit("use", [&](json& p) { p["pool"]["sources"].push_back({{"id", "deep"}, {"name", "snare"}, {"path", (top + "/real/snare.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}}); });
      const QString file = top + "/link/snare.wav"; for (int i = 0; i < 40 && tree->visualRect(fs->index(file)).isEmpty(); ++i) pump(50); emit tree->customContextMenuRequested(tree->visualRect(fs->index(file)).center()); pump(60); QPointer<QMenu> m = g.w.findChild<QMenu*>("fileMenu"); CHECK(m); QTimer::singleShot(80, &g.w, [] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue("clap"); d->accept(); } }); for (QAction* x : m->actions()) if (x->text() == "Rename...") { x->trigger(); break; } if (m) m->close(); pump(150);
      CHECK(QFile::exists(top + "/real/snare.wav") && QFile::exists(top + "/real/clap.wav")); CHECK(QFile::exists(jx::q(g.d->p()["pool"]["sources"][0], "path"))); QSettings().remove("browserDir"); } }
  where = "round 21, D9";  // the clock switched on and off on the way
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); Fix g; CHECK(g.c->engine->engine().start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})")); auto set = [&](bool on) { g.c->engine->command({{"op", "setMidiClock"}, {"port", "out:Synth"}, {"enabled", on}, {"mtc", false}, {"fps", 25}}); }; auto spin = [&](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) pump(20); };
    auto got = [&] { std::string v; std::lock_guard<std::mutex> l2(FakeMidi::mx); for (const auto& [to, m] : FakeMidi::sent) if (m[0] == 0xF2) v += 'p'; else if (m[0] == 0xFA) v += 's'; else if (m[0] == 0xFB) v += 'c'; else if (m[0] == 0xFC) v += 'x'; else if (m[0] == 0xF8 && (v.empty() || v.back() != '.')) v += '.'; FakeMidi::sent.clear(); return v; };
    set(false); spin(100); got(); g.run("transport.play"); spin(500); CHECK(got().empty()); set(true); spin(500); const auto on = got(); set(false); spin(400); const auto off = got(); set(true); spin(300); g.run("transport.stop"); spin(300); const auto again = got(); std::fprintf(stderr, "on %s off %s again %s\n", on.c_str(), off.c_str(), again.c_str()); CHECK(on == "pc." && (off == "x" || off == ".x") && again == "pc.x"); g.c->engine->engine().stop(); sonora::DriverRegistry::midi() = real; }
}

void testRound22(const QString& dir) {
  where = "round 22";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  auto cc = [](double at, int v, int n = 64) { return json{{"id", "e" + std::to_string(at) + std::to_string(v)}, {"kind", "CC"}, {"positionQn", at}, {"channel", 0}, {"data1", n}, {"value", v}}; };
  auto pedal = [&](double len, double up) { json c = lone(1); c["length"] = len; json& e = c["takes"][0]["source"]["midi"]["events"]; e = json::array(); e.push_back(cc(.5, 127)); e.push_back(cc(up, 0)); return c; };
  auto silent = [&] { roll(300); return peak(roll(20)) < .005; };
  where = "round 22, D1";  // the pedal goes up when playing stops, moves, or the part ends
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  put(keys, {pedal(32, 30)}); CHECK(from(0) > .02); CHECK(peak(roll(100)) > .01); f.run("transport.stop"); CHECK(silent()); pump(60);
  CHECK(from(0) > .02); roll(60); f.s->setCursor(31); CHECK(silent()); halt();
  put(keys, {pedal(2, 30)}); CHECK(from(0) > .02); CHECK(silent()); halt();
  { CHECK(from(1.5) < .01); put(keys, {pedal(32, 30)}); f.c->engine->flush(); from(0); roll(80); put(keys, {}); f.c->engine->flush(); CHECK(silent()); halt(); }
  { json a = pedal(4, 30), b = a; a["takes"][0]["source"]["midi"]["notes"][0]["lengthQn"] = b["takes"][0]["source"]["midi"]["notes"][0]["lengthQn"] = 2; b["id"] = "second"; b["position"] = 4; b["takes"][0]["startOffset"] = 4; put(keys, {a, b}); from(0); roll(240); CHECK(peak(roll(20)) > .01); halt(); put(keys, {a}); from(0); roll(240); CHECK(peak(roll(100)) < .01); halt(); }  // split under the pedal: goes on over the cut
  { put(keys, {}); keyTrack("MIDI_NEW", true); f.c->engine->flush(); key(0xB0, 64, 127); key(0x90, 60); key(0x80, 60, 0); CHECK(peak(roll(20)) > .01); f.run("transport.stop"); CHECK(silent()); key(0x90, 60); key(0x80, 60, 0); roll(60); CHECK(peak(roll(20)) > .01); key(0xB0, 64, 0); CHECK(silent()); keyTrack("MIDI_NEW", false); }  // a foot that is still on it
  where = "round 22, D11";  // one pitch twice, transposed between
  { json c = lone(8); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(2, 2, 60)); put(keys, {c}); from(0); f.d->edit("t", [&](json& p) { (*Doc::track(p, keys))["midiTranspose"] = 3; }); f.c->engine->flush(); roll(500); CHECK(silent()); halt(); f.d->edit("t", [&](json& p) { (*Doc::track(p, keys))["midiTranspose"] = 0; }); }
  where = "round 22, D4";  // held over the end of the loop
  { put(keys, {}); keyTrack("MIDI_NEW", true); f.d->edit("loop", [&](json& p) { p["loop"] = {{"start", 0}, {"end", 4}, {"enabled", true}, {"timeBase", "BEATS"}}; }); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) f.run("transport.play");
    roll(40); key(0xB0, 64, 127); key(0xE0, 0, 100); key(0x90, 60); roll(130); key(0x90, 72); roll(5); key(0x80, 72, 0); roll(360); f.run("transport.stop"); roll(20); QElapsedTimer w; w.start(); while (w.elapsed() < 1200) pump(30);
    std::vector<json> got; for (const json& c : track(keys)["clips"]) for (const json& x : c["takes"]) if (const json* m = ops::midiOf(f.d->p(), x)) got.push_back(*m); int full = 0, tails = 0, feet = 0, bends = 0; for (const json& m : got) { for (const json& n : m["notes"]) { full += jx::i(n, "pitch") == 60 && jx::d(n, "startQn") < .01; tails += jx::i(n, "pitch") == 72; } for (const json& e : m["events"]) if (jx::d(e, "positionQn") < .01) { feet += jx::s(e, "kind") == "CC" && jx::i(e, "value") == 127; bends += jx::s(e, "kind") == "PITCH_BEND" && jx::i(e, "value") != 0; } int last = 0; for (const json& e : m["events"]) if (jx::s(e, "kind") == "CC") last = jx::i(e, "value"); CHECK(last == 0); }
    std::fprintf(stderr, "takes %zu, note at the start %d, pedal %d, bend %d, short notes %d\n", got.size(), full, feet, bends, tails); CHECK(got.size() >= 3 && full >= 2 && feet >= 2 && bends >= 2 && tails == 1); key(0x80, 60, 0); key(0xB0, 64, 0); key(0xE0, 0, 64);
    f.d->edit("loop", [&](json& p) { p["loop"]["enabled"] = false; }); keyTrack("MIDI_NEW", false); put(keys, {}); f.c->engine->flush(); halt(); }
  where = "round 22, D9";  // the clock sent to another port on the way
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); Fix g; CHECK(g.c->engine->engine().start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})")); auto set = [&](const char* port) { g.c->engine->command({{"op", "setMidiClock"}, {"port", port}, {"enabled", *port != 0}, {"mtc", false}, {"fps", 25}}); }; auto spin = [&](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) pump(20); };
    auto got = [&](const std::string& port) { std::string v; std::lock_guard<std::mutex> l2(FakeMidi::mx); for (const auto& [to, m] : FakeMidi::sent) if (to == port) { if (m[0] == 0xF2) v += 'p'; else if (m[0] == 0xFA) v += 's'; else if (m[0] == 0xFB) v += 'c'; else if (m[0] == 0xFC) v += 'x'; else if (m[0] == 0xF8 && (v.empty() || v.back() != '.')) v += '.'; } return v; };
    { std::lock_guard<std::mutex> l2(FakeMidi::mx); FakeMidi::sent.clear(); FakeMidi::when.clear(); } set("out:A"); g.run("transport.play"); spin(500); set("out:B"); spin(500); set(""); spin(200); const std::string a = got("out:A"), b = got("out:B"); std::fprintf(stderr, "clock A %s, B %s\n", a.c_str(), b.c_str()); CHECK(a == "ps.x"); CHECK(b == "pc.x" || b == ".pc.x"); g.run("transport.stop"); spin(80); g.c->engine->engine().stop(); sonora::DriverRegistry::midi() = real; }
  where = "round 22, D5, D6";  // a tempo from the first beat on, whatever was there
  { auto map = [&](json tempi) { speed(std::move(tempi)); return f.d->p(); }; auto off = [](const json& p, const std::vector<double>& sec, double q0, double step) { const TimeMap m(p); double w = 0; for (double i = 0; i < double(sec.size()); i += step) w = std::max(w, std::abs(m.sec(q0 + i) - sec[size_t(i)])); return w; };
    std::vector<double> sec; for (int i = 0; i < 17; ++i) sec.push_back(.7 + i * .5); json p = map({{{"qn", 0.0}, {"bpm", 120.0}}}); CHECK(ops::followBeats(p, sec, false)); CHECK(off(p, sec, 4, 1) < 1e-3); for (double& s : sec) s -= .7; p = f.d->p(); CHECK(ops::followBeats(p, sec, false) && off(p, sec, 0, 1) < 1e-3);
    for (bool each : {false, true}) { sec.clear(); for (int i = 0; i < 17; ++i) sec.push_back(2 + i * .6); p = map({{{"qn", 0.0}, {"bpm", 120.0}}, {{"qn", 10.0}, {"bpm", 90.0}}, {{"qn", 13.5}, {"bpm", 140.0}}, {{"qn", 40.0}, {"bpm", 77.0}}}); CHECK(ops::followBeats(p, sec, each)); const double w = off(p, sec, 4, 1); std::fprintf(stderr, "off by %g\n", w); CHECK(w < 1e-3); CHECK(std::abs(TimeMap(p).bpm(41) - 77) < 1e-6 && std::abs(TimeMap(p).bpm(30) - 140) < 1e-6); }
    sec = {.1, .6, 1.1}; p = map({{{"qn", 0.0}, {"bpm", 120.0}}}); CHECK(!ops::followBeats(p, sec, false)); }
  where = "round 22, D2, U66";  // a locked event in the audio editor, and its gain curve bypassed
  { put(wave, {part("one", 0, 4)}); emit f.c->openEditor(q(jx::s(onTrack(wave)[0], "id"))); pump(300); auto* av = dynamic_cast<ed::View*>(f.w.findChild<QWidget*>("audioView")); CHECK(av && av->isVisible()); auto at = [&](double qn) { return av->pointAt(qn, -12); }; auto markRange = [&](double a, double b) { press(av, at(a)); move(av, at((a + b) / 2)); move(av, at(b)); release(av, at(b)); }; auto lock = [&](bool on) { f.d->edit("lock", [&](json& p) { Doc::track(p, wave)->at("clips")[0]["locked"] = on; }); pump(40); };
    lock(true); const json was = track(wave)["clips"]; markRange(2, 4); for (const char* c : {"audio.range.delete", "audio.range.split", "audio.range.mute", "audio.range.louder", "audio.normalize"}) { said.clear(); f.run(c); CHECK(track(wave)["clips"] == was && !said.isEmpty()); } f.run("editor.tool.split"); press(av, at(3)); release(av, at(3)); f.run("editor.tool.select"); CHECK(track(wave)["clips"] == was); lock(false);
    said.clear(); f.run("audio.gain.bypass"); CHECK(!said.isEmpty()); markRange(0, 8); for (int i = 0; i < 6; ++i) f.run("audio.range.quieter"); f.run("transport.stop"); const double low = peak(play(60)); auto steps = undos(); f.run("audio.gain.bypass"); const double plain = peak(play(60)); std::fprintf(stderr, "gain curve %g, bypassed %g\n", low, plain); CHECK(undos() == steps + 1 && plain > low * 1.8); CHECK(ed::gainAt(onTrack(wave)[0], 1) == 1.0 && !onTrack(wave)[0]["envelopes"][0]["points"].empty()); shot(&f.w, "r22_bypass");
    { QPointer<QMenu> m; QMouseEvent e(QEvent::MouseButtonPress, at(3), av->mapToGlobal(at(3)), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(av, &e); pump(40); for (QMenu* x : f.w.findChildren<QMenu*>("rangeMenu")) if (x->isVisible()) m = x; CHECK(m && m->actions()[0]->isChecked()); m->actions()[0]->trigger(); if (m) m->close(); pump(40); } CHECK(std::abs(peak(play(60)) - low) < .01); }
  where = "round 22, D10";  // the repeat of a note answers like the note
  { json c = note(0, 4, "Riff"); c["loopSource"] = true; c["length"] = 16; c["takes"][0]["source"]["midi"]["notes"].push_back(tune(1, 1, 60)); f.c->gridQn = 1;
    for (const char* kind : {"notes", "drums"}) { put(keys, {c}); emit f.c->openEditor(q(jx::s(track(keys)["clips"][0], "id"))); pump(80); f.run((std::string("editor.view.") + kind).c_str()); pump(80); ed::View* v = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (auto* x = dynamic_cast<ed::View*>(w); x && x->isVisible()) v = x; CHECK(v); auto notes = [&] { return ops::midiOf(f.d->p(), *ops::activeTake(track(keys)["clips"][0]))->at("notes").size(); };
      const QPointF at = v->pointAt(9, 60) + QPointF(5, 0); f.run("editor.tool.draw"); press(v, at); release(v, at); pump(40); CHECK(notes() == 1); f.run("editor.tool.select"); press(v, at); release(v, at); { QMouseEvent e(QEvent::MouseButtonDblClick, at, v->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(v, &e); } release(v, at); pump(40); std::fprintf(stderr, "%s: %zu notes\n", kind, notes()); CHECK(notes() == 0); } put(keys, {}); }
  where = "round 22, F66";  // whichever end is nearer
  { put(wave, {part("one", 0, 1.3), part("two", 10, 2)}); f.c->gridQn = 1; f.s->snapEnds = true; view(); auto drag = [&](double by) { const QPointF p = QPointF(f.s->x(.6), trackY(wave) + 40); press(canvas, p); move(canvas, p + QPointF(by * f.s->pxQn / 2, 0)); move(canvas, p + QPointF(by * f.s->pxQn, 0)); release(canvas, p + QPointF(by * f.s->pxQn, 0)); pump(40); double a = -1; for (const json& c : onTrack(wave)) if (jx::s(c, "name") == "one") a = ops::q0(c, f.s->tm()); return a; };
    const double len = ops::q1(onTrack(wave)[0], f.s->tm()); const double a = drag(3.02 - (len - std::floor(len))); std::fprintf(stderr, "length %g, now at %g\n", len, a); CHECK(std::abs(a + len - std::round(a + len)) < 1e-3 && std::abs(a - std::round(a)) > .05); f.run("edit.undo"); pump(40); CHECK(std::abs(drag(3.02) - 3) < 1e-3); f.run("edit.undo"); f.s->snapEnds = false; pump(40); }
  where = "round 22, D7, D8";  // a moved send keeps its automation, and one send to a place is enough
  const std::string bus = add("track.addBus", "Room"), third = add("track.addAudio", "Third"); auto sendsOf = [&](const std::string& t) { return track(t).value("sends", json::array()); }; auto racked = [&](const std::string& t) { json v = json::array(); if (track(t).contains("fx")) for (const json& x : track(t)["fx"].value("slots", json::array())) if (!jx::b(jx::at(x, "extra"), "instrument") && jx::s(x, "position") != "INPUT") v.push_back(x); return v; };
  std::string sid; f.d->edit("send", [&](json& p) { sid = mix::addSend(p, wave, bus, "PRE_FADER"); (*mix::send(*Doc::track(p, wave), sid))["level"] = .3; for (const auto& t : {keys, third}) (*Doc::track(p, t))["sends"] = json::array(); json& l = *ops::autoLane(*Doc::track(p, wave), "send:" + sid + ":level"); l["points"] = json::array({json{{"time", 0.0}, {"value", .5}}}); p["extra"]["midiLinks"] = json::array({json{{"track", wave}, {"target", "send:" + sid + ":level"}, {"cc", 7}}}); });
  { json p = f.d->p(); const std::string first = mix::copySend(p, wave, sid, keys); (*mix::send(*Doc::track(p, wave), sid))["level"] = .7; const std::string again = mix::copySend(p, wave, sid, keys); const json& l = (*Doc::track(p, keys))["sends"]; CHECK(first == again && l.size() == 1 && std::abs(jx::d(l[0], "level") - .7) < 1e-9);
    const std::string now = mix::moveSend(p, wave, sid, third); const json &a = *Doc::track(p, wave), &b = *Doc::track(p, third); auto lanes2 = [](const json& t) { int n = 0; for (const json& x : jx::arr(t, "automation")) n += jx::s(x, "target").rfind("send:", 0) == 0; return n; }; CHECK(!now.empty() && lanes2(a) == 0 && lanes2(b) == 1 && a["sends"].empty()); CHECK(jx::s(b["automation"].back(), "target") == "send:" + now + ":level" && jx::s(p["extra"]["midiLinks"][0], "track") == third); }
  where = "round 22, F64";  // a group that shares its inserts and sends
  f.run("view.mixer"); pump(150); f.d->edit("group", [&](json& p) { p["groups"] = json::array({json{{"id", "g"}, {"name", "G"}, {"active", true}, {"params", {"INSERTS", "SENDS"}}}}); for (const auto& t : {wave, third}) (*Doc::track(p, t))["groupIds"] = json::array({"g"}); (*Doc::track(p, third))["sends"] = json::array(); });
  auto visible = [&](const char* name, const std::string& t) { QWidget* r = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>(name)) if (w->isVisible() && w->parentWidget()->objectName() == q("strip." + t)) r = w; CHECK(r); return r; };
  auto choose = [&](QWidget* w, QPointF at, Qt::MouseButton b, const char* what) { QMouseEvent on(QEvent::MouseButtonPress, at, w->mapToGlobal(at), b, b, Qt::NoModifier), up(QEvent::MouseButtonRelease, at, w->mapToGlobal(at), b, Qt::NoButton, Qt::NoModifier); QPointer<QWidget> still = w; QApplication::sendEvent(w, &on); if (still) QApplication::sendEvent(w, &up); pump(40); QPointer<QMenu> m = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!m) for (QMenu* x : f.w.findChildren<QMenu*>()) if (x->isVisible()) m = x; CHECK(m); QAction* a = nullptr; for (QAction* x : m->actions()) if (x->text() == what) a = x; if (a) a->trigger(); if (m) m->close(); pump(60); return a != nullptr; };
  { json p = f.d->p(); std::string one; { json& w = *Doc::track(p, wave); one = mix::addInsert(p, wave, "sonora.compressor", "Comp", false); (void)w; } CHECK(mix::twins(p, wave, one, false).size() == 1); const std::string two = mix::addInsert(p, third, "sonora.compressor", "Comp", false); const auto pair = mix::twins(p, wave, one, false); CHECK(pair.size() == 2 && pair[1].first == third && pair[1].second == two); CHECK(mix::twins(p, keys, "none", false).empty()); }
  { f.d->edit("other", [&](json& p) { mix::addSend(p, third, bus); (*Doc::track(p, third))["sends"][0]["level"] = .6; }); pump(80); auto steps = undos(); QWidget* x = visible("sends", wave); press(x, {30, 24}); move(x, {50, 24}); release(x, {50, 24}); pump(40); const double a = jx::d(sendsOf(wave)[0], "level"), b = jx::d(sendsOf(third)[0], "level"); std::fprintf(stderr, "sends %g %g\n", a, b); CHECK(undos() == steps + 1 && a > .31 && std::abs(b / a - 2) < .02);
    CHECK(choose(visible("sends", wave), {30, 24}, Qt::RightButton, "Mute send") && jx::b(sendsOf(wave)[0], "mute") && jx::b(sendsOf(third)[0], "mute")); CHECK(choose(visible("sends", wave), {30, 24}, Qt::RightButton, "Remove send") && sendsOf(wave).empty() && sendsOf(third).empty()); CHECK(choose(visible("sends", wave), {30, 6}, Qt::LeftButton, "Room") && sendsOf(wave).size() == 1 && sendsOf(third).size() == 1); f.run("edit.undo"); CHECK(sendsOf(wave).empty() && sendsOf(third).empty()); f.run("edit.redo"); pump(60); }
  where = "round 22, U65";  // clearing a rack
  { f.d->edit("fx", [&](json& p) { for (const auto& t : {wave, third, keys}) for (int i = 0; i < 2; ++i) mix::addInsert(p, t, "sonora.compressor", "Comp", false); mix::addSend(p, keys, bus); }); f.c->select({q(wave)}, {}); pump(80); auto steps = undos(); const bool did = choose(visible("inserts", wave), {30, 24}, Qt::RightButton, "Remove all inserts"); std::fprintf(stderr, "@ did %d steps %d, left %zu %zu %zu\n", did, int(undos() - steps), racked(wave).size(), racked(third).size(), racked(keys).size()); CHECK(did && undos() == steps + 1 && racked(wave).empty() && racked(third).empty() && racked(keys).size() == 2); CHECK(choose(visible("sends", wave), {30, 24}, Qt::RightButton, "Remove all sends") && sendsOf(wave).empty() && sendsOf(third).empty() && sendsOf(keys).size() == 1);
    f.c->select({q(keys)}, {}); pump(60); f.run("mixer.insert.clear"); CHECK(racked(keys).empty() && jx::arr(track(keys)["fx"], "slots").size() == 1); }
  where = "round 22, F65";  // an insert moved to another channel
  { f.d->edit("fx", [&](json& p) { p["groups"] = json::array(); const std::string x = mix::addInsert(p, wave, "sonora.compressor", "Comp", false); json& l = *ops::autoLane(*Doc::track(p, wave), "fx:" + x + ":wet"); l["points"] = json::array({json{{"time", 0.0}, {"value", .5}}}); }); pump(100); auto carry = [&](Qt::KeyboardModifiers m) { QWidget *x = visible("inserts", wave), *y = visible("inserts", third); const QPointF p(30, 24); press(x, p); move(x, p + QPointF(1, 12)); const QPointF to = x->mapFromGlobal(y->mapToGlobal(QPointF(30, 24))); move(x, to); QMouseEvent e(QEvent::MouseButtonRelease, to, x->mapToGlobal(to), Qt::LeftButton, Qt::NoButton, m); QApplication::sendEvent(x, &e); pump(80); }; auto wet = [&](const std::string& t) { int n = 0; for (const json& l : jx::arr(track(t), "automation")) n += jx::s(l, "target").rfind("fx:", 0) == 0; return n; };
    carry(Qt::NoModifier); CHECK(racked(wave).size() == 1 && racked(third).size() == 1 && wet(wave) == 1); f.run("edit.undo"); pump(80); auto steps = undos(); carry(Qt::ShiftModifier); CHECK(undos() == steps + 1 && racked(wave).empty() && racked(third).size() == 1 && wet(wave) == 0 && wet(third) == 1); }
  where = "round 22, U64";  // average and peak in one meter
  { auto meterOf = [&](const std::string& t) { return static_cast<ui::Meter*>(visible("meter", t)); }; CHECK(choose(meterOf(wave), {5, 40}, Qt::RightButton, "Peak/RMS")); ui::Meter* m = meterOf(wave); const json lv{{"peak", json::array({.5, .5})}, {"rms", json::array({.1, .1})}}; press(m, {5, 40}); release(m, {5, 40}); for (int i = 0; i < 200; ++i) m->feed(lv); CHECK(m->mode() == ui::Meter::PeakRms && std::abs(m->shownDb(0) + 20) < .1 && std::abs(m->peakDb(0) + 6.02) < .1 && std::abs(m->holdDb() + 6.02) < .1); shot(&f.w, "r22_mixer"); CHECK(choose(meterOf(wave), {5, 40}, Qt::RightButton, "Peak")); }
  where = "round 22, D3";  // a folder that reaches a used file through a link
  { const QString top = dir + "/chain"; QDir().mkpath(top + "/lib/pack"); QDir().mkpath(top + "/lib/elsewhere"); QFile::copy(dir + "/one.wav", top + "/lib/elsewhere/kick.wav"); std::error_code ec; std::filesystem::create_directory_symlink((top + "/lib/elsewhere").toStdString(), (top + "/lib/pack/samples").toStdString(), ec);
    if (!ec) { QSettings().setValue("browserDir", top + "/lib"); Fix g; g.w.resize(1400, 850); g.w.show(); pump(200); for (auto* x : g.w.findChildren<QTabWidget*>()) for (int i = 0; i < x->count(); ++i) if (x->tabText(i) == "Files") x->setCurrentIndex(i); pump(300); QTreeView* tree = nullptr; for (auto* x : g.w.findChildren<QTreeView*>()) if (qobject_cast<QFileSystemModel*>(x->model())) tree = x; CHECK(tree); auto* fs = qobject_cast<QFileSystemModel*>(tree->model());
      g.d->edit("use", [&](json& p) { p["pool"]["sources"].push_back({{"id", "deep"}, {"name", "kick"}, {"path", (top + "/lib/pack/samples/kick.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}}); });
      const QString file = top + "/lib/pack"; for (int i = 0; i < 40 && tree->visualRect(fs->index(file)).isEmpty(); ++i) pump(50); emit tree->customContextMenuRequested(tree->visualRect(fs->index(file)).center()); pump(60); QPointer<QMenu> m = g.w.findChild<QMenu*>("fileMenu"); CHECK(m); bool told = false; QTimer::singleShot(80, &g.w, [&] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue("box"); d->accept(); } else if (auto* b = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { told = true; b->accept(); } }); for (QAction* x : m->actions()) if (x->text() == "Rename...") { x->trigger(); break; } if (m) m->close(); pump(150);
      CHECK(told && QFile::exists(top + "/lib/pack/samples/kick.wav")); QSettings().remove("browserDir"); } }
}

void testRound23(const QString& dir) {
  where = "round 23";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  auto cc = [](double at, int v, int n = 64) { return json{{"id", "e" + std::to_string(at) + std::to_string(v)}, {"kind", "CC"}, {"positionQn", at}, {"channel", 0}, {"data1", n}, {"value", v}}; };
  auto pedal = [&](double len, double up) { json c = lone(1); c["length"] = len; json& e = c["takes"][0]["source"]["midi"]["events"]; e = json::array(); e.push_back(cc(.5, 127)); e.push_back(cc(up, 0)); return c; };
  auto silent = [&] { roll(300); return peak(roll(20)) < .005; };
  where = "round 23, D4";  // the player's pedal outlives that of a part
  { keyTrack("MIDI_NEW", true); put(keys, {pedal(2, 1.5)}); f.c->engine->flush(); key(0xB0, 64, 127); from(0); key(0x90, 67); key(0x80, 67, 0); roll(240); CHECK(peak(roll(20)) > .01); key(0xB0, 64, 0); CHECK(silent()); halt();
    put(keys, {pedal(16, 14)}); f.c->engine->flush(); from(0); roll(40); key(0xB0, 64, 127); key(0xB0, 64, 0); CHECK(peak(roll(20)) > .01); f.run("transport.stop"); CHECK(silent()); halt(); keyTrack("MIDI_NEW", false); }  // and the other way round
  where = "round 23, D7";  // two parts, one over the other
  { json a = pedal(4, 30), b = pedal(8, 30); b["id"] = "second"; b["position"] = 2; put(keys, {a, b}); from(0); roll(240); CHECK(peak(roll(20)) > .01); roll(240); CHECK(silent()); halt();
    a = pedal(8, 3); put(keys, {a, b}); from(0); roll(150); CHECK(peak(roll(20)) > .01); roll(300); CHECK(silent()); halt();
    b = pedal(8, 1.5); b["id"] = "second"; b["position"] = 4; a = pedal(16, 3); put(keys, {a, b}); from(0); roll(110); CHECK(silent()); halt(); put(keys, {}); f.c->engine->flush(); }  // no other holds it: up where it says
  where = "round 23, D2";  // recording switched off and on by hand while playing
  auto recorded = [&] { roll(20); QElapsedTimer w; w.start(); while (w.elapsed() < 900) pump(30); std::vector<json> got; for (const json& c : track(keys)["clips"]) for (const json& x : c["takes"]) if (const json* m = ops::midiOf(f.d->p(), x)) got.push_back(*m); return got; };
  auto feet = [](const json& m) { int n = 0; for (const json& e : m["events"]) n += jx::i(e, "data1") == 64 && jx::i(e, "value") >= 64; return n; };
  { keyTrack("MIDI_NEW", true); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(40); key(0xB0, 64, 127); key(0x90, 60); roll(60); f.run("transport.record"); roll(40); key(0x80, 60, 0); key(0xB0, 64, 0); key(0x90, 65); roll(40); f.run("transport.record"); roll(40); key(0x90, 72); roll(20); key(0x80, 72, 0); key(0x80, 65, 0); roll(20); f.run("transport.stop");
    const auto got = recorded(); std::fprintf(stderr, "takes %zu\n", got.size()); CHECK(got.size() == 2); std::set<int> second; for (const json& n : got[1]["notes"]) second.insert(jx::i(n, "pitch")); CHECK(feet(got[0]) == 1 && feet(got[1]) == 0); CHECK((second == std::set<int>{65, 72})); halt(); put(keys, {}); }
  where = "round 23, F68";  // what a device does not report
  { auto noteAt = [&](double ms) { f.c->engine->command({{"op", "setRecordOffset"}, {"frames", 0}, {"midiMs", ms}}); put(keys, {}); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(100); key(0x90, 60); roll(20); key(0x80, 60, 0); roll(20); f.run("transport.stop"); const auto got = recorded(); CHECK(got.size() == 1 && got[0]["notes"].size() == 1); const json& c = track(keys)["clips"][0]; const double at = ops::q0(c, f.s->tm()) + jx::d(got[0]["notes"][0], "startQn"); halt(); return at; };
    const double plain = noteAt(0), early = noteAt(-100), late = noteAt(50); std::fprintf(stderr, "note at %g, %g, %g\n", plain, early, late); CHECK(std::abs(plain - early - .2) < .01 && std::abs(late - plain - .1) < .01); keyTrack("MIDI_NEW", false); put(keys, {});
    auto soundAt = [&](int frames) { f.c->engine->command({{"op", "setRecordOffset"}, {"frames", frames}, {"midiMs", 0}}); put(wave, {}); f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, wave); t["recArm"] = true; t["recMode"] = "INPUT"; }); f.c->engine->flush(); f.s->setCursor(4); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(100); f.run("transport.stop"); recorded(); CHECK(onTrack(wave).size() == 1); const double at = ops::secStart(onTrack(wave)[0], f.s->tm()); halt(); return at; };
    const double a = soundAt(0), b = soundAt(4800), c = soundAt(-4800); std::fprintf(stderr, "audio at %g, %g, %g\n", a, b, c); CHECK(std::abs(b - a - .1) < .002 && std::abs(a - c - .1) < .002); f.d->edit("arm", [&](json& p) { (*Doc::track(p, wave))["recArm"] = false; }); f.c->engine->command({{"op", "setRecordOffset"}, {"frames", 0}, {"midiMs", 0}}); put(wave, {}); }
  where = "round 23, F69";  // the click as audio
  { f.d->edit("loop", [&](json& p) { p["loop"] = {{"start", 4}, {"end", 12}, {"enabled", true}, {"timeBase", "BEATS"}}; p["transport"]["clickDuringRecordOnly"] = true; }); const size_t had = f.d->p()["tracks"].size(); auto steps = undos(); f.run("transport.renderClick"); wait(); CHECK(undos() == steps + 1 && f.d->p()["tracks"].size() == had + 1); const json k = f.d->p()["tracks"].back(); CHECK(jx::s(k, "name") == "Click" && k["clips"].size() == 1);
    const json& c = k["clips"][0]; CHECK(std::abs(ops::q0(c, f.s->tm()) - 4) < 1e-3 && std::abs(ops::q1(c, f.s->tm()) - 12) < 1e-3); sonora::dsp::WavData w; const std::string src = jx::s(ops::activeTake(c)->at("source"), "mediaId"); for (const json& s : f.d->p()["pool"]["sources"]) if (jx::s(s, "id") == src) CHECK(sonora::dsp::loadWavFile(f.s->absPath(jx::s(s, "path")).toStdString(), w));
    auto loud = [&](double sec) { double m = 0; for (int i = int(sec * w.sampleRate); i < int((sec + .02) * w.sampleRate); ++i) m = std::max(m, double(std::abs(w.data[size_t(i) * w.channels]))); return m; }; std::fprintf(stderr, "click %g %g, between %g\n", loud(0), loud(.5), loud(.3)); CHECK(loud(0) > .5 && loud(.5) > .2 && loud(3.5) > .2 && loud(0) > loud(.5) * 1.3 && loud(2) > loud(1.5) * 1.3 && loud(.3) < 1e-4); f.run("edit.undo"); }
  where = "round 23, U68";
  { view(); f.run("view.zoomLoop"); const double w = (f.s->x(12) - f.s->x(4)) / canvas->width(); std::fprintf(stderr, "loop takes %g of the width\n", w); CHECK(w > .8 && w < 1 && f.s->x(4) > 0 && f.s->x(12) < canvas->width()); f.d->edit("loop", [&](json& p) { p["loop"]["enabled"] = false; }); }
  where = "round 23, D5";  // after the last repeat of a looped part there is nothing to delete
  { json c = note(0, 4, "Riff"); c["loopSource"] = true; c["length"] = 8; c["takes"][0]["source"]["midi"]["notes"].push_back(tune(1, 1, 60)); f.c->gridQn = 1; put(keys, {c}); emit f.c->openEditor(q(jx::s(track(keys)["clips"][0], "id"))); pump(80); f.run("editor.view.notes"); pump(80); ed::View* v = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>()) if (auto* x = dynamic_cast<ed::View*>(w); x && x->isVisible()) v = x; CHECK(v); f.run("editor.tool.select");
    auto twice = [&](double qn) { const QPointF at = v->pointAt(qn, 60) + QPointF(5, 0); press(v, at); release(v, at); QMouseEvent e(QEvent::MouseButtonDblClick, at, v->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(v, &e); release(v, at); pump(40); }; auto steps = undos(); twice(9); CHECK(notes().size() == 1 && undos() == steps); twice(5); CHECK(notes().empty()); put(keys, {}); }
  where = "round 23, D6";  // the end meets a neighbour, though the start is on the grid
  { put(wave, {part("one", 0, 1.3)}); const double len = ops::q1(onTrack(wave)[0], f.s->tm()), at = 8 + len - .08; put(wave, {part("one", 0, 1.3), part("two", f.s->tm().sec(at), 2)}); f.c->gridQn = 1; f.s->snapEnds = f.s->snapEvents = true; view(); const QPointF p(f.s->x(.6), trackY(wave) + 40); press(canvas, p); move(canvas, p + QPointF(4 * f.s->pxQn, 0)); move(canvas, p + QPointF(8 * f.s->pxQn, 0)); release(canvas, p + QPointF(8 * f.s->pxQn, 0)); pump(40);
    const double now = ops::q1(onTrack(wave)[0], f.s->tm()), now2 = ops::q1(onTrack(wave)[1], f.s->tm()); std::fprintf(stderr, "neighbour at %g, ends at %g\n", at, std::min(now, now2)); CHECK(std::abs(std::min(now, now2) - at) < 1e-3); f.s->snapEnds = f.s->snapEvents = false; }
  where = "round 23, F67";  // a range over a seam says how long the crossfade is
  { auto fade = [&](json one, json two, double before, double after) { put(wave, {one, two}); view(); const double seam = ops::q1(onTrack(wave)[0], f.s->tm()); f.s->setRange(seam - before, seam + after, {q(wave)}); f.run("event.crossfade"); pump(40); const json a = onTrack(wave)[0], b = onTrack(wave)[1]; return std::array<double, 4>{ops::q0(b, f.s->tm()) - seam, ops::q1(a, f.s->tm()) - seam, jx::d(jx::at(a, "fadeOut"), "length"), jx::d(jx::at(b, "fadeIn"), "length")}; };
    json two = part("two", 2, 2); two["takes"][0]["startOffset"] = 1.0; auto r = fade(part("one", 0, 2), two, 1, .5); std::fprintf(stderr, "%g..%g, %g s and %g s\n", r[0], r[1], r[2], r[3]); CHECK(std::abs(r[0] + 1) < 1e-3 && std::abs(r[1] - .5) < 1e-3 && std::abs(r[2] - .75) < 1e-3 && std::abs(r[3] - .75) < 1e-3);
    r = fade(part("one", 0, 2), part("two", 2, 2), 1, .5); CHECK(std::abs(r[0]) < 1e-3 && std::abs(r[1] - .5) < 1e-3 && std::abs(r[3] - .25) < 1e-3);  // nothing recorded before it
    f.s->clearRange(); f.c->select({}, {}); auto steps = undos(); said.clear(); f.run("event.crossfade"); CHECK(undos() == steps && !said.isEmpty()); }
  where = "round 23, D8";  // a cue send tied to the main mix, copied
  const std::string bus = add("track.addBus", "Room"), third = add("track.addAudio", "Third"); auto sendsOf = [&](const std::string& t) { return track(t).value("sends", json::array()); }; auto racked = [&](const std::string& t) { int n = 0; if (track(t).contains("fx")) for (const json& x : track(t)["fx"].value("slots", json::array())) n += jx::s(x, "pluginId") == "sonora.compressor"; return n; };
  { json p = f.d->p(); const std::string s = mix::addSend(p, wave, bus, "PRE_FADER"); json& x = *mix::send(*Doc::track(p, wave), s); x["extra"]["followMain"] = true; x["level"] = 1.0; json& to = *Doc::track(p, third); to["volume"] = .25; to["pan"] = -.5; const std::string made = mix::copySend(p, wave, s, third); const json& got = *mix::send(*Doc::track(p, third), made); CHECK(std::abs(jx::d(got, "level") - .25) < 1e-9 && std::abs(jx::d(got, "pan") + .5) < 1e-9); }
  where = "round 23, D1, D3";  // the racks of the inspector
  { f.run("view.inspector"); if (!f.w.findChild<QWidget*>("inspector") || !f.w.findChild<QWidget*>("inspector")->isVisible()) f.run("view.inspector"); std::string x, y; f.d->edit("buses", [&](json& j) { x = mix::addChannel(j, "BUS", "X"); y = mix::addChannel(j, "BUS", "Y"); mix::addSend(j, x, y, "POST_FADER"); mix::addGroup(j, {wave, third}, "Pair"); j["groups"].back()["params"] = json::array({"INSERTS", "SENDS"}); });
    auto pick = [&](const std::string& t, const QString& button, const QString& item) { f.c->select({q(t)}, {}); pump(200); QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); pump(60); QPushButton* b = nullptr; for (auto* k : f.w.findChildren<QPushButton*>()) if (k->text() == button && k->isVisible()) b = k; CHECK(b); bool done = false;
      QTimer::singleShot(100, &f.w, [&] { if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) { std::function<void(QMenu*)> walk = [&](QMenu* mm) { for (QAction* a : mm->actions()) { if (a->menu()) walk(a->menu()); else if (!done && a->text() == item && a->isEnabled()) { done = true; a->trigger(); return; } } }; walk(m); m->close(); } }); b->click(); pump(200); return done; };
    CHECK(!pick(y, "+ Send", "X") && sendsOf(y).empty()); CHECK(pick(x, "+ Send", "Y") && sendsOf(x).size() == 1);
    CHECK(pick(wave, "+ Send", "X") && sendsOf(wave).size() == 1 && sendsOf(third).size() == 1);
    f.s->addPlugin("sonora.compressor", "Comp", false, "BUILTIN", q(wave)); CHECK(racked(wave) == 1 && racked(third) == 1); std::string fx; for (const json& k : track(wave)["fx"]["slots"]) fx = jx::s(k, "id"); f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, wave), "fx:" + fx + ":wet"); ops::addPoint(l, 0, .5); });
    f.c->select({q(wave)}, {}); pump(200); QCheckBox* on = nullptr; for (auto* k : f.w.findChildren<QCheckBox*>()) if (k->accessibleName() == "Active" && k->isVisible()) on = k; CHECK(on); on->click(); pump(60); auto off = [&](const std::string& t) { bool b = false; for (const json& k : track(t)["fx"]["slots"]) b = jx::b(k, "bypass"); return b; }; CHECK(off(wave) && off(third));
    auto lanesOf = [&](const std::string& t) { int n = 0; for (const json& l : jx::arr(track(t), "automation")) n += jx::s(l, "target").rfind("fx:", 0) == 0; return n; }; CHECK(lanesOf(wave) == 1); CHECK(pick(wave, "...", "Remove") && racked(wave) == 0 && racked(third) == 0 && lanesOf(wave) == 0); }
  where = "round 23, U67, U69";  // the list of groups
  { f.run("view.mixer"); pump(150); auto* g = f.w.findChild<QListWidget*>("groupList"); CHECK(g && g->isVisible() && g->count() == 1 && g->item(0)->text() == "Pair" && g->item(0)->toolTip() == "Wave, Third"); if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) f.w.grab().save(shots + "/r23_groups.png");
    auto steps = undos(); g->item(0)->setCheckState(Qt::Unchecked); pump(60); CHECK(undos() == steps + 1 && !jx::b(f.d->p()["groups"][0], "active", true)); g->item(0)->setText("Drums"); pump(60); CHECK(jx::s(f.d->p()["groups"][0], "name") == "Drums"); g->item(0)->setText("  "); pump(60); CHECK(jx::s(f.d->p()["groups"][0], "name") == "Drums" && g->item(0)->text() == "Drums"); g->item(0)->setCheckState(Qt::Checked); pump(60);
    auto menu = [&](const char* what) { emit g->customContextMenuRequested(g->visualItemRect(g->item(0)).center()); pump(40); QMenu* m = nullptr; for (QMenu* x : f.w.findChildren<QMenu*>("groupListMenu")) if (x->isVisible()) m = x; CHECK(m); QAction* a = nullptr; for (QAction* x : m->actions()) if (x->text() == what) a = x; CHECK(a); a->trigger(); if (QPointer<QMenu> still = m) still->close(); pump(60); };
    auto edits = [&] { const json& l = f.d->p()["groups"][0]["params"]; return std::find(l.begin(), l.end(), json("EDIT")) != l.end(); }; CHECK(!edits()); menu("Editing"); CHECK(edits()); menu("Editing"); CHECK(!edits()); f.c->select({}, {}); menu("Select its channels"); CHECK((f.c->tracks == QSet<QString>{q(wave), q(third)})); menu("Remove the group"); CHECK(f.d->p()["groups"].empty() && jx::arr(track(wave), "groupIds").empty() && !g->isVisible()); }
}

void testRound24(const QString& dir) {
  where = "round 24";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  auto cc = [](double at, int v, int n = 64) { return json{{"id", "e" + std::to_string(at) + std::to_string(v)}, {"kind", "CC"}, {"positionQn", at}, {"channel", 0}, {"data1", n}, {"value", v}}; };
  auto pedal = [&](double len, double up) { json c = lone(1); c["length"] = len; json& e = c["takes"][0]["source"]["midi"]["events"]; e = json::array(); e.push_back(cc(.5, 127)); e.push_back(cc(up, 0)); return c; };
  auto silent = [&] { roll(300); return peak(roll(20)) < .005; };
  auto recorded = [&] { roll(20); QElapsedTimer w; w.start(); while (w.elapsed() < 900) pump(30); std::vector<json> got; for (const json& c : track(keys)["clips"]) for (const json& x : c["takes"]) if (const json* m = ops::midiOf(f.d->p(), x)) got.push_back(*m); return got; };
  auto feet = [](const json& m) { int n = 0; for (const json& e : m["events"]) n += jx::i(e, "data1") == 64 && jx::i(e, "value") >= 64; return n; };
  where = "round 24, D1";  // what is let go while the track does not listen
  { keyTrack("MIDI_NEW", true); put(keys, {pedal(2, 1.5)}); f.c->engine->flush(); key(0xB0, 64, 127); keyTrack("MIDI_NEW", false); f.c->engine->flush(); roll(4); key(0xB0, 64, 0); keyTrack("MIDI_NEW", true); f.c->engine->flush(); from(0); CHECK(silent()); halt();
    put(keys, {}); f.c->engine->flush(); key(0x90, 60); CHECK(peak(roll(20)) > .01); keyTrack("MIDI_NEW", false); f.c->engine->flush(); CHECK(silent()); key(0x80, 60, 0); }
  where = "round 24, D5";  // disarmed and armed again between two takes
  { keyTrack("MIDI_NEW", true); put(keys, {}); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(40); key(0xB0, 64, 127); key(0x90, 60); key(0x90, 62); roll(40); keyTrack("MIDI_NEW", false); f.c->engine->flush(); roll(20); key(0x80, 62, 0); roll(20); keyTrack("MIDI_NEW", true); f.c->engine->flush(); roll(30); key(0x90, 72); roll(20); key(0x80, 72, 0); key(0x80, 60, 0); key(0xB0, 64, 0); roll(20); f.run("transport.stop");
    const auto got = recorded(); std::fprintf(stderr, "takes %zu\n", got.size()); CHECK(got.size() == 2); std::set<int> second; for (const json& n : got[1]["notes"]) second.insert(jx::i(n, "pitch")); CHECK((second == std::set<int>{60, 72})); CHECK(feet(got[0]) == 1 && feet(got[1]) == 1); halt(); put(keys, {}); }
  where = "round 24, D3";  // moved to before the take
  { f.c->engine->command({{"op", "setRecordOffset"}, {"frames", 0}, {"midiMs", -200}}); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(2); key(0x90, 60); key(0x80, 60, 0); roll(100); key(0x90, 64); key(0x80, 64, 0); roll(20); f.run("transport.stop"); const auto got = recorded(); f.c->engine->command({{"op", "setRecordOffset"}, {"frames", 0}, {"midiMs", 0}});
    CHECK(got.size() == 1 && got[0]["notes"].size() == 2); bool first = false; for (const json& n : got[0]["notes"]) if (jx::i(n, "pitch") == 60) { first = jx::d(n, "startQn") < 1e-6 && jx::d(n, "lengthQn") > .02 && jx::d(n, "lengthQn") < .3; } CHECK(first); keyTrack("MIDI_NEW", false); put(keys, {}); f.c->engine->flush(); halt(); }
  where = "round 24, D2";  // a short event over a long one
  { json p = f.d->p(); Doc::track(p, wave)->at("clips") = json::array({part("one", 0, 4), part("two", 1, 1)}); const json was = *Doc::track(p, wave); const TimeMap m(p); CHECK(ops::crossfadeRange(p, {q(wave)}, m.qn(.7), m.qn(1.3), m) == 0 && *Doc::track(p, wave) == was); }
  const std::string bus = add("track.addBus", "Room"), third = add("track.addAudio", "Third");
  where = "round 24, D4, D6";  // the boxes of the inspector turn the group
  { if (!f.w.findChild<QWidget*>("inspectorFader")) {} f.run("view.inspector"); auto box = [&](const char* name) { QDoubleSpinBox* b = nullptr; for (auto* x : f.w.findChildren<QDoubleSpinBox*>()) if (x->accessibleName() == name && x->isVisible()) b = x; return b; }; f.c->select({q(wave)}, {}); pump(100); if (!box("Volume")) { f.run("view.inspector"); pump(100); } CHECK(box("Volume"));
    f.d->edit("pair", [&](json& j) { mix::addGroup(j, {wave, third}, "Pair"); j["groups"].back()["params"] = json::array({"VOLUME", "PAN", "SENDS"}); for (const auto& t : {wave, third}) mix::addSend(j, t, bus); (*Doc::track(j, third))["volume"] = .5; (*Doc::track(j, third))["sends"][0]["level"] = .5; }); pump(100);
    auto steps = undos(); auto level = [&](const std::string& t) { return jx::d(track(t), "volume", 1); }; auto send0 = [&](const std::string& t) { return jx::d(track(t)["sends"][0], "level", 1); };
    for (double db : {-12., -100., -50., 0.}) box("Volume")->setValue(db); std::fprintf(stderr, "volumes %g %g\n", level(wave), level(third)); CHECK(undos() == steps + 1 && std::abs(level(wave) - 1) < 1e-3 && std::abs(level(third) - .5) < 1e-3); box("Volume")->setValue(-6); CHECK(std::abs(level(third) - .25) < .01); pump(700);
    box("Pan")->setValue(-50); CHECK(std::abs(jx::d(track(third), "pan") + .5) < 1e-6 && std::abs(jx::d(track(wave), "pan") + .5) < 1e-6); pump(700);
    for (double db : {-50., -100., -50., 0.}) box("Room")->setValue(db); std::fprintf(stderr, "sends %g %g\n", send0(wave), send0(third)); CHECK(std::abs(send0(wave) - 1) < 1e-3 && std::abs(send0(third) - .5) < 1e-3); pump(700); }
  where = "round 24, F70";  // how audio is stretched
  { writeAudio(dir + "/sine.wav", 4, 48000, [](double s) { return .5 * std::sin(6.283185307 * 440 * s); }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "sine"}, {"name", "sine"}, {"path", (dir + "/sine.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); p["groups"] = json::array(); for (const auto& t : {wave, third}) { json& k = *Doc::track(p, t); k["sends"] = json::array(); k["volume"] = 1.0; k["pan"] = 0.0; k["groupIds"] = json::array(); } });
    json c = part("sine", 0, 3); c["takes"][0]["playRate"] = .5; put(wave, {c}); f.c->select({q(wave)}, {}); pump(100); QComboBox* mode = nullptr; for (auto* x : f.w.findChildren<QComboBox*>()) if (x->isVisible() && x->findData("REPITCH") >= 0) mode = x; CHECK(mode && mode->count() == 4);
    auto tone = [&](const char* algo) { mode = nullptr; for (auto* x : f.w.findChildren<QComboBox*>()) if (x->isVisible() && x->findData("REPITCH") >= 0) mode = x; CHECK(mode); const int i = mode->findData(algo); mode->setCurrentIndex(i); emit mode->activated(i); pump(60); const auto v = play(80); int n = 0; for (size_t k = 1; k < v.size(); ++k) n += v[k - 1] < 0 && v[k] >= 0; return n * 48000. / double(v.size()); };
    const double a = tone("DEFAULT"), d = tone("sonora.granular"), t2 = tone("REPITCH"), s = tone("sonora.wsola"); std::fprintf(stderr, "sound %g Hz, drums %g, tape %g, solo %g\n", a, d, t2, s); CHECK(std::abs(a - 440) < 12 && std::abs(t2 - 220) < 6 && std::abs(s - 440) < 15 && d > 300); CHECK(jx::s(track(wave)["extra"], "stretchAlgo") == "sonora.wsola"); tone("DEFAULT"); CHECK(!jx::at(track(wave), "extra").contains("stretchAlgo")); }
  where = "round 24, F72";  // tape style
  { put(wave, {part("one", 0, 4)}); std::vector<float> voice(512, .1f); const float* in[2] = {voice.data(), voice.data()}; auto heard = [&](bool tape, const char* mon) { f.c->engine->command({{"op", "setTapeMonitor"}, {"enabled", tape}}); f.d->edit("mon", [&](json& p) { json& t = *Doc::track(p, wave); t["monitor"] = mon; t["input"] = {{"kind", "HARDWARE"}, {"channelStart", 0}, {"channelCount", 1}}; ops::setInput(t, "hw:0:1"); }); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); for (int i = 0; i < 60; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(in, 2, out, 2, 512); } const double x = l[300]; f.run("transport.stop"); roll(8); pump(40); return x; };
    const double none = heard(true, "OFF"), both = heard(false, "ON"), only = heard(true, "ON"); std::fprintf(stderr, "track %g, with input %g, tape %g\n", none, both, only); CHECK(none > .1 && both > none * 1.1 && std::abs(both - none - only) < .01 && only > .01); f.c->engine->command({{"op", "setTapeMonitor"}, {"enabled", false}}); f.d->edit("mon", [&](json& p) { (*Doc::track(p, wave))["monitor"] = "AUTO"; }); }
  where = "round 24, F71";  // the feel of one part for another
  { json late = note(0, 4, "Lazy"), stiff = note(4, 4, "Stiff"); for (int k = 0; k < 8; ++k) { late["takes"][0]["source"]["midi"]["notes"].push_back(tune(k * .5 + (k % 2 ? .08 : 0), .2, 60)); stiff["takes"][0]["source"]["midi"]["notes"].push_back(tune(k * .5 + .03, .2, 60)); } f.c->gridQn = .5; put(keys, {late, stiff}); f.c->select({}, {}); said.clear(); auto steps = undos(); f.run("groove.take"); CHECK(undos() == steps && !said.isEmpty());
    auto timing = [&] { std::vector<double> v; for (const json& n : ops::midiOf(f.d->p(), *ops::activeTake(track(keys)["clips"][1]))->at("notes")) v.push_back(jx::d(n, "startQn")); std::sort(v.begin(), v.end()); return v; }; std::vector<double> feel, plain; for (int k = 0; k < 8; ++k) { feel.push_back(k * .5 + (k % 2 ? .08 : 0)); plain.push_back(k * .5); }
    f.c->select({}, {jx::q(track(keys)["clips"][0], "id")}); f.run("groove.take"); wait(); CHECK(f.d->p()["grooves"].size() == 1 && ops::groove(f.d->p())); { std::unique_ptr<QWidget> bar(shell::createToolbar(f.s, nullptr)); auto* b = bar->findChild<QPushButton*>("groove"); CHECK(b && b->text() == "Lazy"); } f.c->select({}, {jx::q(track(keys)["clips"][1], "id")}); f.run("event.quantize"); wait(); same("with the groove", timing(), feel);
    f.s->setGroove(""); f.run("event.quantize"); wait(); same("with the grid", timing(), plain); f.s->setGroove(jx::s(f.d->p()["grooves"][0], "id")); emit f.c->openEditor(jx::q(track(keys)["clips"][1], "id")); pump(80); f.run("editor.view.notes"); pump(60);
    writeAudio(dir + "/hits.wav", 4, 48000, [](double s) { double x = 0; for (int k = 0; k < 8; ++k) { const double u = s - k * .25 - (k % 2 ? .04 : 0) - .02; if (u >= 0 && u < .1) x += .8 * std::exp(-u * 60) * std::sin(6.283185307 * 900 * u); } return x; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "hits"}, {"name", "hits"}, {"path", (dir + "/hits.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); });
    put(wave, {part("hits", 0, 2)}); f.c->select({}, {jx::q(track(wave)["clips"][0], "id")}); f.run("groove.take"); wait(); const json* g = ops::groove(f.d->p()); CHECK(g && f.d->p()["grooves"].size() == 2); double even = 0, odd = 0; for (const json& s : (*g)["steps"]) (int(std::lround(jx::d(s, "positionQn") * 2)) % 2 ? odd : even) += jx::d(s, "offsetQn") / 4; std::fprintf(stderr, "attacks: on %g, off %g\n", even, odd); CHECK((*g)["steps"].size() == 8 && std::abs(odd - even - .08) < .03); f.s->setGroove(""); }
  where = "round 24, U70";
  { f.d->edit("key", [&](json& p) { p["keyEvents"] = json::array(); }); CHECK(f.s->keyText(0).isEmpty()); f.s->setGlobalText("key", "", 0, "A minor"); f.s->setGlobalText("key", "", 8, "Eb"); int at = -1; CHECK(f.s->keyText(4, &at) == "A minor" && at == 0); CHECK(f.s->keyText(9, &at) == "D# major" && at == 1);
    std::unique_ptr<QWidget> bar(shell::createTransport(f.s, &f.w)); bar->show(); auto* b = bar->findChild<QPushButton*>("key"); CHECK(b); f.s->setCursor(0); pump(60); CHECK(b->text() == "Am"); answer("G major"); b->click(); pump(60); CHECK(f.s->keyText(0) == "G major" && f.s->keyText(9) == "D# major" && f.d->p()["keyEvents"].size() == 2 && b->text() == "G"); }
  where = "round 24, U72";  // one alone, with Alt
  { f.run("view.mixer"); pump(150); auto on = [&](const char* k) { QStringList v; for (const json& t : f.d->p()["tracks"]) if (!std::strcmp(k, "monitor") ? jx::s(t, k, "AUTO") == "ON" : jx::b(t, k)) v << jx::q(t, "name"); return v; }; json p = f.d->p();
    f.d->edit("arm", [&](json& j) { for (const auto& t : {wave, third}) { (*Doc::track(j, t))["recArm"] = true; (*Doc::track(j, t))["monitor"] = "ON"; } }); pump(80); auto alt = [&](const std::string& t, const char* name) { QWidget* w = nullptr; for (QWidget* x : f.w.findChildren<QWidget*>(name)) if (x->isVisible()) for (QWidget* u = x; u; u = u->parentWidget()) if (u->objectName() == q("strip." + t)) w = x; CHECK(w); const QPointF at(6, 6); QMouseEvent a(QEvent::MouseButtonPress, at, w->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier), z(QEvent::MouseButtonRelease, at, w->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::AltModifier); QApplication::sendEvent(w, &a); QApplication::sendEvent(w, &z); pump(60); };
    alt(keys, "mixer.record"); std::fprintf(stderr, "armed: %s\n", qPrintable(on("recArm").join(','))); CHECK(on("recArm") == QStringList{"Keys"}); alt(third, "mixer.monitor"); CHECK(on("monitor") == QStringList{"Third"}); alt(third, "mixer.monitor"); CHECK(on("monitor").isEmpty()); f.d->edit("arm", [&](json& j) { mix::onlyFlag(j, {keys}, "recArm"); }); CHECK(on("recArm").isEmpty()); }
  where = "round 24, narrow";  // the transport on a small screen
  { QWidget host; auto* box = new QHBoxLayout(&host); box->setContentsMargins(0, 0, 0, 0); QWidget* bar = shell::createTransport(f.s, &host); box->addWidget(bar); const int full = bar->sizeHint().width(), least = bar->minimumSizeHint().width(); auto items = [&] { int n = 0; for (QLabel* x : bar->findChildren<QLabel*>()) n += x->isVisible() && x->text().startsWith("CPU"); return n; }; host.resize(full + 40, 60); host.show(); pump(40); CHECK(items() == 1); host.resize(least + 20, 60); pump(40); std::fprintf(stderr, "transport %d, at least %d\n", full, least); CHECK(least < full - 150 && bar->width() < full - 100 && items() == 0); host.resize(full + 40, 60); pump(40); CHECK(items() == 1); }
  if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) { f.w.grab().save(shots + "/r24_mixer.png"); std::unique_ptr<QWidget> a(shell::createTransport(f.s, nullptr)); a->resize(1480, 60); a->grab().save(shots + "/r24_transport.png"); }
}

void testRound25(const QString& dir) {
  where = "round 25";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  auto cc = [](double at, int v, int n = 64) { return json{{"id", "e" + std::to_string(at) + std::to_string(v)}, {"kind", "CC"}, {"positionQn", at}, {"channel", 0}, {"data1", n}, {"value", v}}; };
  auto pedal = [&](double len, double up) { json c = lone(1); c["length"] = len; json& e = c["takes"][0]["source"]["midi"]["events"]; e = json::array(); e.push_back(cc(.5, 127)); e.push_back(cc(up, 0)); return c; };
  auto silent = [&] { roll(300); return peak(roll(20)) < .005; };
  auto recorded = [&] { roll(20); QElapsedTimer w; w.start(); while (w.elapsed() < 900) pump(30); std::vector<json> got; for (const json& c : track(keys)["clips"]) for (const json& x : c["takes"]) if (const json* m = ops::midiOf(f.d->p(), x)) got.push_back(*m); return got; };
  auto feet = [](const json& m) { int n = 0; for (const json& e : m["events"]) n += jx::i(e, "data1") == 64 && jx::i(e, "value") >= 64; return n; };
  where = "round 25, D1";  // another channel while a key and the pedal are down
  { auto channel = [&](int c) { f.d->edit("ch", [&](json& p) { (*Doc::track(p, keys))["input"]["midiChannel"] = c; }); f.c->engine->flush(); };
    for (const auto& [a, b, on] : {std::tuple{2, 3, 1}, {0, 1, 4}, {4, 5, 3}}) { keyTrack("MIDI_NEW", true); channel(a); key(0xB0 | on, 64, 127); key(0x90 | on, 60); CHECK(peak(roll(20)) > .01); channel(b); key(0x80 | on, 60, 0); key(0xB0 | on, 64, 0); const bool ok = silent(); if (!ok) std::fprintf(stderr, "channel %d to %d hangs\n", a, b); CHECK(ok); halt(); }
    keyTrack("MIDI_NEW", false); f.c->engine->flush(); }
  where = "round 25, D6";  // monitored, armed on the way for the first time
  { auto mon = [&](const char* m) { f.d->edit("mon", [&](json& p) { (*Doc::track(p, keys))["monitor"] = m; }); f.c->engine->flush(); }; const std::string other = add("track.addAudio", "Other"); (void)other; mon("ON"); put(keys, {}); f.d->edit("arm", [&](json& p) { (*Doc::track(p, wave))["recArm"] = true; }); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.record"); if (!f.s->playing) f.run("transport.play"); roll(40); key(0xB0, 64, 127); key(0x90, 60); roll(40); keyTrack("MIDI_NEW", true); f.c->engine->flush(); roll(40); key(0x90, 72); roll(20); key(0x80, 72, 0); key(0x80, 60, 0); key(0xB0, 64, 0); roll(20); f.run("transport.stop");
    const auto got = recorded(); CHECK(got.size() == 1); std::set<int> heard; for (const json& n : got[0]["notes"]) heard.insert(jx::i(n, "pitch")); CHECK((heard == std::set<int>{60, 72})); CHECK(feet(got[0]) == 1); mon("AUTO"); keyTrack("MIDI_NEW", false); f.d->edit("arm", [&](json& p) { (*Doc::track(p, wave))["recArm"] = false; }); put(keys, {}); put(wave, {}); halt(); }
  where = "round 25, D4";  // a short event inside a long one
  { json p = f.d->p(); const TimeMap m(p); auto three3 = [&] { Doc::track(p, wave)->at("clips") = json::array({part("one", 0, 3), part("two", 1, .5), part("three", 2.5, 1.5)}); (*Doc::track(p, wave))["clips"][0]["fadeOut"] = {{"length", 1.0}, {"shape", "LINEAR"}}; }; auto clip = [&](int n) -> const json& { return Doc::track(p, wave)->at("clips")[size_t(n)]; };
    three3(); const json inner = clip(1); CHECK(ops::crossfadeRange(p, {q(wave)}, m.qn(2.6), m.qn(2.9), m) == 1); CHECK(std::abs(jx::d(clip(0)["fadeOut"], "length") - .3) < 1e-3 && std::abs(jx::d(clip(2)["fadeIn"], "length") - .3) < 1e-3 && clip(1) == inner);
    three3(); const json long1 = clip(0), within = clip(1); CHECK(ops::crossfade(p, {jx::q(clip(0), "id"), jx::q(clip(1), "id")}, .01, m) == 0 && clip(0) == long1); CHECK(ops::crossfade(p, {jx::q(clip(0), "id"), jx::q(clip(1), "id"), jx::q(clip(2), "id")}, .01, m) == 1 && std::abs(jx::d(clip(2)["fadeIn"], "length") - .01) < 1e-6 && clip(1) == within); }
  where = "round 25, D5";  // pitched and backwards
  { writeAudio(dir + "/sweep.wav", 4, 48000, [](double s) { return s < 1 ? .5 * std::sin(6.283185307 * 440 * s) : 0.; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "sweep"}, {"name", "sweep"}, {"path", (dir + "/sweep.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); });
    auto sound = [&](double semis, double rate, const char* algo) { json c = part("sweep", 0, 2 / rate); c["takes"][0]["reverse"] = true; c["takes"][0]["pitchSemis"] = semis; c["takes"][0]["playRate"] = rate; f.d->edit("algo", [&](json& p) { jx::obj(*Doc::track(p, wave), "extra")["stretchAlgo"] = algo; }); put(wave, {c}); f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); auto v = roll(int(2 / rate * 48000 / 512) - 4); f.run("transport.stop"); roll(8); pump(40); return v; };
    auto tone = [](const std::vector<float>& v, double a, double b) { int n = 0; for (size_t k = size_t(a * 48000); k < size_t(b * 48000); ++k) n += v[k - 1] < 0 && v[k] >= 0; return n / (b - a); };
    auto up = sound(12, 1, "DEFAULT"), as = sound(0, 1, "DEFAULT"), slow = sound(0, .5, "DEFAULT"), tape = sound(0, .5, "REPITCH"), solo = sound(12, 1, "sonora.wsola"); std::fprintf(stderr, "backwards: %g Hz, +12 %g, solo %g, half speed %g, tape %g\n", tone(as, 1.2, 1.8), tone(up, 1.2, 1.8), tone(solo, 1.2, 1.8), tone(slow, 2.4, 3.6), tone(tape, 2.4, 3.6));
    CHECK(std::abs(tone(as, 1.2, 1.8) - 440) < 6 && std::abs(tone(up, 1.2, 1.8) - 880) < 20 && std::abs(tone(solo, 1.2, 1.8) - 880) < 30 && std::abs(tone(slow, 2.4, 3.6) - 440) < 12 && std::abs(tone(tape, 2.4, 3.6) - 220) < 6); auto start = [](const std::vector<float>& v) { for (size_t k = 0; k < v.size(); ++k) if (std::abs(v[k]) > .1) return double(k) / 48000; return -1.; }; std::fprintf(stderr, "starts at %g, +12 %g, half %g\n", start(as), start(up), start(slow)); CHECK(std::abs(start(as) - 1) < .02 && std::abs(start(up) - 1) < .04 && std::abs(start(slow) - 2) < .06);
    f.c->select({q(wave)}, {jx::q(track(wave)["clips"][0], "id")}); pump(100); auto pitch = [&] { QDoubleSpinBox* b = nullptr; for (auto* x : f.w.findChildren<QDoubleSpinBox*>()) if (x->accessibleName() == "Pitch" && x->isVisible()) b = x; return b; }; if (!pitch()) { f.run("view.inspector"); pump(100); } CHECK(pitch() && pitch()->isEnabled()); f.d->edit("algo", [&](json& p) { jx::obj(*Doc::track(p, wave), "extra")["stretchAlgo"] = "REPITCH"; }); pump(60); CHECK(!pitch()->isEnabled() && !pitch()->toolTip().isEmpty()); f.d->edit("algo", [&](json& p) { jx::obj(*Doc::track(p, wave), "extra").erase("stretchAlgo"); }); pump(60); CHECK(pitch()->isEnabled()); }
  where = "round 25, D3";  // the groove of a loop
  { writeAudio(dir + "/beat.wav", 1, 48000, [](double s) { double x = 0; for (int k = 0; k < 4; ++k) { const double u = s - k * .25 - (k % 2 ? .04 : .005); if (u >= 0 && u < .1) x += .8 * std::exp(-u * 60) * std::sin(6.283185307 * 900 * u); } return x; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "beat"}, {"name", "beat"}, {"path", (dir + "/beat.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 48000}, {"channels", 1}, {"durationSeconds", 1}}); });
    json c = part("beat", 0, 4); c["loopSource"] = true; put(wave, {c}); f.c->gridQn = .5; f.c->select({}, {jx::q(track(wave)["clips"][0], "id")}); f.run("groove.take"); wait(); const json* g = ops::groove(f.d->p()); CHECK(g); int late = 0; for (const json& x : (*g)["steps"]) late += jx::d(x, "offsetQn") > .05; std::fprintf(stderr, "steps %zu, late %d\n", (*g)["steps"].size(), late); CHECK((*g)["steps"].size() == 16 && late == 8); f.s->setGroove(""); }
  where = "round 25, D2";  // a small screen
  auto widest = [&] { for (QWidget* x : f.w.findChildren<QWidget*>()) if (x->isVisible() && x->minimumSizeHint().width() > 1000) std::fprintf(stderr, "  %s %s needs %d\n", x->metaObject()->className(), qPrintable(x->objectName()), x->minimumSizeHint().width()); std::fprintf(stderr, "  a word is %d wide\n", f.w.fontMetrics().horizontalAdvance("Strength")); };
  { f.w.resize(1280, 760); pump(60); std::fprintf(stderr, "window %d, at least %d\n", f.w.width(), f.w.minimumSizeHint().width()); widest(); CHECK(f.w.width() == 1280 && f.w.minimumSizeHint().width() <= 1280);
    const QString own = qApp->styleSheet(); qApp->setStyleSheet(own + " * { font-family: monospace; font-size: 13pt; }"); pump(80); f.w.resize(1280, 760); pump(80); std::fprintf(stderr, "wider font: window %d, at least %d\n", f.w.width(), f.w.minimumSizeHint().width()); widest(); const bool fits = f.w.width() == 1280 && f.w.minimumSizeHint().width() <= 1280; if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) f.w.grab().save(shots + "/r25_wide.png"); qApp->setStyleSheet(own); pump(80); CHECK(fits); f.w.resize(1480, 900); pump(60); }
  where = "round 25, F73";
  { ride(wave, {1, 2, 3}); f.d->edit("pan", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, wave), "pan"); ops::addPoint(l, 0, .2); }); ride(keys, {1, 2}); f.c->select({q(wave)}, {}); const auto steps = undos(); f.run("track.clearAutomation"); CHECK(undos() == steps + 1 && points(wave).empty() && points(keys).size() == 2); for (const json& l : track(wave)["automation"]) CHECK(l["points"].empty()); said.clear(); f.run("track.clearAutomation"); CHECK(undos() == steps + 1 && said.size() == 1); f.run("edit.undo"); CHECK(points(wave).size() == 3); }
  where = "round 25, F75";
  { f.d->edit("marks", [&](json& p) { p["regions"] = json::array(); p["markers"] = json::array(); for (const auto& [at, n] : {std::pair{4., "Verse"}, {0., "Intro"}, {6., "Chorus"}}) p["markers"].push_back({{"id", newId("mk")}, {"name", n}, {"position", at}, {"timeBase", "BEATS"}}); }); const double end = arrange::projectEnd(f.d->p(), f.s->tm()); const auto steps = undos(); f.run("section.fromMarkers"); CHECK(undos() == steps + 1); is("sections", regions(), {{0, "Intro"}, {4, "Verse"}, {6, "Chorus"}}); for (const json& r : f.d->p()["regions"]) if (jx::s(r, "name") == "Chorus") CHECK(std::abs(jx::d(r, "end") - end) < 1e-6); else if (jx::s(r, "name") == "Verse") CHECK(jx::d(r, "end") == 6); said.clear(); f.run("section.fromMarkers"); CHECK(undos() == steps + 1 && said.size() == 1);
    f.d->edit("one", [&](json& p) { p["regions"].erase(1); }); f.run("section.fromMarkers"); CHECK(regions().size() == 3); }
  where = "round 25, U73";  // the click on Main
  { f.run("view.mixer"); pump(150); if (!f.w.findChild<QToolButton*>("click") || !f.w.findChild<QToolButton*>("click")->isVisible()) { f.run("view.mixer"); pump(150); } auto* b = f.w.findChild<QToolButton*>("click"); auto* s = f.w.findChild<QSlider*>("clickLevel"); CHECK(b && s && b->isVisible()); auto t = [&]() -> json { return jx::at(std::as_const(f.d->p()), "transport"); }; const bool was = jx::b(t(), "metronome"); b->click(); pump(40); CHECK(jx::b(t(), "metronome") == !was && b->isChecked() == !was); f.run("transport.metronome"); pump(60); CHECK(b->isChecked() == was);
    CHECK(s->value() == 0); s->setValue(-20); CHECK(std::abs(jx::d(t(), "clickAccentGain") - .1) < 1e-3 && std::abs(jx::d(t(), "clickGain") - .05) < 1e-3); s->setValue(-40); s->setValue(0); CHECK(std::abs(jx::d(t(), "clickAccentGain") - 1) < 1e-3 && std::abs(jx::d(t(), "clickGain") - .5) < 1e-3); f.d->edit("g", [&](json& p) { p["transport"]["clickAccentGain"] = .5; }); pump(80); CHECK(s->value() == -6); }
  where = "round 25, tools";  // Main stays in sight
  { auto* bar = f.w.findChild<QWidget*>("tools"); auto* main = f.w.findChild<QWidget*>("strip.master"); CHECK(bar && main); auto seen = [&] { return main->visibleRegion().boundingRect().width() == main->width(); }; const QString own = qApp->styleSheet(); for (bool wide : {false, true}) { qApp->setStyleSheet(wide ? own + " * { font-family: monospace; font-size: 13pt; }" : own); pump(80); const int least = bar->minimumSizeHint().width(); for (int w : {2800, 1480, 1280, 2800}) { f.w.resize(w, 900); pump(80); int text = 0; for (auto* b : bar->findChildren<QToolButton*>()) text += b->toolButtonStyle() == Qt::ToolButtonTextBesideIcon && !b->icon().isNull() && !b->text().isEmpty(); std::fprintf(stderr, "at %d: tools %d (at least %d), %d with text, main %s\n", w, bar->width(), bar->minimumSizeHint().width(), text, seen() ? "seen" : "cut"); const bool huge = f.w.fontMetrics().horizontalAdvance("Strength") > 70;  // then the tools have nothing left to drop in a narrow window
      CHECK((seen() || (huge && w < 1500 && text == 0)) && std::abs(bar->minimumSizeHint().width() - least) < 20); if (w == 2800) CHECK(text >= 4); } } qApp->setStyleSheet(own); f.w.resize(1480, 900); pump(60); }
  where = "round 25, U74";  // the large panner
  { auto strip = [&](const std::string& t) { QWidget* w = nullptr; for (QWidget* x : f.w.findChildren<QWidget*>(q("strip." + t))) if (x->isVisible()) w = x; CHECK(w); return w; }; auto* pan = strip(wave)->findChild<QWidget*>("pan"); CHECK(pan); auto twice = [&] { QMouseEvent e(QEvent::MouseButtonDblClick, QPointF(20, 8), pan->mapToGlobal(QPointF(20, 8)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(pan, &e); pump(60); }; twice(); QPointer<QWidget> big = f.w.findChild<QWidget*>("finePan"); CHECK(big && big->isVisible()); auto* n = big->findChild<QDoubleSpinBox*>("pan"); CHECK(n); n->setValue(-33.3); CHECK(std::abs(jx::d(track(wave), "pan") + .333) < 1e-6); f.d->edit("p", [&](json& p) { (*Doc::track(p, wave))["pan"] = .25; }); pump(40); CHECK(big && std::abs(n->value() - 25) < 1e-6); if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) big->grab().save(shots + "/r25_pan.png"); big->close(); pump(60); CHECK(!big);
    QMouseEvent c(QEvent::MouseButtonPress, QPointF(20, 8), pan->mapToGlobal(QPointF(20, 8)), Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier); QApplication::sendEvent(pan, &c); CHECK(jx::d(track(wave), "pan") == 0); f.d->edit("p", [&](json& p) { (*Doc::track(p, wave))["panMode"] = "DUAL"; }); pump(60); pan = strip(wave)->findChild<QWidget*>("pan"); twice(); big = f.w.findChild<QWidget*>("finePan"); CHECK(big && big->findChild<QDoubleSpinBox*>("panR")); big->findChild<QDoubleSpinBox*>("panR")->setValue(40); CHECK(std::abs(jx::d(track(wave), "panR") - .4) < 1e-6); big->close(); pump(60); }
  where = "round 25, U75";  // the instruments of the session
  { const std::string idle = add("track.addInstrument", "Idle"); f.d->edit("i", [&](json& p) { mix::setInstrument(p, idle, "sonora.piano", "Piano"); (*Doc::track(p, idle))["recArm"] = false; }); put(keys, {note(0, 4, "a")}); auto open = [&] { f.run("mixer.instruments"); pump(40); QMenu* m = nullptr; for (auto* x : f.w.findChildren<QMenu*>("instrumentMenu")) if (x->isVisible()) m = x; CHECK(m); return m; }; QMenu* m = open(); QStringList l; for (QAction* a : m->actions()) if (a->menu()) l << a->text(); std::fprintf(stderr, "%s\n", qPrintable(l.join(" | "))); CHECK(l.size() == 2 && l[0].contains("Keys") && !l[0].contains("unused") && l[1].contains("Idle") && l[1].contains("unused")); auto act = [&](QMenu* in, const char* t) { for (QAction* a : in->actions()) if (a->text().startsWith(t)) return a; CHECK(false); return (QAction*)nullptr; };
    act(m->actions()[0]->menu(), "Bypass")->trigger(); CHECK(jx::b(track(keys)["fx"]["slots"][0], "bypass")); act(m, "Remove unused")->trigger(); CHECK(mix::instrumentOf(track(idle)).empty() && !mix::instrumentOf(track(keys)).empty()); m->close(); pump(40); m = open(); CHECK(!act(m, "Remove unused")->isEnabled()); m->close(); pump(40); }
  if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) { f.w.grab().save(shots + "/r25_mixer.png"); f.w.resize(1280, 760); pump(80); f.w.grab().save(shots + "/r25_small.png"); }
  where = "round 25, F74";  // what a start opens
  { QSettings st; const auto start = st.value("start"), page = st.value("startPage"), recent = st.value("recent"); const QString file = dir + "/yesterday.tram"; QString e; CHECK(f.w.session()->save(file, &e)); auto shown = [&](const char* how, const QStringList& files) { st.setValue("start", how); st.setValue("recent", files); shell::MainWindow w({true}); w.begin(); const auto* s = w.findChild<QStackedWidget*>(); CHECK(s); return std::pair{s->currentIndex(), w.session()->path}; };
    CHECK((shown("last", {file}) == std::pair{1, file})); CHECK(shown("last", {dir + "/gone.tram"}).first == 0); CHECK(shown("last", {}).first == 0); CHECK((shown("none", {file}) == std::pair{1, QString()})); CHECK((shown("page", {file}) == std::pair{0, QString()})); for (const auto& [k, v] : {std::pair{"start", start}, {"startPage", page}, {"recent", recent}}) if (v.isValid()) st.setValue(k, v); else st.remove(k); }
}

void testRound26(const QString& dir) {
  where = "round 26";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  auto cc = [](double at, int v, int n = 64) { return json{{"id", "e" + std::to_string(at) + std::to_string(v)}, {"kind", "CC"}, {"positionQn", at}, {"channel", 0}, {"data1", n}, {"value", v}}; };
  auto pedal = [&](double len, double up) { json c = lone(1); c["length"] = len; json& e = c["takes"][0]["source"]["midi"]["events"]; e = json::array(); e.push_back(cc(.5, 127)); e.push_back(cc(up, 0)); return c; };
  auto silent = [&] { roll(300); return peak(roll(20)) < .005; };
  auto recorded = [&] { roll(20); QElapsedTimer w; w.start(); while (w.elapsed() < 900) pump(30); std::vector<json> got; for (const json& c : track(keys)["clips"]) for (const json& x : c["takes"]) if (const json* m = ops::midiOf(f.d->p(), x)) got.push_back(*m); return got; };
  auto feet = [](const json& m) { int n = 0; for (const json& e : m["events"]) n += jx::i(e, "data1") == 64 && jx::i(e, "value") >= 64; return n; };
  where = "round 26, D2";  // the speed and a pitch of its own, without keeping the pitch
  { writeAudio(dir + "/tone.wav", 4, 48000, [](double s) { return .5 * std::sin(6.283185307 * 440 * s); }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "tone"}, {"name", "tone"}, {"path", (dir + "/tone.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); });
    auto hz = [&](double semis, bool keep, bool back) { json c = part("tone", 0, 3); json& k = c["takes"][0]; k["playRate"] = .5; k["pitchSemis"] = semis; k["preservePitch"] = keep; k["reverse"] = back; put(wave, {c}); const auto v = play(80); int n = 0; for (size_t i = 1; i < v.size(); ++i) n += v[i - 1] < 0 && v[i] >= 0; return n * 48000. / double(v.size()); };
    const double a = hz(0, false, false), b = hz(12, false, false), c = hz(12, false, true), d = hz(12, true, false), e = hz(0, true, false); std::fprintf(stderr, "half speed %g Hz, +12 %g, backwards %g; pitch kept: +12 %g, 0 %g\n", a, b, c, d, e); CHECK(std::abs(a - 220) < 6 && std::abs(b - 440) < 12 && std::abs(c - 440) < 12 && std::abs(d - 880) < 25 && std::abs(e - 440) < 12); }
  where = "round 26, D3, F78";  // the same Quantize in both places
  { f.c->gridQn = 1; auto times = [&] { std::vector<double> v; for (const json& n : notes()) { v.push_back(jx::d(n, "startQn")); v.push_back(jx::d(n, "startQn") + jx::d(n, "lengthQn")); } return v; }; auto fresh = [&] { json c = note(0, 8, "q"); for (const auto& [a, l] : {std::pair{.2, .7}, {2.4, .5}}) c["takes"][0]["source"]["midi"]["notes"].push_back(tune(a, l, 60)); put(keys, {c}); f.c->select({q(keys)}, {jx::q(track(keys)["clips"][0], "id")}); pump(40); };
    auto both = [&](const char* what, double strength, double swing, double range, bool ends, std::vector<double> want) { f.c->quantStrength = strength; f.c->swing = swing; f.c->quantRange = range; f.c->quantEnds = ends; fresh(); f.run("event.quantize"); wait(); same(what, times(), want); fresh(); emit f.c->openEditor(jx::q(track(keys)["clips"][0], "id")); pump(120); QWidget* v = nullptr; for (QWidget* x : f.w.findChildren<QWidget*>("noteView")) if (x->isVisible()) v = x; CHECK(v); v->setFocus(); QKeyEvent k(QEvent::KeyPress, Qt::Key_Q, Qt::NoModifier, "q"); QKeyEvent o(QEvent::ShortcutOverride, Qt::Key_Q, Qt::NoModifier, "q"); QApplication::sendEvent(v, &o); QApplication::sendEvent(v, &k); pump(60); same((std::string(what) + ", editor").c_str(), times(), want); };
    both("half", .5, 0, 0, false, {.1, .8, 2.2, 2.7}); both("full", 1, 0, 0, false, {0, .7, 2, 2.5}); both("range", 1, 0, .3, false, {0, .7, 2.4, 2.9}); both("ends", 1, 0, 0, true, {0, 1, 2, 3}); both("ends in range", 1, 0, .3, true, {0, 1, 2.4, 3}); f.run("event.restoreTiming"); pump(40);
    f.c->quantStrength = 1; f.c->swing = 0; f.c->quantRange = 0; f.c->quantEnds = true; fresh(); f.run("event.quantize"); wait(); f.run("event.restoreTiming"); wait(); same("restored", times(), {.2, .9, 2.4, 2.9}); f.c->quantEnds = false; }
  where = "round 26, D4";  // two that start together
  { json p = f.d->p(); const TimeMap m(p); for (bool shortFirst : {true, false}) { json a = part("one", 0, 4), b = part("two", 0, 1); Doc::track(p, wave)->at("clips") = shortFirst ? json::array({b, a}) : json::array({a, b}); const json was = *Doc::track(p, wave); CHECK(ops::crossfade(p, {jx::q(a, "id"), jx::q(b, "id")}, .01, m) == 0 && *Doc::track(p, wave) == was); } }
  const std::string other = add("track.addAudio", "Other");
  where = "round 26, D5";  // tracks of two kinds
  { put(wave, {part("one", 0, 2)}); put(other, {part("two", 0, 2)}); f.d->edit("tape", [&](json& p) { jx::obj(*Doc::track(p, other), "extra")["stretchAlgo"] = "REPITCH"; }); auto semis = [&](const std::string& t) { return jx::d(*ops::activeTake(track(t)["clips"][0]), "pitchSemis"); }; for (const auto& t : {wave}) { f.c->select({q(t)}, {jx::q(track(wave)["clips"][0], "id"), jx::q(track(other)["clips"][0], "id")}); pump(100); QDoubleSpinBox* b = nullptr; for (auto* x : f.w.findChildren<QDoubleSpinBox*>()) if (x->accessibleName() == "Pitch") b = x; CHECK(b); b->setValue(5); if (semis(wave) != 5) b->valueChanged(5); std::fprintf(stderr, "sound %g, tape %g\n", semis(wave), semis(other)); CHECK(semis(wave) == 5 && semis(other) == 0); } f.d->edit("tape", [&](json& p) { jx::obj(*Doc::track(p, other), "extra").erase("stretchAlgo"); }); put(other, {}); }
  where = "round 26, D6";  // the groove of an audio part
  { writeAudio(dir + "/beat.wav", 1, 48000, [](double s) { double x = 0; for (int k = 0; k < 4; ++k) { const double u = s - k * .25 - (k % 2 ? .04 : .005); if (u >= 0 && u < .1) x += .8 * std::exp(-u * 60) * std::sin(6.283185307 * 900 * u); } return x; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", "beat"}, {"name", "beat"}, {"path", (dir + "/beat.wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 48000}, {"channels", 1}, {"durationSeconds", 1}}); });
    put(wave, {part("beat", 0, 1), part("beat", 1, 1)}); f.c->gridQn = .5; f.c->select({q(wave)}, {jx::q(track(wave)["clips"][0], "id"), jx::q(track(wave)["clips"][1], "id")}); f.run("event.glue"); wait(); CHECK(track(wave)["clips"].size() == 1 && ops::isPart(track(wave)["clips"][0])); f.c->select({q(wave)}, {jx::q(track(wave)["clips"][0], "id")}); f.run("groove.take"); wait(); const json* g = ops::groove(f.d->p()); CHECK(g); int late = 0; for (const json& x : (*g)["steps"]) late += jx::d(x, "offsetQn") > .05; CHECK((*g)["steps"].size() == 8 && late == 4); f.s->setGroove(""); }
  where = "round 26, F76";  // several tracks at once
  { f.c->select({q(wave), q(other)}, {}); const auto steps = undos(); for (const char* m : {"touch", "latch", "write", "off", "trim", "read"}) { f.run((std::string("automation.") + m).c_str()); CHECK(QString::fromStdString(jx::s(track(wave), "automationMode")).toLower() == m && track(other)["automationMode"] == track(wave)["automationMode"]); } CHECK(undos() == steps + 6 && jx::s(track(keys), "automationMode", "READ") == "READ"); }
  where = "round 26, U76";  // a box to zoom to
  { put(wave, {part("one", 0, 1)}); view(); auto with = [&](QEvent::Type t, QPointF at, Qt::MouseButton b, Qt::KeyboardModifiers m) { QMouseEvent e(t, at, canvas->mapToGlobal(at), b, t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, m); QApplication::sendEvent(canvas, &e); }; const auto keysDown = Qt::AltModifier | Qt::ShiftModifier; const double y = trackY(wave), h = [&] { for (const auto& r : f.v->rows) if (r.track == wave && r.kind == arrange::Row::Track) return double(r.h); return 0.; }(); const double a = 8, b = 12;
    with(QEvent::MouseButtonPress, {f.s->x(a), y + 5}, Qt::LeftButton, keysDown); with(QEvent::MouseMove, {f.s->x(b), y + h - 5}, Qt::NoButton, keysDown); with(QEvent::MouseButtonRelease, {f.s->x(b), y + h - 5}, Qt::LeftButton, keysDown); pump(40); std::fprintf(stderr, "from %g to %g, the track at %g\n", f.s->qAt(0), f.s->qAt(canvas->width()), trackY(wave)); CHECK(std::abs(f.s->x(a) - 40) < 2 && std::abs(f.s->x(b) - (canvas->width() - 40)) < 2 && std::abs(trackY(wave)) < 3 && f.c->clips.isEmpty()); f.run("edit.undo"); view(); }
  where = "round 26, larger panner";  // Esc drops a half-typed number
  { f.run("view.mixer"); pump(80); QWidget* pan = nullptr; for (QWidget* x : f.w.findChildren<QWidget*>(q("strip." + wave))) if (x->isVisible()) pan = x->findChild<QWidget*>("pan"); CHECK(pan); QMouseEvent e(QEvent::MouseButtonDblClick, QPointF(20, 8), pan->mapToGlobal(QPointF(20, 8)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(pan, &e); pump(60); QPointer<QWidget> big = f.w.findChild<QWidget*>("finePan"); CHECK(big); auto* n = big->findChild<QDoubleSpinBox*>("pan"); CHECK(n); const auto steps = undos(); const double was = jx::d(track(wave), "pan"); auto key = [&](int k, const QString& s) { QKeyEvent p(QEvent::KeyPress, k, Qt::NoModifier, s); QApplication::sendEvent(n, &p); }; n->selectAll(); key(Qt::Key_4, "4"); CHECK(n->text() == "4"); key(Qt::Key_Escape, ""); pump(60); CHECK(!big || !big->isVisible()); CHECK(undos() == steps && jx::d(track(wave), "pan") == was); f.run("view.mixer"); }
  where = "round 26, U77";  // a double click of the range tool
  { put(wave, {part("one", 0, 2)}); view(); f.run("tool.range"); const QPointF at(f.s->x(2), trackY(wave) + 50); auto twice = [&] { QMouseEvent e(QEvent::MouseButtonDblClick, at, canvas->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(canvas, &e); release(canvas, at); pump(40); }; twice(); std::fprintf(stderr, "events %zu\n", track(wave)["clips"].size()); CHECK(track(wave)["clips"].size() == 2); f.run("tool.arrow"); }
  where = "round 26, U78";  // the file of an event
  { put(wave, {part("one", 0, 1), part("two", 2, 1)}); auto* pool = f.w.findChild<QTreeWidget*>("pool"); CHECK(pool); for (int k : {1, 0}) { f.c->select({q(wave)}, {jx::q(track(wave)["clips"][size_t(k)], "id")}); pump(20); CHECK(pool->currentItem() && pool->currentItem()->text(0) == (k ? "two" : "one")); } }
  where = "round 26, D1";  // what a crash left is offered whatever the start
  { QSettings st; const auto start = st.value("start"); for (const auto& r : shell::Session::recoveries()) shell::Session::discard(r); auto shown = [&](const char* how) { st.setValue("start", how); shell::MainWindow w({true}); w.begin(); return w.findChild<QStackedWidget*>()->currentIndex(); }; CHECK(shown("none") == 1); QFile lost(shell::Session::recoveryDir() + "/gone.json"); CHECK(lost.open(QIODevice::WriteOnly)); lost.write(QByteArray::fromStdString(json{{"project", f.d->p()}, {"path", ""}, {"name", "Lost"}, {"pid", 1}}.dump())); lost.close(); CHECK(shell::Session::recoveries().size() == 1); CHECK(shown("none") == 0 && shown("last") == 0); for (const auto& r : shell::Session::recoveries()) shell::Session::discard(r); if (start.isValid()) st.setValue("start", start); else st.remove("start"); }
  if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) { f.c->select({q(keys)}, {}); pump(80); f.w.grab().save(shots + "/r26.png"); }
  where = "round 26, F77";  // an instrument outside
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); { Fix g; CHECK(g.c->engine->engine().start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})")); g.run("track.addInstrument"); const std::string t = g.d->p()["tracks"][0]["id"]; auto spin = [&](int ms) { QElapsedTimer w; w.start(); while (w.elapsed() < ms) pump(10); };
      using Out = std::vector<std::tuple<int, int, int>>; auto take = [&] { std::lock_guard<std::mutex> k(FakeMidi::mx); Out v; for (const auto& [to, m] : FakeMidi::sent) if (to == "out:Synth" && m.size() == 3) v.push_back({m[0], m[1], m[2]}); FakeMidi::sent.clear(); FakeMidi::when.clear(); return v; }; auto count = [](const Out& v, int st, int d1) { return std::count_if(v.begin(), v.end(), [&](const auto& x) { return std::get<0>(x) == st && std::get<1>(x) == d1; }); };
      auto route = [&](const char* port, int ch) { g.d->edit("out", [&](json& p) { json& x = jx::obj(*Doc::track(p, t), "extra"); if (*port) x["midiOut"] = {{"port", port}, {"name", "Synth"}, {"channel", ch}}; else x.erase("midiOut"); }); g.c->engine->flush(); }; json c = ops::newMidiClip(0, 16, "out"); for (int k = 0; k < 4; ++k) c["takes"][0]["source"]["midi"]["notes"].push_back(tune(k * .5, .25, 60 + k)); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(2, 12, 72)); g.d->edit("part", [&](json& p) { Doc::track(p, t)->at("clips") = json::array({c}); }); route("out:Synth", 3); take();
      g.s->setCursor(0); g.run("transport.play"); spin(1500); auto v = take(); std::fprintf(stderr, "sent %zu\n", v.size()); for (int k = 0; k < 4; ++k) CHECK(count(v, 0x92, 60 + k) == 1 && count(v, 0x82, 60 + k) == 1); CHECK(count(v, 0x92, 72) == 1 && count(v, 0x82, 72) == 0); g.run("transport.stop"); spin(200); v = take(); CHECK(count(v, 0x82, 72) == 1);
      { std::vector<int64_t> at; g.s->setCursor(0); g.run("transport.play"); spin(900); g.run("transport.stop"); spin(100); std::lock_guard<std::mutex> k(FakeMidi::mx); for (size_t i = 0; i < FakeMidi::sent.size(); ++i) if (FakeMidi::sent[i].second[0] == 0x92) at.push_back(FakeMidi::when[i]); CHECK(at.size() >= 3); const double gap = double(at[1] - at[0]) / 1e6; std::fprintf(stderr, "a gap of %g ms\n", gap); CHECK(std::abs(gap - 250) < 60); } take();
      g.s->setCursor(4); g.run("transport.play"); spin(200); take(); route("", 0); spin(150); v = take(); CHECK(count(v, 0x82, 72) == 1); g.run("transport.stop"); route("out:Synth", 0); g.s->setCursor(4); g.run("transport.play"); spin(300); v = take(); CHECK(count(v, 0x90, 72) == 1); g.d->edit("gone", [&](json& p) { p["tracks"] = json::array(); }); g.c->engine->flush(); spin(150); v = take(); CHECK(count(v, 0x80, 72) == 1); g.run("transport.stop");
      g.run("track.addInstrument"); g.w.resize(1200, 800); g.w.show(); g.c->select({jx::q(g.d->p()["tracks"][0], "id")}, {}); pump(100); QPushButton* b = nullptr; for (auto* x : g.w.findChildren<QPushButton*>("midiOut")) b = x; CHECK(b && b->menu() && b->text() == "None"); emit b->menu()->aboutToShow(); QAction* a = nullptr; for (QAction* x : b->menu()->actions()) if (x->text() == "Synth") a = x; CHECK(a); a->trigger(); pump(60); CHECK(jx::s(g.d->p()["tracks"][0]["extra"]["midiOut"], "port") == "out:Synth"); for (auto* x : g.w.findChildren<QPushButton*>("midiOut")) b = x; CHECK(b->text() == "Synth"); }
    sonora::DriverRegistry::midi() = real; }
}

struct BurstDriver : sonora::IAudioDriver {  // asks for eight blocks at once, then waits for as long as they last
  sonora::AudioCallback* cb = nullptr; std::thread th; std::atomic<bool> on{false};
  std::string name() const override { return "burst"; }
  std::vector<sonora::AudioDeviceInfo> listDevices() override { return {}; }
  bool open(const sonora::AudioDeviceConfig&, sonora::AudioCallback* c) override { cb = c; return true; }
  bool start() override {
    on = true;
    th = std::thread([this] { std::vector<float> l(256), r(256); float* out[] = {l.data(), r.data()}; auto at = std::chrono::steady_clock::now(); while (on) { for (int k = 0; k < 8; ++k) cb->audioCallback(nullptr, 0, out, 2, 256); std::this_thread::sleep_until(at += std::chrono::microseconds(42667)); } });
    return true;
  }
  void stop() override { on = false; if (th.joinable()) th.join(); }
  void close() override { stop(); }
  bool isRunning() const override { return on; }
  int sampleRate() const override { return 48000; }
  int bufferSize() const override { return 256; }
  int inputChannels() const override { return 0; }
  int outputChannels() const override { return 2; }
};
void testRound27(const QString& dir) {
  where = "round 27";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, int lane = -1) { json c = ops::newMidiClip(a, len, name); if (lane >= 0) c["lane"] = lane; return c; };
  auto points = [&](const std::string& t) { std::vector<double> out; const json& k = track(t); if (k.contains("automation")) for (const json& l : k["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) out.push_back(ops::laneQ(l, jx::d(p, "time"), f.s->tm())); return out; };
  auto ride = [&](const std::string& t, std::vector<double> pts) { f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, t), "volume"); l["points"] = json::array(); for (double at : pts) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .1 + at / 100); }); };
  auto places = [&](const std::string& t, int lane) { std::vector<double> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) { out.push_back(ops::q0(c, f.s->tm())); out.push_back(ops::q1(c, f.s->tm())); } std::sort(out.begin(), out.end()); return out; };
  auto same = [&](const char* what, const std::vector<double>& a, const std::vector<double>& b) { bool ok = a.size() == b.size(); for (size_t i = 0; ok && i < a.size(); ++i) ok = std::abs(a[i] - b[i]) < 1e-3; if (!ok) { std::fprintf(stderr, "%s:", what); for (double x : a) std::fprintf(stderr, " %g", x); std::fputc('\n', stderr); } CHECK(ok); };
  auto dialog = [&](const char* child) { QDialog* d = nullptr; for (QDialog* x : f.w.findChildren<QDialog*>()) if (x->isVisible() && x->findChild<QWidget*>(child)) d = x; CHECK(d); return d; };


  using Two = std::pair<double, std::string>;
  auto named = [&](const std::string& t, int lane) { std::vector<Two> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) == lane) out.push_back({std::round(ops::q0(c, f.s->tm()) * 1000) / 1000, jx::s(c, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto is = [&](const char* what, const std::vector<Two>& a, const std::vector<Two>& b) { if (a == b) return; std::fprintf(stderr, "%s:", what); for (const auto& [x, n] : a) std::fprintf(stderr, " %s@%g", n.c_str(), x); std::fputc('\n', stderr); CHECK(false); };
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"); f.c->gridQn = 1; f.c->snap = true;
  auto layered = [&](const std::string& t, std::vector<json> clips) { f.d->edit("lane", [&](json& p) { json& k = *Doc::track(p, t); k["lanes"] = json::array(); ops::addLayer(k, "Take 1"); jx::obj(k, "extra")["layersFollow"] = true; }); put(t, clips); };
  auto three = [&] { layered(keys, {note(0, 4, "a"), note(4, 4, "b"), note(8, 4, "c"), note(0, 4, "ta", 0), note(4, 4, "tb", 0), note(8, 4, "tc", 0)}); };
  auto id = [&](const std::string& t, const char* name) { for (const json& c : track(t)["clips"]) if (jx::s(c, "name") == name) return jx::q(c, "id"); CHECK(false); return QString(); };

  auto& eng = f.c->engine->engine(); std::vector<float> l(512), r(512); float* out[2] = {l.data(), r.data()};
  std::vector<float> right;
  auto roll = [&](int n) { std::vector<float> got; right.clear(); for (int i = 0; i < n; ++i) { std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f); eng.processBlock(nullptr, 0, out, 2, 512); got.insert(got.end(), l.begin(), l.end()); right.insert(right.end(), r.begin(), r.end()); if (i % 40 == 39) pump(40); } return got; };
  auto peak = [](const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::abs(x)); return double(m); };
  auto play = [&](int n) { f.c->engine->flush(); f.s->setCursor(0); f.run("transport.play"); roll(20); auto v = roll(n), other = right; f.run("transport.stop"); roll(8); pump(60); right = other; return v; };
  eng.setOfflineMode(true);

  arrange::TrackList* list = f.w.findChild<arrange::TrackList*>(); CHECK(list && canvas);
  auto wait = [&] { QElapsedTimer t; t.start(); do pump(30); while (f.s->busy() && t.elapsed() < 20000); pump(60); };
  auto loop = [&] { const json& l = f.d->p()["loop"]; return std::vector<double>{jx::d(l, "start"), jx::d(l, "end")}; };
  auto flat = [&](const char* id, double level) { writeAudio(dir + "/" + id + ".wav", 4, 48000, [=](double) { return level; }); f.d->edit("src", [&](json& p) { p["pool"]["sources"].push_back({{"id", id}, {"name", id}, {"path", (dir + "/" + id + ".wav").toStdString()}, {"sampleRate", 48000}, {"lengthFrames", 192000}, {"channels", 1}, {"durationSeconds", 4}}); }); };
  flat("one", .4); flat("two", .2); flat("three", .1);
  auto part = [&](const char* src, double a, double len, int lane = -1) { json c = ops::newAudioClip(src, a, len, src); if (lane >= 0) c["lane"] = lane; return c; };
  auto stack = [&] { layered(wave, {part("one", 0, 2, 0), part("one", 2, 2, 0), part("two", 0, 4, 1), part("three", 0, 4, 2)}); f.d->edit("lanes", [&](json& p) { json& k = *Doc::track(p, wave); ops::addLayer(k, "Take 2"); ops::addLayer(k, "Take 3"); jx::obj(k, "extra")["layersOpen"] = true; }); };
  auto layerY = [&](int n) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Layer && x.track == wave && x.index == n) return double(x.y - f.s->y0 + x.h / 2); CHECK(false); return 0.; };
  auto trackY = [&](const std::string& t) { for (const auto& x : f.v->rows) if (x.kind == arrange::Row::Track && x.track == t) return double(x.y - f.s->y0); CHECK(false); return 0.; };


  auto onTrack = [&](const std::string& t) { std::vector<json> out; for (const json& c : track(t)["clips"]) if (jx::i(c, "lane", -1) < 0) out.push_back(c); return out; };


  auto view = [&] { f.c->select({}, {}); f.s->clearRange(); f.s->globalId.clear(); f.s->pxQn = 40; f.s->scrollTo(0, 0); pump(); };
  auto escape = [&](QWidget* w) { QKeyEvent k(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); QApplication::sendEvent(w, &k); };


  auto undos = [&] { return f.d->undoNames().size(); };
  auto notes = [&]() -> json { return ops::midiOf(f.d->p(), *ops::activeTake(onTrack(keys)[0]))->at("notes"); };
  auto send = [&](const std::string& t) -> const json& { return track(t)["sends"].at(0); };
  auto levels = [&](const std::string& t) { json m; for (int i = 0; i < 4; ++i) { roll(20); m = json::parse(eng.pollEvents())["meters"][t]["peak"]; } return std::pair{m[0].get<double>(), m[1].get<double>()}; };


  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  auto lanes = [&]() -> arrange::GlobalLanes* { for (auto* g : f.w.findChildren<arrange::GlobalLanes*>()) if (g->accessibleName().startsWith("Ruler")) return g; CHECK(false); return nullptr; };
  auto spot = [&](const char* key, double at) { return QPointF(f.s->x(at), lanes()->laneY(key) + 11); };
  auto regions = [&] { std::vector<Two> out; for (const json& r : f.d->p()["regions"]) out.push_back({jx::d(r, "start"), jx::s(r, "name")}); std::sort(out.begin(), out.end()); return out; };
  auto places2 = [&](const char* list) { std::vector<double> out; for (const json& e : f.d->p()[list]) out.push_back(jx::s(e, "timeBase", !std::strcmp(list, "markers") ? "TIME" : "BEATS") == "BEATS" ? jx::d(e, "position") : f.s->tm().qn(jx::d(e, "position"))); std::sort(out.begin(), out.end()); return out; };
  auto answer = [&](const QString& text) { QTimer::singleShot(80, [text] { if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { d->setTextValue(text); d->accept(); } }); };


  auto section = [](const char* id, double a, double b) { return json{{"id", id}, {"name", id}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}; };
  auto speed = [&](json tempi) { f.d->edit("tempo", [&](json& p) { ops::editTempo(p, [&](json& t) { t["tempi"] = tempi; }); }); };
  auto tempoAt = [&](double q) { return f.s->tm().bpm(q); };


  auto press = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto move = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseMove, p, w->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto release = [](QWidget* w, QPointF p) { QMouseEvent e(QEvent::MouseButtonRelease, p, w->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(w, &e); };
  auto fxOf = [&](const std::string& t) { return jx::s(track(t)["fx"]["slots"][0], "id"); };
  auto window = [&]() -> QWidget* { QWidget* o = nullptr; for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->isVisible()) o = w; CHECK(o); return o; };
  auto closeAll = [&] { for (QWidget* w : f.w.findChildren<QWidget*>("pluginEditor")) if (w->window() != &f.w) w->window()->close(); pump(60); };
  auto drop = [&](QPointF at, const QString& file) { QMimeData m; m.setUrls({QUrl::fromLocalFile(file)}); QDragEnterEvent in(at.toPoint(), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &in); CHECK(in.isAccepted()); QDropEvent e(at, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(window(), &e); wait(); };
  auto hit = [&](const std::string& t, int pitch) { f.d->edit("n", [&](json& p) { json c = ops::newMidiClip(0, 4, "hit"); Doc::track(p, t)->at("clips") = json::array({c}); ops::midiOf(p, *ops::activeTake(Doc::track(p, t)->at("clips")[0]))->at("notes") = json::array({json{{"id", "h"}, {"pitch", pitch}, {"velocity", 127}, {"startQn", .5}, {"lengthQn", 1.0}, {"channel", 0}}}); }); };

  auto tune = [](double s, double len, int pitch) { return json{{"id", newId("nt")}, {"startQn", s}, {"lengthQn", len}, {"pitch", pitch}, {"velocity", 90}}; };
  auto keyTrack = [&](const char* mode, bool arm) { f.d->edit("arm", [&](json& p) { json& t = *Doc::track(p, keys); t["recArm"] = arm; t["recMode"] = mode; t["input"] = {{"kind", "MIDI_ALL"}}; }); };
  auto key = [&](int st, int n, int v = 90) { eng.command(json{{"op", "midiInput"}, {"status", st}, {"d1", n}, {"d2", v}}.dump()); roll(4); };
  auto quiet = [&] { roll(200); return peak(roll(20)) < .01; };
  auto halt = [&] { f.run("transport.stop"); roll(200); pump(60); };
  auto lone = [&](double len) { json c = note(0, 32, "long"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, len, 60)); return c; };
  auto from = [&](double at) { f.c->engine->flush(); f.s->setCursor(at); f.run("transport.play"); return peak(roll(60)); };
  f.d->edit("synth", [&](json& p) { mix::setInstrument(p, keys, "sonora.synth", "Synth"); });
  auto cc = [](double at, int v, int n = 64) { return json{{"id", "e" + std::to_string(at) + std::to_string(v)}, {"kind", "CC"}, {"positionQn", at}, {"channel", 0}, {"data1", n}, {"value", v}}; };
  auto pedal = [&](double len, double up) { json c = lone(1); c["length"] = len; json& e = c["takes"][0]["source"]["midi"]["events"]; e = json::array(); e.push_back(cc(.5, 127)); e.push_back(cc(up, 0)); return c; };
  auto silent = [&] { roll(300); return peak(roll(20)) < .005; };
  auto recorded = [&] { roll(20); QElapsedTimer w; w.start(); while (w.elapsed() < 900) pump(30); std::vector<json> got; for (const json& c : track(keys)["clips"]) for (const json& x : c["takes"]) if (const json* m = ops::midiOf(f.d->p(), x)) got.push_back(*m); return got; };
  auto feet = [](const json& m) { int n = 0; for (const json& e : m["events"]) n += jx::i(e, "data1") == 64 && jx::i(e, "value") >= 64; return n; };
  auto mouse = [&](QEvent::Type ty, QPointF at, Qt::KeyboardModifiers m) { QMouseEvent e(ty, at, canvas->mapToGlobal(at), ty == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, ty == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, m); QApplication::sendEvent(canvas, &e); };
  auto pull = [&](QPointF a, QPointF b, Qt::KeyboardModifiers m = Qt::NoModifier) { mouse(QEvent::MouseButtonPress, a, m); mouse(QEvent::MouseMove, (a + b) / 2, m); mouse(QEvent::MouseMove, b, m); mouse(QEvent::MouseButtonRelease, b, m); pump(40); };
  const std::string other = add("track.addAudio", "Other");
  where = "round 27, D1";  // the menu of a note
  { json c = note(0, 4, "menu"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, 1, 60)); put(keys, {c}); f.c->select({q(keys)}, {jx::q(track(keys)["clips"][0], "id")}); emit f.c->openEditor(jx::q(track(keys)["clips"][0], "id")); pump(150); QWidget* v = nullptr; for (QWidget* x : f.w.findChildren<QWidget*>("noteView")) if (x->isVisible()) v = x; CHECK(v); f.run("note.select.all"); QMenu* m = nullptr;
    for (int y = 2; y < v->height() && !m; y += 5) for (int x : {60, 90, 120, 160}) { QMouseEvent e(QEvent::MouseButtonPress, QPointF(x, y), v->mapToGlobal(QPointF(x, y)), Qt::RightButton, Qt::RightButton, Qt::NoModifier); QApplication::sendEvent(v, &e); QMouseEvent u(QEvent::MouseButtonRelease, QPointF(x, y), v->mapToGlobal(QPointF(x, y)), Qt::RightButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(v, &u); QContextMenuEvent k(QContextMenuEvent::Mouse, QPoint(x, y), v->mapToGlobal(QPoint(x, y))); QApplication::sendEvent(v, &k); for (QMenu* a : v->findChildren<QMenu*>()) { if (!a->isVisible()) continue; if (a->actions().size() == 8) { m = a; break; } a->close(); } if (m) break; }
    CHECK(m); for (QAction* a : m->actions()) CHECK(!a->text().isEmpty()); QAction* up = nullptr; for (QAction* a : m->actions()) if (a->text() == "Up an octave") up = a; CHECK(up); up->trigger(); m->close(); pump(40); CHECK(jx::i(notes()[0], "pitch") == 72); }
  where = "round 27, D6";  // zoom boxes off the tracks
  { put(wave, {part("one", 0, 1)}); view(); const auto keysDown = Qt::AltModifier | Qt::ShiftModifier; auto heights = [&] { std::vector<int> h; for (const auto& r : f.v->rows) h.push_back(r.h); return h; }; const auto was = heights(); const double under = f.v->totalH - f.s->y0 + 12; CHECK(under + 20 < canvas->height()); pull({f.s->x(4), under}, {f.s->x(8), under + 18}, keysDown); CHECK(heights() == was && std::abs(f.s->x(4) - 40) < 2); view();
    ride(wave, {1, 8}); f.d->edit("show", [&](json& p) { for (json& l : Doc::track(p, wave)->at("automation")) l["visible"] = true; (*Doc::track(p, wave))["automationVisible"] = true; }); pump(60); }
  auto lane = [&]() -> const arrange::Row* { for (const auto& r : f.v->rows) if (r.track == wave && r.kind == arrange::Row::Auto) return &r; return nullptr; };
  auto pts = [&] { std::vector<std::pair<double, double>> v; for (const json& l : track(wave)["automation"]) if (jx::s(l, "target") == "volume") for (const json& p : l["points"]) v.push_back({ops::laneQ(l, jx::d(p, "time"), f.s->tm()), jx::d(p, "value")}); return v; };
  if (!lane()) { f.c->select({q(wave)}, {}); f.run("track.showAutomation"); pump(80); } CHECK(lane());
  { view(); const auto before = track(wave)["automation"]; const double y = lane()->y - f.s->y0 + 6; pull({f.s->x(3), y}, {f.s->x(6), y + 12}, Qt::AltModifier | Qt::ShiftModifier); CHECK(track(wave)["automation"] == before && std::abs(f.s->x(3) - 40) < 2); f.s->zoomTracks(.19, 0); pump(30); f.c->doc->endMerge("height"); f.s->scrollTo(0, 0); view(); }
  where = "round 27, F79";  // a range raises and lowers automation
  { f.d->edit("flat", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, wave), "volume"); l["points"] = json::array(); for (double at : {0., 6., 16.}) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .5); }); view(); f.run("tool.range"); f.s->setRange(4, 8, {q(wave)}); pump(40); const auto steps = undos(); const double y = lane()->y - f.s->y0 + lane()->h * .25; pull({f.s->x(5), y}, {f.s->x(5), y + 15}); const auto v = pts(); std::fprintf(stderr, "points"); for (auto [a, b] : v) std::fprintf(stderr, " %.3f=%.3f", a, b); std::fprintf(stderr, "\n"); CHECK(undos() == steps + 1 && v.size() == 7); CHECK(std::abs(v[1].second - .5) < 1e-6 && std::abs(v[1].first - 4) < .01 && v[2].second < .45 && std::abs(v[2].second - v[4].second) < 1e-6 && std::abs(v[3].second - v[2].second) < 1e-6 && std::abs(v[5].second - .5) < 1e-6 && std::abs(v[5].first - 8) < .01);
    pull({f.s->x(5), y}, {f.s->x(5), y + 6}); CHECK(pts().size() == 7); f.run("edit.undo"); f.run("edit.undo"); CHECK(pts().size() == 3); f.s->clearRange(); f.run("tool.arrow");
    for (const char* shape : {"BEZIER", "SLOW", "FAST", "SQUARE", "LINEAR"}) { json l{{"target", "volume"}, {"timeBase", "BEATS"}, {"points", json::array()}}; l["points"].push_back({{"time", 0.}, {"value", .1}, {"shape", shape}, {"tension", .8}}); l["points"].push_back({{"time", 10.}, {"value", .9}, {"shape", "LINEAR"}}); json k = l; ops::shiftAuto(k, 3, 6, [](double x) { return x + .05; }); for (double t = 0; t <= 10; t += .37) { const bool in = t > 3 && t < 6; CHECK(std::abs(ops::autoValue(k, t) - ops::autoValue(l, t) - (in ? .05 : 0)) < .008); } } }
  where = "round 27, U79";  // points along one axis, and finely
  { auto put1 = [&] { f.d->edit("one", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, wave), "volume"); l["points"] = json::array(); ops::addPoint(l, ops::laneT(l, 4, TimeMap(p)), .5); ops::addPoint(l, ops::laneT(l, 30, TimeMap(p)), .5); }); pump(40); }; f.c->gridQn = .25; const bool snap = f.c->snap; f.c->snap = true; view(); put1(); QPointF at; { double y = lane()->y - f.s->y0; for (double t = y; t < y + lane()->h; ++t) { mouse(QEvent::MouseMove, {f.s->x(4), t}, Qt::NoModifier); } }
    auto spot2 = [&] { const json& l = [&]() -> const json& { for (const json& x : track(wave)["automation"]) if (jx::s(x, "target") == "volume") return x; CHECK(false); return track(wave); }(); double lo, hi, d; ops::autoRange("volume", &lo, &hi, &d); lo = jx::d(l, "min", lo); hi = jx::d(l, "max", hi); const double n = std::cbrt((.5 - lo) / (hi - lo)); return QPointF(f.s->x(4), lane()->y - f.s->y0 + 4 + (1 - n) * (lane()->h - 9)); }; auto go = [&](Qt::KeyboardModifiers m, QPointF by) { put1(); pull(spot2(), spot2() + by, m); return pts()[0]; }; const double px = f.s->x(1) - f.s->x(0);
    const auto plain = go(Qt::NoModifier, {px, 10}), level = go(Qt::ControlModifier, {5, 12}), time = go(Qt::ControlModifier, {px, 5}), fine = go(Qt::ShiftModifier, {0, 10}); std::fprintf(stderr, "plain %.3f %.3f, level %.3f %.3f, time %.3f %.3f, fine %.3f %.3f\n", plain.first, plain.second, level.first, level.second, time.first, time.second, fine.first, fine.second); CHECK(std::abs(plain.first - 5) < 1e-6 && plain.second < .5 && level.first == 4 && level.second < .5 && std::abs(time.first - 5) < 1e-6 && std::abs(time.second - .5) < 1e-9 && std::abs(fine.first - 4) < 1e-6 && fine.second < .5 && .5 - fine.second < (.5 - plain.second) * .2); f.c->snap = snap; }
  where = "round 27, F80";  // to another track at the same time
  { put(wave, {part("one", .65, 1)}); put(other, {}); f.c->gridQn = 1; const bool snap = f.c->snap; f.c->snap = true; view(); auto go = [&](double by, bool down) { put(wave, {part("one", .65, 1)}); put(other, {}); f.c->select({}, {}); pump(40); const QPointF a(f.s->x(2), trackY(wave) + 50); pull(a, {a.x() + by, (down ? trackY(other) : trackY(wave)) + 50}); const json& t = track(down ? other : wave); CHECK(t["clips"].size() == 1); return ops::q0(t["clips"][0], f.s->tm()); }; const double px = f.s->x(1) - f.s->x(0); const double a = go(0, true), b = go(8, true), c = go(px, true), d = go(px, false); std::fprintf(stderr, "down %g, a little aside %g, aside %g, along %g\n", a, b, c, d); CHECK(std::abs(a - 1.3) < 1e-9 && std::abs(b - 1.3) < 1e-9 && std::abs(c - std::round(c)) < 1e-9 && std::abs(d - 2) < 1e-9); put(other, {}); f.c->snap = snap; }
  where = "round 27, F81";
  { put(wave, {part("one", 0, 1), part("two", 2, 1), part("one", 4, 1)}); f.d->edit("m", [&](json& p) { for (size_t k : {size_t(0), size_t(2)}) Doc::track(p, wave)->at("clips")[k]["mute"] = true; }); f.run("edit.selectMuted"); CHECK(f.c->clips.size() == 2 && !f.c->clips.contains(jx::q(track(wave)["clips"][1], "id"))); }
  where = "round 27, U80";  // tracks from the keyboard
  { QStringList l; for (const json& t : f.d->p()["tracks"]) l << jx::q(t, "id"); CHECK(l.size() >= 3); f.c->select({l[0]}, {}); f.run("event.transposeDown"); CHECK((f.c->tracks == QSet<QString>{l[0], l[1]})); f.run("event.transposeDown"); CHECK((f.c->tracks == QSet<QString>{l[0], l[1], l[2]})); f.run("event.transposeUp"); f.run("event.transposeUp"); CHECK((f.c->tracks == QSet<QString>{l[0]})); f.c->select({l[1]}, {}); f.run("track.extendUp"); CHECK((f.c->tracks == QSet<QString>{l[0], l[1]})); f.run("track.extendDown"); f.run("track.extendDown"); CHECK((f.c->tracks == QSet<QString>{l[1], l[2]})); }
  where = "round 27, U81";  // the tool that Ctrl borrows
  { const auto was = f.c->secondTool; f.run("second.erase"); pump(20); QWidget *arrow = nullptr, *erase = nullptr; for (auto* b : f.w.findChildren<shell::CommandButton*>()) { if (b->toolTip().startsWith("Arrow tool")) arrow = b; if (b->toolTip().startsWith("Erase tool")) erase = b; } CHECK(arrow && erase && erase->toolTip().contains("Ctrl")); auto* m = qobject_cast<QToolButton*>(arrow)->menu(); CHECK(m); emit m->aboutToShow(); CHECK(m->actions().size() == 7); m->actions()[5]->trigger(); pump(20); CHECK(f.c->secondTool == AppContext::Bend && !erase->toolTip().contains("Ctrl")); f.run("tool.arrow"); CHECK(f.c->secondTool == AppContext::Bend); f.run("second.next"); CHECK(f.c->secondTool == AppContext::Listen); f.run("second.next"); CHECK(f.c->secondTool == AppContext::Range); f.run("second.split"); if (const QString shots = qEnvironmentVariable("TRAM_SHOTS"); !shots.isEmpty()) { pump(60); f.w.grab().save(shots + "/r27.png"); } f.c->secondTool = was; }
  where = "round 27, menus";  // the automation modes are in the Track menu
  { bool there = false; for (QMenu* m : f.w.findChildren<QMenu*>()) if (m->title() == "Automation mode") { there = m->actions().size() == 6; } CHECK(there); }
  where = "round 27, D5";  // a crash copy with a file given
  { for (const auto& r : shell::Session::recoveries()) shell::Session::discard(r); auto shown = [&](bool opened, bool back) { shell::MainWindow w({true}); if (opened) w.context()->run("track.addAudio"); w.showStart(false); w.begin(opened); auto* st = w.findChild<QStackedWidget*>(); const int page = st->currentIndex(); if (back) { auto* b = w.findChild<QPushButton*>("back"); CHECK(b && !b->isHidden()); b->click(); CHECK(st->currentIndex() == 1); } return page; }; CHECK(shown(true, false) == 1); QFile lost(shell::Session::recoveryDir() + "/gone.json"); CHECK(lost.open(QIODevice::WriteOnly)); lost.write(QByteArray::fromStdString(json{{"project", f.d->p()}, {"path", ""}, {"name", "Lost"}, {"pid", 1}}.dump())); lost.close(); CHECK(shown(true, true) == 0); for (const auto& r : shell::Session::recoveries()) shell::Session::discard(r); }
  where = "round 27, order";  // blocks asked for in a burst: what is sent keeps its order
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); sonora::DriverRegistry::add({"burst", []() -> std::unique_ptr<sonora::IAudioDriver> { return std::make_unique<BurstDriver>(); }});
    { sonora::Engine e; e.loadProjectJson(R"({"tracks":[],"master":{"id":"master","kind":"MASTER"}})"); e.command(R"({"op":"setMidiClock","port":"out:Synth","enabled":false,"mtc":true,"fps":30})"); CHECK(e.start(R"({"driver":"burst"})")); wait(); { std::lock_guard<std::mutex> l(FakeMidi::mx); FakeMidi::sent.clear(); FakeMidi::when.clear(); } e.play(); QElapsedTimer w; w.start(); while (w.elapsed() < 1200) pump(20); e.pause(); wait();
      int n = 0, wrong = 0, last = -1; { std::lock_guard<std::mutex> l(FakeMidi::mx); for (const auto& [to, m] : FakeMidi::sent) if (m[0] == 0xF1) { const int k = m[1] >> 4; wrong += last >= 0 && k != (last + 1) % 8; last = k; ++n; } } std::fprintf(stderr, "bursts: %d pieces, %d out of order\n", n, wrong); CHECK(n > 80 && wrong == 0); e.stop(); }
    sonora::DriverRegistry::audio().pop_back(); sonora::DriverRegistry::midi() = real; }
  where = "round 27, D2-D4, D7";  // several tracks on one port
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); { Fix g; CHECK(g.c->engine->engine().start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})")); auto spin = [&](int ms) { QElapsedTimer w; w.start(); while (w.elapsed() < ms) pump(10); };
      using Out = std::vector<std::array<int, 3>>; auto take = [&] { std::lock_guard<std::mutex> k(FakeMidi::mx); Out v; for (const auto& [to, m] : FakeMidi::sent) if (to == "out:Synth" && m.size() == 3) v.push_back({m[0], m[1], m[2]}); FakeMidi::sent.clear(); FakeMidi::when.clear(); return v; }; auto count = [](const Out& v, int st, int d1) { return std::count_if(v.begin(), v.end(), [&](const auto& x) { return x[0] == st && x[1] == d1; }); };
      std::string t[2]; for (int k : {0, 1}) { g.run("track.addInstrument"); t[k] = g.d->p()["tracks"].back()["id"]; for (const json& x : g.d->p()["tracks"]) if (k == 0 || jx::s(x, "id") != t[0]) t[k] = jx::s(x, "id"); }
      g.d->edit("part", [&](json& p) { for (int k : {0, 1}) { json c = ops::newMidiClip(0, 32, "out"); c["takes"][0]["source"]["midi"]["notes"].push_back(tune(0, 30, 60 + k)); for (int i = 0; i < 28; ++i) c["takes"][0]["source"]["midi"]["notes"].push_back(tune(1 + i * .5, .1, 80 + k)); json& x = *Doc::track(p, t[k]); x["clips"] = json::array({c}); jx::obj(x, "extra")["midiOut"] = {{"port", "out:Synth"}, {"name", "Synth"}, {"channel", k + 1}}; } }); g.c->engine->flush();
      auto change = [&](const std::function<void(json&)>& fn) { take(); g.d->edit("x", fn); g.c->engine->flush(); spin(250); return take(); }; auto start = [&] { g.run("transport.stop"); spin(80); take(); g.s->setCursor(0); g.run("transport.play"); spin(200); const auto v = take(); CHECK(count(v, 0x90, 60) == 1 && count(v, 0x91, 61) == 1); };
      auto only = [&](const char* what, const Out& v) { std::fprintf(stderr, "%s: a off %d, b off %d\n", what, int(count(v, 0x80, 60)), int(count(v, 0x81, 61))); return count(v, 0x81, 61) == 1 && count(v, 0x80, 60) == 0 && count(v, 0xB0, 123) == 0; };
      start(); auto v = change([&](json& p) { (*Doc::track(p, t[1]))["mute"] = true; }); CHECK(only("mute", v)); spin(300); v = take(); CHECK(count(v, 0x91, 81) == 0 && count(v, 0x90, 80) >= 1); change([&](json& p) { (*Doc::track(p, t[1]))["mute"] = false; });
      start(); v = change([&](json& p) { (*Doc::track(p, t[0]))["solo"] = true; }); CHECK(only("solo", v)); change([&](json& p) { (*Doc::track(p, t[0]))["solo"] = false; });
      start(); v = change([&](json& p) { json& a = *ops::autoLane(*Doc::track(p, t[1]), "mute"); a["points"] = json::array(); ops::addPoint(a, 0, 1); }); CHECK(only("lane", v)); change([&](json& p) { Doc::track(p, t[1])->at("automation") = json::array(); });
      { g.c->select({q(t[1])}, {}); g.run("track.addVca"); std::string vca; for (const json& x : g.d->p()["tracks"]) if (jx::s(x, "kind") == "VCA") vca = jx::s(x, "id"); CHECK(!vca.empty()); g.d->edit("v", [&](json& p) { (*Doc::track(p, t[1]))["vcaIds"] = json::array({vca}); }); g.c->engine->flush(); start(); v = change([&](json& p) { (*Doc::track(p, vca))["mute"] = true; }); CHECK(only("vca", v)); change([&](json& p) { (*Doc::track(p, vca))["mute"] = false; }); }
      { g.c->select({q(t[1])}, {}); g.run("track.packFolder"); std::string dir; for (const json& x : g.d->p()["tracks"]) if (jx::s(x, "kind") == "FOLDER") dir = jx::s(x, "id"); CHECK(!dir.empty()); g.c->engine->flush(); start(); v = change([&](json& p) { (*Doc::track(p, dir))["mute"] = true; }); CHECK(only("folder", v)); change([&](json& p) { (*Doc::track(p, dir))["mute"] = false; }); }
      start(); v = change([&](json& p) { json& l = p["tracks"]; for (size_t i = l.size(); i-- > 0;) if (jx::s(l[i], "id") == t[1]) l.erase(l.begin() + long(i)); }); CHECK(only("deleted", v)); g.run("transport.stop"); spin(150); v = take(); CHECK(count(v, 0x80, 60) == 1);
      auto late = [&] { std::vector<double> all; for (int k = 0; k < 5; ++k) { g.run("transport.stop"); spin(80); take(); g.s->setCursor(0); const auto now = std::chrono::steady_clock::now(); g.run("transport.play"); spin(250); std::lock_guard<std::mutex> l(FakeMidi::mx); for (size_t i = 0; i < FakeMidi::sent.size(); ++i) if (FakeMidi::sent[i].second[0] == 0x90) { all.push_back(double(FakeMidi::when[i] - std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count()) / 1e6); break; } } CHECK(all.size() == 5); std::sort(all.begin(), all.end()); return all[0]; };  // the least: a busy machine only adds
      const double dry = late(); g.d->edit("lat", [&](json& p) { p["master"]["fx"] = {{"slots", json::array({json{{"id", "eq"}, {"pluginId", "sonora.eq8"}, {"uid", "sonora.eq8"}, {"type", "sonora.eq8"}, {"processorId", "sonora.eq8"}, {"params", {{"Linear Phase", 1.0}}}}})}}; }); g.c->engine->flush(); const double wet = late(); std::fprintf(stderr, "after play: %.1f ms, with 48 ms of plug-in delay %.1f ms\n", dry, wet); CHECK(std::abs(wet - dry - 48) < 25); g.run("transport.stop"); spin(100); }
    sonora::DriverRegistry::midi() = real; }
}
struct HandDriver : sonora::IAudioDriver {  // the test asks for each block itself
  static inline sonora::AudioCallback* cb = nullptr; bool on = false;
  std::string name() const override { return "hand"; }
  std::vector<sonora::AudioDeviceInfo> listDevices() override { return {}; }
  bool open(const sonora::AudioDeviceConfig&, sonora::AudioCallback* c) override { cb = c; return true; }
  bool start() override { return on = true; }
  void stop() override { on = false; }
  void close() override {}
  bool isRunning() const override { return on; }
  int sampleRate() const override { return 48000; }
  int bufferSize() const override { return 4096; }
  int inputChannels() const override { return 0; }
  int outputChannels() const override { return 2; }
};
void testRound28(const QString& dir) {
  where = "round 28";
  Fix f; f.w.resize(1480, 900); f.w.show(); pump();
  auto* canvas = f.w.findChild<arrange::Canvas*>(); CHECK(canvas);
  auto q = [](const std::string& s) { return QString::fromStdString(s); };
  auto track = [&](const std::string& t) -> const json& { const json* x = Doc::track(std::as_const(f.d->p()), t); CHECK(x); return *x; };
  auto add = [&](const char* cmd, const char* name) {
    QSet<QString> had; for (const json& t : f.d->p()["tracks"]) had.insert(jx::q(t, "id"));
    f.run(cmd);
    for (const json& t : f.d->p()["tracks"]) if (!had.contains(jx::q(t, "id"))) { const std::string id = t["id"]; f.d->edit("name", [&](json& p) { (*Doc::track(p, id))["name"] = name; }); return id; }
    CHECK(false); return std::string(); };
  auto put = [&](const std::string& t, std::vector<json> clips) { f.d->edit("put", [&](json& p) { Doc::track(p, t)->at("clips") = clips; }); };
  auto note = [](double a, double len, const char* name, bool mute = false) { json c = ops::newMidiClip(a, len, name); if (mute) c["mute"] = true; return c; };
  auto names = [&](const std::string& t) { QStringList l; for (const json& c : track(t)["clips"]) l << jx::q(c, "name"); return l.join(','); };
  auto mouse = [&](QEvent::Type ty, QPointF at, Qt::KeyboardModifiers m = Qt::NoModifier) { QMouseEvent e(ty, at, canvas->mapToGlobal(at), ty == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, ty == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, m); QApplication::sendEvent(canvas, &e); };
  auto pull = [&](QPointF a, QPointF b, Qt::KeyboardModifiers m = Qt::NoModifier) { mouse(QEvent::MouseButtonPress, a, m); mouse(QEvent::MouseMove, (a + b) / 2, m); mouse(QEvent::MouseMove, b, m); mouse(QEvent::MouseButtonRelease, b, m); pump(40); };
  auto enter = [&](QWidget* w, int k, Qt::KeyboardModifiers m = Qt::NoModifier) { QKeyEvent e(QEvent::KeyPress, k, m, k == Qt::Key_Escape ? QString() : QString("\r")); QApplication::sendEvent(w, &e); pump(40); };
  auto undos = [&] { return f.d->undoNames().size(); };
  QStringList said; QObject::connect(f.s, &ArrangeState::message, [&](const QString& m) { said << m; });
  const std::string keys = add("track.addInstrument", "Keys"), wave = add("track.addAudio", "Wave"), other = add("track.addAudio", "Other");
  f.c->gridQn = 1; f.c->snap = true; f.s->pxQn = 40; f.s->scrollTo(0, 0); pump();

  where = "round 28, D1";  // what is selected is what Delete takes
  for (const char* cmd : {"edit.selectMuted", "edit.selectAll", "edit.selectTrackEvents", "edit.selectToEnd"}) { put(wave, {note(0, 4, "keep")}); put(other, {note(8, 4, "gone", true)}); f.c->select({q(other)}, {}); f.c->cursorQn = 6; f.s->setRange(0, 4, {q(wave)}); f.run(cmd); CHECK(!f.s->range.valid()); f.run("edit.delete"); CHECK(names(other).isEmpty() && names(wave) == (!strcmp(cmd, "edit.selectAll") ? "" : "keep")); }

  where = "round 28, D2";  // outside the range the values stay
  { int tried = 0; for (const char* shape : {"LINEAR", "SQUARE", "BEZIER", "SLOW"}) for (const std::vector<double>& at : {std::vector<double>{0, 4, 8, 12}, {0, 4 - 1e-4, 4, 8, 8 + 1e-4, 12}, {0, 6, 12}, {5}, {4, 8}, {0, 4 - 5e-5, 8 + 5e-5, 12}, {0, 4 - 2e-4, 8 - 1e-4, 12}}) {
      json l{{"target", "volume"}, {"timeBase", "BEATS"}, {"points", json::array()}}; double v = .3; for (double t : at) l["points"].push_back({{"time", t}, {"value", v = .8 - v}, {"shape", shape}});
      const json was = l; for (int again = 0; again < 3; ++again) ops::shiftAuto(l, 4, 8, [](double x) { return x + .1; });
      ops::shiftAuto(l, 8, 11, [](double x) { return x - .1; });
      for (double t = 0; t < 14; t += .01) { const double d = ops::autoValue(l, t) - ops::autoValue(was, t), want = t > 4.001 && t < 7.999 ? .3 : t > 8.001 && t < 10.999 ? -.1 : 0; if (std::abs(t - 4) < .002 || std::abs(t - 8) < .002 || std::abs(t - 11) < .002) continue; if (std::abs(d - want) > .012) { std::fprintf(stderr, "%s, %g first, at %g: %g not %g\n", shape, at[0], t, d, want); CHECK(false); } }
      ++tried; }
    json l{{"target", "volume"}, {"timeBase", "BEATS"}, {"points", json::array({json{{"time", 1.}, {"value", .5}}})}}; const json was = l; ops::shiftAuto(l, 1, 1.0001, [](double) { return 1.; }); CHECK(l == was && tried == 28); }

  where = "round 28, D3";  // the session behind the start page
  { put(wave, {note(0, 4, "one")}); f.c->select({q(wave)}, {jx::q(track(wave)["clips"][0], "id")}); auto act = [&](const QString& text) { for (QAction* a : f.w.findChildren<QAction*>()) if (a->text() == text) return a; CHECK(false); return static_cast<QAction*>(nullptr); };
    QAction *del = act("Delete"), *mute = act("Mute track"), *save = act("Save"); CHECK(del->isEnabled() && mute->isEnabled()); f.w.showStart(true); pump(40); CHECK(!del->isEnabled() && !mute->isEnabled() && save->isEnabled()); f.d->edit("x", [](json&) {}); pump(60); CHECK(!del->isEnabled());
    for (QAction* a : f.w.findChildren<QAction*>()) if (!a->shortcut().isEmpty() && a->isEnabled() && a->text().startsWith("Undo")) CHECK(false); f.w.showStart(false); pump(40); CHECK(del->isEnabled() && mute->isEnabled()); }

  where = "round 28, D5";  // the keyboard goes over the rows that are drawn
  { f.c->select({q(wave), q(other)}, {}); f.run("track.packFolder"); std::string box; for (const json& t : f.d->p()["tracks"]) if (jx::s(t, "kind") == "FOLDER") box = t["id"]; CHECK(!box.empty()); f.d->edit("shut", [&](json& p) { (*Doc::track(p, box))["folderCompact"] = "COLLAPSED"; }); pump(40);
    f.c->select({q(keys)}, {}); for (int i = 0; i < 3; ++i) f.run("track.extendDown"); CHECK((f.c->tracks == QSet<QString>{q(keys), q(box)})); f.run("track.extendUp"); CHECK((f.c->tracks == QSet<QString>{q(keys)})); f.run("track.selectNext"); f.run("track.selectNext"); CHECK((f.c->tracks == QSet<QString>{q(box)}));
    f.c->select({"master"}, {}); f.run("track.extendDown"); CHECK((f.c->tracks == QSet<QString>{"master"})); f.run("track.extendUp"); CHECK((f.c->tracks == QSet<QString>{q(box)}));
    f.d->edit("open", [&](json& p) { (*Doc::track(p, box))["folderCompact"] = "OPEN"; }); pump(40); f.c->select({q(keys)}, {}); for (int i = 0; i < 3; ++i) f.run("track.extendDown"); CHECK(f.c->tracks.size() == 4); f.run("edit.undo"); f.run("edit.undo"); f.run("edit.undo"); pump(40); }

  where = "round 28, D6";  // a VCA under a VCA
  { auto level = [](double vol, bool mute) { json a = Steady::track("A", 0), v = Steady::track("V", -1, "VCA"), over = Steady::track("W", -1, "VCA"); a["vcaIds"] = json::array({"V"}); v["vcaIds"] = json::array({"W"}); over["volume"] = vol; over["mute"] = mute; Steady s; s.level[0] = .4f; s.load(Steady::session({a, v, over})); s.run(); return double(s.last()); };
    const double open = level(1, false), low = level(.25, false), off = level(1, true); std::fprintf(stderr, "vca: %.3f %.3f %.3f\n", open, low, off); CHECK(std::abs(open - .4) < .01 && std::abs(low - .1) < .01 && off < .001); }

  where = "round 28, D7";  // Ctrl on a point after Ctrl borrowed a tool
  { put(wave, {note(8, 4, "one")}); f.d->edit("ride", [&](json& p) { json& l = *ops::autoLane(*Doc::track(p, wave), "volume"); l["points"] = json::array(); for (double at : {4., 30.}) ops::addPoint(l, ops::laneT(l, at, TimeMap(p)), .5); l["visible"] = true; (*Doc::track(p, wave))["automationVisible"] = true; }); pump(60);
    auto lane = [&]() -> const arrange::Row& { for (const auto& r : f.v->rows) if (r.track == wave && r.kind == arrange::Row::Auto) return r; CHECK(false); return f.v->rows[0]; }; auto pt = [&] { const json& l = track(wave)["automation"][0]; return std::pair{ops::laneQ(l, jx::d(l["points"][0], "time"), f.s->tm()), jx::d(l["points"][0], "value")}; };
    auto row = [&] { for (const auto& r : f.v->rows) if (r.track == wave && r.kind == arrange::Row::Track) return double(r.y - f.s->y0); CHECK(false); return 0.; };
    f.run("tool.arrow"); f.run("second.range"); pull({f.s->x(9), row() + 40}, {f.s->x(11), row() + 40}, Qt::ControlModifier); f.s->clearRange(); f.c->select({}, {}); pump(40);
    const json& l = track(wave)["automation"][0]; double lo, hi, d; ops::autoRange("volume", &lo, &hi, &d); lo = jx::d(l, "min", lo); hi = jx::d(l, "max", hi); const double n = std::cbrt((.5 - lo) / (hi - lo)), h = lane().h; double y = 0; for (const double g : {n, (.5 - lo) / (hi - lo)}) { const double t = lane().y - f.s->y0 + 4 + (1 - g) * (h - 9); mouse(QEvent::MouseButtonPress, {f.s->x(4), t}, Qt::ControlModifier); mouse(QEvent::MouseMove, {f.s->x(4) + 15, t + 8}, Qt::ControlModifier); mouse(QEvent::MouseMove, {f.s->x(4) + 30, t + 34}, Qt::ControlModifier); mouse(QEvent::MouseButtonRelease, {f.s->x(4) + 30, t + 34}, Qt::ControlModifier); pump(40); y = t; if (pt().second != .5) break; f.run("edit.undo"); }
    std::fprintf(stderr, "point: %.3f %.3f (y %g)\n", pt().first, pt().second, y); CHECK(std::abs(pt().first - 4) < 1e-6 && pt().second < .45); }

  where = "round 28, D4";  // the last thing a port hears is that all is let go
  { auto real = std::exchange(sonora::DriverRegistry::midi(), {{"fake", []() -> std::unique_ptr<sonora::IMidiDriver> { return std::make_unique<FakeMidi>(); }}}); sonora::DriverRegistry::add({"hand", []() -> std::unique_ptr<sonora::IAudioDriver> { return std::make_unique<HandDriver>(); }});
    auto clear = [] { std::lock_guard<std::mutex> l(FakeMidi::mx); FakeMidi::sent.clear(); FakeMidi::when.clear(); };
    { clear(); json t = Steady::track("t", -1, "INSTRUMENT"); t["extra"]["midiOut"] = {{"port", "out:Synth"}, {"channel", 1}}; json c = note(0, 16, "p"); c["takes"][0]["source"]["midi"]["notes"].push_back({{"id", "n"}, {"pitch", 60}, {"velocity", 100}, {"startQn", .02}, {"lengthQn", 8.}, {"channel", 0}}); t["clips"].push_back(c);
      sonora::Engine e; std::string err; e.command(R"({"op":"setMidiClock","port":"out:Synth","enabled":true})"); CHECK(e.start(R"({"driver":"hand","sampleRate":48000,"bufferFrames":4096})")); CHECK(e.loadProjectJson(Steady::session({t}).dump(), &err)); e.play(); std::vector<float> l(4096), r(4096); float* out[2] = {l.data(), r.data()};
      for (int i = 0; i < 200 && e.positionSeconds() <= 0; ++i) { HandDriver::cb->audioCallback(nullptr, 0, out, 2, 4096); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } e.stop();
      std::lock_guard<std::mutex> k(FakeMidi::mx); int on = -1, off = -1, start = -1, stop = -1, i = 0; for (const auto& [to, m] : FakeMidi::sent) { if (m[0] == 0x90) on = i; if (m[0] == 0xB0 && m[1] == 123) off = i; if (m[0] == 0xFA) start = i; if (m[0] == 0xFC) stop = i; ++i; } std::fprintf(stderr, "stop: on %d, off %d, clock %d to %d\n", on, off, start, stop); CHECK(on >= 0 && off > on && start >= 0 && stop > start); }
    sonora::DriverRegistry::audio().pop_back();
    where = "round 28, D8, D9, F83";
    { Fix g; auto& eng = g.c->engine->engine(); CHECK(eng.start(R"({"driver":"null","sampleRate":48000,"bufferFrames":256})")); g.run("track.addInstrument"); const std::string k = g.d->p()["tracks"][0]["id"]; g.run("track.addAudio"); std::string ret; for (const json& t : g.d->p()["tracks"]) if (jx::s(t, "id") != k) ret = t["id"];
      g.d->edit("x", [&](json& p) { json& t = *Doc::track(p, k); t["extra"]["midiOut"] = {{"port", "out:Synth"}, {"channel", 1}}; json c = ops::newMidiClip(0, 8, "n"); c["takes"][0]["source"]["midi"]["notes"].push_back({{"id", "n"}, {"pitch", 60}, {"velocity", 100}, {"startQn", 0.}, {"lengthQn", .5}, {"channel", 0}}); t["clips"] = json::array({c}); });
      auto spin = [](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) pump(10); };
      auto vel = [&](const char* what) { g.c->engine->flush(); spin(150); clear(); g.s->setCursor(0); g.run("transport.play"); int v = 0; QElapsedTimer t; t.start(); while (!v && t.elapsed() < 700) { pump(20); std::lock_guard<std::mutex> l(FakeMidi::mx); for (const auto& [to, m] : FakeMidi::sent) if (m.size() == 3 && m[0] == 0x90 && m[2]) v = m[2]; } g.run("transport.stop"); spin(80); std::fprintf(stderr, "%s: %d\n", what, v); return v; };
      auto change = [&](const std::function<void(json&)>& fn) { g.d->edit("x", fn); };
      CHECK(vel("plain") == 100); for (auto [per, want] : {std::pair{-50, 50}, {20, 120}, {100, 127}, {-100, 1}}) { change([&, n = per](json& p) { (*Doc::track(p, k))["midiVelocity"] = n; }); CHECK(vel("velocity") == want); } change([&](json& p) { Doc::track(p, k)->erase("midiVelocity"); });
      change([&](json& p) { (*Doc::track(p, ret))["solo"] = true; }); CHECK(vel("solo elsewhere") == 0); change([&](json& p) { jx::obj(jx::obj(p, "extra"), "mixer")["dimSolo"] = true; }); CHECK(vel("dim solo") == 100); change([&](json& p) { (*Doc::track(p, ret))["solo"] = false; });
      QStringList told; QObject::connect(g.s, &ArrangeState::message, [&](const QString& m) { told << m; }); const json was = g.d->p(); g.c->select({q(k)}, {}); g.run("track.freeze"); spin(200); for (QDialog* d : g.w.findChildren<QDialog*>()) if (d->isVisible()) if (auto* bb = d->findChild<QDialogButtonBox*>()) if (bb->button(QDialogButtonBox::Ok)) bb->button(QDialogButtonBox::Ok)->click(); spin(200); CHECK(g.d->p() == was && told.join('|').contains("outside the computer")); }
    sonora::DriverRegistry::midi() = real; }

  where = "round 28, F82";
  { const int n = jx::i(jx::at(f.s->last, "state"), "inputChannels"); const size_t had = f.d->p()["tracks"].size(); const auto steps = undos(); f.s->last["state"]["inputChannels"] = 3; f.run("track.addInputs"); CHECK(f.d->p()["tracks"].size() == had + 3 && undos() == steps + 1 && f.c->tracks.size() == 3); QStringList in; for (const QString& id : f.c->tracks) in << ops::inputCode(track(id.toStdString())); in.sort(); CHECK((in == QStringList{"hw:0:1", "hw:1:1", "hw:2:1"}));
    f.run("edit.undo"); f.s->last["state"]["inputChannels"] = 0; said.clear(); f.run("track.addInputs"); CHECK(f.d->p()["tracks"].size() == had && said.size() == 1); f.s->last["state"]["inputChannels"] = n; }

  where = "round 28, F84";  // a track gives its name to its events
  { put(wave, {note(0, 4, "a"), note(4, 4, "b")}); auto* list = f.w.findChild<arrange::TrackList*>(); CHECK(list); auto box = [&] { int i = 0; while (f.v->rows[size_t(i)].track != wave) ++i; const QPointF at(60, f.v->rows[size_t(i)].y - f.s->y0 + 10); QMouseEvent d(QEvent::MouseButtonDblClick, at, list->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(list, &d); auto* e = list->findChild<QLineEdit*>("renameTrack"); CHECK(e); return e; };
    auto* e = box(); e->setText("Lead"); enter(e, Qt::Key_Return); pump(60); CHECK(jx::s(track(wave), "name") == "Lead" && names(wave) == "a,b"); const auto steps = undos(); e = box(); e->setText("Vox"); enter(e, Qt::Key_Return, Qt::ShiftModifier); pump(60); CHECK(jx::s(track(wave), "name") == "Vox" && names(wave) == "Vox,Vox" && undos() == steps + 1);
    e = box(); e->setText("no"); enter(e, Qt::Key_Escape); pump(60); CHECK(jx::s(track(wave), "name") == "Vox" && undos() == steps + 1 && !list->findChild<QLineEdit*>("renameTrack")); }

  where = "round 28, U82";  // the name in the event
  { put(wave, {note(1, 6, "take")}); f.s->scrollTo(0, 0); pump(40); const QString id = jx::q(track(wave)["clips"][0], "id"); const QRectF r = f.v->clipRect(id); CHECK(r.width() > 100); auto twice = [&](QPointF at, Qt::KeyboardModifiers m = Qt::NoModifier) { mouse(QEvent::MouseButtonDblClick, at, m); pump(40); return canvas->findChild<QLineEdit*>("renameEvent"); };
    auto* e = twice(r.topLeft() + QPointF(12, 7)); CHECK(e && e->text() == "take"); if (const QString s = qEnvironmentVariable("TRAM_SHOTS"); !s.isEmpty()) f.w.grab().save(s + "/round28-name.png"); const auto steps = undos(); e->setText("Chorus"); enter(e, Qt::Key_Return); pump(60); CHECK(names(wave) == "Chorus" && undos() == steps + 1 && !canvas->findChild<QLineEdit*>("renameEvent"));
    e = twice(r.topLeft() + QPointF(12, 7)); CHECK(e); e->setText("x"); enter(e, Qt::Key_Escape); pump(60); CHECK(names(wave) == "Chorus" && undos() == steps + 1); CHECK(!twice({r.right() - 20, r.top() + 7})); CHECK(!twice({r.left() + 12, r.bottom() - 8})); f.w.showStart(false); }

  where = "round 28, U83";
  { f.c->select({q(other)}, {}); said.clear(); f.run("track.hideDisabled"); CHECK(said.size() == 1); f.run("track.disable"); f.run("track.hideDisabled"); CHECK(jx::b(track(other), "hidden") && !jx::b(track(wave), "hidden")); f.run("track.showAll"); f.c->select({q(other)}, {}); f.run("track.disable"); }

  where = "round 28, U84";  // sweeping over the boxes
  { f.run("track.list"); pump(80); QListWidget* l = nullptr; for (auto* d : f.w.findChildren<QDialog*>()) if (d->isVisible()) if (auto* x = d->findChild<QListWidget*>("tracks")) l = x; CHECK(l && l->count() >= 3); auto at = [&](int n) { const QRect r = l->visualItemRect(l->item(n)); return QPointF(r.left() + 10, r.center().y()); };
    auto send = [&](QEvent::Type t, QPointF p) { QMouseEvent e(t, p, l->viewport()->mapToGlobal(p), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(l->viewport(), &e); pump(20); }; auto hidden = [&] { std::string o; for (const json& t : f.d->p()["tracks"]) o += jx::b(t, "hidden") ? 'h' : '.'; return o.substr(0, 3); };
    const auto steps = undos(); send(QEvent::MouseButtonPress, at(0)); CHECK(hidden() == "h.."); send(QEvent::MouseMove, at(2)); send(QEvent::MouseButtonRelease, at(2)); CHECK(hidden() == "hhh" && undos() == steps + 1); send(QEvent::MouseMove, at(0)); CHECK(hidden() == "hhh");
    send(QEvent::MouseButtonPress, at(1)); send(QEvent::MouseButtonRelease, at(1)); CHECK(hidden() == "h.h" && undos() == steps + 2); f.run("edit.undo"); f.run("edit.undo"); pump(40); CHECK(hidden() == "..."); QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, " "); l->setCurrentRow(1); QApplication::sendEvent(l, &space); pump(40); CHECK(hidden() == ".h."); f.run("edit.undo"); l->window()->close(); }
  if (const QString s = qEnvironmentVariable("TRAM_SHOTS"); !s.isEmpty()) { f.c->select({q(keys)}, {}); pump(100); f.w.grab().save(s + "/round28-inspector.png"); f.w.showStart(true); pump(60); f.w.grab().save(s + "/round28-start.png"); }
  Q_UNUSED(dir);
}
}  // namespace

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QApplication::setOrganizationName("OpenStudioTest");
  // one part of the test per process: they run side by side, each with settings of its own
  const std::map<std::string, std::function<void(const QString&)>> parts{
    {"timemap", [](auto&) { testTimeMap(); }}, {"ops", [](auto&) { testOps(); }}, {"window", testWindow}, {"formats", testFormats}, {"panels", [](auto&) { testPanels(); }},
    {"listen", testListen}, {"round2", testRound2}, {"round3", testRound3}, {"tools", testSmallTools}, {"round4", testRound4}, {"control", testControl}, {"encoders", testEncoders},
    {"templates", [](auto&) { testTemplates(); }}, {"recovery", [&](auto&) { testRecovery(argv[0]); }}, {"round5", testRound5}, {"round6", testRound6}, {"round7", testRound7},
    {"round8", testRound8}, {"round9", testRound9}, {"round10", testRound10}, {"round11", testRound11}, {"round12", testRound12}, {"round13", testRound13}, {"round14", testRound14}, {"round15", testRound15}, {"round16", testRound16}, {"round17", testRound17}, {"round18", testRound18}, {"round19", testRound19}, {"round20", testRound20}, {"round21", testRound21}, {"round22", testRound22}, {"round23", testRound23}, {"round24", testRound24}, {"round25", testRound25}, {"round26", testRound26}, {"round27", testRound27}, {"round28", testRound28}};
  const std::string part = argc > 1 ? argv[1] : "";
  QApplication::setApplicationName("arrange_test_" + QString::fromStdString(part == "--crash" ? "recovery" : part));
  QApplication::setStyle("Fusion");
  app.setStyleSheet(shell::styleSheet());
  if (part == "--crash") return crash();
  if (!parts.count(part)) { std::fputs("usage: arrange_test <part>\n", stderr); for (const auto& [n, fn] : parts) std::fprintf(stderr, "  %s\n", n.c_str()); return 2; }
  QSettings().clear();
  QTemporaryDir dir;
  std::thread([] { std::this_thread::sleep_for(std::chrono::seconds(100)); std::fprintf(stderr, "STUCK in [%s]\n", where); std::fflush(nullptr); std::_Exit(4); }).detach();
  QTimer watch;  // tells what was open when the test is stuck
  QObject::connect(&watch, &QTimer::timeout, [] {
    static QPointer<QWidget> last;
    QWidget* w = QApplication::activeModalWidget();
    if (w && w == last) { auto* m = qobject_cast<QMessageBox*>(w); std::fprintf(stderr, "open for 5 s in [%s]: %s %s: %s\n", where, w->metaObject()->className(), qPrintable(w->windowTitle()), m ? qPrintable(m->text()) : ""); }
    last = w;
  });
  watch.start(5000);
  parts.at(part)(dir.path());
  std::printf("%s OK\n", part.c_str());
  return 0;
}
