// Console, plug-in editor and event editors: document operations, undo, synthetic mouse and keyboard events.
// TRAM_SHOTS=<dir> also writes PNG renders of every view.
#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QDir>
#include <QLineEdit>
#include <QMenu>
#include <QInputDialog>
#include <QComboBox>
#include <QElapsedTimer>
#include <QMimeData>
#include <QStandardPaths>
#include <QMouseEvent>
#include <QTimer>
#include <QToolButton>
#include <cmath>
#include <cstdio>
#include <set>
#include "core/engine_bridge.h"
#include "sonora/processor_registry.h"
#include "ui/editors/audio_ops.h"
#include "ui/editors/editors.h"
#include "ui/editors/pattern.h"
#include "ui/editors/session.h"
#include "ui/mixer/controls.h"
#include "ui/mixer/mixer.h"
#include "ui/mixer/mixer_ops.h"
#include "ui/mixer/plugin_editor.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)
#define NEAR(a, b, e) do { const double a_ = (a), b_ = (b); if (!(std::fabs(a_ - b_) <= (e))) { std::fprintf(stderr, "FAIL %s:%d %s = %g, want %s = %g\n", __FILE__, __LINE__, #a, a_, #b, b_); std::exit(1); } } while (0)
using namespace tram;
using namespace tram::ui;

namespace {
void send(QWidget* w, QEvent::Type t, QPointF p, Qt::MouseButton b, Qt::MouseButtons bs, Qt::KeyboardModifiers m = {}) {
  QMouseEvent e(t, p, w->mapToGlobal(p), b, bs, m);
  QApplication::sendEvent(w, &e);
}
void press(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}, Qt::MouseButton b = Qt::LeftButton) { send(w, QEvent::MouseButtonPress, p, b, b, m); }
void move(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}, Qt::MouseButton b = Qt::LeftButton) { send(w, QEvent::MouseMove, p, Qt::NoButton, b, m); }
void release(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}, Qt::MouseButton b = Qt::LeftButton) { send(w, QEvent::MouseButtonRelease, p, b, Qt::NoButton, m); }
void click(QWidget* w, QPointF p, Qt::KeyboardModifiers m = {}, Qt::MouseButton b = Qt::LeftButton) { press(w, p, m, b); release(w, p, m, b); }
void dblclick(QWidget* w, QPointF p) { click(w, p); send(w, QEvent::MouseButtonDblClick, p, Qt::LeftButton, Qt::LeftButton); release(w, p); }
void drag(QWidget* w, QPointF a, QPointF b, Qt::KeyboardModifiers m = {}) { press(w, a, m); for (int i = 1; i <= 4; ++i) move(w, a + (b - a) * i / 4.0, m); release(w, b, m); }
void key(QWidget* w, int k, Qt::KeyboardModifiers m = {}, const QString& t = {}) { QKeyEvent e(QEvent::KeyPress, k, m, t); QApplication::sendEvent(w, &e); }
void shot(QWidget* w, const char* name) {
  const QByteArray dir = qgetenv("TRAM_SHOTS");
  QApplication::processEvents();
  const QPixmap pm = w->grab();
  CHECK(!pm.isNull());
  if (!dir.isEmpty()) CHECK(pm.save(QDir(dir).filePath(QString(name) + ".png")));
}
void pump(int ms = 30) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }
template <class T> T* child(QWidget* w, const char* name) { T* c = dynamic_cast<T*>(w->findChild<QWidget*>(name)); if (!c) { std::fprintf(stderr, "FAIL missing widget %s\n", name); std::exit(1); } return c; }

json demo() {
  json p = emptyProject();
  auto add = [&](const char* id, const char* kind, const char* name) { std::string x = mix::addChannel(p, kind, name); json& t = *Doc::track(p, x); t["id"] = id; };
  add("vox", "AUDIO", "Lead voice"); add("gtr", "AUDIO", "Guitar"); add("keys", "INSTRUMENT", "Keys"); add("drums", "INSTRUMENT", "Drums");
  add("bus", "BUS", "Band"); add("fx", "AUX", "Hall"); add("vca", "VCA", "All music");
  mix::addInsert(p, "vox", "sonora.eq8", "Parametric EQ", false); mix::addInsert(p, "vox", "sonora.comp", "Compressor", false);
  mix::addInsert(p, "keys", "sonora.synth", "Synth", true); mix::addInsert(p, "drums", "sonora.drums", "Drum Machine", true);
  mix::addInsert(p, "fx", "sonora.reverb", "Reverb", false);
  mix::setOutput(p, "gtr", "TRACK", "bus"); mix::setOutput(p, "keys", "TRACK", "bus");
  mix::addSend(p, "vox", "fx"); mix::addSend(p, "gtr", "fx", "PRE_FADER");
  mix::assignVca(p, {"gtr", "keys"}, "vca", true);
  return p;
}

void mixerOps() {
  json p = demo();
  // linked groups keep dB offsets relative to the gesture start
  (*Doc::track(p, "vox"))["volume"] = 1.0; (*Doc::track(p, "gtr"))["volume"] = 0.5;
  mix::addGroup(p, {"vox", "gtr"}, "Front");
  const json base = p;
  mix::setValue(p, base, "vox", "volume", 0.1);
  mix::setValue(p, base, "vox", "volume", 0.5);
  NEAR((*Doc::track(p, "gtr"))["volume"].get<double>(), 0.25, 1e-9);
  mix::setValue(p, base, "vox", "pan", 0.3);  // pan is not linked by default
  CHECK(jv(*Doc::track(p, "gtr"), "pan", 0.0) == 0);
  mix::setFlag(p, {"vox"}, "mute", true);
  CHECK((*Doc::track(p, "gtr"))["mute"] == true);
  // routing refuses feedback
  CHECK(!mix::setOutput(p, "bus", "TRACK", "gtr"));
  CHECK(mix::addSend(p, "fx", "vox").empty());
  CHECK(!mix::addSend(p, "bus", "fx").empty());
  CHECK(!mix::setOutput(p, "fx", "TRACK", "bus"));
  const std::string comp = js((*Doc::track(p, "vox"))["fx"]["slots"][1], "id");
  CHECK(mix::setSidechain(p, "vox", comp, "drums"));
  CHECK(!mix::setSidechain(p, "vox", comp, "fx"));  // vox already feeds fx
  // inserts
  const std::string copy = mix::copyInsert(p, "vox", comp, "gtr");
  CHECK(copy != comp && js(*mix::slot(*Doc::track(p, "gtr"), copy), "sidechainSource") == "drums");
  mix::moveInsert(p, "vox", comp, 0);
  CHECK(js((*Doc::track(p, "vox"))["fx"]["slots"][0], "id") == comp);
  // scenes
  const std::string sc = mix::storeScene(p, "Verse");
  const json before = p;
  (*Doc::track(p, "vox"))["volume"] = 0.9; (*Doc::track(p, "vox"))["fx"]["slots"].clear(); p["master"]["volume"] = 0.2;
  CHECK(mix::recallScene(p, sc, mix::Levels));
  NEAR((*Doc::track(p, "vox"))["volume"].get<double>(), 0.5, 1e-9);
  CHECK((*Doc::track(p, "vox"))["fx"]["slots"].empty());
  mix::recallScene(p, sc);
  CHECK((*Doc::track(p, "vox"))["fx"] == (*Doc::track(before, "vox"))["fx"] && p["master"]["volume"] == 1.0);
  // cue mix: pre-fader sends that follow the main mix until touched
  const std::string cue = mix::addCue(p, "Singer", 2);
  mix::setValue(p, json(p), "vox", "volume", 0.7, false);
  const json& cs = (*Doc::track(p, "vox"))["sends"].back();
  CHECK(cs["targetTrackId"] == cue && cs["point"] == "PRE_FADER" && cs["level"] == 0.7);
  // removing channels leaves no dangling reference
  mix::removeChannels(p, {"bus", "drums", "fx", "vca", cue});
  const std::string dump = p["tracks"].dump();
  for (const char* gone : {"\"bus\"", "\"drums\"", "\"fx\":\"", "\"vca\""}) CHECK(dump.find(gone) == std::string::npos);
  CHECK(dump.find(cue) == std::string::npos);
}

// The drawn curves must agree with what the processors do.
void curves() {
  auto measure = [](const char* pid, const json& slot, double freq, double inDb) {
    auto pr = sonora::ProcessorRegistry::create(pid);
    pr->prepare(48000, 480);
    for (const Param& p : pluginParams(pid)) pr->setParam(p.id, float(fxParam(slot, p)));
    std::vector<float> l(480), r(480);
    double peak = 0;
    sonora::TransportInfo ti{120, 4, 4, 0, 0, false, false, false};
    sonora::MidiBuf mi{nullptr, 0, 0}, mo{nullptr, 0, 0};
    for (int b = 0; b < 200; ++b) {
      for (int i = 0; i < 480; ++i) l[i] = r[i] = float(toGain(inDb) * std::sin(2 * M_PI * freq * (b * 480 + i) / 48000));
      sonora::AudioBuf a{}; a.ch[0] = l.data(); a.ch[1] = r.data(); a.nch = 2; a.nframes = 480;
      pr->process(a, nullptr, mi, mo, ti);
      if (b > 150) for (float x : l) peak = std::max(peak, double(std::fabs(x)));
    }
    return toDb(peak);
  };
  json eq = {{"pluginId", "sonora.eq8"}, {"params", {{"B1 Enable", 1}, {"B1 Freq", 200}, {"B4 Freq", 1000}, {"B4 Gain", 9}, {"B4 Q", 2}, {"B7 Gain", -6}, {"Output Gain", 1.5}}}};
  for (double f : {100., 200., 700., 1000., 3000., 9000., 15000.}) NEAR(eqResponseDb(eq, f), measure("sonora.eq8", eq, f, -20) + 20, 0.35);
  json comp = {{"pluginId", "sonora.comp"}, {"params", {{"Threshold", -30}, {"Ratio", 4}, {"Release", 2500}, {"Attack", 0.1}, {"Makeup", 3}}}};
  for (double d : {-50., -31., -20., -6.}) NEAR(dynamicsOutDb(comp, d), measure("sonora.comp", comp, 1000, d), 0.6);
}

void console(AppContext& ctx) {
  Doc& d = *ctx.doc;
  std::unique_ptr<QWidget> w(createMixer(&ctx, nullptr));
  w->resize(1240, 660);
  w->show();
  QApplication::processEvents();
  auto strip = [&](const char* id) { return child<QWidget>(w.get(), (std::string("strip.") + id).c_str()); };
  for (const char* id : {"vox", "gtr", "keys", "drums", "bus", "fx", "vca", "master"}) CHECK(strip(id)->isVisible());
  // keyboard level: presses in a row are one step, and the control is released afterwards
  { const json was = d.p(); const auto n = d.undoNames().size(); ctx.select({"vox"}, {}); ctx.run("mixer.level.up"); ctx.run("mixer.level.up"); CHECK(d.undoNames().size() == n + 1 && d.inGesture());
    QElapsedTimer w; w.start(); while (d.inGesture() && w.elapsed() < 3000) QApplication::processEvents(QEventLoop::AllEvents, 20);
    CHECK(!d.inGesture()); d.undo(); CHECK(d.p() == was); }
  // fader drag = one undo step, value goes down
  auto* f = child<Fader>(strip("vox"), "fader");
  const size_t steps = d.undoNames().size();
  drag(f, {f->width() / 2.0, f->yOf(0)}, {f->width() / 2.0, f->yOf(-10)});
  NEAR(toDb((*Doc::track(d.p(), "vox"))["volume"].get<double>()), -10, 0.6);
  CHECK(size_t(d.undoNames().size()) == steps + 1);
  d.undo();
  CHECK((*Doc::track(d.p(), "vox"))["volume"] == 1.0);
  NEAR(f->gain(), 1.0, 1e-9);
  // switches act on the strip they belong to, or on the whole selection when it is part of it
  click(child<QWidget>(strip("gtr"), "mixer.mute"), {5, 5});
  CHECK(jv(*Doc::track(d.p(), "gtr"), "mute", false) && !jv(*Doc::track(d.p(), "vox"), "mute", false));
  ctx.select({"vox", "gtr"}, {});
  click(child<QWidget>(strip("vox"), "mixer.solo"), {5, 5});
  CHECK(jv(*Doc::track(d.p(), "gtr"), "solo", false) && jv(*Doc::track(d.p(), "vox"), "solo", false));
  key(w.get(), Qt::Key_S, Qt::ControlModifier | Qt::AltModifier);
  CHECK(!jv(*Doc::track(d.p(), "gtr"), "solo", false));
  click(child<QWidget>(strip("vox"), "mixer.solo"), {5, 5}, {}, Qt::RightButton);
  CHECK(jv(*Doc::track(d.p(), "vox"), "soloSafe", false));
  // two-stroke shortcut
  ctx.select({}, {});
  key(w.get(), Qt::Key_M, Qt::ControlModifier); key(w.get(), Qt::Key_S);
  CHECK(jo(d.p(), "extra")["mixerScenes"].size() == 1);
  // inserts: bypass cell, reorder by dragging, copy to another strip
  auto* ins = child<QWidget>(strip("vox"), "inserts");
  auto chain = [&](const char* t) { std::vector<std::string> v; for (const auto& x : ja(jo(*Doc::track(d.p(), t), "fx"), "slots")) v.push_back(js(x, "pluginId")); return v; };
  click(ins, {3, 17 + 8});
  CHECK(jv((*Doc::track(d.p(), "vox"))["fx"]["slots"][0], "bypass", false));
  d.undo();
  drag(ins, {40, 17 + 8}, {40, 17 * 3 + 4});
  CHECK((chain("vox") == std::vector<std::string>{"sonora.comp", "sonora.eq8"}));
  d.undo();
  auto* gi = child<QWidget>(strip("gtr"), "inserts");
  drag(ins, {40, 17 + 8}, ins->mapFromGlobal(gi->mapToGlobal(QPoint(20, 40))));
  CHECK((chain("gtr") == std::vector<std::string>{"sonora.eq8"}) && chain("vox").size() == 2);
  QString opened;
  auto con = QObject::connect(&ctx, &AppContext::openPlugin, [&](const QString& t, const QString&) { opened = t; });
  dblclick(ins, {40, 17 + 8});
  CHECK(opened == "vox");
  QObject::disconnect(con);
  // insert picker is populated from the engine and adds the chosen effect
  click(gi, {40, 17 * 5}, {}, Qt::RightButton);
  auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
  CHECK(menu);
  bool added = false;
  for (QMenu* sub : menu->findChildren<QMenu*>()) for (QAction* a : sub->actions()) if (!added && a->text() == "Compressor") { a->trigger(); added = true; }
  menu->close();
  CHECK(added && chain("gtr").back() == "sonora.comp");
  // effects dragged from the browser: appended on the strip, inserted at a position over the list, refused on a VCA
  auto dropOn = [&](const char* id, QPoint at, const char* plugin, bool instrument) {
    QMimeData m;
    m.setData("application/x-openstudio-item", QByteArray::fromStdString(json{{"type", "plugin"}, {"id", plugin}, {"name", "Dropped"}, {"instrument", instrument}}.dump()));
    QWidget* t = strip(id);
    QDragEnterEvent en(at, Qt::CopyAction, &m, Qt::LeftButton, {});
    en.ignore();
    QApplication::sendEvent(t, &en);
    if (!en.isAccepted()) return false;
    QDropEvent dr(at, Qt::CopyAction, &m, Qt::LeftButton, {});
    QApplication::sendEvent(t, &dr);
    QApplication::processEvents();
    return true;
  };
  const size_t undoBefore = size_t(d.undoNames().size());
  CHECK(dropOn("vox", {50, 5}, "sonora.delay", false) && chain("vox").back() == "sonora.delay" && size_t(d.undoNames().size()) == undoBefore + 1);
  CHECK(dropOn("vox", child<QWidget>(strip("vox"), "inserts")->geometry().topLeft() + QPoint(40, 17 + 2), "sonora.chorus", false) && chain("vox").front() == "sonora.chorus");
  CHECK(dropOn("master", {50, 5}, "sonora.limiter", false));
  CHECK(!dropOn("vca", {50, 5}, "sonora.delay", false) && !dropOn("vox", {50, 5}, "sonora.synth", true));
  for (int i = 0; i < 3; ++i) d.undo();
  ins = child<QWidget>(strip("vox"), "inserts");
  // a low console gives up list rows, never squashes the controls below them
  { const QSize was = w->size();
    w->resize(was.width(), 420); QApplication::processEvents();
    auto* o = child<QWidget>(strip("vox"), "output"); auto* se = child<QWidget>(strip("vox"), "sends");
    CHECK(o->height() >= 16);
    CHECK(o->visibleRegion().boundingRect().height() == o->height() && o->y() >= se->y() + se->height());
    w->resize(was); QApplication::processEvents(); }
  // send level drag
  auto* snd = child<QWidget>(strip("vox"), "sends");
  drag(snd, {60, 17 + 8}, {30, 17 + 8});
  CHECK(jv((*Doc::track(d.p(), "vox"))["sends"][0], "level", 1.0) < 0.7);
  // pan
  auto* pan = child<QWidget>(strip("vox"), "pan");
  drag(pan, {50, 10}, {20, 10});
  CHECK(jv(*Doc::track(d.p(), "vox"), "pan", 0.0) < -0.3);
  // visibility and search
  ctx.select({"vca"}, {});
  key(w.get(), Qt::Key_H);
  CHECK(!w->findChild<QWidget*>("strip.vca"));
  ctx.run("mixer.show.all");
  child<QLineEdit>(w.get(), "channelSearch")->setText("gui");
  CHECK(w->findChild<QWidget*>("strip.gtr") && !w->findChild<QWidget*>("strip.vox"));
  child<QLineEdit>(w.get(), "channelSearch")->clear();
  // meters follow the engine
  json st = {{"meters", {{"vox", {{"peak", {0.5, 0.25}}, {"rms", {0.2, 0.1}}, {"clip", false}, {"lufsShort", -18.0}, {"lufsIntegrated", -19.0}}}, {"gtr", {{"peak", {1.2, 1.1}}, {"rms", {.4, .4}}, {"clip", true}}}, {"master", {{"peak", {0.8, 0.7}}, {"rms", {.3, .3}}}}}}};
  emit ctx.engine->polled(st);
  NEAR(child<Meter>(strip("vox"), "meter")->shownDb(0), -6.02, 0.05);
  CHECK(child<Meter>(strip("gtr"), "meter")->clipped());
  ctx.select({"vox"}, {});
  ctx.run("mixer.group.suspend");
  shot(w.get(), "mixer");
  ctx.run("mixer.width.all"); ctx.run("mixer.add.cue"); ctx.run("mixer.show.sends");
  emit ctx.engine->polled(st);
  shot(w.get(), "mixer_narrow");
  ctx.run("mixer.width.all"); ctx.run("mixer.show.sends");
  ctx.select({"vox"}, {});
  ctx.run("mixer.overview");
  auto* of = child<Fader>(w.get(), "overviewFader");
  drag(of, {of->width() / 2.0, of->yOf(0)}, {of->width() / 2.0, of->yOf(-6)});
  CHECK(toDb((*Doc::track(d.p(), "vox"))["volume"].get<double>()) < -4);
  shot(w.get(), "overview");
}

void plugin(AppContext& ctx) {
  Doc& d = *ctx.doc;
  const std::string eq = js((*Doc::track(d.p(), "vox"))["fx"]["slots"][0], "id"), comp = js((*Doc::track(d.p(), "vox"))["fx"]["slots"][1], "id");
  const json* s0;
  auto val = [&](const std::string& fx, const char* n) { s0 = mix::slot(*Doc::track(d.p(), "vox"), fx); for (const Param& p : pluginParams(js(*s0, "pluginId"))) if (p.name == n) return fxParam(*s0, p); return -999.0; };
  std::unique_ptr<QWidget> w(createPluginEditor(&ctx, "vox", q(eq), nullptr));
  w->resize(760, 480); w->show(); QApplication::processEvents();
  auto* g = child<QWidget>(w.get(), "graph");
  const double x4 = std::log(1000 / 20.) / std::log(1000) * g->width();
  drag(g, {x4, g->height() / 2.0}, {x4 + 60, g->height() / 2.0 - 40});
  CHECK(val(eq, "B4 Gain") > 4 && val(eq, "B4 Freq") > 1200);
  ctx.run("plugin.ab.flip");  // B starts as a copy
  drag(g, {x4 + 60, g->height() / 2.0 - 40}, {x4 + 60, g->height() / 2.0 + 40});
  CHECK(val(eq, "B4 Gain") < -4);
  ctx.run("plugin.ab.flip");
  CHECK(val(eq, "B4 Gain") > 4);
  shot(w.get(), "plugin_eq");
  std::unique_ptr<QWidget> c(createPluginEditor(&ctx, "vox", q(comp), nullptr));
  c->resize(720, 420); c->show(); QApplication::processEvents();
  auto* k = child<Knob>(c.get(), "param.0");
  drag(k, {28, 30}, {28, 60});
  CHECK(val(comp, "Threshold") < -18);
  d.undo();
  CHECK(val(comp, "Threshold") == -18 && k->value() == -18);
  ctx.run("plugin.bypass");
  CHECK(jv(*mix::slot(*Doc::track(d.p(), "vox"), comp), "bypass", false));
  ctx.run("plugin.bypass");
  ctx.run("plugin.preset.next");
  CHECK(val(comp, "Ratio") == 2);
  shot(c.get(), "plugin_comp");
  // a saved preset outlives the session it was made in
  { auto save = [&] { ctx.run("plugin.preset.save"); QInputDialog* i = nullptr; for (QWidget* t : QApplication::topLevelWidgets()) if (auto* x = qobject_cast<QInputDialog*>(t)) i = x; CHECK(i); i->setTextValue("Mine"); i->accept(); QApplication::processEvents(); };
    const double ratio = val(comp, "Ratio");
    save();
    const json was = d.p();
    json fresh = was; if (fresh.contains("extra")) fresh["extra"].erase("pluginPresets");
    d.reset(fresh);
    std::unique_ptr<QWidget> again(createPluginEditor(&ctx, "vox", q(comp), nullptr));
    again->show(); QApplication::processEvents();
    QComboBox* box = nullptr;
    for (auto* b : again->findChildren<QComboBox*>()) if (b->findText("Mine") >= 0) box = b;
    CHECK(box);
    d.edit("change", [&](json& j) { for (json& t : j["tracks"]) if (js(t, "id") == "vox") for (json& x : t["fx"]["slots"]) if (js(x, "id") == comp) x["params"] = json{{"Ratio", ratio + 3}}; });
    CHECK(val(comp, "Ratio") == ratio + 3);
    box->setCurrentIndex(box->findText("Mine")); emit box->activated(box->currentIndex());
    CHECK(val(comp, "Ratio") == ratio);
    again.reset();
    // a damaged library is set aside, not overwritten
    { const QString lib = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/presets"; QString e;
      QFile bad(lib + "/x.json"); CHECK(bad.open(QIODevice::WriteOnly)); bad.write("[{"); bad.close();
      CHECK(ui::storePresetLibrary("x", json::array({{{"name", "A"}, {"params", json::object()}}}), &e));
      CHECK(ui::presetLibrary("x").size() == 1 && QDir(lib).entryList({"x.json.damaged-*"}).size() == 1); }
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/presets").removeRecursively();
    d.reset(was); }
  const std::string rv = js((*Doc::track(d.p(), "fx"))["fx"]["slots"][0], "id");
  std::unique_ptr<QWidget> r(createPluginEditor(&ctx, "fx", q(rv), nullptr));
  r->resize(720, 420); r->show(); shot(r.get(), "plugin_reverb");
  const std::string dr = js((*Doc::track(d.p(), "drums"))["fx"]["slots"][0], "id");
  std::unique_ptr<QWidget> m(createPluginEditor(&ctx, "drums", q(dr), nullptr));
  m->resize(860, 220); m->show(); shot(m.get(), "plugin_drums");
}
// 2 s mono 16-bit WAV with a click every half second
void writeClicks(const QString& path) {
  const int sr = 48000, n = sr * 2;
  QByteArray d(44 + n * 2, 0);
  auto p32 = [&](int o, quint32 v) { memcpy(d.data() + o, &v, 4); };
  auto p16 = [&](int o, quint16 v) { memcpy(d.data() + o, &v, 2); };
  memcpy(d.data(), "RIFF", 4); p32(4, quint32(36 + n * 2)); memcpy(d.data() + 8, "WAVEfmt ", 8); p32(16, 16); p16(20, 1); p16(22, 1);
  p32(24, sr); p32(28, sr * 2); p16(32, 2); p16(34, 16); memcpy(d.data() + 36, "data", 4); p32(40, quint32(n * 2));
  for (int i = 0; i < n; ++i) { const int k = i % (sr / 2); p16(44 + i * 2, quint16(qint16(k < 4000 ? 16384 * std::exp(-k / 600.0) * std::sin(k * .3) : 0))); }
  QFile f(path); CHECK(f.open(QIODevice::WriteOnly) && f.write(d) == d.size());
}

void editors(AppContext& ctx) {
  Doc& d = *ctx.doc;
  QTemporaryDir tmp;
  const QString wav = tmp.filePath("clicks.wav");
  writeClicks(wav);
  d.edit("Clips", [&](json& p) {
    json notes = json::array();
    int i = 0;
    for (int pitch : {60, 64, 67, 72}) { notes.push_back({{"id", "n" + std::to_string(i)}, {"pitch", pitch}, {"velocity", 90}, {"startQn", double(i)}, {"lengthQn", 1.0}}); ++i; }
    json midi = {{"id", "m1"}, {"lengthQn", 4.0}, {"notes", notes}};
    json take = {{"id", "t1"}, {"source", {{"kind", "MIDI"}, {"midi", midi}}}};
    json clip = {{"id", "part"}, {"name", "Chords"}, {"position", 0.0}, {"length", 4.0}, {"timeBase", "BEATS"}, {"takes", json::array({take})}};
    (*Doc::track(p, "keys"))["clips"] = json::array({clip});
    clip["id"] = "beat"; clip["name"] = "Beat";
    (*Doc::track(p, "drums"))["clips"] = json::array({clip});
    p["pool"]["sources"].push_back({{"id", "src1"}, {"path", s(wav)}});
    json at = {{"id", "t2"}, {"startOffset", 0.0}, {"source", {{"kind", "AUDIO"}, {"mediaId", "src1"}}}};
    (*Doc::track(p, "gtr"))["clips"] = json::array({{{"id", "wave"}, {"name", "Clicks"}, {"position", 1.0}, {"length", 2.0}, {"timeBase", "TIME"}, {"gain", 1.0}, {"takes", json::array({at})}}});
  });
  std::unique_ptr<QWidget> w(createEditorPanel(&ctx, nullptr));
  w->resize(1100, 460); w->show(); QApplication::processEvents();
  auto notes = [&](const char* c) -> const json& { return (*ed::midiOf(d.p(), c))["notes"]; };
  auto view = [&](const char* n) { return child<ed::View>(w.get(), n); };

  CHECK(w->grab().toImage().pixelColor(w->width() / 2, 2).lightness() < 90);  // toolbar uses our dark theme
  // notes: select and drag up two semitones as one undo step, draw, delete, undo
  emit ctx.openEditor("part");
  auto* nv = view("noteView");
  CHECK(nv->isVisible());
  size_t steps = size_t(d.undoNames().size());
  const QPointF a = nv->pointAt(1.5, 64);
  drag(nv, a, {a.x(), nv->pointAt(1.5, 66).y()});
  CHECK(notes("part")[1]["pitch"] == 66 && size_t(d.undoNames().size()) == steps + 1);
  d.undo();
  CHECK(notes("part")[1]["pitch"] == 64);
  ctx.run("editor.tool.draw");
  click(nv, nv->pointAt(2.1, 62));
  CHECK(notes("part").size() == 5);
  ctx.run("editor.tool.select");
  ctx.run("note.select.all"); ctx.run("note.up");
  CHECK(notes("part")[0]["pitch"] == 61);
  d.undo();
  ctx.run("note.duplicate");
  CHECK(notes("part").size() == 10 && (*Doc::clip(const_cast<json&>(d.p()), "part"))["length"] == 8.0);
  d.undo();
  shot(w.get(), "ed_notes");
  // step input: a chord shares a step, the next key goes one step later
  { const json was = d.p(); const size_t n = notes("part").size();
    auto midi = [&](int st, int k, int v) { emit ctx.engine->polled(json{{"events", json::array({{{"type", "MidiActivity"}, {"channel", 0}, {"status", st}, {"d1", k}, {"d2", v}}})}}); };
    ctx.run("editor.step");
    midi(0x90, 60, 90); midi(0x90, 64, 90); midi(0x80, 60, 0); midi(0x90, 64, 0); ctx.run("editor.step.rest"); midi(0x90, 67, 80); midi(0x80, 67, 0);
    CHECK(notes("part").size() == n + 3);
    const json a = notes("part")[n], b = notes("part")[n + 1], c = notes("part")[n + 2];
    CHECK(a["startQn"] == b["startQn"] && a["pitch"] == 60 && b["pitch"] == 64);
    NEAR(c["startQn"].get<double>() - a["startQn"].get<double>(), 2 * a["lengthQn"].get<double>(), 1e-9);
    // undo takes the cursor back; Back removes the last step; a key let go while the editor is hidden is not held for ever
    d.undo(); midi(0x90, 69, 80); midi(0x80, 69, 0); CHECK(notes("part").size() == n + 3 && notes("part").back()["startQn"] == c["startQn"]);
    ctx.run("editor.step.back"); CHECK(notes("part").size() == n + 2); midi(0x90, 71, 80); midi(0x80, 71, 0); CHECK(notes("part").back()["startQn"] == c["startQn"]);
    CHECK(w->findChild<QWidget*>("stepBar")->isVisible()); shot(w.get(), "step_input");
    midi(0x90, 72, 80); w->hide(); w->show(); QApplication::processEvents(); midi(0x90, 74, 80); midi(0x80, 74, 0); midi(0x90, 76, 80); midi(0x80, 76, 0);
    { const json l = notes("part"); CHECK(l[l.size() - 1]["startQn"].get<double>() > l[l.size() - 2]["startQn"].get<double>()); }
    { auto* len = w->findChild<QComboBox*>("stepLength"); const int was = len->currentIndex(); auto pick = [&](int i) { len->setCurrentIndex(i); emit len->activated(i); };
      pick(len->findText("1/2")); midi(0x90, 77, 80); midi(0x80, 77, 0); midi(0x90, 79, 80); midi(0x80, 79, 0); const json l = notes("part");
      NEAR(l[l.size() - 1]["startQn"].get<double>() - l[l.size() - 2]["startQn"].get<double>(), 2, 1e-9); NEAR(l.back()["lengthQn"].get<double>(), 2, 1e-9);
      // undoing something else leaves the cursor alone, even with a step's note deleted by hand
      const std::string id = l[l.size() - 2]["id"]; d.edit("del", [&](json& p) { json& a = (*ed::midiOf(p, "part"))["notes"]; for (size_t i = 0; i < a.size(); ++i) if (a[i]["id"] == id) { a.erase(a.begin() + long(i)); break; } });
      d.edit("rename", [](json& p) { p["name"] = "x"; }); d.undo(); midi(0x90, 81, 80); midi(0x80, 81, 0); NEAR(notes("part").back()["startQn"].get<double>() - l.back()["startQn"].get<double>(), 2, 1e-9); pick(was); }
    ctx.run("editor.step"); CHECK(!w->findChild<QWidget*>("stepBar")->isVisible()); const size_t kept = notes("part").size(); midi(0x90, 70, 90); midi(0x80, 70, 0); CHECK(notes("part").size() == kept);
    while (d.p() != was) d.undo(); }
  // ruler: vertical drag zooms around the pressed time
  const double w0 = nv->pointAt(2, 60).x() - nv->pointAt(1, 60).x(), x1 = nv->pointAt(1, 60).x();
  drag(nv, {x1, 10}, {x1, 60});
  CHECK(nv->pointAt(2, 60).x() - nv->pointAt(1, 60).x() > w0 * 1.4);
  NEAR(nv->pointAt(1, 60).x(), x1, 2);
  drag(nv, {x1, 12}, {x1, -38});  // back, so that the first note is in view again
  // velocity lane: dragging changes velocity
  const QRectF lane = nv->laneArea(0);
  drag(nv, {nv->pointAt(0, 60).x(), lane.center().y()}, {nv->pointAt(0, 60).x() + 2, lane.bottom() - 6});
  CHECK(notes("part")[0]["velocity"].get<int>() < 60);
  ctx.run("editor.view.score");
  CHECK(view("scoreView")->isVisible());
  shot(w.get(), "ed_score");

  emit ctx.openEditor("beat");
  CHECK(!nv->isVisible() && view("drumView")->isVisible());
  shot(w.get(), "ed_drums");
  ctx.run("editor.pattern.create");
  CHECK(ed::hasPattern(*ed::midiOf(d.p(), "beat")) && notes("beat").size() == 4);
  shot(w.get(), "ed_pattern");

  // audio
  emit ctx.openEditor("wave");
  auto* av = view("audioView");
  CHECK(av->isVisible());
  pump(300);
  ctx.run("audio.normalize");
  auto clip = [&]() -> const json& { return *ed::findClip(d.p(), "wave"); };
  CHECK(clip()["gain"].get<double>() > 1.9 && clip()["gain"].get<double>() < 2.6);
  ctx.run("editor.tool.draw");
  drag(av, {200, 120}, {500, 260});
  CHECK(ed::gainAt(clip(), 0) != 1.0);
  ctx.run("editor.tool.select");
  shot(w.get(), "ed_audio");
  const double before = ed::gainAt(clip(), 1.2);
  ctx.run("audio.slice");
  const json& cs = (*Doc::track(d.p(), "gtr"))["clips"];
  std::printf("slices %zu\n", cs.size());
  CHECK(cs.size() >= 4 && cs.size() <= 5);
  double end = 1.0;
  for (const auto& c : cs) { NEAR(c["position"].get<double>(), end, 1e-6); end += c["length"].get<double>(); NEAR(c["takes"][0]["startOffset"].get<double>(), c["position"].get<double>() - 1, 1e-6); }
  NEAR(end, 3.0, 1e-6);
  for (const auto& c : cs) { const double t = 2.2 - c["position"].get<double>(); if (t >= 0 && t < c["length"].get<double>()) NEAR(ed::gainAt(c, t), before, 1e-6); }
  d.undo();
  CHECK((*Doc::track(d.p(), "gtr"))["clips"].size() == 1);
  // bend: add a marker by double-click, drag it, and slicing keeps what is heard at every point
  dblclick(av, av->pointAt(ctx.secToQn(2.0), 0));
  const json& take = clip()["takes"][0];
  CHECK(take["stretchMarkers"].size() == 1);
  NEAR(take["stretchMarkers"][0]["srcPos"].get<double>(), 1.0, 0.01);
  drag(av, av->pointAt(ctx.secToQn(2.0), 0), av->pointAt(ctx.secToQn(2.4), 0));
  NEAR(clip()["takes"][0]["stretchMarkers"][0]["dstPos"].get<double>(), 1.4, 0.01);
  const json bent = clip()["takes"][0];
  NEAR(ed::sourceAt(bent, 0.7), 0.5, 0.01);
  NEAR(ed::clipTimeOf(bent, ed::sourceAt(bent, 1.7)), 1.7, 1e-9);
  json copy = d.p();
  CHECK(ed::sliceClip(&ctx, copy, "wave", {0.7, 1.6}).size() == 3);
  for (const auto& c : (*Doc::track(copy, "gtr"))["clips"]) for (double u : {0.01, 0.2, 0.38}) { const double t = c["position"].get<double>() - 1 + u; NEAR(ed::sourceAt(c["takes"][0], u), ed::sourceAt(bent, t), 1e-6); }
}
}  // namespace

int main(int argc, char** argv) {
  QStandardPaths::setTestModeEnabled(true);  // presets are written to the user's folders
  QApplication app(argc, argv);
  QApplication::setApplicationName("mixer_editors_test");
  mixerOps();
  curves();
  Doc d;
  EngineBridge b(&d);
  AppContext ctx(&d, &b);
  d.reset(demo());
  console(ctx);
  plugin(ctx);
  editors(ctx);
  std::puts("mixer and editors ok");
}
