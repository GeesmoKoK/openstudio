#include "mixer_ops.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include "sonora/processor_registry.h"
#include "controls.h"
#include "plugin_editor.h"

namespace tram::mix {
using namespace tram::ui;

bool isChannel(const json& t) { return js(t, "kind", "AUDIO") != "MIDI"; }
std::string kindOf(const json& t) {
  if (jv(jo(t, "extra"), "cue", false)) return "CUE";
  const std::string k = js(t, "kind", "AUDIO");
  if (k == "GROUP" || k == "FOLDER") return "BUS";
  if (k == "AUX") return "FX";
  if (k == "MASTER" || k == "MONITOR") return "MAIN";
  return k;
}
const json* slot(const json& t, const std::string& fx) {
  for (const auto& x : ja(jo(t, "fx"), "slots")) if (js(x, "id") == fx) return &x;
  return nullptr;
}
json* slot(json& t, const std::string& fx) { return const_cast<json*>(slot(std::as_const(t), fx)); }
const json* send(const json& t, const std::string& id) {
  for (const auto& x : ja(t, "sends")) if (js(x, "id") == id) return &x;
  return nullptr;
}
json* send(json& t, const std::string& id) { return const_cast<json*>(send(std::as_const(t), id)); }
namespace {
// Every value is written on insertion: the engine keeps a parameter that disappears from `params`, so undoing the
// first change of a parameter would otherwise not be heard.
json defaults(const std::string& pid) {
  json m = json::object();
  if (pid.rfind("sonora.", 0) == 0) for (const Param& p : pluginParams(pid)) m[std::to_string(p.id)] = p.def;
  return m;
}
json& need(json& p, const std::string& id) {
  json* t = Doc::track(p, id);
  if (!t) throw std::runtime_error("no such channel: " + id);
  return *t;
}
template <class F> void eachTrack(json& p, F f) { for (auto& t : arr(p, "tracks")) f(t); if (p.contains("master")) f(p["master"]); }
bool contains(const json& a, const std::string& v) { return std::any_of(a.begin(), a.end(), [&](const json& x) { return x.is_string() && x.get<std::string>() == v; }); }
template <class F> void eraseIf(json& a, F f) { a.erase(std::remove_if(a.begin(), a.end(), f), a.end()); }
const char* groupParam(const std::string& k) {
  static const std::map<std::string, const char*> m = {{"volume", "VOLUME"}, {"pan", "PAN"}, {"panR", "PAN"}, {"width", "PAN"}, {"mute", "MUTE"}, {"solo", "SOLO"},
                                                       {"recArm", "REC_ARM"}, {"monitor", "MONITOR"}, {"phaseInvert", "POLARITY"}, {"inserts", "INSERTS"}, {"sends", "SENDS"}};
  auto it = m.find(k);
  return it == m.end() ? nullptr : it->second;
}
void followMain(json& t) {  // locked cue sends copy the main mix
  if (!t.contains("sends")) return;
  for (auto& x : t["sends"])
    if (jv(jo(x, "extra"), "followMain", false)) { x["level"] = jv(t, "volume", 1.0); x["pan"] = jv(t, "pan", 0.0); }
}
}  // namespace

Ids linked(const json& p, const std::string& id, const char* key) {
  Ids out{id};
  const char* gp = groupParam(key);
  const json* t = Doc::track(p, id);
  if (!gp || !t) return out;
  static const json defaults = {"VOLUME", "MUTE", "SOLO", "REC_ARM", "SELECTION"};
  std::set<std::string> active;
  for (const auto& g : ja(p, "groups"))
    if (jv(g, "active", true) && contains(ja(*t, "groupIds"), js(g, "id")) && contains(g.contains("params") ? ja(g, "params") : defaults, gp)) active.insert(js(g, "id"));
  if (active.empty()) return out;
  for (const auto& o : ja(p, "tracks")) {
    const std::string oid = js(o, "id");
    if (oid == id) continue;
    for (const auto& g : ja(o, "groupIds")) if (g.is_string() && active.count(g.get<std::string>())) { out.push_back(oid); break; }
  }
  return out;
}

void setValue(json& p, const json& base, const std::string& id, const char* key, double v, bool link) {
  const bool gain = !std::strcmp(key, "volume") || !std::strcmp(key, "trim");
  const double def = gain || !std::strcmp(key, "width") ? 1.0 : 0.0;
  const json* b = Doc::track(base, id);
  const double from = b ? jv(*b, key, def) : def;
  for (const std::string& o : link ? linked(p, id, key) : Ids{id}) {
    json* t = Doc::track(p, o);
    const json* ob = Doc::track(base, o);
    if (!t) continue;
    double nv = v;
    if (o != id && ob) {  // relative: keep dB offset (gain) or distance (pan)
      const double ov = jv(*ob, key, def);
      nv = gain ? (from > 1e-5 ? ov * v / from : ov) : ov + (v - from);
    }
    if (gain) nv = std::clamp(nv, 0.0, toGain(!std::strcmp(key, "trim") ? 24 : kTopDb));
    else nv = std::clamp(nv, !std::strcmp(key, "width") ? 0.0 : -1.0, !std::strcmp(key, "width") ? 2.0 : 1.0);
    (*t)[key] = nv;
    followMain(*t);
  }
}
void setFlag(json& p, const Ids& ids, const char* key, bool on, bool link) {
  for (const auto& id : ids)
    for (const auto& o : link ? linked(p, id, key) : Ids{id})
      if (json* t = Doc::track(p, o)) {
        if (on && jv(jo(*t, "extra"), "disabled", false) && (!std::strcmp(key, "solo") || !std::strcmp(key, "recArm") || !std::strcmp(key, "monitor"))) continue;  // it would only silence the others
        if (!std::strcmp(key, "monitor")) (*t)[key] = on ? "ON" : "AUTO"; else (*t)[key] = on; }
}
void onlyFlag(json& p, const Ids& ids, const char* key) {
  const bool mon = !std::strcmp(key, "monitor");
  auto is = [&](const json& t) { return mon ? js(t, key, "AUTO") == "ON" : jv(t, key, false); };
  auto own = [&](const json& t) { return std::find(ids.begin(), ids.end(), js(t, "id")) != ids.end(); };
  auto able = [&](const json& t) { return !jv(jo(t, "extra"), "disabled", false); };
  bool alone = true;
  eachTrack(p, [&](json& t) { if (able(t) || is(t)) alone &= is(t) == own(t); });
  eachTrack(p, [&](json& t) { const bool on = own(t) && able(t) && !alone; if (on == is(t)) return; if (mon) t[key] = on ? "ON" : "AUTO"; else t[key] = on; });
}
void soloOnly(json& p, const Ids& ids) {
  eachTrack(p, [&](json& t) { const bool on = std::find(ids.begin(), ids.end(), js(t, "id")) != ids.end(); if (on || jv(t, "solo", false)) t["solo"] = on; });
}
void cyclePanMode(json& p, const std::string& id) {
  static const char* m[] = {"BALANCE", "STEREO", "DUAL", "BINAURAL", "MONO"};
  json& t = need(p, id);
  const std::string cur = js(t, "panMode", "BALANCE");
  int i = 0;
  while (i < 5 && cur != m[i]) ++i;
  t["panMode"] = m[(i + 1) % 5];
  if (t["panMode"] == "DUAL" && !t.contains("panR")) { t["pan"] = -1.0; t["panR"] = 1.0; }
}

// ---------------------------------------------------------------- inserts
std::string addInsert(json& p, const std::string& track, const std::string& pid, const std::string& name, bool instrument, int index) {
  json& t = need(p, track);
  json& sl = arr(obj(t, "fx"), "slots");
  json x = {{"id", newId("fx")}, {"pluginId", pid}, {"name", name}, {"position", "PRE_FADER"}, {"params", defaults(pid)}};
  if (pid.rfind("vst3:", 0) == 0) x["format"] = "VST3";
  ui::startPreset(x);
  if (instrument) { x["extra"] = {{"instrument", true}}; index = 0; }
  const int n = int(sl.size());
  sl.insert(sl.begin() + (index < 0 || index > n ? n : index), x);
  return x["id"];
}
void replaceInsert(json& p, const std::string& track, const std::string& fx, const std::string& pid, const std::string& name) {
  json* x = slot(need(p, track), fx);
  if (!x) return;
  json n = {{"id", js(*x, "id")}, {"pluginId", pid}, {"name", name}, {"position", js(*x, "position", "POST_FADER")}, {"params", defaults(pid)}, {"bypass", jv(*x, "bypass", false)}};
  if (pid.rfind("vst3:", 0) == 0) n["format"] = "VST3";
  ui::startPreset(n);
  if (x->contains("sidechainSource")) n["sidechainSource"] = (*x)["sidechainSource"];
  if (jv(jo(*x, "extra"), "instrument", false)) n["extra"] = {{"instrument", true}};
  // automation written for the previous plug-in would drive unrelated parameters
  if (json* t = Doc::track(p, track); t->contains("automation"))
    eraseIf((*t)["automation"], [&](const json& l) { const std::string tg = js(l, "target"), pre = "fx:" + fx + ":"; return tg.rfind(pre, 0) == 0 && tg != pre + "bypass" && tg != pre + "wet"; });
  *x = n;
}
void removeInsert(json& p, const std::string& track, const std::string& fx) {
  json& t = need(p, track);
  eraseIf(arr(obj(t, "fx"), "slots"), [&](const json& x) { return js(x, "id") == fx; });
  if (t.contains("automation")) eraseIf(t["automation"], [&](const json& l) { return js(l, "target").rfind("fx:" + fx + ":", 0) == 0; });
}
void moveInsert(json& p, const std::string& track, const std::string& fx, int index) {
  json& sl = arr(obj(need(p, track), "fx"), "slots");
  for (int i = 0; i < int(sl.size()); ++i)
    if (js(sl[i], "id") == fx) {
      json x = sl[i];
      sl.erase(i);
      sl.insert(sl.begin() + std::clamp(index, 0, int(sl.size())), x);
      return;
    }
}
std::string copyInsert(json& p, const std::string& from, const std::string& fx, const std::string& to, int index) {
  const json* x = slot(std::as_const(need(p, from)), fx);
  if (!x) return {};
  json c = *x;
  c["id"] = newId("fx");
  if (js(c, "sidechainSource") == to || (!js(c, "sidechainSource").empty() && feeds(p, to, js(c, "sidechainSource")))) c.erase("sidechainSource");
  json& sl = arr(obj(need(p, to), "fx"), "slots");
  const int n = int(sl.size());
  sl.insert(sl.begin() + (index < 0 || index > n ? n : index), c);
  return c["id"];
}
void pasteChannel(json& p, const json& from, const Ids& to) {
  const bool dry = kindOf(from) == "VCA";
  auto instrument = [](const json& x) { return jv(jo(x, "extra"), "instrument", false) || js(x, "position") == "INPUT"; };
  auto cue = [&](const json& s) { const json* t = Doc::track(p, js(s, "targetTrackId")); return t && kindOf(*t) == "CUE"; };
  for (const auto& id : to) {
    json& t = need(p, id);
    if (id == js(from, "id")) continue;
    t["volume"] = jv(from, "volume", 1.0);
    if (dry || kindOf(t) == "VCA") continue;
    for (const char* k : {"pan", "panR", "width", "panMode"}) if (from.contains(k)) t[k] = from[k]; else t.erase(k);
    Ids old;
    for (const auto& x : ja(jo(t, "fx"), "slots")) if (!instrument(x)) old.push_back(js(x, "id"));
    for (const auto& x : old) removeInsert(p, id, x);
    for (json x : ja(jo(from, "fx"), "slots")) {
      if (instrument(x)) continue;
      x["id"] = newId("fx");
      if (const std::string sc = js(x, "sidechainSource"); !sc.empty() && (!Doc::track(p, sc) || feeds(p, id, sc))) x.erase("sidechainSource");
      arr(obj(need(p, id), "fx"), "slots").push_back(std::move(x));
    }
    if (id == "master" || js(from, "id") == "master") continue;  // the main channel has no sends
    old.clear();
    for (const auto& x : ja(t, "sends")) if (!cue(x)) old.push_back(js(x, "id"));
    for (const auto& x : old) removeSend(p, id, x);
    for (json x : ja(from, "sends")) {
      const std::string target = js(x, "targetTrackId");
      if (cue(x) || target == id || !Doc::track(p, target) || feeds(p, target, id)) continue;
      x["id"] = newId("snd");
      arr(need(p, id), "sends").push_back(std::move(x));
    }
  }
}
void copyChain(json& p, const std::string& from, const Ids& to) {
  const json src = ja(jo(need(p, from), "fx"), "slots");
  for (const auto& id : to) if (id != from) for (const auto& x : src) if (!jv(jo(x, "extra"), "instrument", false)) copyInsert(p, from, js(x, "id"), id);
}

std::string instrumentOf(const json& t) {
  for (const auto& x : ja(jo(t, "fx"), "slots")) if (const auto* d = sonora::ProcessorRegistry::find(js(x, "pluginId")); jv(jo(x, "extra"), "instrument", false) || (d && d->isInstrument)) return js(x, "id");
  return {};
}
bool played(const json& p, const json& t) {
  if (!ja(t, "clips").empty() || jv(t, "recArm", false) || js(t, "monitor", "AUTO") == "ON" || js(jo(t, "input"), "kind") == "TRACK") return true;
  for (const auto& o : ja(p, "tracks")) if (js(jo(o, "output"), "targetTrackId") == js(t, "id")) return true;
  return false;
}
int removeUnusedInstruments(json& p) {
  std::vector<std::pair<std::string, std::string>> out;
  for (const auto& t : ja(p, "tracks")) if (const std::string fx = instrumentOf(t); !fx.empty() && !played(p, t)) out.emplace_back(js(t, "id"), fx);
  for (const auto& [t, fx] : out) removeInsert(p, t, fx);
  return int(out.size());
}
void setInstrument(json& p, const std::string& track, const std::string& pluginId, const std::string& name) {
  if (const std::string old = instrumentOf(need(p, track)); old.empty()) addInsert(p, track, pluginId, name, true); else replaceInsert(p, track, old, pluginId, name);
}

// ---------------------------------------------------------------- routing
static bool reaches(const json& p, const std::string& from, const std::string& to, bool around) {
  std::set<std::string> seen;
  Ids todo{from};
  while (!todo.empty()) {
    const std::string id = todo.back();
    todo.pop_back();
    if (id == to && !around) return true;
    around = false;
    if (!seen.insert(id).second) continue;
    if (const json* t = Doc::track(p, id); t && id != "master") {
      const json& o = jo(*t, "output");
      const std::string k = js(o, "kind", "PARENT");
      if (k == "TRACK") todo.push_back(js(o, "targetTrackId"));
      else if (k == "PARENT" && !js(*t, "parentId").empty()) todo.push_back(js(*t, "parentId"));
      else if (k == "PARENT" || k == "MASTER") todo.push_back("master");
      for (const auto& x : ja(*t, "sends")) if (!js(x, "targetTrackId").empty()) todo.push_back(js(x, "targetTrackId"));
    }
    for (const auto& t : ja(p, "tracks")) if (const json& in = jo(t, "input"); js(in, "kind") == "TRACK" && js(in, "sourceTrackId") == id) todo.push_back(js(t, "id"));
    auto sc = [&](const json& t) { for (const auto& x : ja(jo(t, "fx"), "slots")) if (js(x, "sidechainSource") == id) todo.push_back(js(t, "id")); };
    for (const auto& t : ja(p, "tracks")) sc(t);
    if (p.contains("master")) sc(p["master"]);
  }
  return false;
}
bool feeds(const json& p, const std::string& from, const std::string& to) { return reaches(p, from, to, false); }
bool inLoop(const json& p, const std::string& id) { return reaches(p, id, id, true); }
std::string addSend(json& p, const std::string& track, const std::string& target, const char* point) {
  if (track == target || track == "master" || feeds(p, target, track)) return {};
  json x = {{"id", newId("snd")}, {"targetTrackId", target}, {"level", 1.0}, {"pan", 0.0}, {"point", point}};
  if (const json* to = Doc::track(p, target); to && kindOf(*to) != "CUE") x["followPan"] = true;  // a cue send is tied to the whole main mix, or to nothing
  arr(need(p, track), "sends").push_back(x);
  return x["id"];
}
std::string copySend(json& p, const std::string& from, const std::string& id, const std::string& to) {
  const json* x = send(need(p, from), id);
  if (!x || to == "master" || kindOf(need(p, to)) == "VCA") return {};
  const std::string target = js(*x, "targetTrackId");
  if (target == to || feeds(p, target, to)) return {};
  json c = *x;
  for (json& s : arr(need(p, to), "sends")) if (js(s, "targetTrackId") == target && jv(s, "sidechain", false) == jv(c, "sidechain", false)) { c["id"] = s["id"]; s = c; followMain(need(p, to)); return c["id"]; }  // it sends there already: once is enough
  c["id"] = newId("snd");
  arr(need(p, to), "sends").push_back(c);
  followMain(need(p, to));  // one tied to the main mix takes that of its new channel
  return c["id"];
}
// Automation and controller links of what is now called something else on another channel.
static void moveLanes(json& p, const std::string& from, const std::string& was, const std::string& to, const std::string& now) {
  json take = json::array();
  if (json& t = need(p, from); t.contains("automation")) for (const json& l : t["automation"]) if (js(l, "target").rfind(was, 0) == 0) { take.push_back(l); take.back()["target"] = now + js(l, "target").substr(was.size()); }
  for (const json& l : take) { json& a = arr(need(p, to), "automation"); eraseIf(a, [&](const json& o) { return js(o, "target") == js(l, "target"); }); a.push_back(l); }
  if (p.contains("extra") && p["extra"].contains("midiLinks")) for (json& l : p["extra"]["midiLinks"]) if (js(l, "track") == from && js(l, "target").rfind(was, 0) == 0) { l["target"] = now + js(l, "target").substr(was.size()); l["track"] = to; }
}
std::string moveSend(json& p, const std::string& from, const std::string& id, const std::string& to) {
  const std::string now = copySend(p, from, id, to);
  if (now.empty()) return {};
  moveLanes(p, from, "send:" + id + ":", to, "send:" + now + ":");
  removeSend(p, from, id);
  return now;
}
std::string moveInsertTo(json& p, const std::string& from, const std::string& fx, const std::string& to, int index) {
  const std::string now = copyInsert(p, from, fx, to, index);
  if (now.empty()) return {};
  moveLanes(p, from, "fx:" + fx + ":", to, "fx:" + now + ":");
  removeInsert(p, from, fx);
  return now;
}
static bool ownInsert(const json& x) { return jv(jo(x, "extra"), "instrument", false) || js(x, "position") == "INPUT"; }
void clearInserts(json& p, const std::string& track) {
  Ids all;
  for (const json& x : ja(jo(need(p, track), "fx"), "slots")) if (!ownInsert(x)) all.push_back(js(x, "id"));
  for (const auto& x : all) removeInsert(p, track, x);
}
void clearSends(json& p, const std::string& track, bool cue) {
  Ids all;
  for (const json& x : ja(need(p, track), "sends")) if (const json* t = Doc::track(p, js(x, "targetTrackId")); (t && kindOf(*t) == "CUE") == cue) all.push_back(js(x, "id"));
  for (const auto& x : all) removeSend(p, track, x);
}
Ids wide(const json& p, const Ids& ids, const char* key) {
  Ids out;
  for (const auto& id : ids) for (const auto& o : linked(p, id, key)) if (const json* t = Doc::track(p, o); t && kindOf(*t) != "VCA" && std::find(out.begin(), out.end(), o) == out.end()) out.push_back(o);
  return out;
}
std::vector<std::pair<std::string, std::string>> twins(const json& p, const std::string& track, const std::string& id, bool sends) {
  std::vector<std::pair<std::string, std::string>> out;
  const json* t = Doc::track(p, track);
  auto list = [&](const json& x) -> const json& { return sends ? ja(x, "sends") : ja(jo(x, "fx"), "slots"); };
  auto like = [&](const json& a, const json& b) { return sends ? js(a, "targetTrackId") == js(b, "targetTrackId") && jv(a, "sidechain", false) == jv(b, "sidechain", false) : js(a, "pluginId") == js(b, "pluginId") && ownInsert(a) == ownInsert(b); };
  const json* me = t ? (sends ? send(*t, id) : slot(*t, id)) : nullptr;
  if (!me) return out;
  out.push_back({track, id});
  int nth = 0;  // the second compressor goes with the second one there
  for (const json& x : list(*t)) { if (js(x, "id") == id) break; nth += like(x, *me); }
  for (const auto& o : wide(p, {track}, sends ? "sends" : "inserts")) if (o != track) {
    int n = nth;
    for (const json& x : list(*Doc::track(p, o))) if (like(x, *me) && n-- == 0) { out.push_back({o, js(x, "id")}); break; }
  }
  return out;
}
static std::vector<std::pair<std::string, std::string>> twinsIf(const json& p, const std::string& track, const std::string& id, bool sends, bool link) {
  return link ? twins(p, track, id, sends) : std::vector<std::pair<std::string, std::string>>{{track, id}};
}
void onTwins(json& p, const std::string& track, const std::string& id, bool sends, bool link, const std::function<void(json&)>& fn) {
  auto at = [&](const std::string& t, const std::string& x) -> json* { json* k = Doc::track(p, t); return !k ? nullptr : sends ? send(*k, x) : slot(*k, x); };
  const auto all = twinsIf(p, track, id, sends, link);
  json* me = at(track, id);
  if (!me) return;
  const json was = *me;
  fn(*me);
  const json now = *me;
  for (const auto& [t, x] : all) if (json* o = t == track ? nullptr : at(t, x)) {
    for (const auto& [k, v] : now.items()) if (!was.contains(k) || was[k] != v) (*o)[k] = v;
    for (const auto& [k, v] : was.items()) if (!now.contains(k)) o->erase(k);
  }
}
void removeTwins(json& p, const std::string& track, const std::string& id, bool sends, bool link) {
  for (const auto& [t, x] : twinsIf(p, track, id, sends, link)) if (sends) removeSend(p, t, x); else removeInsert(p, t, x);
}
std::string addInserts(json& p, const std::string& track, const std::string& pid, const std::string& name, bool instrument, int index, bool link) {
  if (link && !instrument) for (const auto& o : wide(p, {track}, "inserts")) if (o != track) addInsert(p, o, pid, name, false, index);
  return addInsert(p, track, pid, name, instrument, index);
}
std::string addSends(json& p, const std::string& track, const std::string& target, const char* point, bool link) {
  auto one = [&](const std::string& t) {
    for (const json& x : ja(need(p, t), "sends")) if (js(x, "targetTrackId") == target && !jv(x, "sidechain", false)) return js(x, "id");
    return addSend(p, t, target, point);
  };
  const std::string id = one(track);
  if (!id.empty() && link) for (const auto& o : wide(p, {track}, "sends")) if (o != track) one(o);
  return id;
}
void sendLevel(json& p, const json& base, const std::string& track, const std::string& id, double g, bool link) {
  auto was = [&](const std::string& t, const std::string& x) { const json* k = Doc::track(base, t); const json* s = k ? send(*k, x) : nullptr; return s ? jv(*s, "level", 1.0) : 1.0; };
  const double from = was(track, id);
  for (const auto& [t, x] : twinsIf(p, track, id, true, link)) if (json* k = Doc::track(p, t)) if (json* n = send(*k, x)) {
    (*n)["level"] = t == track ? g : from > 1e-5 ? std::clamp(was(t, x) * g / from, 0.0, toGain(kTopDb)) : was(t, x);
    if (n->contains("extra")) (*n)["extra"].erase("followMain");
  }
}
void removeSend(json& p, const std::string& track, const std::string& id) {
  json& t = need(p, track);
  eraseIf(arr(t, "sends"), [&](const json& x) { return js(x, "id") == id; });
  if (t.contains("automation")) eraseIf(t["automation"], [&](const json& l) { return js(l, "target").rfind("send:" + id + ":", 0) == 0; });
}
bool setOutput(json& p, const std::string& track, const std::string& kind, const std::string& target, int hw) {
  if (kind == "TRACK" && (target == track || feeds(p, target, track))) return false;
  json o = {{"kind", kind}};
  if (kind == "TRACK") o["targetTrackId"] = target;
  if (kind == "HARDWARE") o["hw"] = {{"start", hw}, {"count", 2}};
  need(p, track)["output"] = o;
  return true;
}
bool setSidechain(json& p, const std::string& track, const std::string& fx, const std::string& source) {
  json* x = slot(need(p, track), fx);
  if (!x) return false;
  if (source.empty()) { x->erase("sidechainSource"); return true; }
  if (source == track || feeds(p, track, source)) return false;
  (*x)["sidechainSource"] = source;
  return true;
}
Ids feeders(const json& p, const std::string& id) {
  Ids v;
  for (const auto& t : ja(p, "tracks")) {
    if (!isChannel(t) || kindOf(t) == "VCA") continue;
    const json& o = jo(t, "output");
    const std::string k = js(o, "kind", "PARENT");
    bool in = (k == "TRACK" && js(o, "targetTrackId") == id) || (k == "PARENT" && js(t, "parentId") == id);
    for (const auto& s : ja(t, "sends")) in |= js(s, "targetTrackId") == id;
    if (in) v.push_back(js(t, "id"));
  }
  return v;
}
QString outputName(const json& p, const json& t) {
  const json& o = jo(t, "output");
  const std::string k = js(o, "kind", "PARENT");
  std::string target = k == "TRACK" ? js(o, "targetTrackId") : k == "PARENT" ? js(t, "parentId") : "";
  if (k == "NONE") return QObject::tr("No output");
  if (k == "HARDWARE") { const int n = jv(jo(o, "hw"), "start", 0); return QObject::tr("Out %1+%2").arg(n + 1).arg(n + 2); }
  const json* d = Doc::track(p, target.empty() ? "master" : target);
  return d ? jq(*d, "name", "Main") : QObject::tr("Main");
}

// ---------------------------------------------------------------- channels
std::string addChannel(json& p, const char* kind, const std::string& name) {
  json t = {{"id", newId("trk")}, {"name", name}, {"kind", kind}, {"volume", 1.0}, {"pan", 0.0}, {"clips", json::array()}, {"sends", json::array()}, {"fx", {{"slots", json::array()}}}};
  if (!std::strcmp(kind, "AUDIO")) t["input"] = {{"kind", "AUDIO_HW"}, {"hw", {{"start", 0}, {"count", 2}}}};
  if (!std::strcmp(kind, "INSTRUMENT")) t["input"] = {{"kind", "MIDI_ALL"}};
  arr(p, "tracks").push_back(t);
  return t["id"];
}
void removeChannels(json& p, const Ids& ids) {
  auto gone = [&](const std::string& id) { return id != "master" && std::find(ids.begin(), ids.end(), id) != ids.end(); };
  std::map<std::string, std::string> parent;
  for (const auto& t : ja(p, "tracks")) if (gone(js(t, "id"))) parent[js(t, "id")] = js(t, "parentId");
  eraseIf(arr(p, "tracks"), [&](const json& t) { return gone(js(t, "id")); });
  eachTrack(p, [&](json& t) {
    for (std::string up = js(t, "parentId"); parent.count(up);) { up = parent[up]; if (up.empty()) t.erase("parentId"); else t["parentId"] = up; }
    if (js(jo(t, "output"), "kind") == "TRACK" && gone(js(jo(t, "output"), "targetTrackId"))) t["output"] = {{"kind", "PARENT"}};
    if (t.contains("sends")) eraseIf(t["sends"], [&](const json& x) { return gone(js(x, "targetTrackId")); });
    if (t.contains("vcaIds")) eraseIf(t["vcaIds"], [&](const json& x) { return x.is_string() && gone(x.get<std::string>()); });
    if (t.contains("fx")) for (auto& x : arr(t["fx"], "slots")) if (gone(js(x, "sidechainSource"))) x.erase("sidechainSource");
  });
}
void assignVca(json& p, const Ids& ids, const std::string& vca, bool on) {
  for (const auto& id : ids) {
    if (id == vca || id == "master") continue;
    json& v = arr(need(p, id), "vcaIds");
    eraseIf(v, [&](const json& x) { return x == vca; });
    if (on) v.push_back(vca);
  }
}
std::string addCue(json& p, const std::string& name, int hw) {
  const std::string id = addChannel(p, "AUX", name);
  json& c = need(p, id);
  c["output"] = {{"kind", "HARDWARE"}, {"hw", {{"start", hw}, {"count", 2}}}};
  c["soloSafe"] = true;
  c["extra"] = {{"cue", true}};
  Ids src;
  for (const auto& t : ja(p, "tracks")) { const std::string k = kindOf(t); if (k == "AUDIO" || k == "INSTRUMENT" || k == "FX") src.push_back(js(t, "id")); }
  for (const auto& t : src) if (const std::string sid = addSend(p, t, id, "PRE_FADER"); !sid.empty()) (*send(need(p, t), sid))["extra"] = {{"cue", true}, {"followMain", true}};
  cueFromMain(p, id);
  return id;
}
void cueFromMain(json& p, const std::string& cue) {
  for (auto& t : arr(p, "tracks"))
    if (t.contains("sends")) for (auto& x : t["sends"]) if (js(x, "targetTrackId") == cue) { x["level"] = jv(t, "volume", 1.0); x["pan"] = jv(t, "pan", 0.0); }
}

// ---------------------------------------------------------------- groups, scenes
std::string addGroup(json& p, const Ids& ids, const std::string& name) {
  json g = {{"id", newId("grp")}, {"name", name}, {"active", true}, {"relative", true}, {"params", {"VOLUME", "MUTE", "SOLO", "REC_ARM", "SELECTION"}}};
  arr(p, "groups").push_back(g);
  for (const auto& id : ids) if (id != "master") arr(need(p, id), "groupIds").push_back(g["id"]);
  return g["id"];
}
void dropGroup(json& p, const std::string& id) {
  for (auto& t : arr(p, "tracks")) if (t.contains("groupIds")) eraseIf(t["groupIds"], [&](const json& g) { return g == json(id); });
  if (p.contains("groups")) eraseIf(p["groups"], [&](const json& g) { return js(g, "id") == id; });
}
void ungroup(json& p, const Ids& ids) {
  for (const auto& id : ids) if (json* t = Doc::track(p, id)) t->erase("groupIds");
  std::set<std::string> used;
  for (const auto& t : ja(p, "tracks")) for (const auto& g : ja(t, "groupIds")) used.insert(g.get<std::string>());
  if (p.contains("groups")) eraseIf(p["groups"], [&](const json& g) { return !used.count(js(g, "id")); });
}
namespace {
const std::vector<std::pair<const char*, int>>& sceneKeys() {
  static const std::vector<std::pair<const char*, int>> k = {{"volume", Levels}, {"pan", Levels}, {"panR", Levels}, {"width", Levels}, {"panMode", Levels}, {"trim", Levels},
      {"mute", Switches}, {"solo", Switches}, {"soloSafe", Switches}, {"phaseInvert", Switches}, {"sends", Sends}, {"fx", Inserts}};
  return k;
}
}
std::string storeScene(json& p, const std::string& name, const std::string& id) {
  json ch = json::object();
  eachTrack(p, [&](json& t) {
    if (!isChannel(t)) return;
    json c = json::object();
    for (auto& [k, part] : sceneKeys()) if (t.contains(k)) c[k] = t[k];
    c["mixerHidden"] = jv(jo(t, "extra"), "mixerHidden", false);
    ch[js(t, "id") == js(p["master"], "id") ? "master" : js(t, "id")] = c;
  });
  json& list = arr(obj(p, "extra"), "mixerScenes");
  for (auto& x : list) if (!id.empty() && js(x, "id") == id) { x["channels"] = ch; if (!name.empty()) x["name"] = name; return id; }
  json x = {{"id", newId("scn")}, {"name", name}, {"channels", ch}};
  list.push_back(x);
  return x["id"];
}
bool recallScene(json& p, const std::string& id, int parts, const Ids& only, int* dropped) {
  json ch;
  for (const auto& x : ja(jo(p, "extra"), "mixerScenes")) if (js(x, "id") == id) ch = jo(x, "channels");
  if (ch.is_null()) return false;
  for (auto& [tid, c] : ch.items()) {
    json* t = Doc::track(p, tid);
    if (!t || (!only.empty() && std::find(only.begin(), only.end(), tid) == only.end())) continue;  // removed since: skipped
    for (auto& [k, part] : sceneKeys()) {
      if (!(parts & part)) continue;
      if (c.contains(k)) (*t)[k] = c[k]; else t->erase(k);
    }
    if (parts & Visibility) { if (jv(c, "mixerHidden", false)) obj(*t, "extra")["mixerHidden"] = true; else if (t->contains("extra")) (*t)["extra"].erase("mixerHidden"); }
    // targets deleted after the scene was stored
    if (t->contains("sends")) eraseIf((*t)["sends"], [&](const json& x) { const std::string g = js(x, "targetTrackId"); return !g.empty() && !Doc::track(p, g); });
  }
  // the outputs and inputs may have changed since: what would close a loop now stays out
  int out = 0;
  for (auto& [tid, c] : ch.items()) {
    if (!Doc::track(p, tid) || (!only.empty() && std::find(only.begin(), only.end(), tid) == only.end()) || !inLoop(p, tid)) continue;
    if (parts & Sends) {
      Ids bad;
      for (const auto& x : ja(*Doc::track(p, tid), "sends")) if (const std::string g = js(x, "targetTrackId"); !g.empty() && feeds(p, g, tid)) bad.push_back(js(x, "id"));
      for (const auto& x : bad) removeSend(p, tid, x);
      out += int(bad.size());
    }
    if (parts & Inserts && inLoop(p, tid)) {
      std::set<std::string> bad;
      for (const auto& x : ja(jo(*Doc::track(p, tid), "fx"), "slots")) if (const std::string g = js(x, "sidechainSource"); !g.empty() && feeds(p, tid, g)) bad.insert(js(x, "id"));
      if (!bad.empty()) for (auto& x : arr(obj(*Doc::track(p, tid), "fx"), "slots")) if (bad.count(js(x, "id"))) x.erase("sidechainSource");
      out += int(bad.size());
    }
  }
  if (dropped) *dropped = out;
  return true;
}
void removeScene(json& p, const std::string& id) { eraseIf(arr(obj(p, "extra"), "mixerScenes"), [&](const json& x) { return js(x, "id") == id; }); }
}  // namespace tram::mix
