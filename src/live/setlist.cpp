#include "setlist.h"
#include <QRegularExpression>
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <map>
#include "prep/prep.h"
#include "ui/arrange/ops.h"

namespace tram::live {
json entry(const QString& file, const QString& title) {
  return {{"id", newId("song")}, {"file", file.toStdString()}, {"title", title.toStdString()}, {"transpose", 0}, {"atEnd", "auto"}};
}
QString shown(const QString& file, const QString& library) {
  const QString r = QDir(library).relativeFilePath(file);
  return r.startsWith("..") || QDir::isAbsolutePath(r) ? file : r;
}
QString found(const QString& file, const QString& library) { return QDir::isAbsolutePath(file) ? file : QDir(library).filePath(file); }

namespace {
const char* kSong = "fromSong";  // extra: the song a track came with, "*" when several share it
std::string songOf(const json& t) { return jx::s(jx::at(t, "extra"), kSong); }
std::string busOf(const json& t) { return jx::s(jx::at(t, "extra"), "liveBus"); }
bool nothing(const json& v) { return v.is_null() || (v.is_boolean() && !v.get<bool>()) || (v.is_number() && v.get<double>() == 0) || (v.is_structured() && v.empty()) || (v.is_string() && v.get_ref<const std::string&>().empty()); }
// Nothing but events and a volume, so that its events can as well be on a track with those of other songs
bool plain(const json& t, const char* kind) {
  if (jx::s(t, "kind", "AUDIO") != kind) return false;
  static const QSet<QString> any{"id", "name", "kind", "color", "height", "clips", "volume", "input", "parentId", "recArm", "solo", "monitor", "extra", "automation", "fx", "output", "collapsed"};
  const json fresh = ops::newTrack(kind, "", 0);
  for (const auto& [k, v] : t.items()) if (!any.contains(QString::fromStdString(k)) && !nothing(v) && v != jx::at(fresh, k.c_str())) return false;
  for (const auto& [k, v] : jx::at(t, "extra").items()) if (k != kSong && k != "liveBus" && !nothing(v)) return false;
  for (const json& l : jx::arr(t, "automation")) if (!jx::arr(l, "points").empty()) return false;
  const json& to = jx::at(t, "output");
  return jx::arr(jx::at(t, "fx"), "slots").empty() && jx::s(to, "targetTrackId").empty() && jx::s(to, "kind") != "HARDWARE";
}
bool silenced(const json& t) {
  if (!jx::b(t, "mute")) return false;
  for (const json& l : jx::arr(t, "automation")) if (jx::s(l, "target") == "mute" && !jx::arr(l, "points").empty()) return false;
  return true;
}
json levels(const json& t) { return {{"volume", jx::d(t, "volume", 1)}, {"pan", jx::d(t, "pan")}, {"mute", jx::b(t, "mute")}}; }
void inRow(json& p) {  // every folder followed by what is in it
  const json& t = jx::arr(p, "tracks");
  json out = json::array();
  std::function<void(const std::string&)> put = [&](const std::string& up) {
    for (const json& x : t) if (jx::s(x, "parentId") == up) { out.push_back(x); if (jx::s(x, "kind") == "FOLDER") put(jx::s(x, "id")); }
  };
  put({});
  if (out.size() == t.size()) p["tracks"] = std::move(out);
}
}  // namespace

json build(json p, const json& songs, const Reader& read, QStringList* problems) {
  // ---- what stays from before
  std::map<std::string, json> had;  // tracks of the songs, by where they were
  auto place = [](const json& p, const json& t) { const json* up = Doc::track(p, jx::s(t, "parentId")); return songOf(t) + '\n' + (up ? jx::s(*up, "name") : std::string()) + '\n' + jx::s(t, "name"); };
  if (!jx::at(p, "tracks").is_array()) p = emptyProject();
  json keep = json::array();
  for (json& t : jx::arr(p, "tracks")) if (songOf(t).empty()) keep.push_back(t); else had[place(p, t)] = t;
  p["tracks"] = std::move(keep);
  const std::set<std::string> used = ops::mediaOf(p["tracks"]), notes = ops::mediaOf(p["tracks"], "midiId");
  auto only = [](json& l, const std::set<std::string>& ids) { json out = json::array(); for (json& x : l) if (ids.count(jx::s(x, "id"))) out.push_back(std::move(x)); l = std::move(out); };
  only(jx::arr(jx::obj(p, "pool"), "sources"), used);
  only(jx::arr(p, "midiPool"), notes);
  for (const char* k : {"regions", "markers", "chords", "keyEvents"}) p[k] = json::array();
  for (const char* k : {"loop", "punch", "timeSelection"}) p.erase(k);

  // ---- the songs, and one time line for all
  struct In { json item, song; TimeMap map; double at = 0, end = 0; };
  std::vector<In> in;
  json tempi = json::array(), sigs = json::array(), list = json::array();
  int bar = 0;
  double at = 0;
  for (json item : songs) {
    if (jx::s(item, "id").empty()) item["id"] = newId("song");
    QString e;
    json s = read(jx::q(item, "file"), &e);
    list.push_back(item);  // one that is missing today stays in the list
    if (!jx::at(s, "tracks").is_array()) { *problems << (e.isEmpty() ? jx::q(item, "title") : QStringLiteral("%1: %2").arg(jx::q(item, "title"), e)); continue; }
    const QString root = jx::q(s, "root");
    for (json& x : jx::arr(jx::obj(s, "pool"), "sources")) if (const QString f = jx::q(x, "path"); !f.isEmpty() && !QDir::isAbsolutePath(f)) x["path"] = QDir::cleanPath(root + '/' + f).toStdString();
    const TimeMap m(s);
    double last = 0, end = m.barQn(std::max(0, jx::i(jx::at(jx::at(s, "extra"), "live"), "endBar")));
    for (const json& t : jx::arr(s, "tracks")) for (const json& c : jx::arr(t, "clips")) last = std::max(last, ops::q1(c, m));
    if (end <= 0) end = last;
    auto upTo = [&](double q) { const int b = m.bar(q); return m.barQn(b) < q - 1e-6 ? b + 1 : b; };
    end = m.barQn(std::max(1, upTo(end)));
    const int bars = std::max(upTo(end), upTo(last)) + 1;  // an empty bar between two songs
    json t = jx::arr(jx::at(s, "tempoMap"), "tempi"), g = jx::arr(jx::at(s, "tempoMap"), "timeSigs");
    if (t.empty()) t.push_back({{"bpm", 120.}});
    t[0]["qn"] = 0.;
    t.back().erase("shape");  // it does not slide into the next song
    for (json& x : t) { x["qn"] = jx::d(x, "qn") + at; if (jx::d(x, "qn") < at + m.barQn(bars)) tempi.push_back(x); }
    if (g.empty() || jx::i(g[0], "bar") > 0) sigs.push_back({{"bar", bar}, {"num", 4}, {"den", 4}});
    for (json& x : g) { x["bar"] = jx::i(x, "bar") + bar; if (jx::i(x, "bar") < bar + bars) sigs.push_back(x); }
    in.push_back({item, std::move(s), m, at, end});
    bar += bars;
    at += m.barQn(bars);
  }
  if (in.empty()) { tempi.push_back({{"qn", 0.}, {"bpm", 120.}}); sigs.push_back({{"bar", 0}, {"num", 4}, {"den", 4}}); }
  else if (in[0].song.contains("sampleRate")) p["sampleRate"] = in[0].song["sampleRate"];
  p["tempoMap"] = {{"tempi", tempi}, {"timeSigs", sigs}};
  const TimeMap m(p);

  // ---- their tracks
  auto bus = [&](const std::string& name) {
    for (const json& t : jx::arr(p, "tracks")) if (busOf(t) == name && songOf(t).empty()) return jx::s(t, "id");
    const QStringList order = prep::buses();
    const auto rank = [&](const std::string& b) { const qsizetype i = order.indexOf(QString::fromStdString(b)); return i < 0 ? order.size() : i; };
    json f = ops::newTrack("FOLDER", QString::fromStdString(name), int(rank(name)));
    f["extra"]["liveBus"] = name;
    const std::string id = jx::s(f, "id");
    json& l = p["tracks"];
    auto it = l.begin();
    while (it != l.end() && !(!busOf(*it).empty() && rank(busOf(*it)) > rank(name))) ++it;
    l.insert(it, std::move(f));
    return id;
  };
  struct Lane { std::string id, name; int song; };
  std::map<std::string, std::vector<Lane>> lanes;  // tracks shared by the songs, by bus
  for (int n = 0; n < int(in.size()); ++n) {
    In& s = in[size_t(n)];
    const std::string id = jx::s(s.item, "id"), title = jx::s(s.item, "title");
    const int up = std::clamp(jx::i(s.item, "transpose"), -24, 24);
    s.song["tempoMap"] = p["tempoMap"];
    ops::retime(s.song, s.map, [&](double q) { return q + s.at; });
    p["regions"].push_back({{"id", id}, {"name", title}, {"start", s.at}, {"end", s.at + s.end}, {"timeBase", "BEATS"}, {"kind", "SONG"}});
    p["markers"].push_back({{"id", newId("mrk")}, {"name", title}, {"position", s.at}, {"timeBase", "BEATS"}});
    int k = 0;
    for (json r : jx::arr(s.song, "regions")) {
      if (jx::s(r, "kind") != "SECTION") continue;
      const bool b = jx::s(r, "timeBase", "TIME") == "BEATS";
      const double x = b ? jx::d(r, "start") : m.qn(jx::d(r, "start")), y = std::min(b ? jx::d(r, "end") : m.qn(jx::d(r, "end")), s.at + s.end);
      r["id"] = id + "_" + std::to_string(k++);  // the same the next time
      r["start"] = x; r["end"] = y; r["timeBase"] = "BEATS";
      if (y > x) p["regions"].push_back(std::move(r));
    }
    ops::ImportWhat what;
    json& mine = jx::arr(s.song, "tracks");
    for (const json& t : mine) if (jx::s(t, "kind") != "MASTER") what.tracks.insert(jx::q(t, "id"));
    for (const json& t : mine) if (silenced(t)) for (const QString& x : ops::subtree(s.song, jx::q(t, "id"))) what.tracks.remove(x);  // what is muted is not brought
    const ops::Ids made = ops::importTracks(p, s.song, what);
    json rest = json::array(), fresh = json::array();
    for (json& t : p["tracks"]) (made.contains(jx::q(t, "id")) ? fresh : rest).push_back(std::move(t));
    p["tracks"] = std::move(rest);
    std::map<std::string, std::pair<std::string, double>> gone;  // folder of the song that is not needed -> bus and gain
    std::map<std::string, std::string> busName;                  // of each track
    for (json& t : fresh) {
      jx::obj(t, "extra")[kSong] = id;
      const std::string parent = jx::s(t, "parentId"), kind = jx::s(t, "kind", "AUDIO");
      if (!parent.empty()) continue;
      if (kind == "AUX" || kind == "BUS" || kind == "VCA" || !jx::s(jx::at(t, "output"), "targetTrackId").empty() || jx::s(jx::at(t, "output"), "kind") == "HARDWARE") continue;
      std::string b = busOf(t);
      if (b.empty()) b = prep::placeOf(jx::q(t, "name")).bus.toStdString();
      busName[jx::s(t, "id")] = b;
    }
    for (bool more = true; more;) {
      more = false;
      for (const json& t : fresh) if (auto it = busName.find(jx::s(t, "parentId")); it != busName.end() && !busName.count(jx::s(t, "id"))) { const std::string b = it->second; busName[jx::s(t, "id")] = b; more = true; }
    }
    for (json& t : fresh) {
      const std::string tid = jx::s(t, "id");
      if (busName.count(tid) && jx::s(t, "parentId").empty() && jx::s(t, "kind") == "FOLDER" && plain(t, "FOLDER")) gone[tid] = {bus(busName[tid]), jx::d(t, "volume", 1)};
    }
    for (json& t : fresh) {
      const std::string tid = jx::s(t, "id"), parent = jx::s(t, "parentId");
      if (gone.count(tid)) continue;
      const std::string b = busName.count(tid) ? busName[tid] : std::string();
      if (auto g = gone.find(parent); g != gone.end()) { t["parentId"] = g->second.first; t["volume"] = jx::d(t, "volume", 1) * g->second.second; }
      else if (parent.empty() && !b.empty()) { t["parentId"] = bus(b); if (jx::s(t, "kind") == "FOLDER") t["name"] = title; }
      if (jx::s(t, "kind") == "FOLDER") t["extra"].erase("liveBus");
      if (up && b != "CLICK" && b != "GUIDE" && b != "MD" && b != "DRUMS" && b != "PERC")
        for (json& c : jx::arr(t, "clips")) for (json& x : jx::arr(c, "takes")) x["pitchSemis"] = jx::d(x, "pitchSemis") + up;
      Lane* to = nullptr;
      const bool shares = !b.empty() && jx::s(t, "parentId") == bus(b) && plain(t, "AUDIO");
      if (shares) {
        const std::string name = QString::fromStdString(jx::s(t, "name")).toLower().toStdString();
        auto& l = lanes[b];
        for (Lane& x : l) if (!to && x.song != n && x.name == name) to = &x;
        for (Lane& x : l) if (!to && x.song != n && std::none_of(fresh.begin(), fresh.end(), [&](const json& o) { return jx::s(o, "kind") != "FOLDER" && jx::q(o, "name").toLower().toStdString() == x.name; })) to = &x;
        for (json& c : jx::arr(t, "clips")) c["gain"] = jx::d(c, "gain", 1) * jx::d(t, "volume", 1);
        if (to) {
          to->song = n;
          json* o = Doc::track(p, to->id);
          if (to->name != name) (*o)["name"] = b + " " + std::to_string(to - l.data() + 1);
          for (json& c : jx::arr(t, "clips")) jx::arr(*o, "clips").push_back(std::move(c));
          continue;
        }
        t["volume"] = 1.;
        t["extra"][kSong] = "*";
        l.push_back({tid, name, n});
      }
      p["tracks"].push_back(std::move(t));
    }
  }
  // ---- what was changed on their tracks since the list was made
  for (json& t : p["tracks"]) {
    if (songOf(t).empty()) continue;
    const json was = levels(t);
    if (auto it = had.find(place(p, t)); it != had.end()) {
      const json now = levels(it->second), &then = jx::at(jx::at(it->second, "extra"), "was");
      for (const char* k : {"volume", "pan", "mute"}) if (then.is_object() && jx::at(then, k) != now[k]) t[k] = now[k];
      if (songOf(t) == "*") {
        for (const char* k : {"fx", "output"}) if (it->second.contains(k)) t[k] = it->second[k];
        json sends = json::array();
        for (const json& x : jx::arr(it->second, "sends")) if (const json* a = Doc::track(p, jx::s(x, "targetTrackId")); a && songOf(*a).empty()) sends.push_back(x);
        t["sends"] = std::move(sends);
      }
    }
    t["extra"]["was"] = was;
  }
  inRow(p);
  jx::obj(p, "extra")["setlist"]["songs"] = std::move(list);
  p["extra"].erase("live");
  return p;
}

std::vector<Song> songsOf(const json& p) {
  static const QRegularExpression safe("\\A[A-Za-z0-9_-]{1,80}\\z");  // they end up in the web page
  std::vector<Song> out;
  const json& regions = jx::arr(p, "regions");
  for (const json& s : jx::arr(jx::at(jx::at(p, "extra"), "setlist"), "songs")) for (const json& r : regions) {
    if (jx::s(r, "kind") != "SONG" || jx::s(r, "id") != jx::s(s, "id") || !safe.match(jx::q(s, "id")).hasMatch()) continue;
    Song k;
    k.id = jx::q(s, "id"); k.name = jx::q(s, "title"); k.a = jx::d(r, "start"); k.b = jx::d(r, "end");
    for (const json& x : regions) if (jx::s(x, "kind") == "SECTION" && safe.match(jx::q(x, "id")).hasMatch() && jx::d(x, "start") >= k.a - 1e-6 && jx::d(x, "start") < k.b - 1e-6) k.sections.push_back({jx::q(x, "id"), jx::q(x, "name"), jx::d(x, "start"), std::min(jx::d(x, "end"), k.b), jx::argb(x)});
    std::sort(k.sections.begin(), k.sections.end(), [](const Part& a, const Part& b) { return a.a < b.a; });
    out.push_back(std::move(k));
    break;
  }
  return out;
}
}  // namespace tram::live
