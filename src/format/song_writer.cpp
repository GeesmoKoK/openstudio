// Project JSON -> .song.
//
// There is one path: patch an archive. With an original, that archive is patched, so everything we do not model stays as it
// was and untouched entries keep their bytes. Without one, a small skeleton built here is patched the same way.
// The result is read back and compared with the project; whatever did not survive becomes a warning.
#include "song.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <set>
#include "song_model.h"
#include "ui/arrange/ops.h"

namespace tram::fmt {
namespace {
const QString kForever = "1.7976931348623156386368421785227527018228425601508e+200";

bool same(double a, double b, double rel = 1e-9) { return std::abs(a - b) <= rel * std::max({1.0, std::abs(a), std::abs(b)}); }
QString newUid() { return QUuid::createUuid().toString(QUuid::WithBraces).toUpper(); }
QString fileUrl(const QString& p) { return p.startsWith('/') ? "file://" + p : "file:///" + p; }
QString colorText(qint64 argb) {
  const quint32 v = quint32(argb);
  return QString("%1").arg((v & 0xFF00FF00u) | (v & 0xFF) << 16 | (v >> 16 & 0xFF), 8, 16, QChar('0')).toUpper();
}
// Upserts: leave the text alone when it already means the wanted value.
void num(Xml& x, const char* k, double v, double def = 0) { if (!same(x.num(k, def), v)) x.set(k, v); }
void flag(Xml& x, const char* k, bool v) { if (x.flag(k) != v) x.set(k, QString(v ? "1" : "0")); }
void text(Xml& x, const char* k, const QString& v) { if (x.at(k) != v) x.set(k, v); }

// Puts the wanted nodes in the wanted order; other children keep their place.
void reorder(std::list<Xml>& kids, const std::vector<Xml*>& want) {
  std::vector<Xml*> cur;
  const std::set<Xml*> members(want.begin(), want.end());
  for (auto& k : kids) if (members.count(&k)) cur.push_back(&k);
  if (cur == want || cur.size() != want.size()) return;
  std::list<Xml> taken;
  std::map<Xml*, std::list<Xml>::iterator> at;
  std::vector<std::list<Xml>::iterator> gaps;  // where each member was, as "insert before"
  for (auto it = kids.begin(); it != kids.end();) {
    const auto next = std::next(it);
    if (members.count(&*it)) { at[&*it] = it; taken.splice(taken.end(), kids, it); gaps.push_back(next); }
    it = next;
  }
  // a gap may point at a node that was taken too; walk back to the first one still present
  for (size_t i = gaps.size(); i-- > 0;) if (gaps[i] != kids.end() && at.count(&*gaps[i])) gaps[i] = i + 1 < gaps.size() ? gaps[i + 1] : kids.end();
  for (size_t i = 0; i < want.size(); ++i) kids.splice(gaps[i], taken, at[want[i]]);
}

// The project in the reader's own terms: beats, one take per clip, PARENT resolved.
json normal(const json& project, const Tempo& t, Warnings& warn) {
  json p = ops::flattened(project);
  if (ops::hasParts(project)) warn.add("Audio parts are stored as the events in them");
  for (const char* k : {"tracks", "markers", "regions", "chords", "keyEvents"}) if (!p.contains(k) || !p[k].is_array()) p[k] = json::array();
  if (!p.contains("master") || !p["master"].is_object()) p["master"] = json{{"id", "master"}, {"name", "Main"}, {"kind", "MASTER"}};
  auto beats = [&](json& o, const char* k) { if (jstr(o, "timeBase", "TIME") != "BEATS") o[k] = t.qn(jnum(o, k)); };
  for (const char* k : {"markers", "chords", "keyEvents"}) for (auto& o : p[k]) {
    if (std::string(k) != "markers" && !o.contains("timeBase")) o["timeBase"] = "BEATS";  // model default of chords and keys
    beats(o, "position");
    o["timeBase"] = "BEATS";
  }
  for (auto& o : p["regions"]) { beats(o, "start"); beats(o, "end"); o["timeBase"] = "BEATS"; }
  std::map<std::string, std::string> kind;
  for (const auto& tr : p["tracks"]) kind[jstr(tr, "id")] = jstr(tr, "kind", "AUDIO");
  auto lanes = [&](json& tr) {
    if (tr.contains("automation")) for (auto& a : tr["automation"]) if (a.is_object()) {
      if (jstr(a, "timeBase", "TIME") != "BEATS" && a.contains("points")) for (auto& pt : a["points"]) pt["time"] = t.qn(jnum(pt, "time"));
      a["timeBase"] = "BEATS";
    }
  };
  lanes(p["master"]);
  for (auto& tr : p["tracks"]) {
    lanes(tr);
    if (jstr(jobj(tr, "output"), "kind", "PARENT") == "PARENT") {
      const std::string par = jstr(tr, "parentId"), pk = kind.count(par) ? kind[par] : "";
      if (pk == "GROUP" || pk == "BUS" || pk == "AUX") tr["output"] = {{"kind", "TRACK"}, {"targetTrackId", par}};
      else tr["output"] = {{"kind", "MASTER"}};
    }
    if (!tr.contains("clips") || !tr["clips"].is_array()) tr["clips"] = json::array();
    for (auto& c : tr["clips"]) {
      const double q = clipPosQn(c, t), l = clipLenQn(c, t);
      c["position"] = q;
      c["length"] = l;
      c["timeBase"] = "BEATS";
      const json* a = activeTake(c);
      json take = a ? *a : json::object();
      if (jarr(c, "takes").size() > 1) warn.add("Only the active take of a clip is stored in a .song");
      if (const double g = jnum(take, "gain", 1); g != 1) { c["gain"] = jnum(c, "gain", 1) * g; take["gain"] = 1.0; }
      c["takes"] = json::array({take});
      c["activeTake"] = 0;
    }
  }
  return p;
}

// ---- comparison of what was wanted with what the file now says ----
struct Verify {
  Warnings& warn;
  static bool blank(const std::string& k, const json& v) {
    static const std::map<std::string, json> def{{"volume", 1.0}, {"width", 1.0}, {"trim", 1.0}, {"gain", 1.0}, {"playRate", 1.0}, {"wet", 1.0}, {"level", 1.0}, {"enabled", true},
      {"preservePitch", true}, {"oversample", 1}, {"channels", 2}, {"lane", -1}, {"midiRemapChannel", -1}, {"releaseVelocity", 64}, {"panMode", "BALANCE"}, {"soloMode", "IN_PLACE"},
      {"recMode", "INPUT"}, {"monitor", "AUTO"}, {"automationMode", "READ"}, {"stretchAlgo", "DEFAULT"}, {"channelMode", "NORMAL"}, {"shape", "LINEAR"}, {"kind", "AUDIO"},
      {"velocity", 100}, {"panLaw", "CONST_POWER_3DB"}, {"scale", "major"}, {"sampleRate", 48000}, {"bitDepth", 24}};
    if (const auto it = def.find(k); it != def.end() && !(v.is_number() && it->second.is_number() ? same(v, it->second) : v == it->second)) return false; else if (it != def.end()) return true;
    if (v.is_null() || (v.is_boolean() && !v.get<bool>()) || (v.is_number() && v.get<double>() == 0)) return true;
    if (v.is_string()) return v.get_ref<const std::string&>().empty();
    if (v.is_object()) { if (jstr(v, "kind") == "NONE") return true; for (const auto& [n, x] : v.items()) if (n != "extra" && !blank(n, x)) return false; return true; }
    return v.is_array() && v.empty();
  }
  static bool eq(const json& a, const json& b) {
    if (a.is_number() && b.is_number()) return same(a, b, 1e-6);
    if (a.is_object() && b.is_object()) {
      for (const auto& [k, v] : a.items()) if (k != "extra" && !(b.contains(k) ? eq(v, b[k]) || (blank(k, v) && blank(k, b[k])) : blank(k, v))) return false;
      return true;
    }
    if (a.is_array() && b.is_array()) { if (a.size() != b.size()) return false; for (size_t i = 0; i < a.size(); ++i) if (!eq(a[i], b[i])) return false; return true; }
    return a == b;
  }
  void fields(const QString& what, const json& w, const json& got, const std::set<std::string>& skip) {
    for (const auto& [k, v] : w.items()) {
      if (skip.count(k) || k == "id" || k == "extra") continue;
      const bool there = got.is_object() && got.contains(k);
      if (there ? eq(v, got[k]) || (blank(k, v) && blank(k, got[k])) : blank(k, v)) continue;
      warn.add(what + " setting \"" + QString::fromStdString(k) + "\" cannot be stored in a .song");
    }
  }
  // pairs by id; f(want, got)
  template <class F> void list(const json& w, const json& g, const QString& what, F f) {
    std::map<std::string, const json*> by;
    for (const auto& x : g) by[jstr(x, "id")] = &x;
    for (const auto& x : w) {
      const auto it = by.find(jstr(x, "id"));
      if (it == by.end()) warn.add(what + " \"" + jq(x, "name", jstr(x, "pluginId", jstr(x, "text").c_str()).c_str()) + "\" cannot be stored in a .song");
      else f(x, *it->second);
    }
  }
  void midi(const json& w, const json& g) {
    using Key = std::tuple<int, qint64, qint64, int, bool>;
    auto notes = [](const json& m) {
      std::multiset<Key> s;
      for (const auto& n : jarr(m, "notes")) s.insert({int(jnum(n, "pitch", 60)), qint64(std::llround(jnum(n, "startQn") * 1e5)), qint64(std::llround(jnum(n, "lengthQn") * 1e5)), int(jnum(n, "velocity", 100)), jbool(n, "muted")});
      return s;
    };
    if (notes(w) != notes(g)) warn.add("Notes of \"" + jq(w, "name") + "\" were changed by saving");
    for (const auto& n : jarr(w, "notes")) fields("Note", n, n, {}), fields("Note", n, json::object(), {"pitch", "velocity", "startQn", "lengthQn", "muted", "selected"});
    for (const auto& e : jarr(w, "events")) {
      const std::string k = jstr(e, "kind");
      if (k != "CC" && k != "PITCH_BEND" && k != "CHANNEL_PRESSURE") warn.add("MIDI events of type " + QString::fromStdString(k) + " cannot be stored in a .song");
      else if (jbool(e, "muted")) warn.add("Muted controller events are stored as sounding");
      else if (jnum(e, "channel")) warn.add("The MIDI channel of controller events is not stored in a .song");
    }
  }
  void track(const json& w, const json& g, const json& wp, const json& gp) {
    fields("Track", w, g, {"kind", "clips", "fx", "sends", "automation", "lanes", "height", "icon", "folderCompact", "groupIds", "input", "monitor", "output", "extra"});
    if (!blank("input", jobj(w, "input"))) warn.add("Track inputs are not written");
    if (jstr(g, "kind") != "FOLDER" && jstr(g, "kind") != "VCA" && w.contains("output") && g.contains("output")) fields("Track", {{"output", w.value("output", json())}}, g, {});
    if (jbool(jobj(w, "fx"), "bypass")) warn.add("Bypassing a whole effect chain cannot be stored in a .song");
    list(jarr(jobj(w, "fx"), "slots"), jarr(jobj(g, "fx"), "slots"), "Effect", [&](const json& a, const json& b) {
      fields("Effect", a, b, {"stateBase64", "pluginId", "format", "name", "position", "params", "presetName", "uiOpen", "latencySamples"});
      if (jbool(jobj(jobj(b, "extra"), "song"), "instrument")) {}
      else if (jstr(a, "position", "POST_FADER") == "POST_FADER" ? jstr(b, "position") != "POST_FADER" : jstr(b, "position") == "POST_FADER") warn.add("Effect position changed by saving");
      if (a.contains("stateBase64") && !b.contains("stateBase64")) warn.add("Settings of \"" + jq(a, "name") + "\" could not be stored");
    });
    list(jarr(w, "sends"), jarr(g, "sends"), "Send", [&](const json& a, const json& b) { fields("Send", a, b, {"kind", "point"}); if (jstr(a, "point", "POST_FADER") != jstr(b, "point", "POST_FADER") && jstr(a, "kind") != "MIDI") warn.add("Send position changed by saving"); });
    std::map<std::string, const json*> lanes;
    for (const auto& a : jarr(g, "automation")) lanes[jstr(a, "target")] = &a;
    for (const auto& a : jarr(w, "automation")) if (!jarr(a, "points").empty()) {
      const auto it = lanes.find(jstr(a, "target"));
      if (it == lanes.end() && jarr(a, "points").size() > 1) warn.add("Automation of \"" + jq(a, "target") + "\" cannot be stored in a .song");
      for (const auto& pt : jarr(a, "points")) if (const std::string s = jstr(pt, "shape", "LINEAR"); s != "LINEAR" && s != "SQUARE") warn.add("Automation curves are stored as straight lines");
    }
    list(jarr(w, "clips"), jarr(g, "clips"), "Clip", [&](const json& a, const json& b) {
      fields("Clip", a, b, {"takes", "activeTake", "timeBase", "locked", "groupId", "snapOffset"});
      const json &x = a["takes"][0], &y = b["takes"][0];
      fields("Clip", x, y, {"source", "name", "transientMarkers", "color"});
      const json *mw = midiOf(wp, x), *mg = midiOf(gp, y);
      if (mw && mg) midi(*mw, *mg); else if (mw) warn.add("Notes of \"" + jq(a, "name") + "\" could not be stored");
    });
  }
  void project(const json& w, const json& g) {
    fields("Project", w, g, {"schemaVersion", "tracks", "master", "markers", "regions", "chords", "pool", "midiPool", "root", "view", "transport", "render", "recording", "createdAt",
      "modifiedAt", "appVersion", "timeSelection", "punch", "loop", "tempoMap", "keyEvents", "metadata"});
    fields("Metadata", jobj(w, "metadata").is_object() ? w["metadata"] : json::object(), jobj(g, "metadata"), {});
    const Tempo a(w), b(g);
    for (double q : {1.0, 17.0, 101.0, 1003.0}) if (!same(a.sec(q), b.sec(q), 1e-4)) { warn.add("The tempo map was changed by saving"); break; }
    if (jarr(w, "keyEvents").size() != jarr(g, "keyEvents").size()) warn.add("Key changes were not all stored");
    list(jarr(w, "markers"), jarr(g, "markers"), "Marker", [&](const json& x, const json& y) { fields("Marker", x, y, {"timeBase", "kind", "number", "locked"}); });
    list(jarr(w, "regions"), jarr(g, "regions"), "Range", [&](const json& x, const json& y) { fields("Range", x, y, {"timeBase", "kind", "number"}); });
    list(jarr(w, "chords"), jarr(g, "chords"), "Chord", [&](const json& x, const json& y) { fields("Chord", x, y, {"timeBase", "text", "quality"}); });
    if (jobj(w, "monitor").is_object()) warn.add("The monitor bus cannot be stored in a .song");
    track(w["master"], g["master"], w, g);
    list(w["tracks"], g["tracks"], "Track", [&](const json& x, const json& y) { track(x, y, w, g); });
  }
};

struct Writer {
  SongModel& m;
  json base;     // what the archive said before
  json want;     // normal() of the project
  Tempo t, bt;
  Warnings warn;
  bool canDelete;
  QString newDocPath;                 // set when the session moves to another place
  bool tempoChanged = false;
  std::map<std::string, const json*> bTracks, bClips;
  std::set<std::string> wTracks, wClips;
  std::map<std::string, json> written;      // pool id -> MIDI content already stored under it
  std::map<std::string, Xml*> poolNode;     // want pool/midi id -> node, for this save
  std::set<Xml*> usedPool;

  Writer(SongModel& model, const json& project, bool canDelete, const QString& path)
      : m(model), base(model.project), t(project), bt(base), canDelete(canDelete), newDocPath(path) {
    want = normal(project, t, warn);
    const json &a = jarr(jobj(want, "tempoMap"), "tempi"), &b = jarr(jobj(base, "tempoMap"), "tempi");
    tempoChanged = a.size() != b.size();
    for (size_t i = 0; !tempoChanged && i < a.size(); ++i)
      tempoChanged = !same(jnum(a[i], "qn"), jnum(b[i], "qn")) || !same(jnum(a[i], "bpm", 120), jnum(b[i], "bpm", 120)) || (jstr(a[i], "shape", "STEP") == "STEP") != (jstr(b[i], "shape", "STEP") == "STEP");
    index(base["master"], true);
    for (const auto& x : base["tracks"]) index(x, true);
    for (const auto& x : want["tracks"]) index(x, false);
    for (const auto& [id, n] : m.node) if (id.find(':') == std::string::npos || id.starts_with("mid_")) m.assigned[n] = id;
    for (const auto& x : base["tracks"]) if (Xml* c = m.at("ch:" + jstr(x, "id")); c && !m.at(jstr(x, "id"))) m.assigned[c] = jstr(x, "id");
  }
  void index(const json& tr, bool b) {
    if (b) bTracks[jstr(tr, "id")] = &tr; else wTracks.insert(jstr(tr, "id"));
    for (const auto& c : jarr(tr, "clips")) if (b) bClips[jstr(c, "id")] = &c; else wClips.insert(jstr(c, "id"));
  }
  Xml& bind(Xml& n, const std::string& id) { m.node[id] = &n; m.assigned[&n] = id; return n; }
  void erase(Xml& parent, Xml* n) {
    n->walk([&](Xml& k) {  // a freed address may be reused by the next new element
      if (const auto it = m.assigned.find(&k); it != m.assigned.end()) { m.node.erase(it->second); m.assigned.erase(it); }
    });
    parent.remove(n);
  }
  Xml* parentOf(Xml& root, const Xml* n) {
    for (auto& k : root.kids) { if (&k == n) return &root; if (Xml* p = parentOf(k, n)) return p; }
    return nullptr;
  }
  void removeFrom(const QString& doc, const std::string& key) {
    Xml *n = m.at(key), *d = m.doc(doc);
    if (n && d) if (Xml* p = parentOf(*d, n)) erase(*p, n);
    m.node.erase(key);
  }
  Xml& root() { Xml* r = m.doc(kSong)->byId("Root"); return r ? *r : *m.doc(kSong)->child("Attributes"); }
  Xml& docFor(const QString& name, const QString& tag) { Xml& d = m.docs[name]; if (d.tag.isEmpty()) d.tag = tag; return d; }
  QString freshEntry(const QString& dir, const QString& name, const QString& ext) {
    QString e = dir + name + ext;
    auto taken = [&](const QString& x) { return std::any_of(m.zip.entries.begin(), m.zip.entries.end(), [&](const ZipEntry& z) { return z.name.compare(x, Qt::CaseInsensitive) == 0; }); };
    for (int i = 2; taken(e); ++i) e = dir + name + " (" + QString::number(i) + ")" + ext;
    return e;
  }
  void color(Xml& x, const json& w, const json* b) {
    const json c = w.value("color", json()), o = b ? b->value("color", json()) : json();
    if (c.is_number() && c != o) x.set("color", colorText(c.get<qint64>()));
    else if (c.is_null() && !o.is_null()) x.drop("color");
  }

  // ---- project level ----
  void meta() {
    Xml& d = docFor(kMeta, "MetaInformation");
    auto put = [&](const char* id, const QString& v) {
      for (auto& k : d.kids) if (k.at("id") == id) { text(k, "value", v); return; }
      if (!v.isEmpty()) d.add("Attribute", {{"id", id}, {"value", v}});
    };
    if (want.value("name", "") != base.value("name", "") || !m.zip.find(kMeta)) put("Document:Title", jq(want, "name"));
    const std::pair<const char*, const char*> f[] = {{"Media:Title", "title"}, {"Media:Artist", "artist"}, {"Media:Album", "album"}, {"Media:Genre", "genre"},
      {"Media:Year", "year"}, {"Media:Songwriter", "composer"}, {"Media:Copyright", "copyright"}};
    for (const auto& [id, k] : f) if (jstr(jobj(want, "metadata"), k) != jstr(jobj(base, "metadata"), k)) put(id, jq(jobj(want, "metadata"), k));
    if (const int sr = int(jnum(want, "sampleRate", 48000)); sr != int(jnum(base, "sampleRate"))) {
      put("Media:SampleRate", QString::number(sr));
      if (Xml* c = root().byId("timeContext")) c->set("sampleRate", QString::number(sr));
    }
    if (const int bd = int(jnum(want, "bitDepth", 24)); bd != int(jnum(base, "bitDepth"))) put("Media:BitDepth", QString::number(bd));
    if (tempoChanged) put("Media:Tempo", numText(t.bpm(0)));
    if (jstr(want, "notes") != jstr(base, "notes")) m.zip.put(kNotes, QByteArray::fromStdString(jstr(want, "notes")));
    const json& l = jobj(want, "loop");
    if (l.is_object()) {
      auto sec = [&](const char* k) { return jstr(l, "timeBase", "TIME") == "BEATS" ? t.sec(jnum(l, k)) : jnum(l, k); };
      if (sec("end") > sec("start")) {
        Xml& tr = docFor(kTransport, "TransportDevice");
        num(tr, "loopStart", sec("start"));
        num(tr, "loopEnd", sec("end"));
        flag(tr, "loopActive", jbool(l, "enabled", true));
      }
    } else if (jobj(base, "loop").is_object() && jbool(base["loop"], "enabled")) flag(docFor(kTransport, "TransportDevice"), "loopActive", false);
  }

  // Replaces the children of `map` that lie on the timeline; scratch pad entries stay behind them.
  template <class Is> void timeline(Xml& map, Is is, std::list<Xml> fresh) {
    auto pos = map.kids.begin();
    while (pos != map.kids.end() && !is(*pos)) ++pos;
    for (auto it = pos; it != map.kids.end();) if (is(*it) && it->num("start") < kScratchQn) { if (it == pos) ++pos; it = map.kids.erase(it); } else ++it;
    map.kids.splice(pos, fresh);
  }
  void time() {
    Xml& ctx = root().ensure("Attributes", "timeContext");
    if (tempoChanged) {
      Xml& tm = ctx.ensure("TempoMap", "tempoMap");
      std::list<Xml> segs, pts;
      const json& tempi = jarr(jobj(want, "tempoMap"), "tempi");
      double scratch = 0;
      for (auto& k : tm.kids) if (k.tag == "TempoMapSegment" && k.num("start") >= kScratchQn && !scratch) scratch = k.num("start");
      for (size_t i = 0; i < std::max<size_t>(1, tempi.size()); ++i) {
        const double q = i ? jnum(tempi[i], "qn") : 0, bpm = tempi.empty() ? 120 : std::clamp(jnum(tempi[i], "bpm", 120), 1.0, 10000.0);
        const bool ramp = !tempi.empty() && i + 1 < tempi.size() && jstr(tempi[i], "shape", "STEP") != "STEP";
        const QString end = i + 1 < tempi.size() ? numText(jnum(tempi[i + 1], "qn")) : scratch ? numText(scratch) : kForever;
        Xml& s = segs.emplace_back();
        s.tag = "TempoMapSegment";
        s.attrs = {{"curveType", ramp ? "1" : "0"}, {"start", numText(q)}, {"end", end}, {"tempo", numText(60 / bpm)}};
        Xml& e = pts.emplace_back();
        e.tag = "EnvelopePoint";
        if (q) e.set("start", q);
        e.set("value", std::clamp((bpm - 10) / 390, 0.0, 1.0));
      }
      timeline(tm, [](const Xml& x) { return x.tag == "TempoMapSegment"; }, std::move(segs));
      // The program keeps its tempo curve here as well, on the scale (bpm - 10) / 390.
      if (Xml* env = tm.byId("envelope")) timeline(*env, [](const Xml& x) { return x.tag == "EnvelopePoint"; }, std::move(pts));
    }
    if (jarr(jobj(want, "tempoMap"), "timeSigs") != jarr(jobj(base, "tempoMap"), "timeSigs")) {
      std::list<Xml> segs;
      for (const auto& s : jarr(want["tempoMap"], "timeSigs")) {
        Xml& x = segs.emplace_back();
        x.tag = "TimeSignatureMapSegment";
        x.attrs = {{"start", numText(t.barToQn(int(jnum(s, "bar"))))}, {"numerator", numText(jnum(s, "num", 4))}, {"denominator", numText(jnum(s, "den", 4))}};
      }
      timeline(ctx.ensure("TimeSignatureMap", "timeSignatureMap"), [](const Xml& x) { return x.tag == "TimeSignatureMapSegment"; }, std::move(segs));
    }
    if (!Verify::eq(want["keyEvents"], base["keyEvents"]) || want["keyEvents"].size() != base["keyEvents"].size()) {
      std::list<Xml> segs;
      for (const auto& k : want["keyEvents"]) {
        const bool minor = jstr(k, "scale", "major") != "major";
        int f = ((int(jnum(k, "root")) * 7) % 12 + 12) % 12;  // tonic as steps on the circle of fifths
        if (minor) f -= 3;
        if (f > 6) f -= 12;
        Xml& x = segs.emplace_back();
        x.tag = "Attributes";
        x.attrs = {{"root", QString::number(f)}, {"scale", jq(k, "scale", "major")}, {"start", numText(jnum(k, "position"))}, {"anchor", segs.size() == 1 ? "1" : "0"}};
      }
      if (segs.empty()) { Xml& x = segs.emplace_back(); x.tag = "Attributes"; x.attrs = {{"root", "0"}, {"scale", ""}, {"start", "0"}, {"anchor", "1"}}; }
      timeline(ctx.ensure("KeySignatureMap", "keySignatureMap"), [](const Xml&) { return true; }, std::move(segs));
    }
  }

  // Markers, sections, chords: lists of simple elements on a global track.
  template <class F> void globals(const char* key, const QString& trackTag, const QString& tag, F fill) {
    Xml& list = *m.tracksList();
    std::map<std::string, const json*> old;
    for (const auto& x : base[key]) old[jstr(x, "id")] = &x;
    std::set<std::string> alive;
    for (const auto& w : want[key]) {
      const std::string id = jstr(w, "id");
      alive.insert(id);
      Xml* n = old.count(id) ? m.at(id) : nullptr;
      const json* b = n ? old[id] : nullptr;
      if (b && Verify::eq(w, *b) && Verify::eq(*b, w)) continue;
      Xml *tr = list.child(trackTag), *into = nullptr;
      if (!n) {
        if (!tr) { list.kids.emplace_front(); tr = &list.kids.front(); tr->tag = trackTag; tr->attrs = {{"version", "1"}, {"timeFormat", "2"}}; }
        into = tr->byId("Events") ? tr->byId("Events") : tr;
        n = &into->add(tag, {{"timeFormat", "2"}});
      }
      if (!fill(*n, w, b)) { if (into) into->remove(n); continue; }
      color(*n, w, b);
      if (into) bind(*n, id);
    }
    if (canDelete) for (const auto& [id, b] : old) if (!alive.count(id)) removeFrom(kSong, id);
  }
  static void start(Xml& n, double q) { if (!same(n.num("start"), q)) { if (q) n.set("start", q); else n.drop("start"); } }

  void globalTracks() {
    globals("markers", "MarkerTrack", "MarkerEvent", [&](Xml& n, const json& w, const json*) {
      if (!n.has("markerType")) n.set("markerType", QString("0"));
      start(n, jnum(w, "position"));
      text(n, "name", jq(w, "name"));
      return true;
    });
    globals("regions", "ArrangerTrack", "ArrangerEvent", [&](Xml& n, const json& w, const json*) {
      start(n, jnum(w, "start"));
      num(n, "length", jnum(w, "end") - jnum(w, "start"));
      text(n, "name", jq(w, "name"));
      return true;
    });
    globals("chords", "ChordTrack", "ChordEvent", [&](Xml& n, const json& w, const json* b) {
      start(n, jnum(w, "position"));
      if (b && w.value("root", json()) == b->value("root", json()) && w.value("quality", json()) == b->value("quality", json())) return true;
      static const std::map<std::string, std::pair<const char*, int>> q{{"maj", {"0,4,7", 0}}, {"", {"0,4,7", 0}}, {"m", {"0,3,7", 1}}, {"min", {"0,3,7", 1}}, {"5", {"0,7", 0}}, {"dim", {"0,3,6", 1}},
        {"aug", {"0,4,8", 0}}, {"sus4", {"0,5,7", 5}}, {"sus2", {"0,2,7", 4}}, {"7", {"0,4,7,10", 0}}, {"maj7", {"0,4,7,11", 0}}, {"m7", {"0,3,7,10", 1}}, {"mMaj7", {"0,3,7,11", 1}},
        {"dim7", {"0,3,6,9", 1}}, {"m7b5", {"0,3,6,10", 1}}, {"6", {"0,4,7,9", 0}}, {"m6", {"0,3,7,9", 1}}, {"add9", {"0,2,4,7", 0}}, {"9", {"0,2,4,7,10", 0}}, {"m9", {"0,2,3,7,10", 1}}};
      const auto it = q.find(jstr(w, "quality", "maj"));
      if (it == q.end() || !w.contains("root") || !w["root"].is_number()) return false;
      const QStringList on = QString(it->second.first).split(',');
      QStringList slots_;
      for (int i = 0; i < 12; ++i) slots_ << (on.contains(QString::number(i)) ? "FF" : "0");
      int f = ((int(jnum(w, "root")) * 7) % 12 + 12) % 12;
      if (f > 6) f -= 12;
      if (!n.has("length")) n.set("length", 4.0);
      Xml& c = n.ensure("Attributes", "chord");
      c.set("root", QString::number(f));
      c.set("intervals", slots_.join(' '));
      c.set("type", QString::number(it->second.second));
      return true;
    });
    // session start/end markers
    Xml* mt = m.tracksList()->child("MarkerTrack");
    const json &wl = jobj(jobj(want, "extra"), "song"), &bl = base["extra"]["song"];
    if (mt) for (auto& e : mt->kids) {
      if (e.at("markerType") == u"2" && wl.contains("startQn") && wl["startQn"] != bl.value("startQn", json())) start(e, jnum(wl, "startQn"));
      if (e.at("markerType") == u"3" && wl.contains("endQn") && wl["endQn"] != bl.value("endQn", json())) start(e, jnum(wl, "endQn"));
    }
  }

  // ---- media ----
  Xml& mediaFolder(const QString& name) {
    Xml& f = docFor(kPool, "MediaPool").ensure("Attributes", "rootFolder");
    for (auto& k : f.kids) if (k.tag == "MediaFolder" && k.at("name") == name) return k;
    return f.add("MediaFolder", {{"name", name}});
  }
  Xml* audioNode(const std::string& id) {
    if (const auto it = poolNode.find(id); it != poolNode.end()) return it->second;
    const json* w = nullptr;
    for (const auto& s : jarr(jobj(want, "pool"), "sources")) if (jstr(s, "id") == id) w = &s;
    if (!w) return poolNode[id] = nullptr;
    const json* b = nullptr;
    for (const auto& s : base["pool"]["sources"]) if (jstr(s, "id") == id) b = &s;
    Xml* n = b ? m.at(id) : nullptr;
    const QString path = mediaPath(want, *w);
    if (!n) {
      n = &bind(mediaFolder("Audio").add("AudioClip", {{"mediaID", newUid()}, {"useCount", "0"}}), id);
      n->add("Url", {{"x:id", "path"}, {"type", "1"}, {"url", fileUrl(path)}});
      Xml& f = n->add("Attributes", {{"x:id", "format"}});
      f.set("frameCount", jnum(*w, "lengthFrames"));
      f.set("sampleRate", jnum(*w, "sampleRate"));
      f.set("numChannels", jnum(*w, "channels"));
      f.set("bitDepth", jnum(*w, "bitDepth"));
    } else {
      const bool moved = path != jq(*b, "path");
      const bool relink = !newDocPath.isEmpty() && !jbool(jobj(*b, "extra"), "missing") && jq(*b, "path") != jq(*b, "originalPath");
      Xml* u = n->byId("path") ? n->byId("path") : n->child("Url");
      if (u && (moved || relink)) u->set("url", fileUrl(path));
    }
    return poolNode[id] = n;
  }

  static int laneOf(const json& e) {
    const std::string k = jstr(e, "kind");
    return k == "CC" ? int(jnum(e, "data1")) : k == "PITCH_BEND" ? 128 : k == "CHANNEL_PRESSURE" ? 129 : -1;
  }
  static int laneValue(int cc, double v) { return cc == 128 ? int(std::clamp(std::round((v - 0.5) * 16384), -8192.0, 8191.0)) : int(std::round(v * 127)); }
  static Ubj point(double q, double v) { Ubj o = Ubj::object(); if (q) o.set("start", Ubj::real(q)); o.set("value", Ubj::real(v)); return o; }

  bool patchNotes(Ubj& u, const json& w, const std::string& id) {
    if (!u.get("events")) u.set("events", Ubj::array());
    Ubj& ev = *u.get("events");
    std::map<std::string, const json*> byId;
    std::multimap<std::pair<int, qint64>, const json*> byPlace;
    for (const auto& n : jarr(w, "notes")) byId[jstr(n, "id")] = &n;
    if (byId.size() != jarr(w, "notes").size()) { byId.clear(); int i = 0; for (const auto& n : jarr(w, "notes")) byId["\x01" + std::to_string(i++)] = &n; }  // ids missing or repeated
    bool changed = false;
    qint64 maxId = 0;
    std::vector<std::pair<size_t, const json*>> match;
    std::vector<size_t> loose;
    QSet<qint64> seen;
    for (size_t i = 0; i < ev.items.size(); ++i) {  // same numbering as the reader
      const Ubj& e = ev.items[i].value;
      if (!e.get("pitch")) continue;
      qint64 nid = qint64(e.num("noteId", 0));
      maxId = std::max(maxId, nid);
      if (nid <= 0 || seen.contains(nid)) nid = -1 - qint64(i);
      seen << nid;
      const auto it = byId.find(id + ":" + std::to_string(nid));
      if (it == byId.end()) { loose.push_back(i); continue; }
      match.push_back({i, it->second});
      byId.erase(it);
    }
    auto place = [](int pitch, double q) { return std::pair{pitch, qint64(std::llround(q * 1e6))}; };
    for (const auto& [k, n] : byId) byPlace.insert({place(int(jnum(*n, "pitch", 60)), jnum(*n, "startQn")), n});
    std::set<size_t> drop;
    for (size_t i : loose) {
      const Ubj& e = ev.items[i].value;
      const auto it = byPlace.find(place(int(e.num("pitch", 60)), e.num("start", 0)));
      if (it != byPlace.end()) { match.push_back({i, it->second}); byPlace.erase(it); } else if (canDelete) drop.insert(i);
    }
    auto fill = [&](Ubj& e, const json& n) {
      const double q = jnum(n, "startQn"), l = jnum(n, "lengthQn", 0.25);
      const int p = int(std::clamp(jnum(n, "pitch", 60), 0.0, 127.0)), v = int(std::clamp(jnum(n, "velocity", 100), 1.0, 127.0));
      if (int(e.num("pitch", -1)) != p) e.set("pitch", Ubj::integer(p)), changed = true;
      if (!same(e.num("start", 0), q)) { if (q) e.set("start", Ubj::real(q)); else e.erase("start"); changed = true; }
      if (!same(std::max(0.0, e.num("length", 0.25)), l)) e.set("length", Ubj::real(l)), changed = true;
      if (int(std::clamp(std::round(e.num("velocity", 0.8) * 127), 1.0, 127.0)) != v) e.set("velocity", Ubj::real(v / 127.0)), changed = true;
      if ((e.num("mute", 0) != 0) != jbool(n, "muted")) { if (jbool(n, "muted")) e.set("mute", Ubj::integer(1)); else e.erase("mute"); changed = true; }
    };
    for (auto& [i, n] : match) fill(ev.items[i].value, *n);
    for (auto it = drop.rbegin(); it != drop.rend(); ++it) ev.items.erase(ev.items.begin() + qsizetype(*it)), changed = true;
    for (const auto& [k, n] : byPlace) {
      Ubj e = Ubj::object();
      e.set("pitch", Ubj::integer(60));
      e.set("noteId", Ubj::integer(++maxId));
      e.set("velocity", Ubj::real(jnum(*n, "velocity", 100) / 127));
      e.set("length", Ubj::real(0.25));
      fill(e, *n);
      ev.push(std::move(e));
      changed = true;
    }
    if (changed) std::stable_sort(ev.items.begin(), ev.items.end(), [](const auto& a, const auto& b) { return a.value.num("start", 0) < b.value.num("start", 0); });
    return changed;
  }

  bool patchLanes(Ubj& u, const json& w) {
    struct P { double q; int v; bool hold; };
    std::map<int, std::vector<P>> lanes;
    for (const auto& e : jarr(w, "events")) if (const int cc = laneOf(e); cc >= 0) lanes[cc].push_back({jnum(e, "positionQn"), int(jnum(e, "value")), jstr(e, "shape", "SQUARE") == "SQUARE"});
    if (lanes.empty() && !u.get("envelopes")) return false;
    if (!u.get("envelopes")) u.set("envelopes", Ubj::array());
    Ubj& envs = *u.get("envelopes");
    bool changed = false;
    auto rebuild = [&](Ubj& ev, int cc, std::vector<P>& ps) {
      std::map<std::pair<qint64, int>, double> raw;
      auto key = [](double q, int v) { return std::pair{qint64(std::llround(q * 1e7)), v}; };
      bool equal = ps.size() == ev.items.size();
      for (size_t i = 0; i < ev.items.size(); ++i) {
        const double q = ev.items[i].value.num("start", 0), v = std::clamp(ev.items[i].value.num("value", 0), 0.0, 1.0);
        raw[key(q, laneValue(cc, v))] = v;
        equal = equal && same(ps[i].q, q) && ps[i].v == laneValue(cc, v);
      }
      if (equal) return;
      changed = true;
      std::stable_sort(ps.begin(), ps.end(), [](const P& a, const P& b) { return a.q < b.q; });
      ev = Ubj::array();
      double last = 0;
      for (size_t i = 0; i < ps.size(); ++i) {
        const auto it = raw.find(key(ps[i].q, ps[i].v));
        const double v = it != raw.end() ? it->second : cc == 128 ? ps[i].v / 16384.0 + 0.5 : ps[i].v / 127.0;
        // the file joins points with lines; a step is two points at one time
        if (i && ps[i - 1].hold && ps[i].q > ps[i - 1].q && !same(v, last)) ev.push(point(ps[i].q, last));
        ev.push(point(ps[i].q, v));
        last = v;
      }
    };
    for (auto& it : envs.items) {
      const Ubj* ident = it.value.get("identity");
      if (!ident || !ident->str.startsWith("Control/")) continue;
      bool ok = false;
      const int cc = ident->str.mid(8).toInt(&ok);
      if (!ok || cc < 0 || cc > 129) continue;
      if (!it.value.get("events")) it.value.set("events", Ubj::array());
      if (lanes.count(cc) || canDelete) rebuild(*it.value.get("events"), cc, lanes[cc]);
      lanes.erase(cc);
    }
    for (auto& [cc, ps] : lanes) {
      if (ps.empty()) continue;
      Ubj e = Ubj::object();
      e.set("identity", Ubj::string("Control/" + QByteArray::number(cc)));
      if (cc == 128) e.set("bipolar", Ubj::integer(1));
      e.set("events", Ubj::array());
      rebuild(*e.get("events"), cc, ps);
      envs.push(std::move(e));
    }
    return changed;
  }

  // Pool clip holding this MIDI content. Clips that share an id but not the content get their own.
  Xml* midiNode(const json& w, const QString& clipName, const QString& trackName) {
    const std::string id = jstr(w, "id");
    json content{{"n", jarr(w, "notes")}, {"e", jarr(w, "events")}};
    Xml* n = nullptr;
    const auto done = written.find(id);
    if (done != written.end() && done->second == content) return poolNode[id];
    const bool diverged = done != written.end();
    if (!diverged && !id.empty()) { n = m.at(id); if (n && n->tag != "MusicClip") n = nullptr; }
    QString entry;
    if (n) if (Xml* u = n->byId("dataPath")) entry = mediaEntry(m.zip, u->at("url"));
    Ubj u = Ubj::object();
    bool changed = !n;
    if (!entry.isEmpty()) {
      try { u = Ubj::parse(*m.zip.find(entry)); }
      catch (const FormatError&) {
        if (jarr(w, "notes").empty() && jarr(w, "events").empty()) { written[id] = content; return poolNode[id] = n; }  // damaged and untouched: keep it
      }
    }
    if (!u.get("timeFormat")) u.set("timeFormat", Ubj::integer(2));
    const std::string key = n ? id : std::string();
    changed |= patchNotes(u, w, key);
    changed |= patchLanes(u, w);
    if (!n) {
      const QString name = safeName(clipName.isEmpty() ? trackName : clipName, "Part"), folder = safeName(trackName, "Track");
      n = &mediaFolder("Music").add("MusicClip", {{"mediaID", newUid()}, {"name", clipName}, {"useCount", "0"}});
      if (!diverged && !id.empty() && !m.at(id)) bind(*n, id);
    }
    if (entry.isEmpty() && (changed || !n->byId("dataPath"))) {
      entry = freshEntry("Performances/" + safeName(trackName, "Track") + "/", safeName(clipName.isEmpty() ? trackName : clipName, "Part"), ".musicx");
      Xml& p = n->ensure("Url", "dataPath");
      p.set("type", QString("1"));
      p.set("url", "media:///" + entry);
      changed = true;
    }
    if (changed) m.zip.put(entry, u.encode());
    if (!diverged) { written[id] = content; poolNode[id] = n; }
    return n;
  }

  // ---- clips ----
  void clip(Xml& list, const json& c, const json& tr) {
    const std::string id = jstr(c, "id");
    const json& take = c["takes"][0];
    const json& src = jobj(take, "source");
    const std::string kind = jstr(src, "kind", "EMPTY");
    const auto bi = bClips.find(id);
    const json* b = bi == bClips.end() ? nullptr : bi->second;
    Xml* n = b ? m.at(id) : nullptr;
    const json* mid = midiOf(want, take);
    Xml* pool = kind == "AUDIO" ? audioNode(jstr(src, "mediaId")) : mid ? midiNode(*mid, jq(c, "name"), jq(tr, "name")) : nullptr;
    if (!n && !pool) return;  // the check afterwards reports it
    if (!n) { n = &list.add(kind == "MIDI" ? "MusicPart" : "AudioEvent"); bind(*n, id); }
    else if (Xml* old = parentOf(*m.doc(kSong), n); old != &list)
      for (auto it = old->kids.begin(); it != old->kids.end(); ++it) if (&*it == n) { list.kids.splice(list.kids.end(), old->kids, it); break; }
    const bool fresh = !b;
    if (pool) { usedPool.insert(pool); text(*n, "clipID", pool->at("mediaID")); }
    const double q = jnum(c, "position"), len = jnum(c, "length"), t0 = t.sec(q);
    if (fresh) n->set("timeFormat", QString(kind == "MIDI" ? "2" : "0"));
    start(*n, q);
    text(*n, "name", jq(c, "name"));
    if (n->flag("mute") != jbool(c, "mute")) flag(*n, "mute", jbool(c, "mute"));
    color(*n, c, b);
    const double off = jnum(take, "startOffset");
    if (n->tag == "MusicPart") {
      num(*n, "length", len, -1);
      num(*n, "offset", off);
      num(*n, "transpose", jnum(take, "pitchSemis"));
      num(*n, "velocity", jnum(take, "velocityOffset"));
      return;
    }
    const bool secs = n->at("timeFormat") == u"0";
    auto toFile = [&](double s) { return secs ? s : t.qn(t0 + s) - q; };
    const double end = t.sec(q + len);
    num(*n, "length", secs ? end - t0 : len, -1);
    num(*n, "offset", off ? toFile(off) : 0);
    num(*n, "speed", jnum(take, "playRate", 1), 1);
    if (const double st = jnum(take, "pitchSemis"); !same(n->num("transpose") + n->num("tune") / 100, st)) { n->set("transpose", std::round(st)); n->set("tune", (st - std::round(st)) * 100); }
    Xml* v = n->byId("volumeCurve");
    const double g = jnum(c, "gain", 1), fi = jnum(jobj(c, "fadeIn"), "length"), fo = jnum(jobj(c, "fadeOut"), "length");
    if (!v && !n->has("gain") && !n->has("fadeIn") && !n->has("fadeOut") && g == 1 && !fi && !fo) return;
    if (!v) { v = &n->add("Attributes", {{"x:id", "volumeCurve"}}); if (n->has("gain")) v->set("level", n->at("gain")); }
    num(*v, "level", g, 1);
    const double fof = secs ? fo : q + len - t.qn(end - fo);
    if (fi || v->num("fadeIn.length") || n->num("fadeIn")) { num(*v, "fadeIn.length", toFile(fi)); n->drop("fadeIn"); }
    if (fo || v->num("fadeOut.length") || n->num("fadeOut")) { num(*v, "fadeOut.length", fof); n->drop("fadeOut"); }
  }

  void clips(Xml& tr, const json& w, const json* b) {
    const json &lanes = jarr(w, "lanes"), &old = b ? jarr(*b, "lanes") : jarr(w, "none");
    Xml* layers = tr.byId("Layers");
    std::vector<Xml*> laneList;
    if (!lanes.empty()) {
      if (!layers) layers = &tr.add("List", {{"x:id", "Layers"}});
      int next = 0;
      for (auto& l : layers->kids) next = std::max(next, int(l.num("id")) + 1);
      int active = -1, sounding = 0;
      for (size_t i = 0; i < lanes.size(); ++i) {
        const std::string id = jstr(lanes[i], "id", ("lan_" + jstr(w, "id") + "_" + std::to_string(i)).c_str());
        Xml* l = m.at(id);
        if (!l) l = &bind(layers->add("Attributes", {{"id", QString::number(next++)}, {"layerName", jq(lanes[i], "name")}}), id);
        text(*l, "layerName", jq(lanes[i], "name"));
        if (!jbool(lanes[i], "muted") && !sounding++) active = int(l->num("id"));
        laneList.push_back(&l->ensure("List", "Events"));
      }
      if (sounding > 1) warn.add("Only one layer of a track can sound in a .song; the first one was chosen");
      if (sounding && tr.byId("Events") && jarr(w, "clips").size()) warn.add("A track with both clips and a sounding layer plays only the clips in a .song");
      if (active >= 0) { Xml& holder = layers->has("activeLayer") ? *layers : tr; if (int(holder.num("activeLayer", 0)) != active || !holder.has("activeLayer")) if (active || holder.has("activeLayer")) holder.set("activeLayer", QString::number(active)); }
    }
    for (const auto& c : w["clips"]) {
      const int lane = int(jnum(c, "lane", -1));
      Xml& list = lane >= 0 && lane < int(laneList.size()) ? *laneList[size_t(lane)] : tr.ensure("List", "Events");
      clip(list, c, w);
    }
    if (canDelete && layers) for (const auto& o : old) {
      const std::string id = jstr(o, "id");
      if (std::none_of(lanes.begin(), lanes.end(), [&](const json& l) { return jstr(l, "id") == id; })) if (Xml* l = m.at(id)) erase(*layers, l);
    }
  }

  // ---- mixer ----
  Xml& channelBox(const QString& doc, const QString& rootTag, const QString& group) {
    Xml& box = docFor(doc, rootTag).ensure("Attributes", "channels");
    if (!box.has("name")) { box.set("name", QString("Channels")); box.set("flags", QString("1")); }
    for (auto& g : box.kids) if (g.tag == "ChannelGroup" && g.at("name") == group) return g;
    return box.add("ChannelGroup", {{"name", group}, {"flags", "1"}});
  }
  Xml& newChannel(const QString& tag, const QString& group, const QString& uid, const QString& label) {
    Xml& g = channelBox(kMixer, "AudioMixer", group);
    Xml& c = g.add(tag, {{"gain", "1"}, {"pan", "0.5"}, {"name", QString("Channel%1").arg(g.kids.size() + 1, 2, 10, QChar('0'))}, {"label", label}, {"mute", "0"}, {"solo", "0"}, {"soloSafe", "0"}});
    if (tag != "AudioVCAChannel") c.add("SpeakerSetup", {{"x:id", "speakerType"}, {"type", "Stereo"}});
    c.add("UID", {{"x:id", "uniqueID"}, {"uid", uid}});
    c.add("Attributes", {{"x:id", "Automation"}, {"mode", "1"}});
    return c;
  }
  static Xml& connect(Xml& holder, const QString& xid, const QString& object, const QString& friendly) {
    Xml& c = holder.ensure("Connection", xid);
    if (c.at("objectID") != object) { c.set("objectID", object); c.set("friendlyName", friendly); }
    return c;
  }

  void presets(Xml& rack) { if (!rack.byId("Presets")) rack.add("Attributes", {{"x:id", "Presets"}, {"pname", "default"}, {"dirty", "0"}}); }
  // New slots go before the rack's closing Presets element.
  Xml& slotIn(Xml& rack, const QString& name) {
    presets(rack);
    auto it = rack.kids.begin();
    while (it != rack.kids.end() && it->at("x:id") != u"Presets") ++it;
    Xml& s = *rack.kids.emplace(it);
    s.tag = "Attributes";
    s.set("name", name);
    return s;
  }

  // Fills a new insert or instrument slot. False if the format has no place for this kind of effect.
  static bool storable(const json& f) { return jstr(f, "pluginId").starts_with("vst3:") && jstr(f, "pluginId").size() == 37; }
  void device(Xml& s, const json& f, const QString& category) {
    const QString hex = jq(f, "pluginId").mid(5).toUpper(), name = jq(f, "name", "Effect");
    const QString cid = '{' + hex.left(8) + '-' + hex.mid(8, 4) + '-' + hex.mid(12, 4) + '-' + hex.mid(16, 4) + '-' + hex.mid(20) + '}';
    s.add("UID", {{"x:id", "uniqueID"}, {"uid", newUid()}});
    s.add("UID", {{"x:id", "deviceClassID"}, {"uid", cid}});
    s.add("Attributes", {{"x:id", "deviceData"}, {"name", name}}).add("UID", {{"x:id", "uniqueID"}, {"uid", newUid()}});
    s.add("Attributes", {{"x:id", "ghostData"}, {"presetType", "vstpreset"}})
        .add("Attributes", {{"x:id", "classInfo"}, {"classID", cid}, {"name", name}, {"category", category}, {"subCategory", "VST3"}});
    s.add("Attributes", {{"x:id", "Presets"}, {"pname", "default"}, {"dirty", "1"}});
  }
  void fxState(Xml& s, const json& f, const json* b, const QString& dir, int number) {
    flag(s, "bypass", jbool(f, "bypass"));
    flag(s, "disabled", !jbool(f, "enabled", true));
    const std::string state = jstr(f, "stateBase64");
    if (state.empty() || (b && state == jstr(*b, "stateBase64"))) return;
    const QByteArray data = toVstPreset(QByteArray::fromBase64(QByteArray::fromStdString(state)), jq(f, "pluginId").mid(5).toUpper());
    if (data.isEmpty()) { warn.add("Settings of \"" + jq(f, "name") + "\" are in an unknown form and were not stored"); return; }
    QString entry = b ? jq(jobj(jobj(*b, "extra"), "song"), "preset") : QString();
    if (entry.isEmpty()) entry = freshEntry(dir, QString::number(number) + " - " + safeName(jq(f, "name"), "Effect"), ".vstpreset");
    m.zip.put(entry, data);
    s.ensure("String", "presetPath").set("text", entry);
  }

  void inserts(Xml& ch, const json& w, const json* b, const json* skip) {
    std::map<std::string, const json*> old;
    if (b) for (const auto& f : jarr(jobj(*b, "fx"), "slots")) if (!jbool(jobj(jobj(f, "extra"), "song"), "instrument")) old[jstr(f, "id")] = &f;
    std::map<QString, std::vector<Xml*>> order;
    std::set<std::string> alive;
    int i = 0;
    const QString dir = "Presets/Channels/" + safeName(ch.at("label"), "Channel") + "/";
    for (const auto& f : jarr(jobj(w, "fx"), "slots")) {
      ++i;
      if (&f == skip) continue;
      const std::string id = jstr(f, "id");
      const QString box = jstr(f, "position", "POST_FADER") == "POST_FADER" ? "PostFaderInserts" : "Inserts";
      alive.insert(id);
      Xml* s = old.count(id) ? m.at(id) : nullptr;
      if (!s) {
        if (!storable(f)) continue;
        Xml& rack = ch.ensure("Attributes", box);
        s = &bind(slotIn(rack, QString("FX%1").arg(i, 2, 10, QChar('0'))), id);
        device(*s, f, "AudioEffect");
      } else if (Xml* from = parentOf(ch, s); from && from->at("x:id") != box) {
        Xml& rack = ch.ensure("Attributes", box);
        presets(rack);
        for (auto it = from->kids.begin(); it != from->kids.end(); ++it) if (&*it == s) { rack.kids.splice(std::prev(rack.kids.end()), from->kids, it); break; }
      }
      order[box].push_back(s);
      fxState(*s, f, old.count(id) ? old[id] : nullptr, dir, i);
    }
    if (canDelete) for (const auto& [id, f] : old) if (!alive.count(id)) if (Xml* s = m.at(id)) if (Xml* r = parentOf(ch, s)) { erase(*r, s); }
    for (auto& [box, list] : order) reorder(ch.byId(box)->kids, list);
  }

  QString channelUid(const std::string& track) { Xml* c = m.at("ch:" + track); return c ? uidOf(c->byId("uniqueID")) : QString(); }

  void levels(Xml& ch, const json& w, const json* b) {
    auto differs = [&](const char* k) { return !b || w.value(k, json()) != b->value(k, json()); };
    if (differs("volume")) num(ch, "gain", jnum(w, "volume", 1), 1);
    const bool dual = jstr(w, "panMode") == "DUAL";
    if (differs("pan") || differs("panR") || differs("panMode")) {
      Xml* p = ch.byId("Panner");
      const double x1 = (1 - jnum(w, "pan")) / 2;
      if (!dual) num(ch, "pan", x1, 0.5);
      if (dual && !p) p = &ch.add("Attributes", {{"x:id", "Panner"}});
      if (p) { num(*p, "panX1", x1, -1); if (dual) num(*p, "panX2", (1 - jnum(w, "panR")) / 2, -1); if (dual != (p->num("stereoMode") == 1)) p->set("stereoMode", QString(dual ? "1" : "0")); }
    }
    if (const std::string mode = jstr(w, "automationMode", "READ"); mode != (b ? jstr(*b, "automationMode", "READ") : "READ")) {
      static const std::map<std::string, const char*> modes{{"OFF", "0"}, {"READ", "1"}, {"TOUCH", "2"}, {"LATCH", "3"}, {"WRITE", "4"}};
      if (const auto it = modes.find(mode); it != modes.end()) ch.ensure("Attributes", "Automation").set("mode", QString(it->second));
    }
    const int mask = jbool(w, "phaseInvert") ? 3 : int(jnum(w, "phaseMask"));
    if (differs("trim") || differs("phaseMask") || differs("phaseInvert")) if (jnum(w, "trim", 1) != 1 || mask || ch.byId("InputFX")) {
      Xml& i = ch.ensure("Attributes", "InputFX");
      num(i, "gain", 20 * std::log10(std::max(1e-7, jnum(w, "trim", 1))));
      flag(i, "invertPhaseL", mask & 1);
      flag(i, "invertPhaseR", mask & 2);
    }
  }
  // mute/solo/arm may sit on the channel or on the note channel; the reader takes either.
  void switches(Xml* primary, Xml* other, Xml* trackNode, const json& w, const json* b) {
    for (const char* k : {"mute", "solo", "soloSafe"}) {
      const bool v = jbool(w, k);
      if (b && v == jbool(*b, k)) continue;
      if (primary) flag(*primary, k, v);
      if (other && !v) flag(*other, k, false);
      if (trackNode && std::string(k) == "mute" && trackNode->has("mute")) flag(*trackNode, k, v);
    }
    if (jbool(w, "recArm") != (b && jbool(*b, "recArm")) && primary)
      flag(primary->ensure("Attributes", "RecordUnit").ensure("Connection", "recordPort").ensure("Attributes", "data"), "recordArmed", jbool(w, "recArm"));
  }

  const json* instrumentOf(const json& w) {
    if (jstr(w, "kind") != "INSTRUMENT") return nullptr;
    const json& s = jarr(jobj(w, "fx"), "slots");
    for (const auto& f : s) if (jbool(jobj(jobj(f, "extra"), "song"), "instrument")) return &f;
    return !s.empty() && storable(s[0]) ? &s[0] : nullptr;
  }

  void noteChannel(Xml& mc, const json& w, const json* b, const json* inst) {
    const std::string id = jstr(w, "id");
    if (int(jnum(w, "midiTranspose")) != (b ? int(jnum(*b, "midiTranspose")) : 0)) num(mc, "transpose", jnum(w, "midiTranspose"));
    if (!inst) return;
    Xml* syn = m.at("syn:" + id);
    const json* bi = nullptr;
    if (b) for (const auto& f : jarr(jobj(*b, "fx"), "slots")) if (jstr(f, "id") == jstr(*inst, "id")) bi = &f;
    Xml& folder = docFor(kSynths, "AudioSynthFolder");
    if (!syn || !bi) {  // new or replaced instrument
      if (!storable(*inst)) return;
      int number = 1;
      for (auto& k : folder.kids) if (k.at("name").startsWith("Inst")) number = std::max(number, k.at("name").mid(4).toInt() + 1);
      if (syn) { erase(folder, syn); m.node.erase("syn:" + id); }
      syn = &bind(slotIn(folder, QString("Inst%1").arg(number, 2, 10, QChar('0'))), jstr(*inst, "id"));
      device(*syn, *inst, "AudioSynth");
      m.node["syn:" + id] = syn;
      Xml* ch = m.at("ch:" + id);
      if (!ch) { ch = &newChannel("AudioSynthChannel", "AudioSynth", newUid(), jq(w, "name")); m.node["ch:" + id] = ch; }
      const QString uid = uidOf(ch->byId("uniqueID"));
      syn->add("List", {{"x:id", "synthChannels"}}).add("UID", {{"uid", uid}});
      connect(mc, "instrumentOut", uid + "/Input", jq(w, "name"));
      connect(mc, "destination", uidOf(syn->byId("deviceData")->byId("uniqueID")) + "/MusicInput00", QString("%1 - %2/Synth Input").arg(number).arg(jq(*inst, "name")));
      fxState(*syn, *inst, nullptr, "Presets/Synths/", number);
    } else fxState(*syn, *inst, bi, "Presets/Synths/", int(folder.kids.size()));
  }

  // ---- tracks ----
  static bool onTimeline(const std::string& k) { return k == "AUDIO" || k == "MIDI" || k == "INSTRUMENT"; }
  void tracks() {
    Xml& list = *m.tracksList();
    const auto folderUid = [&](const std::string& id) { Xml* f = m.at(id); return f && f->tag == "FolderTrack" ? f->at("trackID") : QString(); };
    if (canDelete) for (const auto& [id, b] : bTracks) if (id != "master" && !wTracks.count(id)) {
      // children and clips that were moved elsewhere have to leave first
      if (Xml* n = m.at(id)) n->walk([&](Xml& k) {
        for (auto it = k.kids.begin(); it != k.kids.end();) {
          const auto nx = std::next(it);
          const auto a = m.assigned.find(&*it);
          if (a != m.assigned.end() && (wTracks.count(a->second) || wClips.count(a->second))) list.kids.splice(list.kids.end(), k.kids, it);  // clip() takes clips from here
          it = nx;
        }
      });
      if (m.at("syn:" + id)) removeFrom(kSynths, "syn:" + id);
      removeFrom(kMusicDev, "mc:" + id);
      removeFrom(kMixer, "ch:" + id);
      removeFrom(kSong, id);
    }
    // first the elements, then what refers to them
    for (const auto& w : want["tracks"]) {
      const std::string id = jstr(w, "id"), kind = jstr(w, "kind", "AUDIO");
      if (bTracks.count(id) && (m.at(id) || m.at("ch:" + id))) continue;
      const QString name = jq(w, "name");
      if (kind == "FOLDER") bind(list.add("FolderTrack", {{"version", "1"}, {"trackID", newUid()}, {"timeFormat", "2"}, {"name", name}}), id);
      else if (onTimeline(kind)) {
        const QString uid = newUid();
        Xml& n = bind(list.add("MediaTrack", {{"mediaType", kind == "AUDIO" ? "Audio" : "Music"}, {"tempoFollow", kind == "AUDIO" ? "1" : "2"}, {"materialMode", "0"}, {"layersFollow", "1"},
          {"version", "1"}, {"trackID", newUid()}, {"timeFormat", "2"}, {"name", name}}), id);
        if (kind == "AUDIO") n.add("SpeakerSetup", {{"x:id", "trackFormat"}, {"type", "Stereo"}});
        n.add("UID", {{"x:id", "channelID"}, {"uid", uid}});
        n.add("Attributes", {{"x:id", "AutomationRegionList"}, {"visible", "0"}});
        n.add("List", {{"x:id", "Events"}});
        if (kind == "AUDIO") m.node["ch:" + id] = &newChannel("AudioTrackChannel", "AudioTrack", uid, name);
        else {
          Xml& g = channelBox(kMusicDev, "MusicTrackDevice", "MusicTrack");
          Xml& c = g.add("MusicTrackChannel", {{"transpose", "0"}, {"velocity", "0"}, {"name", QString("Channel%1").arg(g.kids.size() + 1, 2, 10, QChar('0'))}, {"label", name}, {"mute", "0"}, {"solo", "0"}, {"soloSafe", "0"}});
          c.add("UID", {{"x:id", "uniqueID"}, {"uid", uid}});
          c.add("Attributes", {{"x:id", "Automation"}, {"mode", "0"}});
          presets(c.ensure("Attributes", "Inserts"));
          m.node["mc:" + id] = &c;
        }
      } else {
        const bool vca = kind == "VCA", aux = kind == "AUX";
        Xml& c = newChannel(vca ? "AudioVCAChannel" : aux ? "AudioEffectChannel" : "AudioGroupChannel", vca ? "AudioVCA" : aux ? "AudioEffect" : "AudioGroup", newUid(), name);
        m.node["ch:" + id] = &c;
        m.assigned[&c] = id;
      }
    }
    std::vector<Xml*> order;
    for (const auto& w : want["tracks"]) {
      const std::string id = jstr(w, "id");
      const json* b = bTracks.count(id) ? bTracks[id] : nullptr;
      Xml *n = m.at(id), *mc = m.at("mc:" + id);
      if (n && (n->tag == "MediaTrack" || n->tag == "FolderTrack")) {
        if (!b || jstr(w, "name") != jstr(*b, "name")) text(*n, "name", jq(w, "name"));
        color(*n, w, b);
        if (jbool(w, "hidden") != (b && jbool(*b, "hidden"))) flag(n->ensure("Attributes", "attributes"), "hidden", jbool(w, "hidden"));
        if (jstr(w, "parentId") != (b ? jstr(*b, "parentId") : "")) {
          const QString f = folderUid(jstr(w, "parentId"));
          if (Xml* p = parentOf(list, n); p && p != &list) for (auto it = p->kids.begin(); it != p->kids.end(); ++it) if (&*it == n) { list.kids.splice(list.kids.end(), p->kids, it); break; }
          if (f.isEmpty()) n->drop("parentFolder"); else n->set("parentFolder", f);
        }
        if (n->tag == "MediaTrack") clips(*n, w, b);
        if (std::any_of(list.kids.begin(), list.kids.end(), [&](const Xml& k) { return &k == n; })) order.push_back(n);
      }
      const json* inst = instrumentOf(w);
      if (mc) noteChannel(*mc, w, b, inst);
      Xml* ch = m.at("ch:" + id);
      for (Xml* c : {ch, mc}) if (c) {
        if (!b || jstr(w, "name") != jstr(*b, "name")) text(*c, "label", jq(w, "name"));
        color(*c, w, b);
      }
      switches(mc ? mc : ch, mc ? ch : nullptr, n, w, b);
      if (ch) { levels(*ch, w, b); if (ch->tag != "AudioVCAChannel") inserts(*ch, w, b, inst); }
    }
    list.kids.remove_if([](const Xml& k) { return k.tag == "MusicPart" || k.tag == "AudioEvent"; });
    reorder(list.kids, order);
    if (Xml* c = m.at("ch:master")) { const json* b = bTracks["master"]; levels(*c, want["master"], b); switches(c, nullptr, nullptr, want["master"], b); inserts(*c, want["master"], b, nullptr);
      if (jstr(want["master"], "name") != jstr(*b, "name")) text(*c, "label", jq(want["master"], "name")); }
  }

  void routing() {
    std::map<std::string, const json*> wt;
    for (const auto& w : want["tracks"]) wt[jstr(w, "id")] = &w;
    for (const auto& w : want["tracks"]) {
      const std::string id = jstr(w, "id");
      const json* b = bTracks.count(id) ? bTracks[id] : nullptr;
      Xml *ch = m.at("ch:" + id), *mc = m.at("mc:" + id);
      if (mc && !ch) for (const auto& s : jarr(w, "sends")) if (jstr(s, "kind") == "MIDI") {  // plays another track's instrument
        const std::string target = jstr(s, "targetTrackId");
        if (Xml* syn = m.at("syn:" + target)) if (Xml* d = syn->byId("deviceData")) {
          const QString uid = uidOf(d->byId("uniqueID"));
          if (objectUid(mc->byId("destination")) != uid) connect(*mc, "destination", uid + "/MusicInput00", d->at("name"));
          if (!mc->byId("instrumentOut")) connect(*mc, "instrumentOut", channelUid(target) + "/Input", wt.count(target) ? jq(*wt[target], "name") : QString());
        }
        break;
      }
      if (!ch || ch->tag == "AudioVCAChannel") continue;
      const json& o = jobj(w, "output");
      if (!b || !Verify::eq(o, jobj(*b, "output"))) {
        const std::string k = jstr(o, "kind"), target = k == "TRACK" ? jstr(o, "targetTrackId") : k == "MASTER" ? "master" : "";
        if (const QString uid = target.empty() ? QString() : channelUid(target); !uid.isEmpty())
          connect(*ch, "destination", uid + "/Input", target == "master" ? jq(want["master"], "name") : wt.count(target) ? jq(*wt[target], "name") : QString());
      }
      // VCA: one per channel in this format
      const json &v = jarr(w, "vcaIds"), &ov = b ? jarr(*b, "vcaIds") : jarr(w, "none");
      if (v != ov) {
        if (v.empty()) { if (Xml* x = ch->byId("VCATarget")) ch->remove(x); }
        else if (const std::string vid = v[0].is_string() ? v[0].get<std::string>() : ""; !channelUid(vid).isEmpty())
          connect(ch->ensure("Attributes", "VCATarget"), "vcaTarget", channelUid(vid) + "/Output", wt.count(vid) ? jq(*wt[vid], "name") : QString());
      }
      sends(*ch, w, b);
    }
  }
  void sends(Xml& ch, const json& w, const json* b) {
    std::map<std::string, const json*> old;
    if (b) for (const auto& s : jarr(*b, "sends")) old[jstr(s, "id")] = &s;
    std::set<std::string> alive;
    for (const auto& s : jarr(w, "sends")) {
      const std::string id = jstr(s, "id"), target = jstr(s, "targetTrackId");
      alive.insert(id);
      if (jstr(s, "kind", "AUDIO") == "MIDI") continue;
      const json* o = old.count(id) ? old[id] : nullptr;
      Xml* n = o ? m.at(id) : nullptr;
      const QString uid = channelUid(target);
      if (!n) {
        if (uid.isEmpty() || jbool(s, "sidechain")) continue;  // new side chains need the target device's own port name
        Xml& rack = ch.ensure("Attributes", "Sends");
        n = &bind(slotIn(rack, QString("Send%1").arg(rack.kids.size(), 2, 10, QChar('0'))), id);
        n->attrs += {{"bypass", "0"}, {"prefader", "0"}, {"level", "1"}, {"pan", "0.5"}, {"lockPan", "0"}};
      }
      num(*n, "level", jnum(s, "level", 1), 1);
      if (jnum(s, "pan") != (o ? jnum(*o, "pan") : 0)) num(*n, "pan", (1 - jnum(s, "pan")) / 2, 0.5);
      flag(*n, "bypass", jbool(s, "mute"));
      flag(*n, "prefader", jstr(s, "point", "POST_FADER") != "POST_FADER");
      if ((!o || jstr(*o, "targetTrackId") != target) && !uid.isEmpty() && !jbool(s, "sidechain")) {
        const Xml* tc = m.at("ch:" + target);
        connect(*n, "destination", uid + "/Input", tc->at("label"));
      }
    }
    if (canDelete) for (const auto& [id, s] : old) if (!alive.count(id) && jstr(*s, "kind") != "MIDI") if (Xml* n = m.at(id)) if (Xml* r = parentOf(ch, n)) { erase(*r, n); }
  }

  void automation() {
    auto lanes = [&](const json& w) {
      const std::string id = jstr(w, "id");
      const json* b = bTracks.count(id) ? bTracks[id] : nullptr;
      std::map<std::string, const json*> now, old;
      for (const auto& a : jarr(w, "automation")) now[jstr(a, "target")] = &a;
      if (b) for (const auto& a : jarr(*b, "automation")) old[jstr(a, "target")] = &a;
      for (const std::string target : {"volume", "pan", "mute"}) {
        static const json none = json::object();
        const json& a = now.count(target) ? *now[target] : none;
        const json &pts = jarr(a, "points"), &opts = old.count(target) ? jarr(*old[target], "points") : jarr(a, "none");
        if (Verify::eq(pts, opts) || (pts.empty() && !canDelete)) continue;
        const QString uid = channelUid(id);
        Xml *r = m.at("env:" + id + ":" + target), *tr = m.at(id);
        if (uid.isEmpty() || (!r && !tr)) continue;
        QString entry;
        if (!r) {
          const QString title = target == "volume" ? "Volume" : target == "pan" ? "Pan" : "Mute", tag = m.at("ch:" + id)->tag;
          entry = freshEntry("Envelopes/" + safeName(jq(w, "name"), "Track") + "/", title, ".envelopex");
          r = &tr->ensure("Attributes", "AutomationRegionList").add("AutomationRegion", {{"title", title}, {"identity", "param:///AudioMixer/" + uid + '/' + (target == "pan" ? "panL_R" : QString::fromStdString(target))},
            {"metaIdentity", tag + '/' + QString::fromStdString(target)}, {"userRenamed", "0"}, {"mute", "0"}});
          r->add("Url", {{"x:id", "points"}, {"type", "1"}, {"url", "media:///" + entry}});
        } else entry = mediaEntry(m.zip, r->byId("points")->at("url"));
        Ubj u = Ubj::object();
        if (const QByteArray* d = m.zip.find(entry)) try { u = Ubj::parse(*d); } catch (const FormatError&) {}
        Ubj ev = Ubj::array();
        auto conv = [&](double v) { return target == "volume" ? v * kEnvPerGain : target == "pan" ? (1 - v) / 2 : v; };
        double last = 0;
        bool hold = false;
        std::vector<const json*> sorted;
        for (const auto& pt : pts) sorted.push_back(&pt);
        std::stable_sort(sorted.begin(), sorted.end(), [](const json* x, const json* y) { return jnum(*x, "time") < jnum(*y, "time"); });
        for (const json* pt : sorted) {
          const double q = jnum(*pt, "time"), v = conv(jnum(*pt, "value"));
          if (hold && !same(v, last)) ev.push(point(q, last));
          ev.push(point(q, v));
          last = v;
          hold = jstr(*pt, "shape", "LINEAR") == "SQUARE";
        }
        if (ev.items.empty()) ev.push(point(0, conv(target == "volume" ? jnum(w, "volume", 1) : target == "pan" ? jnum(w, "pan") : 0.0)));
        if (const Ubj* o = u.get("events")) for (const auto& it : o->items) if (it.value.num("start", 0) >= kScratchQn) ev.push(it.value);
        u.set("events", std::move(ev));
        m.zip.put(entry, u.encode());
      }
    };
    lanes(want["master"]);
    for (const auto& w : want["tracks"]) lanes(w);
  }

  void run() {
    if (!m.tracksList()) root().add("List", {{"x:id", "Tracks"}});
    meta();
    time();
    globalTracks();
    // clips that stay on a track are handled there; the rest are gone
    tracks();
    if (canDelete) for (const auto& [id, c] : bClips) if (!wClips.count(id) && m.at(id)) removeFrom(kSong, id);
    routing();
    automation();
    std::map<QString, int> uses;
    m.doc(kSong)->walk([&](Xml& x) { if (x.has("clipID")) ++uses[x.at("clipID")]; });
    if (m.doc(kPool)) for (Xml* x : usedPool) num(*x, "useCount", uses[x->at("mediaID")]);
    if (!newDocPath.isEmpty() && m.doc(kPool)) { Xml& d = m.doc(kPool)->ensure("Attributes", "documentPath"); d.set("type", QString("1")); text(d, "url", fileUrl(newDocPath)); }
  }
};

QByteArray skeleton(const json& p) {
  Zip z;
  auto add = [&](const QString& name, const Xml& x) { z.put(name, x.write()); };
  auto el = [](const QString& tag, const QList<std::pair<QString, QString>>& a = {}) { Xml x; x.tag = tag; x.attrs = a; return x; };
  const Tempo t(p);
  double end = 64;
  for (const auto& tr : jarr(p, "tracks")) for (const auto& c : jarr(tr, "clips")) end = std::max(end, clipPosQn(c, t) + clipLenQn(c, t));
  const QString length = numText(std::ceil(t.sec(end))), rate = QString::number(int(jnum(p, "sampleRate", 48000)));
  Xml meta = el("MetaInformation");
  for (const auto& [k, v] : QList<std::pair<QString, QString>>{{"Document:MimeType", "application/x-presonus-song"}, {"Document:FormatVersion", "6"}, {"Document:Title", jq(p, "name")},
         {"Document:Generator", "OpenStudio"}, {"Document:Notes", "notes.txt"}, {"Media:SampleRate", rate}, {"Media:FrameType", "1"}, {"Media:Tempo", numText(t.bpm(0))}, {"Media:Length", length},
         {"Media:BitDepth", QString::number(int(jnum(p, "bitDepth", 24)))}, {"Media:TimeFormat", "2"}}) meta.add("Attribute", {{"id", k}, {"value", v}});
  add(kMeta, meta);
  z.put(kNotes, {});
  add("notepad.xml", el("NotepadData"));
  Xml set = el("Settings", {{"name", "Settings"}, {"version", "1"}});
  add("settings.xml", set);
  Xml song = el("Song", {{"popup", "0"}, {"copyrighted", "0"}, {"masterWithEffects", "1"}});
  Xml& root = song.add("Attributes", {{"x:id", "Root"}, {"defaultTimeFormat", "2"}, {"stretch", "1"}, {"envelopeVisibility", "1"}, {"timeFormat", "0"}, {"length", length}});
  Xml& ctx = root.add("Attributes", {{"x:id", "timeContext"}, {"sampleRate", rate}, {"frameType", "1"}, {"frameOffset", "0"}, {"timeOffset", "0"}, {"barOffset", "0"}});
  Xml& tm = ctx.add("TempoMap", {{"x:id", "tempoMap"}});
  tm.add("Attributes", {{"x:id", "envelope"}}).add("EnvelopePoint", {{"value", numText(110.0 / 390)}});
  tm.add("TempoMapSegment", {{"curveType", "0"}, {"start", "0"}, {"end", kForever}, {"tempo", "0.5"}});
  ctx.add("TimeSignatureMap", {{"x:id", "timeSignatureMap"}}).add("TimeSignatureMapSegment", {{"start", "0"}, {"numerator", "4"}, {"denominator", "4"}});
  ctx.add("KeySignatureMap", {{"x:id", "keySignatureMap"}}).add("Attributes", {{"root", "0"}, {"scale", ""}, {"start", "0"}, {"anchor", "1"}});
  Xml& mk = root.add("List", {{"x:id", "Tracks"}}).add("MarkerTrack", {{"version", "1"}, {"timeFormat", "2"}});
  mk.add("MarkerEvent", {{"markerType", "2"}, {"timeFormat", "2"}, {"name", "Start"}});
  mk.add("MarkerEvent", {{"markerType", "3"}, {"start", numText(end)}, {"timeFormat", "2"}, {"name", "End"}});
  add(kSong, song);
  Xml pool = el("MediaPool");
  pool.add("Attributes", {{"x:id", "rootFolder"}});
  add(kPool, pool);
  Xml mixer = el("AudioMixer");
  Xml& out = mixer.add("Attributes", {{"x:id", "channels"}, {"name", "Channels"}, {"flags", "1"}}).add("ChannelGroup", {{"name", "AudioOutput"}, {"flags", "1"}})
                 .add("AudioOutputChannel", {{"gain", "1"}, {"pan", "0.5"}, {"name", "Channel01"}, {"label", "Main"}, {"mute", "0"}, {"solo", "0"}, {"soloSafe", "0"}});
  out.add("SpeakerSetup", {{"x:id", "speakerType"}, {"type", "Stereo"}});
  out.add("UID", {{"x:id", "uniqueID"}, {"uid", newUid()}});
  out.add("Attributes", {{"x:id", "Automation"}, {"mode", "1"}});
  for (const char* r : {"Inserts", "PostFaderInserts"}) out.add("Attributes", {{"x:id", r}}).add("Attributes", {{"x:id", "Presets"}, {"pname", "default"}, {"dirty", "0"}});
  add(kMixer, mixer);
  Xml md = el("MusicTrackDevice");
  md.add("Attributes", {{"x:id", "channels"}, {"name", "Channels"}, {"flags", "1"}});
  add(kMusicDev, md);
  Xml sy = el("AudioSynthFolder");
  sy.add("Attributes", {{"x:id", "Presets"}, {"pname", "default"}, {"dirty", "0"}});
  add(kSynths, sy);
  add(kTransport, el("TransportDevice", {{"position", "0"}, {"loopStart", "0"}, {"loopEnd", "0"}, {"loopActive", "0"}}));
  return z.write();
}

QByteArray sha(const QByteArray& b) { return QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex(); }

SongExport patch(const json& project, const QByteArray& original, const QString& newDocPath) {
  const json& link = jobj(jobj(project, "extra"), "song");
  const bool fresh = original.isEmpty();
  SongModel m;
  if (!fresh && !jstr(link, "path").empty()) m.dir = QFileInfo(jq(link, "path")).absolutePath();
  m.open(fresh ? skeleton(project) : original);
  m.build({});
  // Something absent from the project counts as deleted only if this is the very archive the project came from.
  const bool canDelete = fresh || jstr(link, "sha256") == sha(original).toStdString();
  std::map<QString, QByteArray> before;
  for (const auto& [n, x] : m.docs) before[n] = x.write();
  Writer w(m, project, canDelete, newDocPath);
  if (!canDelete) w.warn.add("The archive is not the one this project was read from: nothing was deleted from it");
  if (fresh && link.is_object() && link.contains("scratch")) w.warn.add("Scratch pads can only be saved into the session they came from");
  w.run();
  for (const auto& [n, x] : m.docs) if (QByteArray now = x.write(); !before.count(n) || before[n] != now) m.zip.put(n, std::move(now));
  // Read the result back: gives the id table and shows what was lost.
  SongModel check;
  check.dir = m.dir;
  m.warn = {};
  m.build(jq(project, "name"));
  json ids = json::object();
  for (const auto& [k, v] : m.renamed) ids[k] = v;
  const QByteArray* had = m.zip.find(kIds);
  if (had ? json::parse(had->begin(), had->end(), nullptr, false) != ids : !ids.empty()) m.zip.put(kIds, QByteArray::fromStdString(ids.dump()));
  // What only we have a place for: the tempo of audio files and how tracks follow the session tempo.
  json own = json::object();
  for (const auto& s : jarr(jobj(w.want, "pool"), "sources")) if (const double bpm = jnum(s, "bpm"); bpm > 0) own["bpm"][jstr(s, "id")] = bpm;
  for (const auto& tr : jarr(w.want, "tracks")) for (const char* k : {"tempoMode", "recordQuantize"}) if (jobj(tr, "extra").is_object() && tr["extra"].contains(k)) own["tracks"][jstr(tr, "id")][k] = tr["extra"][k];
  const QByteArray* kept = m.zip.find(kOwn);
  if (kept ? json::parse(kept->begin(), kept->end(), nullptr, false) != own : !own.empty()) m.zip.put(kOwn, QByteArray::fromStdString(own.dump()));
  SongExport out;
  out.archive = m.zip.write();
  check.open(out.archive);
  check.build(jq(project, "name"));
  Verify{w.warn}.project(w.want, check.project);
  for (const auto& s : jarr(jobj(w.want, "pool"), "sources")) if (const double bpm = jnum(s, "bpm"); bpm > 0) {
    bool found = false;
    for (const auto& g : jarr(jobj(check.project, "pool"), "sources")) found |= jstr(g, "id") == jstr(s, "id") && same(jnum(g, "bpm"), bpm);
    if (!found) w.warn.add("The tempo of \"" + jq(s, "name") + "\" was not stored: no event uses the file");
  }
  out.warnings = w.warn.list();
  return out;
}
}  // namespace
}  // namespace tram::fmt

namespace tram {
using namespace fmt;

SongExport writeSong(const json& project, const QByteArray& original) { return patch(project, original, {}); }

SongSaved saveSong(const json& project, const QString& path) {
  const json& link = jobj(jobj(project, "extra"), "song");
  const QString from = jq(link, "path"), to = QFileInfo(path).absoluteFilePath();
  const bool inPlace = !from.isEmpty() && QFileInfo(from).absoluteFilePath() == to;
  QByteArray original;
  QStringList notes;
  if (!from.isEmpty()) {
    if (!QFile::exists(from)) notes << "The original session is gone; data this program does not understand could not be carried over";
    else if (original = readFile(from); sha(original).toStdString() != jstr(link, "sha256")) {
      if (inPlace) throw FormatError("the session was changed by another program since it was opened; save it under another name");
      original.clear();
      notes << "The original session has changed since it was opened; data this program does not understand could not be carried over";
    }
  }
  SongExport e = patch(project, original, to != QFileInfo(from).absoluteFilePath() ? to : QString());
  if (inPlace && !original.isEmpty() && jstr(link, "generator") != "OpenStudio") {
    const QString backup = to.chopped(to.endsWith(".song", Qt::CaseInsensitive) ? 5 : 0) + ".before-openstudio.song";
    if (!QFile::exists(backup)) writeFileAtomic(backup, original);
  }
  writeFileAtomic(to, e.archive);
  SongSaved s;
  s.link = link.is_object() ? link : json::object();
  s.link["path"] = to.toStdString();
  s.link["sha256"] = sha(e.archive).toStdString();
  if (!s.link.contains("generator") || original.isEmpty()) s.link["generator"] = "OpenStudio";
  s.warnings = notes + e.warnings;
  return s;
}
}  // namespace tram
