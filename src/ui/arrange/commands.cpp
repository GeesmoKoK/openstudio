// Every arrangement and transport action, registered once in AppContext::commands.
#include <QSettings>
#include <QInputDialog>
#include <QColorDialog>
#include "view.h"
#include "ui/mixer/mixer_ops.h"
#include "ui/mixer/plugin_editor.h"
#include <QApplication>
#include <QDateTime>
#include <cmath>
#include <set>
#include "state.h"

namespace tram {
using ops::Ids;
namespace {
QWidget* win() { return QApplication::activeWindow(); }

struct Reg {
  ArrangeState* s;
  AppContext* c;
  Doc* d;
  void add(const char* id, const char* group, const QString& title, const char* key, std::function<void()> fn, std::function<bool()> check = {}) {
    c->add({id, group, title, key && *key ? QKeySequence(QString::fromLatin1(key)) : QKeySequence(), std::move(fn)});
    if (check) s->checks[id] = std::move(check);
  }
  const TimeMap& m() const { return s->tm(); }
  Ids clips() const { return ops::expandGroups(d->p(), c->clips, m()); }
  double at() const { return s->playing ? s->posQn : c->cursorQn; }
  std::string track() const {  // the focused track: first selected in list order
    for (const json& t : jx::arr(d->p(), "tracks")) if (c->tracks.contains(jx::q(t, "id"))) return jx::s(t, "id");
    return {};
  }
  void eachClip(const QString& name, const std::function<void(json&)>& fn, const QString& merge = {}) {
    const Ids ids = clips();
    if (ids.isEmpty()) { emit s->message(QObject::tr("Select one or more events first")); return; }
    d->edit(name, [&](json& p) { ops::forClips(p, ids, [&](json&, json& k) { if (!jx::b(k, "locked")) fn(k); }); }, merge);
  }
  void eachTrack(const QString& name, const std::function<void(json&)>& fn, const QString& merge = {}) {
    if (c->tracks.isEmpty()) { emit s->message(QObject::tr("Select a track first")); return; }
    const Ids ids = c->tracks;
    d->edit(name, [&](json& p) { for (const QString& id : ids) if (json* t = Doc::track(p, id.toStdString())) fn(*t); }, merge);
  }
  void toggleTracks(const QString& name, const char* key, bool def = false) {
    const json* f = Doc::track(d->p(), track());
    const bool on = f ? !jx::b(*f, key, def) : true, alone = std::string(key) == "solo";
    if (alone && on && f && ops::isDisabled(*f)) { emit s->message(QObject::tr("Enable the track first")); return; }
    eachTrack(name, [&](json& t) { if (!(alone && on && ops::isDisabled(t))) t[key] = on; });
  }
  // Recording and monitoring belong to the tracks with events: on a folder, all that are in it.
  void toggleSources(const QString& name, const std::function<bool(const json&)>& is, const std::function<void(json&, bool)>& set) {
    if (c->tracks.isEmpty()) { emit s->message(QObject::tr("Select a track first")); return; }
    QStringList ids;
    for (const QString& id : c->tracks) for (const QString& k : ops::sources(d->p(), id)) if (const json* t = Doc::track(d->p(), k.toStdString()); t && !ops::isDisabled(*t) && !ids.contains(k)) ids << k;
    if (ids.isEmpty()) { emit s->message(QObject::tr("Enable the track first")); return; }
    QStringList first = ops::sources(d->p(), QString::fromStdString(track()));
    first.removeIf([&](const QString& k) { return !ids.contains(k); });
    if (first.isEmpty()) first = ids;
    const bool on = !std::all_of(first.begin(), first.end(), [&](const QString& k) { const json* t = Doc::track(d->p(), k.toStdString()); return t && is(*t); });
    d->edit(name, [&](json& p) { for (const QString& id : ids) if (json* t = Doc::track(p, id.toStdString())) set(*t, on); });
  }
};

void timeRange(Reg r, const char* key, const QString& name) {
  double a, b;
  if (r.s->range.valid()) { a = r.s->range.a; b = r.s->range.b; }
  else {
    a = 1e18; b = 0;
    for (const QString& id : r.c->clips) if (const json* k = ops::findClip(r.d->p(), id.toStdString())) { a = std::min(a, ops::q0(*k, r.m())); b = std::max(b, ops::q1(*k, r.m())); }
  }
  if (b <= a) { emit r.s->message(QObject::tr("Select events or a range first")); return; }
  r.d->edit(name, [&](json& p) { p[key] = {{"start", a}, {"end", b}, {"enabled", true}, {"timeBase", "BEATS"}}; });
}
void toggleRange(Reg r, const char* key, const QString& name) {
  r.d->edit(name, [&](json& p) {
    if (p.contains(key) && p[key].is_object()) p[key]["enabled"] = !jx::b(p[key], "enabled", true);
    else { const double a = r.m().barQn(r.m().bar(r.c->cursorQn)); p[key] = {{"start", a}, {"end", a + 4 * r.m().sig(a).barLen()}, {"enabled", true}, {"timeBase", "BEATS"}}; }
  });
}
double markerQ(const json& e, const TimeMap& m) { const double x = jx::d(e, "position"); return jx::s(e, "timeBase", "TIME") == "BEATS" ? x : m.qn(x); }
}  // namespace

void registerArrangeCommands(ArrangeState* s) {
  auto R = std::make_shared<Reg>(Reg{s, s->ctx, s->ctx->doc});
  Reg& r = *R;
  AppContext* c = s->ctx;
  Doc* d = c->doc;
  auto T = [](const char* t) { return QObject::tr(t); };
  sonora::Engine* e = &c->engine->engine();

  // ---- transport ----
  s->returnToStart = QSettings().value("returnToStart", true).toBool();
  s->fitImports = QSettings().value("fitImports").toBool();
  auto stop = [s, c, e] {
    const bool was = s->playing, rec = s->recording;
    const double at = s->posQn;
    e->stopTransport();
    e->record(false);
    if (!was) { s->setCursor(0); }
    else if (!s->returnToStart) s->setCursor(at, !rec);  // the next Play goes on from here
  };
  auto play = [s, c, e] { c->engine->flush(); if (!s->playing) e->seekSeconds(s->tm().sec(c->cursorQn)); e->play(); };
  r.add("transport.toggle", "Transport", T("Play / stop"), "Space", [=] { s->playing ? stop() : play(); });
  r.add("transport.play", "Transport", T("Play"), "Enter", play);
  r.add("transport.pause", "Transport", T("Pause"), "Shift+Space", [=] { if (s->playing) { e->pause(); s->setCursor(s->posQn, false); } else play(); });
  r.add("transport.returnToStart", "Transport", T("Return to where playback started on stop"), "Alt+Num+0", [=] { s->returnToStart = !s->returnToStart; QSettings().setValue("returnToStart", s->returnToStart); emit s->flagsChanged(); }, [=] { return s->returnToStart; });
  r.add("import.fitTempo", "Import", T("Stretch imported loops to the session tempo"), "", [=] { s->fitImports = !s->fitImports; QSettings().setValue("fitImports", s->fitImports); emit s->flagsChanged(); }, [=] { return s->fitImports; });
  r.add("event.fitTempo", "Event", T("Fit to the session tempo"), "", [=] {
    bool any = false;
    d->edit(QObject::tr("Fit to tempo"), [&](json& p) { const TimeMap m(p); const json& now = d->p(); ops::forClips(p, R->clips(), [&](json&, json& k) { any |= ops::fitTempo(now, k, m); }); });
    if (!any) emit s->message(QObject::tr("Nothing to fit: the file tempo is not known, or the event is already at the session tempo"));
  });
  r.add("event.detectTempo", "Event", T("Detect the tempo of the file"), "", [=] { s->detectTempo(R->clips()); });
  r.add("event.tempoTrack", "Event", T("Tempo track from the audio: one tempo per bar"), "", [=] { s->tempoFromAudio(R->clips(), false); });
  r.add("event.tempoTrackBeats", "Event", T("Tempo track from the audio: one tempo per beat"), "", [=] { s->tempoFromAudio(R->clips(), true); });
  r.add("transport.stop", "Transport", T("Stop"), "Num+0", stop);
  r.add("transport.record", "Transport", T("Record"), "Num+*", [=] {
    if (s->recording) { e->record(false); return; }
    bool armed = false;
    for (const json& t : jx::arr(d->p(), "tracks")) armed |= jx::b(t, "recArm");
    if (!armed) { emit s->message(QObject::tr("Arm a track to record")); return; }
    s->mediaDir();
    c->engine->flush();
    e->record(true);
    if (!s->playing) play();
  }, [=] { return s->recording; });
  r.add("transport.toStart", "Transport", T("Return to start"), "Home", [=] { s->setCursor(0); s->scrollTo(0, s->y0); });
  r.add("transport.toEnd", "Transport", T("Go to end"), "End", [=] {
    double b = 0;
    for (const json& t : jx::arr(d->p(), "tracks")) for (const json& k : jx::arr(t, "clips")) b = std::max(b, ops::q1(k, s->tm()));
    s->setCursor(b);
  });
  r.add("transport.barBack", "Transport", T("Back one bar"), "Num+-", [=] {
    const TimeMap& m = s->tm(); const double q = R->at(); const int b = m.bar(q);
    s->setCursor(m.barQn(std::max(0, q - m.barQn(b) > 1e-3 ? b : b - 1)));
  });
  r.add("transport.barForward", "Transport", T("Forward one bar"), "Num++", [=] { s->setCursor(s->tm().barQn(s->tm().bar(R->at()) + 1)); });
  r.add("transport.loop", "Transport", T("Loop"), "Num+/", [=] { toggleRange(*R, "loop", QObject::tr("Loop")); }, [=] { const json& l = jx::at(d->p(), "loop"); return l.is_object() && jx::b(l, "enabled", true); });
  r.add("transport.loopSelection", "Transport", T("Loop the selection"), "Shift+P", [=] { timeRange(*R, "loop", QObject::tr("Loop range")); });
  r.add("transport.locateMouse", "Transport", T("Go to the mouse pointer"), "Ctrl+Space", [=] {
    const QPoint at = QCursor::pos();
    QWidget* w = QApplication::widgetAt(at);
    if (const auto it = c->timeAt.constFind(w); it != c->timeAt.constEnd()) if (const double q = (*it)(w->mapFromGlobal(at)); q >= 0) s->setCursor(q);
  });
  r.add("transport.loopFollows", "Transport", T("Loop follows the selection"), "Ctrl+Alt+P", [=] { s->loopFollows = !s->loopFollows; emit s->flagsChanged(); if (s->loopFollows && (s->range.valid() || !c->clips.isEmpty())) timeRange(*R, "loop", QObject::tr("Loop range")); }, [=] { return s->loopFollows; });
  r.add("edit.cursorFollows", "Edit", T("Cursor goes to what is selected"), "", [=] { c->cursorFollows = !c->cursorFollows; emit s->flagsChanged(); }, [=] { return c->cursorFollows; });
  r.add("transport.toLoopStart", "Transport", T("Go to loop start"), "Num+1", [=] { const json& l = jx::at(d->p(), "loop"); if (l.is_object()) s->setCursor(jx::s(l, "timeBase", "TIME") == "BEATS" ? jx::d(l, "start") : s->tm().qn(jx::d(l, "start"))); });
  r.add("transport.toLoopEnd", "Transport", T("Go to loop end"), "Num+2", [=] { const json& l = jx::at(d->p(), "loop"); if (l.is_object()) s->setCursor(jx::s(l, "timeBase", "TIME") == "BEATS" ? jx::d(l, "end") : s->tm().qn(jx::d(l, "end"))); });
  auto loopEnds = [=] {  // equal when there is none
    const json& l = jx::at(d->p(), "loop");
    if (!l.is_object()) return std::pair{0.0, 0.0};
    const bool beats = jx::s(l, "timeBase", "TIME") == "BEATS";
    const double a = jx::d(l, "start"), b = jx::d(l, "end");
    return beats ? std::pair{a, b} : std::pair{s->tm().qn(a), s->tm().qn(b)};
  };
  auto setLoop = [=](const QString& name, double a, double b) { d->edit(name, [&](json& p) { const bool on = !jx::at(p, "loop").is_object() || jx::b(p["loop"], "enabled", true); p["loop"] = {{"start", a}, {"end", b}, {"enabled", on}, {"timeBase", "BEATS"}}; }); };
  auto length = [=](double a, double b, double at) { return b > a ? b - a : 4 * s->tm().sig(at).barLen(); };
  r.add("transport.setLoopStart", "Transport", T("Set loop start"), "", [=] { const double q = R->at(); const auto [a, b] = loopEnds(); setLoop(QObject::tr("Loop start"), q, b > q + 1e-6 ? b : q + length(a, b, q)); });
  r.add("transport.setLoopEnd", "Transport", T("Set loop end"), "", [=] {
    const double q = R->at();
    if (q <= 1e-6) { emit s->message(QObject::tr("The loop cannot end at the start of the session")); return; }
    const auto [a, b] = loopEnds();
    setLoop(QObject::tr("Loop end"), b > a && a < q - 1e-6 ? a : std::max(0.0, q - length(a, b, q)), q);
  });
  for (const bool on : {false, true}) r.add(on ? "transport.loopForward" : "transport.loopBack", "Transport", on ? T("Shift loop forward") : T("Shift loop back"), "", [=] {
    const auto [a, b] = loopEnds();
    if (b <= a) { emit s->message(QObject::tr("There is no loop")); return; }
    const double by = on ? b - a : -std::min(a, b - a);
    if (by) setLoop(QObject::tr("Shift loop"), a + by, b + by);
  });
  r.add("transport.punch", "Transport", T("Punch in / out"), "I", [=] { toggleRange(*R, "punch", QObject::tr("Punch")); }, [=] { const json& l = jx::at(d->p(), "punch"); return l.is_object() && jx::b(l, "enabled", true); });
  r.add("transport.punchSelection", "Transport", T("Punch the selection"), "", [=] { timeRange(*R, "punch", QObject::tr("Punch range")); });
  r.add("transport.metronome", "Transport", T("Metronome"), "C", [=] { d->edit(QObject::tr("Metronome"), [](json& p) { json& t = jx::obj(p, "transport"); t["metronome"] = !jx::b(t, "metronome"); }); },
        [=] { return jx::b(jx::at(d->p(), "transport"), "metronome"); });
  r.add("transport.countIn", "Transport", T("Count-in"), "Shift+C", [=] { d->edit(QObject::tr("Count-in"), [](json& p) { json& t = jx::obj(p, "transport"); t["countInBars"] = jx::i(t, "countInBars") ? 0 : 1; }); },
        [=] { return jx::i(jx::at(d->p(), "transport"), "countInBars") > 0; });
  r.add("transport.preRoll", "Transport", T("Pre-roll"), "O", [=] { d->edit(QObject::tr("Pre-roll"), [](json& p) { json& t = jx::obj(p, "transport"); t["preRollBars"] = jx::i(t, "preRollBars") ? 0 : std::max(1, jx::i(t, "preRollLength", 2)); }); },
        [=] { return jx::i(jx::at(d->p(), "transport"), "preRollBars") > 0; });
  r.add("transport.preRollLength", "Transport", T("Pre-roll length..."), "", [=] {
    bool ok; const int n = QInputDialog::getInt(win(), QObject::tr("Pre-roll"), QObject::tr("Bars played before recording starts"), std::max(1, jx::i(jx::at(d->p(), "transport"), "preRollLength", 2)), 1, 32, 1, &ok);
    if (ok) d->edit(QObject::tr("Pre-roll"), [&](json& p) { json& t = jx::obj(p, "transport"); t["preRollLength"] = t["preRollBars"] = n; });
  });
  for (const auto& [id, title, mode] : {std::tuple{"transport.follow.turn", "Follow by turning the page", 0}, {"transport.follow.centre", "Follow with the playhead in the middle", 1}, {"transport.follow.left", "Follow with the playhead at the left", 2}})
    r.add(id, "Transport", T(title), "", [=, mode = mode] { s->followMode = mode; s->follow = true; QSettings().setValue("edit/followMode", mode); emit s->flagsChanged(); }, [=, mode = mode] { return s->followMode == mode; });
  r.add("transport.follow", "Transport", T("Follow the playhead"), "F", [=] { s->follow = !s->follow; emit s->flagsChanged(); }, [=] { return s->follow; });
  r.add("transport.renderClick", "Transport", T("Render the click to a track"), "", [=] { s->renderClick(); });
  // Metronome state lives in the document; the engine takes it as a command.
  auto sent = std::make_shared<int>(0);
  auto metro = [=] {
    const json& t = jx::at(d->p(), "transport");
    const int v = jx::b(t, "metronome") * 100 + jx::i(t, "countInBars") + 1;
    if (*sent != v) { *sent = v; e->setMetronome(jx::b(t, "metronome"), jx::i(t, "countInBars")); }
  };
  QObject::connect(d, &Doc::changed, s, metro);
  metro();

  // ---- tools, snap, grid ----
  static const struct { const char *id, *title, *key; } tools[] = {{"tool.arrow", "Arrow tool", "1"}, {"tool.range", "Range tool", "2"}, {"tool.split", "Split tool", "3"}, {"tool.erase", "Erase tool", "4"},
    {"tool.paint", "Paint tool", "5"}, {"tool.mute", "Mute tool", "6"}, {"tool.bend", "Bend tool", "7"}, {"tool.listen", "Listen tool", "8"}};
  for (int i = 0; i < 8; ++i) r.add(tools[i].id, "Tools", T(tools[i].title), tools[i].key, [=] { c->setTool(AppContext::Tool(i)); }, [=] { return c->tool == i; });
  static const struct { const char *id, *title; int tool; } second[] = {{"second.range", "Ctrl borrows: range", 1}, {"second.split", "Ctrl borrows: split", 2}, {"second.erase", "Ctrl borrows: erase", 3},
    {"second.paint", "Ctrl borrows: paint", 4}, {"second.mute", "Ctrl borrows: mute", 5}, {"second.bend", "Ctrl borrows: bend", 6}, {"second.listen", "Ctrl borrows: listen", 7}};
  c->smartArrow = QSettings().value("smartArrow").toBool();
  r.add("arrow.smart", "Tools", T("Arrow selects ranges in the upper half of a track"), "Shift+1", [=] { c->smartArrow = !c->smartArrow; QSettings().setValue("smartArrow", c->smartArrow); emit s->flagsChanged(); }, [=] { return c->smartArrow; });
  c->secondTool = AppContext::Tool(std::clamp(QSettings().value("secondTool", 1).toInt(), 1, 7));
  for (const auto& x : second) r.add(x.id, "Tools", T(x.title), "", [=, k = x.tool] { c->secondTool = AppContext::Tool(k); QSettings().setValue("secondTool", k); emit s->flagsChanged(); }, [=, k = x.tool] { return c->secondTool == k; });
  r.add("second.next", "Tools", T("Ctrl borrows: the next tool"), "", [=] {
    const int k = c->secondTool % 7 + 1;
    c->run(QByteArray(tools[k].id).replace("tool.", "second."));
    emit s->message(QObject::tr("Ctrl borrows: %1").arg(T(tools[k].title)));
  });
  static const struct { const char *id, *title; } shapes[] = {{"draw.free", "Draw freehand"}, {"draw.line", "Draw lines"}, {"draw.curve", "Draw curves"}, {"draw.sine", "Draw sine waves"}, {"draw.triangle", "Draw triangles"}, {"draw.saw", "Draw saws"}, {"draw.square", "Draw squares"}};
  for (int i = 0; i < 7; ++i) r.add(shapes[i].id, "Tools", T(shapes[i].title), "", [=] { s->shape = ArrangeState::Shape(i); emit s->flagsChanged(); }, [=] { return s->shape == i; });
  auto flag = [=](const char* id, const char* group, const QString& t, const char* key, bool ArrangeState::*f) { R->add(id, group, t, key, [=] { s->*f = !(s->*f); emit s->flagsChanged(); }, [=] { return s->*f; }); };
  r.add("snap.toggle", "Snap", T("Snap"), "N", [=] { c->snap = !c->snap; emit s->flagsChanged(); }, [=] { return c->snap; });
  flag("snap.relative", "Snap", T("Relative snap"), "", &ArrangeState::relativeSnap);
  flag("snap.events", "Snap", T("Snap to events"), "", &ArrangeState::snapEvents);
  flag("snap.markers", "Snap", T("Snap to markers, loop and cursor"), "", &ArrangeState::snapMarkers);
  flag("snap.ends", "Snap", T("Snap event end"), "", &ArrangeState::snapEnds);
  r.add("grid.adaptive", "Snap", T("Adaptive grid"), "", [=] { s->adaptiveGrid = !s->adaptiveGrid; emit s->flagsChanged(); emit s->viewChanged(); }, [=] { return s->adaptiveGrid; });
  static const struct { const char *id, *title; double qn; } grids[] = {{"grid.bar", "Bar", 4}, {"grid.half", "1/2", 2}, {"grid.quarter", "1/4", 1}, {"grid.eighth", "1/8", .5}, {"grid.sixteenth", "1/16", .25}, {"grid.thirtysecond", "1/32", .125},
    {"grid.sixtyfourth", "1/64", .0625}, {"grid.quarterT", "1/4 triplet", 2 / 3.}, {"grid.eighthT", "1/8 triplet", 1 / 3.}, {"grid.sixteenthT", "1/16 triplet", 1 / 6.}, {"grid.eighthD", "1/8 dotted", .75}, {"grid.sixteenthD", "1/16 dotted", .375}};
  for (const auto& g : grids) r.add(g.id, "Grid", T("Grid ") + T(g.title), "", [=] { s->adaptiveGrid = false; c->gridQn = g.qn == 4 ? s->tm().sig(R->at()).barLen() : g.qn; emit s->flagsChanged(); }, [=] { return !s->adaptiveGrid && std::abs(c->gridQn - g.qn) < 1e-9; });

  // ---- view ----
  r.add("view.zoomIn", "View", T("Zoom in"), "E", [=] { s->zoom(1.4, s->x(R->at()) > 0 ? s->x(R->at()) : 0); });
  r.add("view.zoomOut", "View", T("Zoom out"), "W", [=] { s->zoom(1 / 1.4, s->x(R->at()) > 0 ? s->x(R->at()) : 0); });
  r.add("view.taller", "View", T("Taller tracks"), "Shift+E", [=] { s->zoomTracks(1.25); });
  r.add("view.shorter", "View", T("Shorter tracks"), "Shift+W", [=] { s->zoomTracks(.8); });
  auto ruler = [=](int unit) { s->ruler = unit; QSettings().setValue("view/ruler", unit); emit s->flagsChanged(); emit s->ticked(); };
  for (const auto& [id, title, unit] : {std::tuple{"view.ruler.bars", "Ruler in bars", ArrangeState::Bars}, {"view.ruler.seconds", "Ruler in seconds", ArrangeState::Seconds}, {"view.ruler.frames", "Ruler in time code", ArrangeState::Frames}, {"view.ruler.samples", "Ruler in samples", ArrangeState::Samples}})
    r.add(id, "View", T(title), "", [=, unit = unit] { ruler(unit); }, [=, unit = unit] { return s->ruler == unit; });
  r.add("view.ruler.next", "View", T("Next unit of the ruler"), "", [=] { ruler((s->ruler + 1) % 4); });
  for (const auto& [k, t] : std::initializer_list<std::pair<const char*, const char*>>{{"markers", "Marker track"}, {"arranger", "Arranger track"}, {"chords", "Chord track"}, {"key", "Key track"}, {"tempo", "Tempo track"}, {"signature", "Signature track"}, {"lyrics", "Lyrics track"}}) {
    const QString key = k;
    r.add(("view.global." + key).toLatin1().constData(), "View", T(t), "", [=] { s->globals[key] = !s->globals[key]; emit s->flagsChanged(); }, [=] { return s->globals.value(key); });
  }

  // ---- selection and clipboard ----
  r.add("edit.selectAll", "Edit", T("Select all"), "Ctrl+A", [=] { Ids k; const auto away = s->away(); for (const json& t : jx::arr(d->p(), "tracks")) if (!away.count(jx::s(t, "id"))) for (const json& e2 : jx::arr(t, "clips")) if (jx::i(e2, "lane", -1) < 0) k.insert(jx::q(e2, "id")); s->clearRange(); c->select(c->tracks, k); });
  r.add("edit.selectNone", "Edit", T("Deselect"), "Ctrl+D", [=] { s->points = {}; s->clearRange(); s->globalId.clear(); c->select({}, {}); });
  r.add("edit.selectTrackEvents", "Edit", T("Select events on track"), "Ctrl+Shift+A", [=] { Ids k; const auto away = s->away(); for (const json& t : jx::arr(d->p(), "tracks")) if (!away.count(jx::s(t, "id")) && c->tracks.contains(jx::q(t, "id"))) for (const json& e2 : jx::arr(t, "clips")) if (jx::i(e2, "lane", -1) < 0) k.insert(jx::q(e2, "id")); s->clearRange(); c->select(c->tracks, k); });
  r.add("edit.selectMuted", "Edit", T("Select muted events"), "", [=] {
    Ids k;
    const auto away = s->away();
    for (const json& t : jx::arr(d->p(), "tracks")) if (!away.count(jx::s(t, "id"))) for (const json& e2 : jx::arr(t, "clips")) if (jx::i(e2, "lane", -1) < 0 && jx::b(e2, "mute")) k.insert(jx::q(e2, "id"));
    if (k.isEmpty()) emit s->message(QObject::tr("No event is muted"));
    s->clearRange();  // Delete and Copy would take it first
    c->select(c->tracks, k);
  });
  r.add("edit.selectToEnd", "Edit", T("Select from cursor to end"), "", [=] { Ids k; const auto away = s->away(); for (const json& t : jx::arr(d->p(), "tracks")) if (!away.count(jx::s(t, "id")) && (c->tracks.isEmpty() || c->tracks.contains(jx::q(t, "id")))) for (const json& e2 : jx::arr(t, "clips")) if (ops::q0(e2, s->tm()) >= c->cursorQn - 1e-6) k.insert(jx::q(e2, "id")); s->clearRange(); c->select(c->tracks, k); });
  auto copy = [=] {
    s->cutShared = nullptr;
    if (s->range.valid()) s->clipboard = ops::copyRange(d->p(), s->range.tracks, s->range.a, s->range.b, s->tm(), true);
    else if (!c->clips.isEmpty()) s->clipboard = ops::copyClips(d->p(), R->clips(), s->tm());
    else if (s->globalKind == "markers" && !s->globalId.isEmpty()) for (const json& k : jx::arr(d->p(), "markers")) if (jx::q(k, "id") == s->globalId) s->clipboard = {{"marker", k}};
  };
  auto removeOr = [=](bool cut) {
    if (!cut && !s->points.times.empty() && c->clips.isEmpty() && !s->range.valid() && s->globalId.isEmpty()) {
      json next = d->p();
      if (s->dropPoints(next)) { d->edit(QObject::tr("Delete automation points"), [&](json& p) { p = std::move(next); }); s->points = {}; return; }
    }
    if (!s->globalId.isEmpty() && c->clips.isEmpty() && !s->range.valid()) {
      const std::string id = s->globalId.toStdString(), kind = s->globalKind.toStdString();
      d->edit(QObject::tr("Delete %1").arg(s->globalKind), [&](json& p) {
        auto drop = [&](json& a) { json o = json::array(); for (json& x : a) if (jx::s(x, "id") != id) o.push_back(std::move(x)); a = std::move(o); };
        if (kind == "markers") drop(jx::arr(p, "markers"));
        else if (kind == "arranger") drop(jx::arr(p, "regions"));
        else if (kind == "chords") drop(jx::arr(p, "chords"));
        else if (kind == "lyrics") drop(jx::arr(jx::obj(p, "extra"), "lyrics"));
        else {  // key, tempo and signature entries are addressed by index; the first tempo and signature always stay
          const size_t i = size_t(std::max(0, s->globalId.toInt()));
          auto cut = [&](json& a, size_t min) { if (i >= min && i < a.size()) a.erase(a.begin() + i); };
          if (kind == "key") cut(jx::arr(p, "keyEvents"), 0);
          else if (kind == "tempo") ops::editTempo(p, [&](json& t) { cut(jx::arr(t, "tempi"), 1); });
          else if (kind == "signature") cut(jx::arr(jx::obj(p, "tempoMap"), "timeSigs"), 1);
        }
      });
      s->globalId.clear();
      emit s->flagsChanged();
      return;
    }
    if (s->range.valid()) {
      const auto g = s->range;
      d->edit(QObject::tr("Delete range"), [&](json& p) {
        const TimeMap m(p);
        for (json& t : jx::arr(p, "tracks")) if (g.tracks.contains(jx::q(t, "id"))) { if (cut || s->ripple) ops::cutRange(p, t, g.a, g.b, false, m); else ops::eraseRange(t, -1, g.a, g.b, m); }
        if (!s->ripple) return;
        const json before = p;
        for (json& t : jx::arr(p, "tracks")) if (g.tracks.contains(jx::q(t, "id"))) ops::rippleShift(t, -1, g.b, g.a - g.b, m);
        ops::follow(before, p, s->autoFollow);
      });
      if (s->ripple) s->clearRange();
      return;
    }
    const Ids ids = R->clips();
    if (!ids.isEmpty()) d->edit(QObject::tr("Delete events"), [&](json& p) { ops::removeClips(p, ids, s->ripple, TimeMap(p)); if (s->ripple) ops::follow(d->p(), p, s->autoFollow); });
  };
  auto remove = [=] { removeOr(false); };
  auto held = [=]() -> json {  // the clipboard, linked again when it comes from a cut whose content still exists
    const json cut = std::exchange(s->cutShared, nullptr);
    if (!cut.is_object()) return s->clipboard;
    for (const json& e2 : jx::arr(cut, "clips")) for (const json& k : jx::arr(jx::at(e2, "clip"), "takes"))
      if (jx::s(jx::at(k, "source"), "kind") == "MIDI" && !ops::midiOf(d->p(), k)) return s->clipboard;
    return cut;
  };
  auto ranged = [](const json& cb) { return jx::b(cb, "range"); };
  auto pasteAt = [=](json cb, double at, const std::string& t, const QString& name) {
    if (cb.contains("marker")) {
      json k = cb["marker"];
      const std::string id = newId("mrk");
      k["id"] = id; k["timeBase"] = "BEATS"; k["position"] = at;
      d->edit(name, [&](json& p) { jx::arr(p, "markers").push_back(k); });
      c->select(c->tracks, {});
      s->globalKind = "markers"; s->globalId = QString::fromStdString(id);
      emit s->flagsChanged();
      return;
    }
    if (!ranged(cb) && std::any_of(jx::arr(cb, "clips").begin(), jx::arr(cb, "clips").end(), [&](const json& e) { return !e.contains("home") && !jx::b(e["clip"], "locked") && ops::findClip(d->p(), jx::s(e["clip"], "id")); })) {  // the cut was undone: the takes are copied from where they are
      json own = json::array();
      for (json& e : cb["clips"]) if (!e.contains("home")) own.push_back(std::move(e));
      cb["clips"] = std::move(own);
    }
    if (jx::arr(cb, "clips").empty() && jx::arr(cb, "auto").empty()) return;
    Ids made;
    d->edit(name, [&](json& p) {
      const TimeMap m(p);
      ops::Copies from;
      json before;
      if (s->ripple) { ops::push(p, cb, at, t, m); ops::follow(d->p(), p, s->autoFollow); before = p; }
      made = ops::paste(p, cb, at, t, m, &from);
      if (!s->ripple) ops::resolveOverlaps(p, made, false, m);
      if (!ranged(cb)) ops::follow(s->ripple ? before : d->p(), p, s->autoFollow, from);  // a range brings its own
    });
    c->select(c->tracks, made);
  };
  r.add("edit.copy", "Edit", T("Copy"), "Ctrl+C", copy);
  r.add("edit.cut", "Edit", T("Cut"), "Ctrl+X", [=] {
    copy();
    const bool under = s->ripple && !s->range.valid() && !c->clips.isEmpty();  // the gap closes, so their takes leave with them
    if (under) s->clipboard = ops::copyClips(d->p(), R->clips(), s->tm(), false, true);
    // What is cut and pasted once has only moved, so shared content stays shared; later pastes are copies.
    s->cutShared = s->range.valid() ? ops::copyRange(d->p(), s->range.tracks, s->range.a, s->range.b, s->tm(), true, true) : c->clips.isEmpty() ? json() : ops::copyClips(d->p(), R->clips(), s->tm(), true, under);
    removeOr(true);
  });
  r.add("edit.delete", "Edit", T("Delete"), "Del", remove);
  r.add("edit.paste", "Edit", T("Paste"), "Ctrl+V", [=] { pasteAt(held(), c->cursorQn, R->track(), QObject::tr("Paste")); s->setCursor(c->cursorQn + ops::spanOf(s->clipboard), !s->playing); });
  r.add("edit.pasteOriginal", "Edit", T("Paste on the original tracks"), "Ctrl+Shift+V", [=] { pasteAt(held(), c->cursorQn, "", QObject::tr("Paste")); });
  auto dup = [=](int n, bool shared = false, bool push = false) {
    json cb;
    double at;
    if (s->range.valid() && !shared) { cb = ops::copyRange(d->p(), s->range.tracks, s->range.a, s->range.b, s->tm(), true); at = s->range.a; }
    else {
      const Ids ids = R->clips();
      if (ids.isEmpty()) return;
      if (shared) {
        bool any = false;
        for (const QString& id : ids) if (const json* k = ops::findClip(d->p(), id.toStdString())) any |= ops::isMidi(*k);
        if (!any) { emit s->message(QObject::tr("Only instrument parts can share their content")); return; }
      }
      cb = ops::copyClips(d->p(), ids, s->tm());
      at = 1e18;
      for (const QString& id : ids) if (const json* k = ops::findClip(d->p(), id.toStdString())) at = std::min(at, ops::q0(*k, s->tm()));
    }
    double span = ops::spanOf(cb);
    if (c->snap && !s->range.valid() && c->gridQn > 0) span = std::max(c->gridQn, std::ceil(span / c->gridQn - 1e-6) * c->gridQn);
    Ids made;
    if (push) cb["span"] = span;  // what follows makes room for the whole step
    d->edit(shared ? QObject::tr("Duplicate shared") : push ? QObject::tr("Duplicate and insert") : n == 1 ? QObject::tr("Duplicate") : QObject::tr("Repeat"), [&](json& p) {
      const TimeMap m(p);
      if (shared) {
        ops::forClips(p, R->clips(), [&](json&, json& k) { ops::share(p, k); });
        cb = ops::copyClips(p, R->clips(), m, true);
      }
      json before = d->p();
      if (push) {
        Ids on = s->range.valid() ? s->range.tracks : Ids{};
        for (const json& e2 : jx::arr(std::as_const(cb), "clips")) on.insert(jx::q(e2, "track"));
        ops::makeRoom(p, on, at + span, span, m);
        before = p;
      }
      ops::Copies from;
      const bool ripple = s->ripple && !push, own = s->range.valid() && !shared;  // a range brings its own points and takes
      for (int i = 1; i <= n; ++i) {
        if (ripple) { ops::push(p, cb, at + span * i, "", m); ops::follow(before, p, s->autoFollow); before = p; }
        made = ops::paste(p, cb, at + span * i, "", m, &from);
        if (!ripple && !push) ops::resolveOverlaps(p, made, false, m);
        if (ripple && !own) { ops::follow(before, p, s->autoFollow, from); before = p; from.clear(); }
      }
      if (!own && !from.isEmpty()) ops::follow(before, p, s->autoFollow, from);
    });
    c->select(c->tracks, made);
    if (s->range.valid()) s->setRange(s->range.a + span * n, s->range.b + span * n, s->range.tracks);
  };
  r.add("edit.duplicate", "Edit", T("Duplicate"), "D", [=] { dup(1); });
  r.add("edit.duplicateInsert", "Edit", T("Duplicate and insert"), "Alt+D", [=] { dup(1, false, true); });
  r.add("edit.duplicateShared", "Edit", T("Duplicate shared"), "Shift+D", [=] { dup(1, true); });
  r.add("edit.separateShared", "Edit", T("Separate shared copy"), "", [=] {
    const Ids ids = R->clips();
    if (ids.isEmpty()) { emit s->message(QObject::tr("Select one or more events first")); return; }
    d->edit(QObject::tr("Separate shared copy"), [&](json& p) { ops::forClips(p, ids, [&](json&, json& k) { ops::separate(p, k); }); });
  });
  r.add("edit.repeat", "Edit", T("Repeat..."), "Ctrl+R", [=] {
    bool ok; const int n = QInputDialog::getInt(win(), QObject::tr("Repeat"), QObject::tr("Number of copies"), 4, 1, 999, 1, &ok);
    if (ok) dup(n);
  });
  r.add("edit.repeat4", "Edit", T("Repeat four times"), "", [=] { dup(4); });

  // ---- events ----
  r.add("event.split", "Event", T("Split at cursor"), "Alt+X", [=] {
    if (s->range.valid()) {
      const auto g = s->range;
      Ids inside;
      d->edit(QObject::tr("Split range"), [&](json& p) {
        const TimeMap m(p);
        Ids ids;
        for (const json& t : jx::arr(p, "tracks")) if (g.tracks.contains(jx::q(t, "id"))) for (const json& k : jx::arr(t, "clips")) ids.insert(jx::q(k, "id"));
        ops::splitAt(p, ids, g.b, m);
        ops::splitAt(p, ids, g.a, m);
        for (const json& t : jx::arr(p, "tracks")) if (g.tracks.contains(jx::q(t, "id"))) for (const json& k : jx::arr(t, "clips")) if (ops::q0(k, m) >= g.a - 1e-6 && ops::q1(k, m) <= g.b + 1e-6) inside.insert(jx::q(k, "id"));
      });
      c->select(c->tracks, inside);
      return;
    }
    Ids ids = R->clips();
    if (ids.isEmpty())
      for (const json& t : jx::arr(d->p(), "tracks")) if (c->tracks.isEmpty() || c->tracks.contains(jx::q(t, "id"))) for (const json& k : jx::arr(t, "clips")) if (jx::i(k, "lane", -1) < 0) ids.insert(jx::q(k, "id"));
    Ids right;
    d->edit(QObject::tr("Split"), [&](json& p) { right = ops::splitAt(p, ids, R->at(), TimeMap(p)); });
    if (right.isEmpty()) emit s->message(QObject::tr("No event under the cursor")); else c->select(c->tracks, right);
  });
  r.add("event.splitGrid", "Event", T("Split at grid"), "", [=] {
    const Ids ids = R->clips();
    if (ids.isEmpty() || c->gridQn <= 0) return;
    d->edit(QObject::tr("Split at grid"), [&](json& p) {
      const TimeMap m(p);
      double a = 1e18, b = 0;
      ops::forClips(p, ids, [&](json&, json& k) { a = std::min(a, ops::q0(k, m)); b = std::max(b, ops::q1(k, m)); });
      for (double q = std::floor(b / c->gridQn) * c->gridQn; q > a; q -= c->gridQn) ops::splitAt(p, ids, q, m);
    });
  });
  r.add("event.glue", "Event", T("Merge events"), "G", [=] {
    const Ids ids = R->clips();
    if (ids.size() < 2) { emit s->message(QObject::tr("Select at least two events")); return; }
    bool ok = false;
    QString made;
    d->edit(QObject::tr("Merge events"), [&](json& p) { ok = ops::glue(p, ids, TimeMap(p), &made); });
    if (ok) c->select(c->tracks, {made}); else emit s->message(QObject::tr("Select at least two events of the same track"));
  });
  for (const auto& [id, title, dir] : {std::tuple{"event.nextTake", T("Next take in its place"), 1}, {"event.previousTake", T("Previous take in its place"), -1}})
    r.add(id, "Event", title, "", [=, dir = dir] {
      Ids made;
      json next = d->p();
      made = ops::swapTakes(next, R->clips(), dir, s->tm());
      if (made.isEmpty()) { emit s->message(QObject::tr("No other layer has a take all along these events")); return; }
      d->edit(QObject::tr("Swap take"), [&](json& p) { p = std::move(next); });
      c->select(c->tracks, made);
    });
  r.add("event.dissolve", "Event", T("Dissolve audio part"), "", [=] {
    const Ids ids = R->clips();
    bool any = false;
    for (const QString& id : ids) if (const json* k = ops::findClip(d->p(), id.toStdString())) any |= ops::isPart(*k) && !jx::b(*k, "locked");
    if (!any) { emit s->message(QObject::tr("Select an audio part")); return; }
    Ids made;
    d->edit(QObject::tr("Dissolve audio part"), [&](json& p) { made = ops::dissolve(p, ids, TimeMap(p)); });
    c->select(c->tracks, made);
  });
  r.add("event.mute", "Event", T("Mute events"), "Shift+M", [=] {
    bool all = true;
    for (const QString& id : c->clips) if (const json* k = ops::findClip(d->p(), id.toStdString())) all &= jx::b(*k, "mute");
    R->eachClip(QObject::tr("Mute events"), [&](json& k) { k["mute"] = !all; });
  });
  r.add("event.lock", "Event", T("Lock events"), "", [=] {
    const Ids ids = c->clips;
    bool all = !ids.isEmpty();
    for (const QString& id : ids) if (const json* k = ops::findClip(d->p(), id.toStdString())) all &= jx::b(*k, "locked");
    d->edit(QObject::tr("Lock events"), [&](json& p) { ops::forClips(p, ids, [&](json&, json& k) { k["locked"] = !all; }); });
  });
  r.add("event.group", "Event", T("Group events"), "Ctrl+G", [=] { if (c->clips.size() > 1) { const std::string g = newId("cgr"); R->eachClip(QObject::tr("Group events"), [&](json& k) { k["groupId"] = g; }); } });
  r.add("event.ungroup", "Event", T("Ungroup events"), "Ctrl+Shift+G", [=] { R->eachClip(QObject::tr("Ungroup events"), [](json& k) { k.erase("groupId"); }); });
  auto nudge = [=](double dq) {
    const Ids ids = R->clips();
    if (ids.isEmpty()) return;
    d->edit(QObject::tr("Nudge"), [&](json& p) { const TimeMap m(p); ops::forClips(p, ids, [&](json&, json& k) { if (!jx::b(k, "locked")) ops::setStart(k, ops::q0(k, m) + dq, m); }); ops::follow(d->p(), p, s->autoFollow); }, "nudge");
    s->cursorToEvents();
  };
  r.add("event.nudgeRight", "Event", T("Nudge right"), "Alt+Right", [=] { nudge(c->gridQn > 0 ? c->gridQn : .25); });
  r.add("event.nudgeLeft", "Event", T("Nudge left"), "Alt+Left", [=] { nudge(c->gridQn > 0 ? -c->gridQn : -.25); });
  r.add("event.nudgeBarRight", "Event", T("Nudge one bar right"), "Ctrl+Alt+Right", [=] { nudge(s->tm().sig(R->at()).barLen()); });
  r.add("event.nudgeBarLeft", "Event", T("Nudge one bar left"), "Ctrl+Alt+Left", [=] { nudge(-s->tm().sig(R->at()).barLen()); });
  r.add("event.moveToCursor", "Event", T("Move to cursor"), "Ctrl+L", [=] {
    const Ids ids = R->clips();
    d->edit(QObject::tr("Move to cursor"), [&](json& p) {
      const TimeMap m(p); double a = 1e18;
      ops::forClips(p, ids, [&](json&, json& k) { a = std::min(a, ops::q0(k, m)); });
      ops::forClips(p, ids, [&](json&, json& k) { if (!jx::b(k, "locked")) ops::setStart(k, ops::q0(k, m) + c->cursorQn - a, m); });
      ops::follow(d->p(), p, s->autoFollow);
    });
  });
  r.add("event.trimStart", "Event", T("Trim start to cursor"), "Alt+A", [=] { const TimeMap& m = s->tm(); const double q = R->at(); R->eachClip(QObject::tr("Trim start"), [&](json& k) { if (q < ops::q1(k, m) - 1e-6 && q > ops::q0(k, m)) ops::setBounds(k, q, ops::q1(k, m), m); }); });
  r.add("event.trimEnd", "Event", T("Trim end to cursor"), "Alt+S", [=] { const TimeMap& m = s->tm(); const double q = R->at(); R->eachClip(QObject::tr("Trim end"), [&](json& k) { if (q > ops::q0(k, m) + 1e-6 && q < ops::q1(k, m)) ops::setBounds(k, ops::q0(k, m), q, m); }); });
  r.add("event.quantize", "Event", T("Quantize"), "Q", [=] { if (const Ids ids = R->clips(); !ids.isEmpty()) s->quantizeClips(ids, c->quantStrength); });
  r.add("event.quantizeHalf", "Event", T("Quantize at 50 %"), "Alt+Q", [=] { if (const Ids ids = R->clips(); !ids.isEmpty()) s->quantizeClips(ids, .5); });
  r.add("groove.take", "Event", T("Groove from the selected events"), "", [=] { s->takeGroove(); });
  r.add("event.restoreTiming", "Event", T("Restore timing"), "Shift+Q", [=] { if (const Ids ids = R->clips(); !ids.isEmpty()) d->edit(QObject::tr("Restore timing"), [&](json& p) { ops::restoreTiming(p, ids, TimeMap(p)); }); });
  r.add("event.crossfade", "Event", T("Crossfade"), "X", [=] {
    const Ids ids = c->clips;
    int n = 0;
    json now = d->p();  // tried aside: with no seam there is nothing to undo
    if (s->range.valid()) n = ops::crossfadeRange(now, s->range.tracks, s->range.a, s->range.b, TimeMap(now));
    if (!n) n = ops::crossfade(now, ids, s->fadeMs / 1000, TimeMap(now));
    if (n) d->edit(QObject::tr("Crossfade"), [&](json& p) { p = std::move(now); });
    if (!n) emit s->message(QObject::tr("Select touching or overlapping audio events on one track, or a range over their seam"));
  });
  auto fade = [=](const char* key, const QString& name) {
    const double q = R->at();
    const TimeMap& m = s->tm();
    const bool in = std::string(key) == "fadeIn";
    R->eachClip(name, [&](json& k) {
      const double a = ops::secStart(k, m), l = ops::secLen(k, m), t = m.sec(q), len = in ? t - a : a + l - t;
      if (len > 0 && len < l) { json& f = jx::obj(k, key); f["length"] = len; f["auto"] = false; }
    });
  };
  r.add("event.fadeInToCursor", "Event", T("Fade in to cursor"), "Alt+Shift+A", [=] { fade("fadeIn", QObject::tr("Fade in")); });
  r.add("event.fadeOutFromCursor", "Event", T("Fade out from cursor"), "Alt+Shift+S", [=] { fade("fadeOut", QObject::tr("Fade out")); });
  r.add("event.clearFades", "Event", T("Remove fades"), "", [=] { R->eachClip(QObject::tr("Remove fades"), [](json& k) { k.erase("fadeIn"); k.erase("fadeOut"); }); });
  auto gain = [=](double db) { R->eachClip(QObject::tr("Event gain"), [&](json& k) { k["gain"] = std::clamp(jx::d(k, "gain", 1) * std::pow(10, db / 20), 0.0, 16.0); }, "gainstep"); };
  r.add("event.gainUp", "Event", T("Gain +1 dB"), "Alt+Up", [=] { gain(1); });
  r.add("event.gainDown", "Event", T("Gain -1 dB"), "Alt+Down", [=] { gain(-1); });
  r.add("event.gainReset", "Event", T("Reset gain"), "", [=] { R->eachClip(QObject::tr("Reset gain"), [](json& k) { k["gain"] = 1.0; }); });
  r.add("event.normalize", "Event", T("Normalize gain"), "Alt+N", [=] {
    bool waiting = false;
    R->eachClip(QObject::tr("Normalize"), [&](json& k) {
      const json* t = ops::activeTake(k);
      const json* src = t ? s->source(jx::s(jx::at(*t, "source"), "mediaId")) : nullptr;
      if (!src) return;
      const arrange::Peaks* pk = s->peaks.get(s->absPath(jx::s(*src, "path")));
      if (!pk) { waiting = true; return; }
      const double sr = std::max(1.0, jx::d(*src, "sampleRate", 48000)), f0 = jx::d(*t, "startOffset") * sr, f1 = f0 + ops::secLen(k, s->tm()) * jx::d(*t, "playRate", 1) * sr;
      float top = 0;
      for (int ch = 0; ch < pk->channels; ++ch) { auto [lo, hi] = pk->range(ch, f0, f1); top = std::max({top, -lo, hi}); }
      if (top > 1e-4f) k["gain"] = std::clamp(1.0 / top, 0.0, 16.0);
    });
    if (waiting) emit s->message(QObject::tr("The waveform is still being analysed; try again in a moment"));
  });
  auto takeEdit = [=](const QString& name, const std::function<void(json&, json&)>& fn) { R->eachClip(name, [&](json& k) { if (json* t = ops::activeTake(k)) fn(k, *t); }); };
  auto anyPart = [=] {
    for (const QString& id : c->clips) if (const json* k = ops::findClip(d->p(), id.toStdString()); k && ops::isPart(*k)) { emit s->message(QObject::tr("Dissolve the audio part first: this works on its events")); return true; }
    return false;
  };
  r.add("cursor.nextTransient", "Transport", T("Go to next transient (Tab on the timeline)"), "", [=] { s->toTransient(1); });
  r.add("cursor.previousTransient", "Transport", T("Go to previous transient"), "Ctrl+Backspace", [=] { s->toTransient(-1); });
  r.add("range.nextTransient", "Transport", T("Extend range to next transient (Shift+Tab on the timeline)"), "", [=] { s->toTransient(1, true); });
  r.add("range.previousTransient", "Transport", T("Shorten range to previous transient"), "Ctrl+Shift+Backspace", [=] { s->toTransient(-1, true); });
  r.add("event.reverse", "Event", T("Reverse audio"), "", [=] { if (anyPart()) return; takeEdit(QObject::tr("Reverse"), [](json& k, json& t) { if (!ops::isMidi(k)) t["reverse"] = !jx::b(t, "reverse"); }); });
  struct Span { QString from, to; };
  auto extend = [=, span = std::make_shared<Span>()](int dir) {  // from where it began, so that the way back takes tracks out again
    const QStringList l = s->drawn();
    if (l.isEmpty()) return;
    auto all = [&] { Ids k; const int a = int(l.indexOf(span->from)), b = int(l.indexOf(span->to)); if (a >= 0 && b >= 0) for (int i = std::min(a, b); i <= std::max(a, b); ++i) k.insert(l[i]); return k; };
    if (c->tracks.isEmpty() || c->tracks != all()) {
      span->from = QString::fromStdString(R->track());
      for (const QString& id : l) if (c->tracks.contains(id)) { if (dir > 0) { span->from = id; break; } span->from = id; }
      if (!l.contains(span->from)) {  // Main, or one that is folded away
        if (dir < 0) { span->from = span->to = l.last(); c->select({l.last()}, c->clips); }
        return;
      }
      span->to = span->from;
      for (const QString& id : l) if (c->tracks.contains(id)) { if (dir < 0) { span->to = id; break; } span->to = id; }
    }
    span->to = l[std::clamp<int>(int(l.indexOf(span->to)) + dir, 0, int(l.size()) - 1)];
    c->select(all(), c->clips);
  };
  r.add("track.extendUp", "Track", T("Select the track above too (Shift+Up with no event selected)"), "", [=] { extend(-1); });
  r.add("track.extendDown", "Track", T("Select the track below too (Shift+Down with no event selected)"), "", [=] { extend(1); });
  auto transpose = [=](int n) {
    const Ids ids = R->clips();
    if (ids.isEmpty()) { emit s->message(QObject::tr("Select one or more events first")); return; }
    d->edit(QObject::tr("Transpose"), [&](json& p) {
      std::set<const json*> seen;  // shared content moves once
      ops::forClips(p, ids, [&](json& on, json& k) {
        json* t = ops::activeTake(k);
        if (!t || jx::b(k, "locked") || (!ops::isMidi(k) && ops::isTape(on, *t))) return;
        if (!ops::isMidi(k)) { (*t)["pitchSemis"] = jx::d(*t, "pitchSemis") + n; return; }
        json* mid = ops::midiOf(p, *t);
        if (mid && seen.insert(mid).second) for (json& x : jx::arr(*mid, "notes")) x["pitch"] = std::clamp(jx::i(x, "pitch", 60) + n, 0, 127);
      });
    });
  };
  r.add("event.transposeUp", "Event", T("Transpose up"), "Shift+Up", [=] { if (R->clips().isEmpty()) extend(-1); else transpose(1); });
  r.add("event.transposeDown", "Event", T("Transpose down"), "Shift+Down", [=] { if (R->clips().isEmpty()) extend(1); else transpose(-1); });
  r.add("event.octaveUp", "Event", T("Octave up"), "", [=] { transpose(12); });
  r.add("event.octaveDown", "Event", T("Octave down"), "", [=] { transpose(-12); });
  r.add("event.loopSource", "Event", T("Loop event content"), "", [=] { if (!anyPart()) R->eachClip(QObject::tr("Loop content"), [](json& k) { k["loopSource"] = !jx::b(k, "loopSource"); }); });
  r.add("event.bounce", "Event", T("Bounce selection"), "Ctrl+B", [=] { if (c->clips.isEmpty()) emit s->message(QObject::tr("Select the events to bounce")); else s->bounce(R->clips(), true); });
  r.add("event.edit", "Event", T("Open in editor"), "F2", [=] { if (!c->clips.isEmpty()) emit c->openEditor(*c->clips.begin()); });
  r.add("event.color", "Event", T("Event colour..."), "", [=] {
    const json* own = nullptr;
    const json* k = c->clips.isEmpty() ? nullptr : ops::findClip(d->p(), c->clips.begin()->toStdString(), &own);
    if (!k) return;
    const QColor col = QColorDialog::getColor(QColor::fromRgb(jx::argb(*k) ? jx::argb(*k) : own ? jx::argb(*own) : 0), win(), QObject::tr("Event colour"));
    if (col.isValid()) R->eachClip(QObject::tr("Event colour"), [&](json& x) { x["color"] = jx::toArgb(col.rgb()); });
  });
  r.add("event.colorReset", "Event", T("Colour of the track"), "", [=] { R->eachClip(QObject::tr("Event colour"), [](json& x) { x.erase("color"); }); });
  r.add("event.rename", "Event", T("Rename event..."), "", [=] {
    const json* k = c->clips.isEmpty() ? nullptr : ops::findClip(d->p(), c->clips.begin()->toStdString());
    if (!k) return;
    bool ok; const QString n = QInputDialog::getText(win(), QObject::tr("Rename event"), QObject::tr("Name"), QLineEdit::Normal, jx::q(*k, "name"), &ok);
    if (ok) R->eachClip(QObject::tr("Rename event"), [&](json& x) { x["name"] = n.toStdString(); });
  });
  flag("edit.ripple", "Edit", T("Ripple edit"), "R", &ArrangeState::ripple);
  flag("edit.autoCrossfade", "Edit", T("Automatic crossfades"), "", &ArrangeState::autoCrossfade);
  flag("edit.automationFollows", "Edit", T("Automation follows events"), "", &ArrangeState::autoFollow);
  flag("input.instrumentFollows", "Track", T("Instrument input follows the selection"), "", &ArrangeState::instrumentFollows);
  flag("input.audioFollows", "Track", T("Audio input follows the selection"), "", &ArrangeState::audioFollows);
  r.add("inserts.toggle", "Mixer", T("All inserts off or back on"), "", [=] { d->edit(ops::insertsOff(d->p()) ? QObject::tr("Inserts back on") : QObject::tr("All inserts off"), ops::toggleInserts); }, [=] { return !ops::insertsOff(d->p()); });
  flag("edit.takesToLayers", "Edit", T("Record takes to layers"), "", &ArrangeState::tracksToLayers);

  // ---- tracks ----
  auto addTrack = [=](const char* kind, const QString& base) {
    int n = 1;
    for (const json& t : jx::arr(d->p(), "tracks")) n += jx::s(t, "kind") == kind;
    json t = ops::newTrack(kind, base + ' ' + QString::number(n), int(jx::arr(d->p(), "tracks").size()));
    const QString id = jx::q(t, "id");
    if (std::string(kind) == "INSTRUMENT") { t["fx"]["slots"].push_back({{"id", newId("fx")}, {"pluginId", "sonora.piano"}, {"name", "Piano"}, {"position", "INPUT"}, {"enabled", true}}); ui::startPreset(t["fx"]["slots"][0]); }
    const std::string after = R->track();
    d->edit(QObject::tr("Add track"), [&](json& p) { ops::insertTrack(p, t, after); });
    c->select({id}, {});
  };
  r.add("track.addAudio", "Track", T("Add audio track"), "Ctrl+T", [=] { addTrack("AUDIO", QObject::tr("Audio")); });
  r.add("track.addInstrument", "Track", T("Add instrument track"), "Ctrl+Shift+T", [=] { addTrack("INSTRUMENT", QObject::tr("Instrument")); });
  r.add("track.addFolder", "Track", T("Add folder"), "", [=] { addTrack("FOLDER", QObject::tr("Folder")); });
  r.add("track.addBus", "Track", T("Add bus"), "", [=] { addTrack("BUS", QObject::tr("Bus")); });
  r.add("track.addFx", "Track", T("Add effects channel"), "", [=] { addTrack("AUX", QObject::tr("FX")); });
  r.add("track.addVca", "Track", T("Add VCA"), "", [=] { addTrack("VCA", QObject::tr("VCA")); });
  r.add("track.delete", "Track", T("Delete tracks"), "Shift+Del", [=] { Ids ids = c->tracks; ids.remove("master"); if (!ids.isEmpty()) d->edit(QObject::tr("Delete tracks"), [&](json& p) { ops::removeTracks(p, ids); }); });
  r.add("track.duplicateEmpty", "Track", T("Duplicate tracks"), "", [=] { Ids made; d->edit(QObject::tr("Duplicate tracks"), [&](json& p) { made = ops::duplicateTracks(p, c->tracks, false); }); if (!made.isEmpty()) c->select(made, {}); });
  r.add("track.duplicate", "Track", T("Duplicate tracks with their events"), "Ctrl+Shift+D", [=] { Ids made; d->edit(QObject::tr("Duplicate tracks"), [&](json& p) { made = ops::duplicateTracks(p, c->tracks); }); if (!made.isEmpty()) c->select(made, {}); });
  r.add("track.packFolder", "Track", T("Put tracks in a folder"), "", [=] {
    const std::string first = R->track();
    if (first.empty()) return;
    json f = ops::newTrack("FOLDER", QObject::tr("Folder"), int(c->tracks.size()));
    const std::string fid = f["id"];
    const Ids ids = c->tracks;
    json p = d->p();
    {
      const json* t = Doc::track(p, first);
      if (const std::string up = jx::s(*t, "parentId"); !up.empty()) f["parentId"] = up;
      json& a = jx::arr(p, "tracks");
      for (size_t i = 0; i < a.size(); ++i) if (jx::s(a[i], "id") == first) { a.insert(a.begin() + i, f); break; }
      QStringList order;
      for (const json& k : a) if (ids.contains(jx::q(k, "id")) && !ids.contains(jx::q(k, "parentId"))) order << jx::q(k, "id");
      for (const QString& id : order) {  // directly behind what is already inside
        const QStringList in = ops::subtree(p, QString::fromStdString(fid));
        std::string before;
        for (size_t i = 0; i + 1 < a.size(); ++i) if (in.contains(jx::q(a[i], "id")) && !in.contains(jx::q(a[i + 1], "id"))) before = jx::s(a[i + 1], "id");
        if (before == id.toStdString()) { (*Doc::track(p, before))["parentId"] = fid; continue; }
        ops::moveTrack(p, id.toStdString(), before, fid);
      }
    }
    if (mix::inLoop(p, fid) && !mix::inLoop(d->p(), first)) { emit s->message(QObject::tr("In one folder, one of these tracks would hear itself")); return; }
    d->edit(QObject::tr("Pack folder"), [&](json& now) { now = std::move(p); });
    c->select({QString::fromStdString(fid)}, {});
  });
  r.add("track.unpackFolder", "Track", T("Dissolve folder"), "", [=] { Ids f; for (const QString& id : c->tracks) if (const json* t = Doc::track(d->p(), id.toStdString()); t && jx::s(*t, "kind") == "FOLDER") f.insert(id); if (!f.isEmpty()) d->edit(QObject::tr("Dissolve folder"), [&](json& p) { ops::removeTracks(p, f); }); });
  auto shift = [=](int dir) {
    const std::string id = R->track();
    if (id.empty()) return;
    d->edit(QObject::tr("Move track"), [&](json& p) {
      const json& a = jx::arr(p, "tracks");
      const json* me = Doc::track(std::as_const(p), id);
      const std::string par = jx::s(*me, "parentId");
      std::vector<std::string> sib;
      for (const json& t : a) if (jx::s(t, "parentId") == par) sib.push_back(jx::s(t, "id"));
      const int i = int(std::find(sib.begin(), sib.end(), id) - sib.begin()), n = i + dir;
      if (n < 0 || n >= int(sib.size())) return;
      if (dir < 0) { ops::moveTrack(p, id, sib[n], par); return; }
      ops::moveTrack(p, sib[n], id, par);
    });
  };
  r.add("track.hide", "Track", T("Hide track"), "", [=] {
    const Ids ids = c->tracks;
    if (ids.isEmpty()) { emit s->message(QObject::tr("Select a track first")); return; }
    d->edit(QObject::tr("Hide track"), [&](json& p) { for (const QString& id : ids) if (id != "master") if (json* t = Doc::track(p, id.toStdString())) (*t)["hidden"] = true; });
    c->select({}, {});  // what cannot be seen is not left selected
  });
  r.add("track.showAll", "Track", T("Show all tracks"), "", [=] { d->edit(QObject::tr("Show all tracks"), [&](json& p) { for (json& t : jx::arr(p, "tracks")) t.erase("hidden"); }); });
  auto showOnly = [=](const QString& name, const std::function<Ids()>& which, const QString& none) {
    const Ids k = which();
    if (k.isEmpty()) { emit s->message(none); return; }
    d->edit(name, [&](json& p) { ops::showOnly(p, k); });
  };
  auto with = [=](double a, double b) { Ids k; for (const json& t : jx::arr(d->p(), "tracks")) for (const json& e2 : jx::arr(t, "clips")) if (jx::i(e2, "lane", -1) < 0 && ops::q0(e2, s->tm()) < b - 1e-6 && ops::q1(e2, s->tm()) > a + 1e-6) k.insert(jx::q(t, "id")); return k; };
  r.add("track.showSelected", "Track", T("Show only the selected tracks"), "", [=] { showOnly(QObject::tr("Show selected tracks"), [=] { Ids k = c->tracks; k.remove("master"); return k; }, QObject::tr("Select a track first")); });
  r.add("track.showAtCursor", "Track", T("Show only tracks with events at the cursor"), "", [=] { showOnly(QObject::tr("Show tracks at the cursor"), [=] { return with(R->at() - 2e-6, R->at() + 2e-6); }, QObject::tr("No track has an event at the cursor")); });
  r.add("track.showInLoop", "Track", T("Show only tracks with events in the loop"), "", [=] {
    const json& l = jx::at(d->p(), "loop");
    const bool q = jx::s(l, "timeBase", "TIME") == "BEATS";
    const double a = q ? jx::d(l, "start") : s->tm().qn(jx::d(l, "start")), b = q ? jx::d(l, "end") : s->tm().qn(jx::d(l, "end"));
    showOnly(QObject::tr("Show tracks in the loop"), [=] { return b > a ? with(a, b) : Ids{}; }, QObject::tr("No track has events in the loop"));
  });
  r.add("track.showSoloed", "Track", T("Show only soloed tracks"), "", [=] { showOnly(QObject::tr("Show soloed tracks"), [=] { Ids k; for (const json& t : jx::arr(d->p(), "tracks")) if (jx::b(t, "solo")) k.insert(jx::q(t, "id")); return k; }, QObject::tr("No track is soloed")); });
  r.add("track.addInputs", "Track", T("Add an audio track for each input"), "", [=] {
    const int n = jx::i(jx::at(s->last, "state"), "inputChannels");
    if (n < 1) { emit s->message(QObject::tr("No audio input is open: choose one in the options")); return; }
    Ids made;
    d->edit(QObject::tr("Add a track for each input"), [&](json& p) {
      for (int i = 0; i < n; ++i) {
        json t = ops::newTrack("AUDIO", QObject::tr("Input %1").arg(i + 1), int(jx::arr(p, "tracks").size()));
        t["channels"] = 1;
        t["input"] = {{"kind", "AUDIO_HW"}, {"hw", {{"start", i}, {"count", 1}}}};
        made.insert(jx::q(t, "id"));
        ops::insertTrack(p, std::move(t), "");
      }
    });
    c->select(made, {});
  });
  r.add("track.hideDisabled", "Track", T("Hide disabled tracks"), "", [=] {
    bool any = false;
    for (const json& t : jx::arr(d->p(), "tracks")) any |= ops::isDisabled(t) && !jx::b(t, "hidden");
    if (!any) { emit s->message(QObject::tr("No track that is shown is disabled")); return; }
    d->edit(QObject::tr("Hide disabled tracks"), [&](json& p) { for (json& t : jx::arr(p, "tracks")) if (ops::isDisabled(t)) t["hidden"] = true; });
  });
  r.add("track.hideEmpty", "Track", T("Hide empty tracks"), "", [=] { d->edit(QObject::tr("Hide empty tracks"), ops::hideEmpty); });
  r.add("track.moveUp", "Track", T("Move track up"), "Ctrl+Up", [=] { shift(-1); });
  r.add("track.moveDown", "Track", T("Move track down"), "Ctrl+Down", [=] { shift(1); });
  auto step = [=](int dir) {
    const QStringList l = s->drawn();
    if (l.isEmpty()) return;
    const int i = int(l.indexOf(QString::fromStdString(R->track())));
    c->select({l[std::clamp<int>(i + dir, 0, int(l.size()) - 1)]}, c->clips);
  };
  r.add("track.selectPrevious", "Track", T("Select previous track"), "Up", [=] { step(-1); });
  r.add("track.selectNext", "Track", T("Select next track"), "Down", [=] { step(1); });
  r.add("track.mute", "Track", T("Mute track"), "M", [=] { R->toggleTracks(QObject::tr("Mute"), "mute"); });
  r.add("track.disable", "Track", T("Disable / enable track"), "", [=] {
    Ids ids = c->tracks; ids.remove("master");
    if (ids.isEmpty()) return;
    bool off = false;
    for (const json& t : jx::arr(d->p(), "tracks")) off |= ids.contains(jx::q(t, "id")) && !ops::isDisabled(t);
    if (off) s->beforeRender();  // what the plug-ins are set to, before they go
    d->edit(off ? QObject::tr("Disable track") : QObject::tr("Enable track"), [&](json& p) { ops::disableTracks(p, ids, off); });
  });
  r.add("track.solo", "Track", T("Solo track"), "S", [=] { R->toggleTracks(QObject::tr("Solo"), "solo"); });
  r.add("track.arm", "Track", T("Record arm"), "Shift+R", [=] { R->toggleSources(QObject::tr("Record arm"), [](const json& t) { return jx::b(t, "recArm"); }, [](json& t, bool on) { t["recArm"] = on; }); });
  r.add("track.monitor", "Track", T("Input monitoring"), "U", [=] { R->toggleSources(QObject::tr("Monitoring"), [](const json& t) { return jx::s(t, "monitor", "AUTO") == "ON"; }, [](json& t, bool on) { t["monitor"] = on ? "ON" : "AUTO"; }); });
  r.add("track.flipSolo", "Track", T("Clear the solos, or bring them back"), "", [=] {
    QStringList now;
    for (const json& t : jx::arr(d->p(), "tracks")) if (jx::b(t, "solo")) now << jx::q(t, "id");
    const bool clear = !now.isEmpty();
    if (clear) c->soloed = now;
    QStringList back;
    for (const QString& id : c->soloed) if (const json* t = Doc::track(d->p(), id.toStdString()); t && !ops::isDisabled(*t)) back << id;
    if (back.isEmpty() && !clear) return;
    d->edit(clear ? QObject::tr("Clear solo") : QObject::tr("Solo"), [&](json& p) { for (json& t : jx::arr(p, "tracks")) if (clear ? jx::b(t, "solo") : back.contains(jx::q(t, "id"))) t["solo"] = !clear; });
  });
  r.add("track.clearSolo", "Track", T("Clear all solos"), "", [=] { d->edit(QObject::tr("Clear solo"), [](json& p) { for (json& t : jx::arr(p, "tracks")) if (jx::b(t, "solo")) t["solo"] = false; }); });
  r.add("track.clearMute", "Track", T("Clear all mutes"), "", [=] { d->edit(QObject::tr("Clear mute"), [](json& p) { for (json& t : jx::arr(p, "tracks")) if (jx::b(t, "mute")) t["mute"] = false; }); });
  r.add("track.bounce", "Track", T("Bounce to new audio track"), "", [=] { s->bounceTracks(c->tracks); });
  r.add("track.color", "Track", T("Track colour..."), "", [=] {
    const json* t = Doc::track(d->p(), R->track());
    if (!t) return;
    const QColor k = QColorDialog::getColor(QColor::fromRgb(jx::argb(*t)), win(), QObject::tr("Track colour"));
    if (k.isValid()) R->eachTrack(QObject::tr("Track colour"), [&](json& x) { x["color"] = jx::toArgb(k.rgb()); });
  });
  r.add("track.showAutomation", "Track", T("Show automation"), "A", [=] {
    const json* f = Doc::track(d->p(), R->track());
    if (!f) return;
    bool any = false;
    for (const json& l : jx::arr(*f, "automation")) any |= jx::b(l, "visible");
    R->eachTrack(QObject::tr("Show automation"), [&](json& t) { if (jx::arr(t, "automation").empty()) ops::autoLane(t, "volume"); for (json& l : t["automation"]) l["visible"] = !any; });
  });
  r.add("track.clearAutomation", "Track", T("Remove all automation"), "", [=] {
    bool any = false;
    for (const QString& id : c->tracks) if (const json* t = Doc::track(d->p(), id.toStdString())) for (const json& l : jx::arr(*t, "automation")) any |= !jx::arr(l, "points").empty();
    if (!any) { emit s->message(QObject::tr("The selected tracks have no automation")); return; }
    R->eachTrack(QObject::tr("Remove all automation"), [](json& t) { for (json& l : jx::arr(t, "automation")) l["points"] = json::array(); });
  });
  for (const auto& [mode, title, key] : {std::tuple{"OFF", T("Automation: Off"), ""}, {"READ", T("Automation: Read"), "Shift+J"}, {"TOUCH", T("Automation: Touch"), "K"}, {"LATCH", T("Automation: Latch"), ""}, {"WRITE", T("Automation: Write"), ""}, {"TRIM", T("Automation: Trim"), ""}})
    r.add(("automation." + QByteArray(mode).toLower()).constData(), "Track", title, key, [=, mode = std::string(mode)] { R->eachTrack(QObject::tr("Automation mode"), [&](json& t) { t["automationMode"] = mode; }); });
  r.add("track.showLayers", "Track", T("Show layers"), "L", [=] {
    const json* f = Doc::track(d->p(), R->track());
    if (!f) return;
    const bool on = !jx::b(jx::at(*f, "extra"), "layersOpen");
    R->eachTrack(QObject::tr("Show layers"), [&](json& t) { jx::obj(t, "extra")["layersOpen"] = on; if (on && jx::arr(t, "lanes").empty()) ops::addLayer(t, ""); });
  });
  r.add("track.addLayer", "Track", T("Add layer"), "", [=] { R->eachTrack(QObject::tr("Add layer"), [](json& t) { ops::addLayer(t, ""); jx::obj(t, "extra")["layersOpen"] = true; }); });
  r.add("track.mainToLayer", "Track", T("Move main lane to a new layer"), "", [=] { R->eachTrack(QObject::tr("Move to layer"), [](json& t) { const int l = ops::addLayer(t, ""); for (json& k : jx::arr(t, "clips")) if (jx::i(k, "lane", -1) < 0) k["lane"] = l; jx::obj(t, "extra")["layersOpen"] = true; }); });
  r.add("track.compRange", "Track", T("Use range from the first audible layer"), "", [=] {
    if (!s->range.valid()) return;
    const auto g = s->range;
    d->edit(QObject::tr("Comp"), [&](json& p) { const TimeMap m(p); for (const QString& id : g.tracks) if (json* t = Doc::track(p, id.toStdString())) { const json& l = jx::arr(*t, "lanes"); for (size_t i = 0; i < l.size(); ++i) if (!jx::b(l[i], "muted")) { ops::compFromLayer(*t, int(i), g.a, g.b, m); break; } } });
  });
  r.add("track.group", "Track", T("Group tracks"), "", [=] {
    if (c->tracks.size() < 2) { emit s->message(QObject::tr("Select at least two tracks")); return; }
    const std::string id = newId("grp");
    const Ids ids = c->tracks;
    d->edit(QObject::tr("Group tracks"), [&](json& p) {
      json& g = jx::arr(p, "groups");
      g.push_back({{"id", id}, {"name", "Group " + std::to_string(g.size() + 1)}, {"active", true}, {"relative", true}, {"params", {"VOLUME", "MUTE", "SOLO", "REC_ARM", "SELECTION", "EDIT"}}});
      for (const QString& t : ids) if (json* k = Doc::track(p, t.toStdString())) jx::arr(*k, "groupIds").push_back(id);
    });
  });
  r.add("track.ungroup", "Track", T("Ungroup tracks"), "", [=] {
    std::set<std::string> gone;
    for (const QString& t : c->tracks) if (const json* k = Doc::track(d->p(), t.toStdString())) for (const json& g : jx::arr(*k, "groupIds")) if (g.is_string()) gone.insert(g);
    if (!gone.empty()) d->edit(QObject::tr("Ungroup tracks"), [&](json& p) {
      auto drop = [&](json& a, bool obj) { json o = json::array(); for (json& x : a) if (!gone.count(obj ? jx::s(x, "id") : x.get<std::string>())) o.push_back(std::move(x)); a = std::move(o); };
      drop(jx::arr(p, "groups"), true);
      for (json& t : jx::arr(p, "tracks")) if (t.contains("groupIds")) drop(jx::arr(t, "groupIds"), false);
    });
  });

  // ---- global tracks ----
  auto addMarker = [=] {
    d->edit(QObject::tr("Add marker"), [&](json& p) { json& a = jx::arr(p, "markers"); const int n = int(a.size()) + 1; a.push_back({{"id", newId("mrk")}, {"name", "Marker " + std::to_string(n)}, {"position", R->at()}, {"timeBase", "BEATS"}, {"number", n}}); });
    if (!s->globals["markers"]) { s->globals["markers"] = true; emit s->flagsChanged(); }
  };
  r.add("marker.add", "Marker", T("Add marker"), "Y", addMarker);
  auto jump = [=](int dir) {
    const double q = R->at();
    double best = dir > 0 ? 1e18 : -1;
    for (const json& k : jx::arr(d->p(), "markers")) { const double x = markerQ(k, s->tm()); if (dir > 0 ? x > q + 1e-3 && x < best : x < q - 1e-3 && x > best) best = x; }
    if (best >= 0 && best < 1e17) s->setCursor(best);
  };
  r.add("marker.next", "Marker", T("Next marker"), "Shift+N", [=] { jump(1); });
  r.add("marker.previous", "Marker", T("Previous marker"), "Shift+B", [=] { jump(-1); });
  auto marks = [=] { std::vector<double> l; for (const json& k : jx::arr(d->p(), "markers")) l.push_back(markerQ(k, s->tm())); std::sort(l.begin(), l.end()); return l; };
  auto recall = [=](int n) { const auto l = marks(); if (n < 1 || n > int(l.size())) emit s->message(l.empty() ? QObject::tr("There are no markers") : QObject::tr("There is no marker %1, the last is %2").arg(n).arg(l.size())); else s->setCursor(l[size_t(n) - 1]); };
  r.add("marker.recall", "Marker", T("Go to marker number..."), "J", [=] {
    const int last = int(marks().size());
    if (!last) { recall(0); return; }
    bool ok; const int n = QInputDialog::getInt(win(), QObject::tr("Go to marker"), QObject::tr("Number of the marker, from the left"), 1, 1, last, 1, &ok);
    if (ok) recall(n);
  });
  for (int n = 1; n <= 9; ++n) r.add(qPrintable(QStringLiteral("marker.recall%1").arg(n)), "Marker", QObject::tr("Go to marker %1").arg(n), "", [=] { recall(n); });
  r.add("marker.stop", "Marker", T("Stop at this marker"), "", [=] {
    const std::string id = s->globalId.toStdString();
    if (s->globalKind != "markers") { emit s->message(QObject::tr("Select a marker first")); return; }
    d->edit(QObject::tr("Stop at marker"), [&](json& p) { for (json& k : jx::arr(p, "markers")) if (jx::s(k, "id") == id) { if (jx::b(k, "stop")) k.erase("stop"); else k["stop"] = true; } });
  });
  r.add("section.fromSelection", "Marker", T("Section from selection"), "", [=] {
    double a = s->range.a, b = s->range.b;
    if (!s->range.valid()) { a = s->tm().barQn(s->tm().bar(R->at())); b = s->tm().barQn(s->tm().bar(a) + 8); }
    d->edit(QObject::tr("Add section"), [&](json& p) { json& k = jx::arr(p, "regions"); k.push_back({{"id", newId("reg")}, {"name", "Section " + std::to_string(k.size() + 1)}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}}); });
    s->globals["arranger"] = true;
    emit s->flagsChanged();
  });
  r.add("section.fromMarkers", "Marker", T("Sections from the markers"), "", [=] {
    const TimeMap& m = s->tm();
    std::vector<std::pair<double, std::string>> at;
    for (const json& k : jx::arr(d->p(), "markers")) at.emplace_back(markerQ(k, m), jx::s(k, "name"));
    std::sort(at.begin(), at.end());
    std::vector<std::pair<double, double>> there;  // these stay as they are
    for (const json& k : jx::arr(d->p(), "regions")) if (jx::s(k, "kind") == "SECTION") { const bool q = jx::s(k, "timeBase", "TIME") == "BEATS"; there.emplace_back(q ? jx::d(k, "start") : m.qn(jx::d(k, "start")), q ? jx::d(k, "end") : m.qn(jx::d(k, "end"))); }
    json made = json::array();
    for (size_t i = 0; i < at.size(); ++i) {
      const double a = at[i].first, b = i + 1 < at.size() ? at[i + 1].first : arrange::projectEnd(d->p(), m);
      if (b - a < 1e-3 || std::any_of(there.begin(), there.end(), [&](const auto& x) { return x.first < b - 1e-6 && x.second > a + 1e-6; })) continue;
      made.push_back({{"id", newId("reg")}, {"name", at[i].second}, {"start", a}, {"end", b}, {"timeBase", "BEATS"}, {"kind", "SECTION"}});
    }
    if (made.empty()) { emit s->message(at.empty() ? QObject::tr("There are no markers") : QObject::tr("There is no room between the markers for a new section")); return; }
    d->edit(QObject::tr("Sections from the markers"), [&](json& p) { for (json& k : made) jx::arr(p, "regions").push_back(k); });
    s->globals["arranger"] = true;
    emit s->flagsChanged();
  });
  auto section = [=](double* a, double* b) {
    for (const json& k : jx::arr(d->p(), "regions")) if (jx::q(k, "id") == s->globalId) {
      const bool q = jx::s(k, "timeBase", "TIME") == "BEATS";
      *a = q ? jx::d(k, "start") : s->tm().qn(jx::d(k, "start")); *b = q ? jx::d(k, "end") : s->tm().qn(jx::d(k, "end"));
      return true;
    }
    emit s->message(QObject::tr("Select a section on the arranger track"));
    return false;
  };
  r.add("section.duplicate", "Marker", T("Duplicate section"), "", [=] {
    double a, b;
    if (!section(&a, &b)) return;
    d->edit(QObject::tr("Duplicate section"), [&](json& p) { ops::moveSection(p, s->globalId.toStdString(), b, true); });
  });
  r.add("section.delete", "Marker", T("Delete section and its content"), "", [=] { double a, b; if (section(&a, &b)) d->edit(QObject::tr("Delete section"), [&](json& p) { ops::removeTime(p, a, b); }); });
  r.add("section.moveToCursor", "Marker", T("Move section to cursor"), "", [=] {
    double a, b;
    if (!section(&a, &b)) return;
    const double to = c->cursorQn;
    if (to > a - 1e-6 && to < b + 1e-6) return;
    d->edit(QObject::tr("Move section"), [&](json& p) { ops::moveSection(p, s->globalId.toStdString(), to > b ? to - (b - a) : to, false); });
  });
  r.add("section.color", "Marker", T("Section colour..."), "", [=] {
    double a, b;
    if (!section(&a, &b)) return;
    QColor now;
    for (const json& k : jx::arr(d->p(), "regions")) if (jx::q(k, "id") == s->globalId) now = QColor::fromRgb(jx::argb(k));
    const QColor col = QColorDialog::getColor(now, win(), QObject::tr("Section colour"));
    if (col.isValid()) d->edit(QObject::tr("Section colour"), [&](json& p) { for (json& k : jx::arr(p, "regions")) if (jx::q(k, "id") == s->globalId) k["color"] = jx::toArgb(col.rgb()); });
  });
  r.add("section.colorReset", "Marker", T("Default section colour"), "", [=] { double a, b; if (section(&a, &b)) d->edit(QObject::tr("Section colour"), [&](json& p) { for (json& k : jx::arr(p, "regions")) if (jx::q(k, "id") == s->globalId) k.erase("color"); }); });
  r.add("chords.extract", "Event", T("Extract to chord track"), "", [=] { s->extractChords(); });
  r.add("track.openInstrument", "Track", T("Open the instrument"), "F11", [=] {
    for (const json& t : jx::arr(d->p(), "tracks")) if (c->tracks.contains(jx::q(t, "id"))) if (const std::string fx = mix::instrumentOf(t); !fx.empty()) { emit c->openPlugin(jx::q(t, "id"), QString::fromStdString(fx)); return; }
    emit s->message(QObject::tr("Select a track with an instrument"));
  });
  r.add("time.insert", "Edit", T("Insert time"), "Ctrl+Alt+I", [=] {
    const bool g = s->range.valid();
    const double a = g ? s->range.a : c->cursorQn, l = g ? s->range.b - s->range.a : s->tm().sig(a).barLen();
    d->edit(QObject::tr("Insert time"), [&](json& p) { ops::insertTime(p, a, l); });
  });
  r.add("time.delete", "Edit", T("Delete time"), "Ctrl+Alt+D", [=] { if (!s->range.valid()) { emit s->message(QObject::tr("Select a range first")); return; } const auto g = s->range; s->clearRange(); d->edit(QObject::tr("Delete time"), [&](json& p) { ops::removeTime(p, g.a, g.b); }); });
  r.add("tempo.tap", "Transport", T("Tap tempo"), "", [=] {
    static QList<qint64> taps;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!taps.isEmpty() && now - taps.last() > 2000) taps.clear();
    taps << now;
    if (taps.size() > 8) taps.removeFirst();
    if (taps.size() >= 3) { const double bpm = 60000.0 * (taps.size() - 1) / double(taps.last() - taps.first()); d->edit(QObject::tr("Tap tempo"), [&](json& p) { ops::setTempoAt(p, R->at(), std::round(bpm * 10) / 10); }, "tap"); }
  });
}
}  // namespace tram
