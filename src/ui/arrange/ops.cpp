#include "ops.h"
#include "ui/editors/midi_ops.h"
#include <QRegularExpression>
#include "sonora/processor_registry.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <map>
#include <set>

namespace tram::ops {
namespace {
constexpr double kEps = 1e-9;
bool beats(const json& o, const char* def) { return jx::s(o, "timeBase", def) == "BEATS"; }
std::string kind(const json& t) { return jx::s(t, "kind", "AUDIO"); }
bool accepts(const json& track, const json& clip) {
  const std::string k = kind(track);
  return isMidi(clip) ? k == "INSTRUMENT" || k == "MIDI" : k == "AUDIO";
}
void eraseIf(json& a, const std::function<bool(const json&)>& f) {
  json out = json::array();
  for (json& e : a) if (!f(e)) out.push_back(std::move(e));
  a = std::move(out);
}
void refreshIds(json& clip) {
  clip["id"] = newId("clp");
  for (json& t : jx::arr(clip, "takes")) {
    t["id"] = newId("tke");
    json& src = jx::obj(t, "source");
    if (src.contains("midi") && src["midi"].is_object()) src["midi"]["id"] = newId("mid");
  }
}
}  // namespace

const json* activeTake(const json& c) {
  const json& t = jx::arr(c, "takes");
  const int n = jx::i(c, "activeTake");
  return n >= 0 && n < int(t.size()) ? &t[n] : nullptr;
}
json* activeTake(json& c) { return const_cast<json*>(activeTake(std::as_const(c))); }
bool isPart(const json& c) { const json* t = activeTake(c); return t && jx::s(jx::at(*t, "source"), "kind") == "PART"; }
bool isMidi(const json& c) { const json* t = activeTake(c); return t && jx::s(jx::at(*t, "source"), "kind") == "MIDI"; }

double q0(const json& c, const TimeMap& m) { const double p = jx::d(c, "position"); return beats(c, "TIME") ? p : m.qn(p); }
double q1(const json& c, const TimeMap& m) { const double e = jx::d(c, "position") + jx::d(c, "length"); return beats(c, "TIME") ? e : m.qn(e); }
double secStart(const json& c, const TimeMap& m) { const double p = jx::d(c, "position"); return beats(c, "TIME") ? m.sec(p) : p; }
double secLen(const json& c, const TimeMap& m) { return beats(c, "TIME") ? m.sec(jx::d(c, "position") + jx::d(c, "length")) - m.sec(jx::d(c, "position")) : jx::d(c, "length"); }

void setStart(json& c, double q, const TimeMap& m) {
  q = std::max(0.0, q);
  if (std::abs(q - q0(c, m)) < kEps) return;
  c["position"] = beats(c, "TIME") ? q : m.sec(q);
}

// The event starts `d` seconds later (earlier when negative) over audio that stays where it is.
static void shiftHead(json& t, double d, double len) {
  json& marks = jx::arr(t, "stretchMarkers");
  const double off = jx::d(t, "startOffset");
  if (marks.empty()) { t["startOffset"] = off + d * jx::d(t, "playRate", 1); return; }
  if (d < 0) { t["startOffset"] = off + d * jx::d(t, "playRate", 1); marks.insert(marks.begin(), json{{"srcPos", off}, {"dstPos", 0.0}}); }
  else { t["startOffset"] = srcAt(t, d, len); eraseIf(marks, [&](const json& k) { return jx::d(k, "dstPos") <= d + 1e-6; }); }
  for (json& k : marks) k["dstPos"] = jx::d(k, "dstPos") - d;
}

void setBounds(json& c, double a, double b, const TimeMap& m) {
  a = std::max(0.0, a);
  const double oa = q0(c, m), ob = q1(c, m);
  const double s0 = secStart(c, m), s1 = s0 + secLen(c, m);
  const bool left = std::abs(a - oa) > kEps, right = std::abs(b - ob) > kEps;
  const double n0 = left ? m.sec(a) : s0, n1 = right ? m.sec(b) : s1;
  if (beats(c, "TIME")) {
    if (left) c["position"] = a;
    c["length"] = std::max(1e-4, (right ? b : ob) - (left ? a : oa));
  } else {
    if (left) c["position"] = n0;
    c["length"] = std::max(1e-4, n1 - n0);
  }
  for (json& t : jx::arr(c, "takes")) {
    const bool midi = jx::s(jx::at(t, "source"), "kind") == "MIDI";
    const double off = jx::d(t, "startOffset");
    if (midi) { if (left) t["startOffset"] = off + (a - oa); continue; }
    const double rate = jx::d(t, "playRate", 1);
    // Reversed audio reads the source backwards from its far end, so the right edge owns the offset.
    if (jx::b(t, "reverse")) { if (right) t["startOffset"] = off + (s1 - n1) * rate; }
    else if (left) shiftHead(t, n0 - s0, s1 - s0);
  }
  if (left)
    for (json& e : jx::arr(c, "envelopes")) {
      const double d = n0 - s0, v = autoValue(e, d);
      json& pts = jx::arr(e, "points");
      if (pts.empty()) continue;
      eraseIf(pts, [&](const json& p) { return jx::d(p, "time") <= d; });
      for (json& p : pts) p["time"] = jx::d(p, "time") - d;
      if (d > 0) pts.insert(pts.begin(), json{{"time", 0.0}, {"value", v}});
    }
  const double len = n1 - n0;
  for (const char* f : {"fadeIn", "fadeOut"})
    if (c.contains(f) && jx::d(c[f], "length") > len) c[f]["length"] = len;
}

void slip(json& c, double dq, const TimeMap& m) {
  const double a = q0(c, m), dsec = m.sec(a + dq) - m.sec(a);
  for (json& t : jx::arr(c, "takes")) {
    const bool midi = jx::s(jx::at(t, "source"), "kind") == "MIDI";
    if (!midi && !jx::b(t, "reverse")) { shiftHead(t, -dsec, secLen(c, m)); continue; }
    t["startOffset"] = jx::d(t, "startOffset") + (midi ? -dq : dsec * jx::d(t, "playRate", 1));
  }
}

void stretch(json& c, double nq1, const TimeMap& m) {
  const double a = q0(c, m), b = q1(c, m);
  if (nq1 <= a + 1e-3 || std::abs(nq1 - b) < kEps) return;
  const double oldSec = secLen(c, m), newSec = m.sec(nq1) - m.sec(a), f = (nq1 - a) / (b - a);
  c["length"] = beats(c, "TIME") ? nq1 - a : newSec;
  for (json& t : jx::arr(c, "takes")) {
    json& src = jx::obj(t, "source");
    if (jx::s(src, "kind") == "MIDI") {
      t["startOffset"] = jx::d(t, "startOffset") * f;
      if (!src.contains("midi") || !src["midi"].is_object()) continue;
      json& mid = src["midi"];
      mid["lengthQn"] = jx::d(mid, "lengthQn", 4) * f;
      for (json& n : jx::arr(mid, "notes")) { n["startQn"] = jx::d(n, "startQn") * f; n["lengthQn"] = jx::d(n, "lengthQn", .25) * f; }
      for (json& e : jx::arr(mid, "events")) e["positionQn"] = jx::d(e, "positionQn") * f;
    } else {
      t["playRate"] = jx::d(t, "playRate", 1) * oldSec / newSec;
      for (json& k : jx::arr(t, "stretchMarkers")) k["dstPos"] = jx::d(k, "dstPos") * newSec / oldSec;
    }
  }
  for (json& e : jx::arr(c, "envelopes")) for (json& p : jx::arr(e, "points")) p["time"] = jx::d(p, "time") * newSec / oldSec;
}

json splitClip(json& c, double q, const TimeMap& m) {
  json r = c;
  refreshIds(r);
  const double b = q1(c, m);
  setBounds(r, q, b, m);
  setBounds(c, q0(c, m), q, m);
  c.erase("fadeOut");
  r.erase("fadeIn");
  return r;
}

Ids keepParts(json& p, const std::string& id, const std::vector<std::pair<double, double>>& sec, double fade, const TimeMap& m) {
  Ids made;
  for (json& t : jx::arr(p, "tracks")) {
    json& clips = jx::arr(t, "clips");
    for (size_t i = 0; i < clips.size(); ++i) {
      if (jx::s(clips[i], "id") != id) continue;
      const json c = clips[i];
      const double start = secStart(c, m), len = secLen(c, m);
      clips.erase(clips.begin() + long(i));
      for (auto [a, b] : sec) {
        json k = c;
        refreshIds(k);
        setBounds(k, m.qn(start + a), m.qn(start + b), m);
        const double f = std::min(fade, (b - a) / 2);
        if (a > 1e-6) k["fadeIn"] = {{"length", f}, {"shape", "LINEAR"}};
        if (b < len - 1e-6) k["fadeOut"] = {{"length", f}, {"shape", "LINEAR"}};
        made.insert(jx::q(k, "id"));
        clips.push_back(std::move(k));
      }
      return made;
    }
  }
  return made;
}

int replaceAudio(json& p, const Ids& ids, const std::string& mediaId, double seconds) {
  int n = 0;
  forClips(p, ids, [&](json&, json& c) {
    json* t = activeTake(c);
    if (!t || isMidi(c) || isPart(c) || jx::b(c, "locked")) return;
    (*t)["source"] = {{"kind", "AUDIO"}, {"mediaId", mediaId}};
    for (const char* k : {"stretchMarkers", "transientMarkers"}) t->erase(k);  // they belong to the old recording
    if (jx::d(*t, "startOffset") >= seconds) (*t)["startOffset"] = 0.0;
    ++n;
  });
  return n;
}
double sourceSeconds(const json& p, const json& c) {
  const json* t = activeTake(c);
  if (!t) return 0;
  const std::string id = jx::s(jx::at(*t, "source"), "mediaId");
  for (const json& s : jx::arr(jx::at(p, "pool"), "sources"))
    if (jx::s(s, "id") == id) return jx::d(s, "sampleRate") > 0 ? jx::d(s, "lengthFrames") / jx::d(s, "sampleRate") : 0;
  return 0;
}

json newMidiClip(double q, double len, const std::string& name) {
  return {{"id", newId("clp")}, {"name", name}, {"position", q}, {"length", len}, {"timeBase", "BEATS"},
          {"takes", json::array({{{"id", newId("tke")}, {"source", {{"kind", "MIDI"}, {"midi", {{"id", newId("mid")}, {"lengthQn", len},
            {"notes", json::array()}, {"events", json::array()}}}}}}})}};
}
json newAudioClip(const std::string& media, double sec, double len, const std::string& name) {
  return {{"id", newId("clp")}, {"name", name}, {"position", sec}, {"length", len}, {"timeBase", "TIME"},
          {"takes", json::array({{{"id", newId("tke")}, {"name", name}, {"source", {{"kind", "AUDIO"}, {"mediaId", media}}}}})}};
}

const json* midiOf(const json& p, const json& take) {
  const json& src = jx::at(take, "source");
  if (jx::s(src, "kind") != "MIDI") return nullptr;
  if (jx::at(src, "midi").is_object()) return &src["midi"];
  const std::string id = jx::s(src, "midiId");
  if (!id.empty()) for (const json& m : jx::arr(p, "midiPool")) if (jx::s(m, "id") == id) return &m;
  return nullptr;
}
json* midiOf(json& p, json& take) { return const_cast<json*>(midiOf(std::as_const(p), std::as_const(take))); }
void separate(const json& p, json& c) {
  for (json& t : jx::arr(c, "takes")) {
    if (!t.contains("source") || jx::at(t["source"], "midi").is_object()) continue;
    const json* m = midiOf(p, t);
    if (!m) continue;
    json own = *m;
    own["id"] = newId("mid");
    t["source"].erase("midiId");
    t["source"]["midi"] = std::move(own);
  }
}
void share(json& p, json& c) {
  for (json& t : jx::arr(c, "takes")) {
    if (!t.contains("source") || !jx::at(t["source"], "midi").is_object()) continue;
    json m = t["source"]["midi"];
    m["id"] = newId("mid");
    t["source"].erase("midi");
    t["source"]["midiId"] = m["id"];
    jx::arr(p, "midiPool").push_back(std::move(m));
  }
}
std::set<std::string> sharedContent(const json& p) {
  std::set<std::string> once, more;
  for (const json& t : jx::arr(p, "tracks")) for (const json& c : jx::arr(t, "clips")) for (const json& k : jx::arr(c, "takes"))
    if (const std::string id = jx::s(jx::at(k, "source"), "midiId"); !id.empty() && !once.insert(id).second) more.insert(id);
  return more;
}

json heardNotes(const json& c, const TimeMap& m) {
  json out = json::array();
  const json* t = activeTake(c);
  if (!t) return out;
  const json& mid = jx::at(jx::at(*t, "source"), "midi");
  const double len = q1(c, m) - q0(c, m), off = jx::d(*t, "startOffset"), src = std::max(1e-3, jx::d(mid, "lengthQn", 4));
  const bool loop = jx::b(c, "loopSource");
  const int reps = loop ? std::min(100000, int(std::ceil((len + off) / src)) + 1) : 1;
  for (int r = 0; r < reps; ++r)
    for (const json& n : jx::arr(mid, "notes")) {
      const double s0 = jx::d(n, "startQn"), s = s0 - off + r * src;
      if ((loop && s0 >= src) || s < -kEps || s >= len) continue;
      json k = n;
      k["startQn"] = s;
      k["lengthQn"] = std::min(jx::d(n, "lengthQn", .25), len - s);
      const int pitch = jx::i(n, "pitch", 60) + int(std::lround(jx::d(*t, "pitchSemis")));
      if (pitch < 0 || pitch > 127) continue;
      k["pitch"] = pitch;
      k["velocity"] = std::clamp(int(std::lround(jx::i(n, "velocity", 100) * (1 + jx::d(*t, "velocityOffset")))), 1, 127);
      out.push_back(std::move(k));
    }
  return out;
}

void asPlayed(const json& take, json& n) {
  n["pitch"] = std::clamp(jx::i(n, "pitch", 60) - int(std::lround(jx::d(take, "pitchSemis"))), 0, 127);
  n["velocity"] = std::clamp(int(std::lround(jx::i(n, "velocity", 100) / std::max(.01, 1 + jx::d(take, "velocityOffset")))), 1, 127);
}

void forClips(json& p, const Ids& ids, const std::function<void(json&, json&)>& fn) {
  for (json& t : jx::arr(p, "tracks"))
    for (json& c : jx::arr(t, "clips")) if (ids.contains(jx::q(c, "id"))) fn(t, c);
}
const json* findClip(const json& p, const std::string& id, const json** owner) {
  for (const json& t : jx::arr(p, "tracks"))
    for (const json& c : jx::arr(t, "clips")) if (jx::s(c, "id") == id) { if (owner) *owner = &t; return &c; }
  return nullptr;
}

Ids expandGroups(const json& p, Ids ids, const TimeMap& m) {
  std::set<std::string> groups, editGroups;
  for (const json& g : jx::arr(p, "groups")) {
    if (!jx::b(g, "active", true)) continue;
    for (const json& k : jx::arr(g, "params")) if (k == "EDIT") editGroups.insert(jx::s(g, "id"));
  }
  struct Peer { std::string group; double a, b; int lane; };
  std::vector<Peer> peers;
  for (const json& t : jx::arr(p, "tracks"))
    for (const json& c : jx::arr(t, "clips")) {
      if (!ids.contains(jx::q(c, "id"))) continue;
      if (auto g = jx::s(c, "groupId"); !g.empty()) groups.insert(g);
      for (const json& g : jx::arr(t, "groupIds"))
        if (g.is_string() && editGroups.count(g)) peers.push_back({g, q0(c, m), q1(c, m), jx::i(c, "lane", -1)});
    }
  if (groups.empty() && peers.empty()) return ids;
  for (const json& t : jx::arr(p, "tracks"))
    for (const json& c : jx::arr(t, "clips")) {
      const auto g = jx::s(c, "groupId");
      bool in = !g.empty() && groups.count(g);
      for (const Peer& e : peers) {
        if (in) break;
        for (const json& tg : jx::arr(t, "groupIds"))
          in |= tg == e.group && jx::i(c, "lane", -1) == e.lane && std::abs(q0(c, m) - e.a) < 1e-3 && std::abs(q1(c, m) - e.b) < 1e-3;
      }
      if (in) ids.insert(jx::q(c, "id"));
    }
  return ids;
}

Ids splitAt(json& p, const Ids& ids, double q, const TimeMap& m) {
  Ids right;
  std::map<std::string, std::string> regroup;
  for (json& t : jx::arr(p, "tracks")) {
    json add = json::array();
    for (json& c : jx::arr(t, "clips")) {
      if (!ids.contains(jx::q(c, "id")) || jx::b(c, "locked") || q <= q0(c, m) + 1e-6 || q >= q1(c, m) - 1e-6) continue;
      json r = splitClip(c, q, m);
      separate(p, r);
      if (auto g = jx::s(r, "groupId"); !g.empty()) {
        auto& n = regroup[g];
        if (n.empty()) n = newId("cgr");
        r["groupId"] = n;
      }
      right.insert(jx::q(r, "id"));
      add.push_back(std::move(r));
    }
    for (json& r : add) t["clips"].push_back(std::move(r));
  }
  return right;
}

void rippleShift(json& t, int lane, double from, double dq, const TimeMap& m, const Ids& except) {
  for (json& c : jx::arr(t, "clips"))
    if (jx::i(c, "lane", -1) == lane && !jx::b(c, "locked") && !except.contains(jx::q(c, "id")) && q0(c, m) >= from - 1e-6)
      setStart(c, q0(c, m) + dq, m);
}

void removeClips(json& p, const Ids& ids, bool ripple, const TimeMap& m) {
  if (ripple) dropTakes(p, ids, m);
  for (json& t : jx::arr(p, "tracks")) {
    struct Gap { int lane; double a, b; };
    std::vector<Gap> gaps;
    eraseIf(jx::arr(t, "clips"), [&](const json& c) {
      if (!ids.contains(jx::q(c, "id")) || jx::b(c, "locked")) return false;
      gaps.push_back({jx::i(c, "lane", -1), q0(c, m), q1(c, m)});
      return true;
    });
    if (!ripple) continue;
    std::sort(gaps.begin(), gaps.end(), [](auto& a, auto& b) { return a.a > b.a; });
    for (const Gap& g : gaps) rippleShift(t, g.lane, g.b, g.a - g.b, m);
  }
}

void eraseRange(json& t, int lane, double a, double b, const TimeMap& m, const Ids& keep) {
  json out = json::array();
  for (json& c : jx::arr(t, "clips")) {
    const double x = q0(c, m), y = q1(c, m);
    if (jx::i(c, "lane", -1) != lane || keep.contains(jx::q(c, "id")) || jx::b(c, "locked") || y <= a + 1e-6 || x >= b - 1e-6) { out.push_back(std::move(c)); continue; }
    if (x < a - 1e-6 && y > b + 1e-6) {
      json r = splitClip(c, b, m);
      setBounds(c, x, a, m);
      out.push_back(std::move(c));
      out.push_back(std::move(r));
    } else if (x < a - 1e-6) { setBounds(c, x, a, m); c.erase("fadeOut"); out.push_back(std::move(c)); }
    else if (y > b + 1e-6) { setBounds(c, b, y, m); c.erase("fadeIn"); out.push_back(std::move(c)); }
  }
  t["clips"] = std::move(out);
}

void resolveOverlaps(json& p, const Ids& moved, bool xfade, const TimeMap& m) {
  for (json& t : jx::arr(p, "tracks")) {
    std::vector<std::array<double, 2>> spans;
    std::vector<int> lanes;
    for (json& c : jx::arr(t, "clips")) {
      if (!moved.contains(jx::q(c, "id")) || isMidi(c)) continue;
      const double a = q0(c, m), b = q1(c, m);
      double lo = a, hi = b;
      if (xfade)
        for (json& o : t["clips"]) {
          if (&o == &c || moved.contains(jx::q(o, "id")) || isMidi(o) || jx::i(o, "lane", -1) != jx::i(c, "lane", -1)) continue;
          const double x = q0(o, m), y = q1(o, m);
          if (x < a && y > a && y < b) { o["fadeOut"] = {{"length", 0.0}, {"shape", "EQUAL_POWER"}, {"auto", true}}; c["fadeIn"] = o["fadeOut"]; lo = std::max(lo, y); }
          else if (x > a && x < b && y > b) { o["fadeIn"] = {{"length", 0.0}, {"shape", "EQUAL_POWER"}, {"auto", true}}; c["fadeOut"] = o["fadeIn"]; hi = std::min(hi, x); }
        }
      if (hi > lo) { spans.push_back({lo, hi}); lanes.push_back(jx::i(c, "lane", -1)); }
    }
    for (size_t i = 0; i < spans.size(); ++i) eraseRange(t, lanes[i], spans[i][0], spans[i][1], m, moved);
  }
}

static json makePart(const std::vector<json>& v, const TimeMap& m);
bool glue(json& p, const Ids& ids, const TimeMap& m, QString* made) {
  json next = p;
  forClips(next, ids, [&](json&, json& c) { separate(p, c); });
  bool any = false;
  for (json& t : jx::arr(next, "tracks")) {
    std::map<int, std::vector<json>> byLane;
    for (const json& c : jx::arr(t, "clips")) if (ids.contains(jx::q(c, "id")) && !jx::b(c, "locked")) byLane[jx::i(c, "lane", -1)].push_back(c);
    for (auto& [lane, v] : byLane) {
      if (v.size() < 2) continue;
      std::sort(v.begin(), v.end(), [&](auto& a, auto& b) { return q0(a, m) < q0(b, m); });
      json g;
      if (std::all_of(v.begin(), v.end(), [](auto& c) { return isMidi(c); })) {
        const double a = q0(v[0], m);
        double b = a;
        for (auto& c : v) b = std::max(b, q1(c, m));
        g = newMidiClip(a, b - a, jx::s(v[0], "name"));
        json& mid = g["takes"][0]["source"]["midi"];
        const bool silent = std::all_of(v.begin(), v.end(), [](const json& c) { return jx::b(c, "mute"); });
        if (silent) g["mute"] = true;
        for (auto& c : v) {
          const bool mute = !silent && jx::b(c, "mute");  // stays silent, now note by note
          const json& from = jx::at(jx::at(*activeTake(c), "source"), "midi");
          const double base = q0(c, m) - a, off = jx::d(*activeTake(c), "startOffset"), len = q1(c, m) - q0(c, m), src = std::max(1e-3, jx::d(from, "lengthQn", 4));
          for (json n : heardNotes(c, m)) { n["id"] = newId("nt"); n["startQn"] = jx::d(n, "startQn") + base; if (mute) n["muted"] = true; mid["notes"].push_back(std::move(n)); }
          const int reps = jx::b(c, "loopSource") ? std::min(100000, int(std::ceil((len + off) / src)) + 1) : 1;
          for (int r = 0; r < reps; ++r)
            for (json e : jx::arr(from, "events")) {
              const double x = jx::d(e, "positionQn") - off + r * src;
              if (x < 0 || x >= len) continue;
              if (reps > 1) e["id"] = newId("ev");
              e["positionQn"] = x + base;
              if (mute) e["muted"] = true;
              mid["events"].push_back(std::move(e));
            }
        }
        for (const char* k : {"color", "gain", "groupId"}) if (v[0].contains(k)) g[k] = v[0][k];
      } else {
        g = v[0];
        double end = secStart(g, m) + secLen(g, m);
        bool oneFile = !isPart(v[0]);
        for (size_t i = 1; i < v.size() && oneFile; ++i) {
          const json *x = activeTake(v[i - 1]), *y = activeTake(v[i]);
          if (!x || !y || isMidi(v[i])) return false;
          if (isPart(v[i]) || !jx::arr(*x, "stretchMarkers").empty() || !jx::arr(*y, "stretchMarkers").empty() || jx::b(v[i - 1], "mute") != jx::b(v[i], "mute")) { oneFile = false; break; }
          const double rate = jx::d(*x, "playRate", 1), prevLen = secLen(v[i - 1], m);
          if (jx::s(jx::at(*x, "source"), "mediaId") != jx::s(jx::at(*y, "source"), "mediaId") || jx::b(*x, "reverse") || jx::b(*y, "reverse") ||
              std::abs(rate - jx::d(*y, "playRate", 1)) > 1e-9 || std::abs(jx::d(v[i - 1], "gain", 1) - jx::d(v[i], "gain", 1)) > 1e-6 ||
              jx::d(*x, "pitchSemis") != jx::d(*y, "pitchSemis") || std::abs(secStart(v[i], m) - (secStart(v[i - 1], m) + prevLen)) > 1e-3 ||
              std::abs(jx::d(*y, "startOffset") - jx::d(*x, "startOffset") - prevLen * rate) > 1e-3 || !jx::arr(v[i], "envelopes").empty()) {
            oneFile = false;  // unrelated audio becomes a part that can be taken apart again
            break;
          }
          end = secStart(v[i], m) + secLen(v[i], m);
        }
        if (!oneFile) g = makePart(v, m);
        else {
          setBounds(g, q0(g, m), m.qn(end), m);
          if (v.back().contains("fadeOut")) g["fadeOut"] = v.back()["fadeOut"]; else g.erase("fadeOut");
          g["id"] = newId("clp");
        }
      }
      if (lane >= 0) g["lane"] = lane;
      if (made) *made = jx::q(g, "id");
      eraseIf(t["clips"], [&](const json& c) { return ids.contains(jx::q(c, "id")) && jx::i(c, "lane", -1) == lane && !jx::b(c, "locked"); });
      t["clips"].push_back(std::move(g));
      any = true;
    }
  }
  if (any) p = std::move(next);
  return any;
}

// An edge of an audio part is the edge of the events inside it: they are the ones with more recording to give.
static double roomBefore(const json& c) {
  const json* t = activeTake(c);
  if (!t) return 0;
  const double off = jx::d(*t, "startOffset"), rate = std::max(.01, jx::d(*t, "playRate", 1));
  if (!isPart(c)) return off / rate;
  double best = 1e9;
  for (const json& k : jx::arr(jx::at(*t, "source"), "clips"))
    if (const double x = jx::d(k, "position"); x <= off + 2e-3 && x + jx::d(k, "length") > off + 2e-3) best = std::min(best, off - x + roomBefore(k));
  return best < 1e9 ? best / rate : 0;
}
static void openEdge(json& c, bool right, double sec, const TimeMap& m) {
  if (!isPart(c) || sec <= 0) return;
  static const TimeMap flat;
  json& t = *activeTake(c);
  const double rate = std::max(.01, jx::d(t, "playRate", 1));
  json& kids = jx::arr(jx::obj(t, "source"), "clips");
  if (const double shift = right ? 0 : std::max(0.0, sec * rate - jx::d(t, "startOffset")); shift > 0) {  // nothing inside may start before zero
    for (json& k : kids) k["position"] = jx::d(k, "position") + shift;
    t["startOffset"] = jx::d(t, "startOffset") + shift;
  }
  const double edge = jx::d(t, "startOffset") + (right ? secLen(c, m) * rate : 0), to = edge + (right ? sec : -sec) * rate;
  for (json& k : kids) {
    const double x = jx::d(k, "position"), y = x + jx::d(k, "length");
    if (right ? x < edge && y >= edge - 2e-3 && y < to : x <= edge + 2e-3 && y > edge && x > to) setBounds(k, flat.qn(right ? x : to), flat.qn(right ? to : y), flat);
  }
}
// Each event with the earlier one that reaches furthest into it; one that lies wholly within another has no seam.
static std::vector<std::pair<json*, json*>> seams(std::vector<json*> v, const TimeMap& m) {
  std::sort(v.begin(), v.end(), [&](json* a, json* b) { const double x = q0(*a, m), y = q0(*b, m); return x != y ? x < y : secLen(*a, m) > secLen(*b, m); });  // of two that start together the longer one holds the other
  std::vector<std::pair<json*, json*>> s;
  json* far = nullptr;
  double end = 0;
  for (json* c : v) {
    const double e = secStart(*c, m) + secLen(*c, m);
    if (far && (end > e + 2e-3 || secStart(*c, m) - secStart(*far, m) < 2e-3)) continue;
    if (far) s.emplace_back(far, c);
    far = c; end = e;
  }
  return s;
}
int crossfadeRange(json& p, const Ids& tracks, double qa, double qb, const TimeMap& m) {
  const double ra = m.sec(qa), rb = m.sec(qb);
  auto spare = [&](const json& c, bool before) {  // seconds of recording beyond an edge
    const json* t = activeTake(c);
    if (!t) return 0.;
    if (isPart(c)) return before ? roomBefore(c) : 1e9;
    if (jx::b(c, "loopSource")) return 1e9;
    const double off = jx::d(*t, "startOffset"), rate = std::max(.01, jx::d(*t, "playRate", 1)), all = sourceSeconds(p, c), rest = all > 0 ? all - off - secLen(c, m) * rate : 1e9;
    return std::max(0.0, (before != jx::b(*t, "reverse") ? off : rest) / rate);
  };
  int n = 0;
  for (json& t : jx::arr(p, "tracks")) if (tracks.contains(jx::q(t, "id"))) {
    std::map<int, std::vector<json*>> lanes;
    for (json& c : jx::arr(t, "clips")) if (!isMidi(c)) lanes[jx::i(c, "lane", -1)].push_back(&c);
    for (auto& [lane, v] : lanes) {
      for (const auto& [x, y] : seams(v, m)) {
        json &a = *x, &b = *y;
        const double sa = secStart(a, m), ea = sa + secLen(a, m), sb = secStart(b, m), eb = sb + secLen(b, m);
        if (jx::b(a, "locked") || jx::b(b, "locked") || sb - ea > 2e-3 || sb > rb || ea < ra) continue;
        const double from = std::max({ra, sb - spare(b, true), sa + .005}), to = std::min({rb, ea + spare(a, false), eb - .005});
        if (to - from < 1e-3) continue;
        openEdge(a, true, to - ea, m);
        openEdge(b, false, sb - from, m);
        setBounds(a, q0(a, m), m.qn(to), m);
        setBounds(b, m.qn(from), q1(b, m), m);
        a["fadeOut"] = {{"length", to - from}, {"shape", "EQUAL_POWER"}, {"auto", true}};
        b["fadeIn"] = a["fadeOut"];
        ++n;
      }
    }
  }
  return n;
}
int crossfade(json& p, const Ids& ids, double seconds, const TimeMap& m) {
  int n = 0;
  for (json& t : jx::arr(p, "tracks")) {
    std::map<int, std::vector<json*>> lanes;
    for (json& c : jx::arr(t, "clips")) if (ids.contains(jx::q(c, "id")) && !isMidi(c)) lanes[jx::i(c, "lane", -1)].push_back(&c);
    for (const auto& [lane, v] : lanes) for (const auto& [x, y] : seams(v, m)) {
      json &a = *x, &b = *y;
      const double ea = secStart(a, m) + secLen(a, m), sb = secStart(b, m);
      if (sb - ea > 2e-3) continue;
      if (ea - sb < 2e-3) {  // touching: open an overlap centred on the seam, as far as the material allows
        const double back = std::min(seconds / 2, std::max(0.0, roomBefore(b)));
        openEdge(a, true, seconds - back, m);
        openEdge(b, false, back, m);
        setBounds(a, q0(a, m), m.qn(ea + seconds - back), m);
        setBounds(b, m.qn(sb - back), q1(b, m), m);
      }
      a["fadeOut"] = {{"length", seconds}, {"shape", "EQUAL_POWER"}, {"auto", true}};
      b["fadeIn"] = a["fadeOut"];
      ++n;
    }
  }
  return n;
}

// Where a note or event was before it was first quantized; forgotten once it is moved by hand.
void remember(json& o, double was, double now, double len) {
  json& x = jx::obj(jx::obj(o, "extra"), "played");
  if (!x.contains("was") || std::abs(jx::d(x, "at") - was) > 1e-6) x = {{"was", was}};
  if (len > 0 && !x.contains("len")) x["len"] = len;
  x["at"] = now;
}
void restoreTiming(json& p, const Ids& ids, const TimeMap& m) {
  auto back = [](json& o, double now, const std::function<void(double)>& to) {
    json& e = jx::obj(o, "extra");
    if (const json x = jx::at(e, "played"); x.is_object()) { if (std::abs(jx::d(x, "at") - now) < 1e-6) { to(jx::d(x, "was")); if (x.contains("len")) o["lengthQn"] = x["len"]; } e.erase("played"); }
    if (e.empty()) o.erase("extra");
  };
  forClips(p, ids, [&](json&, json& c) {
    json* t = activeTake(c);
    if (!t || jx::b(c, "locked")) return;
    if (json* mid = isMidi(c) ? midiOf(p, *t) : nullptr) { for (json& n : jx::arr(*mid, "notes")) if (jx::at(n, "extra").is_object()) back(n, jx::d(n, "startQn"), [&](double q) { n["startQn"] = q; }); return; }
    if (isMidi(c)) return;
    if (jx::at(c, "extra").is_object()) back(c, q0(c, m), [&](double q) { setStart(c, q, m); });
    t->erase("stretchMarkers");
  });
}
const json* groove(const json& p) {
  const std::string id = jx::s(jx::at(p, "extra"), "grooveId");
  if (!id.empty()) for (const json& g : jx::arr(p, "grooves")) if (jx::s(g, "id") == id) return &g;
  return nullptr;
}
void quantize(json& p, const Ids& ids, double grid, double strength, double swing, const TimeMap& m, const Hits& hits, double range, bool ends) {
  ed::Quantize feel{grid, 1, swing}, plain = feel;
  if (const json* g = groove(p)) feel.groove = *g;
  if (grid <= 0 && feel.groove.is_null()) return;
  auto target = [&](double x) {
    const double to = std::max(0.0, ed::quantized(x, feel, nullptr));
    return range > 0 && std::abs(to - x) > range ? x : x + (to - x) * strength;
  };
  std::set<const json*> seen;
  std::set<std::string> edit;
  for (const json& g : jx::arr(p, "groups")) if (jx::b(g, "active", true)) for (const json& k : jx::arr(g, "params")) if (k == "EDIT") edit.insert(jx::s(g, "id"));
  std::map<std::string, std::vector<json*>> audio;  // by group: its events follow the hits of one of them
  forClips(p, ids, [&](json& owner, json& c) {
    if (jx::b(c, "locked")) return;
    json* t = activeTake(c);
    if (!t || !isMidi(c)) {
      std::string key = jx::s(c, "groupId");
      for (const json& g : jx::arr(owner, "groupIds")) if (key.empty() && g.is_string() && edit.count(g)) key = g;
      audio[key.empty() ? "clip " + jx::s(c, "id") : key].push_back(&c);
      return;
    }
    json* mid = midiOf(p, *t);
    if (!mid || !seen.insert(mid).second) return;  // shared content is quantized once
    const double base = q0(c, m) - jx::d(*t, "startOffset"), lo = jx::d(*t, "startOffset");
    for (json& n : jx::arr(*mid, "notes")) {
      const double was = jx::d(n, "startQn"), now = std::max(std::min(lo, was), target(base + was) - base), len = jx::d(n, "lengthQn");
      double end = was + len;
      if (ends && grid > 0) if (const double to = ed::quantized(base + end, plain, nullptr) - base; range <= 0 || std::abs(to - end) <= range) end += (to - end) * strength;
      const double size = !ends ? len : end > now + 1e-3 ? end - now : std::max(grid, .01);
      if (std::abs(now - was) < 1e-9 && std::abs(size - len) < 1e-9) continue;
      remember(n, was, now, ends ? len : 0);
      n["startQn"] = now;
      n["lengthQn"] = size;
    }
  });
  auto bends = [](const json& c) { const json* t = activeTake(c); return t && !isPart(c) && !jx::b(c, "loopSource") && !jx::b(*t, "reverse"); };
  constexpr double kEdge = .01;  // a hit this close to the start of its event belongs to the start
  for (auto& [key, v] : audio) {
    std::vector<double> at;  // seconds on the timeline
    for (const json* c : v) {
      if (!hits || !bends(*c) || !at.empty()) continue;
      const double s = secStart(*c, m), len = secLen(*c, m);
      for (const double h : hits(*c)) if (const double u = heardAt(*activeTake(*c), h, len); u > kEdge && u < len - kEdge) at.push_back(s + u);
      std::sort(at.begin(), at.end());
    }
    if (at.empty()) {  // nothing inside to move: the event itself goes to the grid
      const double d = target(q0(*v[0], m)) - q0(*v[0], m);
      if (std::abs(d) > 1e-9) for (json* c : v) { const double was = q0(*c, m); setStart(*c, was + d, m); remember(*c, was, q0(*c, m)); }
      continue;
    }
    for (json* c : v) {
      if (!bends(*c)) continue;
      json& t = *activeTake(*c);
      const double s = secStart(*c, m), len = secLen(*c, m);
      struct Mark { double src, dst, moved; };
      std::vector<Mark> marks;
      for (const double x : at) {
        const double u = x - s, d = m.sec(target(m.qn(x))) - s;
        if (u <= kEdge || u >= len - kEdge || d <= kEdge || d >= len) continue;
        const Mark k{srcAt(t, u, len), d, std::abs(d - u)};
        if (!marks.empty() && d - marks.back().dst < kEdge) { if (k.moved < marks.back().moved) marks.back() = k; continue; }  // two hits for one place: the nearer one gets it
        marks.push_back(k);
      }
      json out = json::array();
      double last = jx::d(t, "startOffset");
      for (const Mark& k : marks) if (k.src > last) { out.push_back({{"srcPos", k.src}, {"dstPos", k.dst}}); last = k.src; }
      if (!out.empty()) t["stretchMarkers"] = std::move(out);
    }
  }
}

// ---- clipboard ----
// ---- takes under events ----
namespace {
bool layered(const json& t) { return jx::b(jx::at(t, "extra"), "layersFollow"); }
struct Take { int home; std::string name; json clip; };
// A take that had no room in its layer waits in an extra one, which knows the layer it belongs to ("from").
int homeOf(const json& t, int lane) {
  const json& l = jx::arr(t, "lanes");
  const std::string from = lane < int(l.size()) ? jx::s(l[size_t(lane)], "from") : "";
  if (!from.empty()) for (size_t i = 0; i < l.size(); ++i) if (jx::s(l[i], "id") == from) return int(i);
  return lane;
}
using Spans = std::vector<std::pair<double, double>>;
Spans without(const Spans& in, double u, double v) {
  Spans left;
  for (const auto& [s, e] : in) { if (std::min(e, u) > s + 1e-6) left.push_back({s, std::min(e, u)}); if (e > std::max(s, v) + 1e-6) left.push_back({std::max(s, v), e}); }
  return left;
}
struct Event { double a, b; bool mine; };  // on the main lane; mine: its takes are wanted
std::vector<Event> eventsOf(const json& t, const TimeMap& m, const std::function<bool(const json&)>& mine) {
  std::vector<Event> out;
  for (const json& c : jx::arr(t, "clips")) if (jx::i(c, "lane", -1) < 0) out.push_back({q0(c, m), q1(c, m), mine(c)});
  return out;
}
// What the layers hold from a to b, cut out of longer takes. A take that waits in an extra layer belongs to the event it
// lies under most: it goes with that one only, and stands for its stretch of the layer, which is then left alone, except
// where another wanted event has its own take there. With `copy` the track stays as it is.
std::vector<Take> takes(const json& p, json& t, double a, double b, bool copy, const TimeMap& m, const std::vector<Event>& events, bool own = true, const std::function<bool(const json&)>& skip = {}) {
  std::vector<Take> out, waiting;
  std::map<int, Spans> covered;
  std::map<size_t, Spans> parked;  // by index of the event: what is taken of it
  const json& all = jx::arr(std::as_const(t), "clips");
  for (size_t i = 0; i < all.size(); ++i) {
    const json& c = all[i];
    const int lane = jx::i(c, "lane", -1), home = lane < 0 ? lane : homeOf(t, lane);
    const double x = std::max(a, q0(c, m)), y = std::min(b, q1(c, m));
    if (home == lane) continue;
    parked[i];
    if (y <= x + 1e-6) continue;
    const Event* owner = nullptr;
    double most = 0;
    for (const Event& e : events) if (const double o = std::min(e.b, q1(c, m)) - std::max(e.a, q0(c, m)); o > most + 1e-6 || (owner && !owner->mine && e.mine && o > most - 1e-6)) { most = std::max(most, o); owner = &e; }
    if (owner && !owner->mine) continue;
    parked[i] = {{x, y}};
    Spans over{{x, y}};
    for (const Event& e : events) if (e.mine && &e != owner) over = without(over, e.a, e.b);
    for (const auto& s : over) covered[home].push_back(s);
  }
  json keep = json::array();
  size_t index = 0;
  for (json& c : jx::arr(t, "clips")) {
    const int lane = jx::i(c, "lane", -1);
    const double x = std::max(a, q0(c, m)), y = std::min(b, q1(c, m));
    Spans parts;
    const auto wait = parked.find(index++);
    if (lane >= 0 && !jx::b(c, "locked") && y > x + 1e-6 && !(skip && skip(c))) parts = wait != parked.end() ? wait->second : Spans{{x, y}};
    if (const auto it = covered.find(lane); it != covered.end()) for (const auto& [u, v] : it->second) parts = without(parts, u, v);
    if (parts.empty()) { keep.push_back(std::move(c)); continue; }
    const int home = homeOf(t, lane);
    const json& names = jx::arr(std::as_const(t), "lanes");
    const std::string name = home < int(names.size()) ? jx::s(names[size_t(home)], "name") : "";
    json rest = c;
    for (const auto& [s, e] : parts) {
      if (s > q0(rest, m) + 1e-6) { json r = splitClip(rest, s, m); separate(p, r); if (!copy) keep.push_back(std::move(rest)); rest = std::move(r); }
      json piece;
      if (e < q1(rest, m) - 1e-6) { json r = splitClip(rest, e, m); separate(p, r); piece = std::move(rest); rest = std::move(r); } else { piece = std::move(rest); rest = nullptr; }
      if (copy) { if (own) separate(p, piece); refreshIds(piece); }
      (wait != parked.end() ? waiting : out).push_back({home, name, std::move(piece)});
      if (rest.is_null()) break;
    }
    if (copy) keep.push_back(std::move(c)); else if (!rest.is_null()) keep.push_back(std::move(rest));
  }
  t["clips"] = std::move(keep);
  for (Take& k : waiting) out.push_back(std::move(k));  // last, so that the others find their layer free
  return out;
}
// Into its layer when there is room, else into an extra one. Nothing that is there is touched.
void putTake(json& t, Take k, const TimeMap& m) {
  while (int(jx::arr(t, "lanes").size()) <= k.home) addLayer(t, k.name);
  json& l = t["lanes"];
  if (jx::s(l[size_t(k.home)], "id").empty()) l[size_t(k.home)]["id"] = newId("lan");
  const std::string id = jx::s(l[size_t(k.home)], "id");
  const double x = q0(k.clip, m), y = q1(k.clip, m);
  auto free = [&](int i) { return std::none_of(jx::arr(t, "clips").begin(), jx::arr(t, "clips").end(), [&](const json& c) { return jx::i(c, "lane", -1) == i && q0(c, m) < y - 1e-6 && q1(c, m) > x + 1e-6; }); };
  int at = free(k.home) ? k.home : -1;
  for (int i = 0; at < 0 && i < int(l.size()); ++i) if (jx::s(l[size_t(i)], "from") == id && free(i)) at = i;
  if (at < 0) {
    const bool muted = jx::b(l[size_t(k.home)], "muted"), alone = jx::b(l[size_t(k.home)], "solo");
    at = addLayer(t, jx::s(l[size_t(k.home)], "name") + " (moved)");
    json& made = t["lanes"][size_t(at)];
    made["from"] = id;
    made["muted"] = muted;
    if (alone) made["solo"] = true;
  }
  k.clip["lane"] = at;
  jx::arr(t, "clips").push_back(std::move(k.clip));
}
void tidyTakes(json& t) {  // extra layers go when nothing waits in them any more
  for (int i = int(jx::arr(t, "lanes").size()) - 1; i >= 0; --i)
    if (!jx::s(t["lanes"][size_t(i)], "from").empty() && std::none_of(jx::arr(t, "clips").begin(), jx::arr(t, "clips").end(), [&](const json& c) { return jx::i(c, "lane", -1) == i; })) removeLayer(t, i);
}
// What lies under a locked event stays with it.
Spans lockedSpans(const json& t, const TimeMap& m) {
  Spans out;
  for (const json& c : jx::arr(t, "clips")) if (jx::b(c, "locked") && jx::i(c, "lane", -1) < 0) out.push_back({q0(c, m), q1(c, m)});
  return out;
}
bool held(const Spans& locked, double q) { return std::any_of(locked.begin(), locked.end(), [&](const auto& s) { return q >= s.first - 1e-6 && q <= s.second + 1e-6; }); }
Spans ownSpans(const std::vector<Event>& events, const Event& e) {  // what is under one that stays, stays
  Spans rest{{e.a, e.b}};
  for (const Event& o : events) if (!o.mine) rest = without(rest, o.a, o.b);
  return rest;
}
}  // namespace

json copyClips(const json& p, const Ids& ids, const TimeMap& m, bool keepShared, bool under) {
  json r = {{"clips", json::array()}, {"auto", json::array()}};
  double a = 1e18, b = 0;
  int index = 0, first = -1;
  for (const json& t : jx::arr(p, "tracks")) {
    for (const json& c : jx::arr(t, "clips")) {
      if (!ids.contains(jx::q(c, "id"))) continue;
      if (first < 0) first = index;
      a = std::min(a, q0(c, m));
      b = std::max(b, q1(c, m));
      r["clips"].push_back({{"t", index - first}, {"track", jx::s(t, "id")}, {"q", q0(c, m)}, {"clip", c}});
      if (!keepShared) separate(p, r["clips"].back()["clip"]);
    }
    if (under && layered(t)) {
      json rest = t;
      const auto events = eventsOf(t, m, [&](const json& c) { return ids.contains(jx::q(c, "id")) && !jx::b(c, "locked"); });
      for (const Event& e : events) for (const auto& [x, y] : e.mine ? ownSpans(events, e) : Spans{}) for (Take& k : takes(p, rest, x, y, false, m, events, !keepShared))
        r["clips"].push_back({{"t", index - first}, {"track", jx::s(t, "id")}, {"q", q0(k.clip, m)}, {"home", k.home}, {"layer", k.name}, {"clip", std::move(k.clip)}});
    }
    ++index;
  }
  for (json& c : r["clips"]) c["q"] = jx::d(c, "q") - a;
  r["span"] = std::max(0.0, b - a);
  return r;
}
void dropTakes(json& p, const Ids& ids, const TimeMap& m) {
  const json before = p;
  for (json& t : jx::arr(p, "tracks")) {
    if (!layered(t)) continue;
    const auto events = eventsOf(t, m, [&](const json& c) { return ids.contains(jx::q(c, "id")) && !jx::b(c, "locked"); });
    for (const Event& e : events) if (e.mine) for (const auto& [a, b] : ownSpans(events, e)) takes(before, t, a, b, false, m, events);
    tidyTakes(t);
  }
}

json copyRange(const json& p, const Ids& tracks, double a, double b, const TimeMap& m, bool automation, bool keepShared, bool allLayers) {
  json r = {{"clips", json::array()}, {"auto", json::array()}, {"span", b - a}, {"range", true}};
  int index = 0, first = -1;
  for (const json& t : jx::arr(p, "tracks")) {
    const int at = index++;
    if (!tracks.contains(jx::q(t, "id"))) continue;
    if (first < 0) first = at;
    for (const json& c : jx::arr(t, "clips")) {
      if (!allLayers && jx::i(c, "lane", -1) >= 0) continue;
      const double x = std::max(a, q0(c, m)), y = std::min(b, q1(c, m));
      if (y <= x + 1e-6) continue;
      json k = c;
      if (!keepShared) separate(p, k);
      setBounds(k, x, y, m);
      if (x > q0(c, m) + 1e-6) k.erase("fadeIn");
      if (y < q1(c, m) - 1e-6) k.erase("fadeOut");
      r["clips"].push_back({{"t", at - first}, {"track", jx::s(t, "id")}, {"q", x - a}, {"clip", std::move(k)}});
    }
    if (!allLayers && layered(t)) {  // the takes under the events come along
      json copy = t;
      for (Take& k : takes(p, copy, a, b, true, m, eventsOf(t, m, [](const json&) { return true; }), !keepShared)) r["clips"].push_back({{"t", at - first}, {"track", jx::s(t, "id")}, {"q", q0(k.clip, m) - a}, {"home", k.home}, {"layer", k.name}, {"clip", std::move(k.clip)}});
    }
    if (!automation) continue;
    for (const json& l : jx::arr(t, "automation")) {
      json pts = json::array();
      for (const json& pt : jx::arr(l, "points")) {
        const double q = laneQ(l, jx::d(pt, "time"), m);
        if (q >= a - kEps && q < b) { json k = pt; k["time"] = q - a; pts.push_back(std::move(k)); }
      }
      if (!pts.empty()) r["auto"].push_back({{"track", jx::s(t, "id")}, {"target", jx::s(l, "target")}, {"points", std::move(pts)}});
    }
  }
  return r;
}
double spanOf(const json& cb) { return jx::d(cb, "span"); }

// Where something on the clipboard goes: counted from the chosen track when that one can hold it, else back to its own.
static json* landing(json& p, const json& e, const std::string& firstTrack) {
  json& tracks = jx::arr(p, "tracks");
  if (!firstTrack.empty()) for (size_t i = 0; i < tracks.size(); ++i) if (jx::s(tracks[i], "id") == firstTrack) {
    const size_t at = i + size_t(std::max(0, jx::i(e, "t")));
    if (at < tracks.size() && accepts(tracks[at], e["clip"])) return &tracks[at];
  }
  return Doc::track(p, jx::s(e, "track"));
}
void push(json& p, const json& cb, double at, const std::string& firstTrack, const TimeMap& m) {
  std::set<std::pair<std::string, int>> done;
  for (const json& e : jx::arr(cb, "clips")) {
    json* t = landing(p, e, firstTrack);
    const int lane = t && jx::i(e["clip"], "lane", -1) < int(jx::arr(*t, "lanes").size()) ? jx::i(e["clip"], "lane", -1) : -1;
    if (t && !e.contains("home") && done.insert({jx::s(*t, "id"), lane}).second) rippleShift(*t, lane, at, spanOf(cb), m);
  }
}
Ids paste(json& p, const json& cb, double at, const std::string& firstTrack, const TimeMap& m, Copies* copies) {
  Ids made;
  std::map<std::string, std::string> regroup;
  for (const json& e : jx::arr(cb, "clips")) {
    json c = e["clip"];
    json* t = landing(p, e, firstTrack);
    if (!t) continue;
    const QString from = jx::q(c, "id");
    refreshIds(c);
    if (auto g = jx::s(c, "groupId"); !g.empty()) { auto& n = regroup[g]; if (n.empty()) n = newId("cgr"); c["groupId"] = n; }
    c.erase("locked");
    setStart(c, at + jx::d(e, "q"), m);
    if (e.contains("home")) { putTake(*t, {jx::i(e, "home"), jx::s(e, "layer"), std::move(c)}, m); continue; }
    if (copies) (*copies)[jx::q(c, "id")] = from;
    if (jx::i(c, "lane", -1) >= int(jx::arr(*t, "lanes").size())) c["lane"] = -1;
    made.insert(jx::q(c, "id"));
    jx::arr(*t, "clips").push_back(std::move(c));
  }
  for (const json& a : jx::arr(cb, "auto")) {
    json* t = Doc::track(p, jx::s(a, "track"));
    if (!t) continue;
    json* l = autoLane(*t, jx::s(a, "target"));
    eraseAuto(*l, laneT(*l, at, m), laneT(*l, at + spanOf(cb), m));
    for (const json& pt : jx::arr(a, "points")) {
      json k = pt;
      k["time"] = laneT(*l, at + jx::d(pt, "time"), m);
      jx::arr(*l, "points").push_back(std::move(k));
    }
    std::sort((*l)["points"].begin(), (*l)["points"].end(), [](const json& x, const json& y) { return jx::d(x, "time") < jx::d(y, "time"); });
  }
  return made;
}

void makeRoom(json& p, const Ids& tracks, double at, double len, const TimeMap& m) {
  Ids all;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) if (tracks.contains(jx::q(t, "id"))) for (const json& c : jx::arr(t, "clips")) all.insert(jx::q(c, "id"));
  splitAt(p, all, at, m);
  for (json& t : jx::arr(p, "tracks")) {
    if (!tracks.contains(jx::q(t, "id"))) continue;
    const Spans locked = lockedSpans(t, m);  // a locked event stays, and what is over it
    Spans audio;  // placed in seconds: across a change of tempo it keeps them, and so does what is over and under it
    for (const json& c : jx::arr(t, "clips")) if (jx::i(c, "lane", -1) < 0 && !jx::b(c, "locked") && !beats(c, "TIME") && q0(c, m) >= at - 1e-6) audio.push_back({q0(c, m), q1(c, m)});
    std::sort(audio.begin(), audio.end());
    auto later = [&](double q) {
      for (auto it = audio.rbegin(); it != audio.rend(); ++it) if (q >= it->first - 1e-6 && q <= it->second + 1e-6) return m.qn(m.sec(q) - m.sec(it->first) + m.sec(it->first + len));
      return q + len;
    };
    for (json& c : jx::arr(t, "clips")) if (!jx::b(c, "locked") && q0(c, m) >= at - 1e-6) setStart(c, jx::i(c, "lane", -1) < 0 ? q0(c, m) + len : later(q0(c, m)), m);
    for (json& l : jx::arr(t, "automation")) {
      json end;  // a point right at the place both ends what is before and begins what is after
      for (json& pt : jx::arr(l, "points")) {
        const double q = laneQ(l, jx::d(pt, "time"), m);
        if (q < at - 1e-6 || held(locked, q)) continue;
        if (q < at + 1e-6) end = pt;
        pt["time"] = laneT(l, later(q), m);
      }
      if (!end.is_null()) { json& a = l["points"]; a.insert(std::find_if(a.begin(), a.end(), [&](const json& x) { return jx::d(x, "time") > jx::d(end, "time") + kEps; }), end); }
      if (l.contains("points")) std::stable_sort(l["points"].begin(), l["points"].end(), [](const json& x, const json& y) { return jx::d(x, "time") < jx::d(y, "time"); });
    }
  }
}

void follow(const json& before, json& p, bool autos, const Copies& copies) {
  if (!autos && std::none_of(jx::arr(before, "tracks").begin(), jx::arr(before, "tracks").end(), layered)) return;
  const TimeMap m(p);
  struct Was { std::string track; double a, b; int lane; };
  std::map<QString, Was> was;
  std::map<std::string, std::vector<double>> starts;
  for (const json& t : jx::arr(before, "tracks")) for (const json& c : jx::arr(t, "clips")) {
    const Was w{jx::s(t, "id"), q0(c, m), q1(c, m), jx::i(c, "lane", -1)};
    if (w.lane < 0) starts[w.track].push_back(w.a);
    was[jx::q(c, "id")] = w;
  }
  // Audio is placed in seconds: across a change of tempo it keeps its seconds, and so does what is over and under it.
  struct Move { std::string from, to; double a, b, d; bool sec, copy; std::set<QString> events; };
  const auto moved = [&](const Move& v, double q) { return v.sec ? m.qn(std::max(0.0, m.sec(q) + v.d)) : q + v.d; };
  std::vector<Move> moves;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) for (const json& c : jx::arr(t, "clips")) {
    if (jx::i(c, "lane", -1) >= 0) continue;
    const QString id = jx::q(c, "id"), old = copies.value(id, id);
    const auto w = was.find(old);
    if (w == was.end() || w->second.lane >= 0) continue;
    const double d = q0(c, m) - w->second.a;
    if (id == old && w->second.track == jx::s(t, "id") && std::abs(d) < 1e-6) continue;
    const bool sec = !beats(c, "TIME");
    moves.push_back({w->second.track, jx::s(t, "id"), w->second.a, w->second.b, sec ? secStart(c, m) - m.sec(w->second.a) : d, sec, id != old, {old}});
  }
  // neighbours that went the same way are one piece, so that nothing is cut between them
  std::sort(moves.begin(), moves.end(), [](const Move& x, const Move& y) { return std::tie(x.from, x.to, x.copy, x.a) < std::tie(y.from, y.to, y.copy, y.a); });
  std::vector<Move> pieces;
  for (const Move& v : moves) {
    auto hit = std::find_if(pieces.begin(), pieces.end(), [&](const Move& k) { return k.from == v.from && k.to == v.to && k.copy == v.copy && k.sec == v.sec && std::abs(k.d - v.d) < 1e-6 && v.a <= k.b + 1e-6; });
    if (hit != pieces.end()) { hit->b = std::max(hit->b, v.b); hit->events.insert(v.events.begin(), v.events.end()); } else pieces.push_back(v);
  }
  if (autos) {
    struct Lift { std::string to, target; double a, b; json points; };
    std::vector<Lift> up;
    for (const Move& v : pieces) {
      const auto& s = starts[v.from];
      // a point right at the end belongs to it, unless another event starts there
      const double end = std::any_of(s.begin(), s.end(), [&](double x) { return std::abs(x - v.b) < 1e-6; }) ? v.b - 1e-6 : v.b + 1e-6;
      for (const json& l : jx::arr(*Doc::track(before, v.from), "automation")) {
        const std::string target = jx::s(l, "target");
        if (v.from != v.to && target.find(':') != std::string::npos) continue;  // an insert or a send the other track does not have
        Lift k{v.to, target, moved(v, v.a) - 1e-6, moved(v, end), json::array()};
        for (const json& pt : jx::arr(l, "points")) if (const double q = laneQ(l, jx::d(pt, "time"), m); q >= v.a - 1e-6 && q < end) { json x = pt; x["time"] = moved(v, q); k.points.push_back(std::move(x)); }
        if (k.points.empty()) continue;
        if (jx::d(k.points[0], "time") > moved(v, v.a) + 1e-6) k.a += 2e-6;  // a point right where it lands ends what is before: it stays
        if (!v.copy) if (json* t = Doc::track(p, v.from)) if (json* o = autoLane(*t, target, false)) eraseAuto(*o, laneT(*o, v.a - 1e-6, m), laneT(*o, end, m));
        up.push_back(std::move(k));
      }
    }
    for (const Lift& k : up) { json* l = autoLane(*Doc::track(p, k.to), k.target); eraseAuto(*l, laneT(*l, k.a, m), laneT(*l, k.b, m)); }
    for (Lift& k : up) {
      json* l = autoLane(*Doc::track(p, k.to), k.target);
      for (json& pt : k.points) { pt["time"] = std::max(0.0, laneT(*l, jx::d(pt, "time"), m)); jx::arr(*l, "points").push_back(std::move(pt)); }
      std::stable_sort((*l)["points"].begin(), (*l)["points"].end(), [](const json& x, const json& y) { return jx::d(x, "time") < jx::d(y, "time"); });
    }
  }
  std::vector<std::pair<std::string, Take>> under;
  std::set<std::string> touched;
  std::set<QString> here;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) for (const json& c : jx::arr(t, "clips")) here.insert(jx::q(c, "id"));
  for (const Move& v : pieces) {
    json* t = Doc::track(p, v.from);
    if (!t || !layered(*Doc::track(before, v.from))) continue;
    std::vector<Event> events;  // where they were, without those that are gone
    for (const json& c : jx::arr(*Doc::track(before, v.from), "clips")) if (const QString id = jx::q(c, "id"); jx::i(c, "lane", -1) < 0 && here.count(id)) events.push_back({q0(c, m), q1(c, m), v.events.count(id) > 0});
    for (Take& k : takes(p, *t, v.a, v.b, v.copy, m, events, true, [&](const json& c) {  // one that was moved itself is where it should be
           const auto w = was.find(jx::q(c, "id"));
           return w != was.end() && (w->second.track != v.from || std::abs(w->second.a - q0(c, m)) > 1e-6);
         })) {
      setStart(k.clip, moved(v, q0(k.clip, m)), m);
      under.push_back({v.to, std::move(k)});
    }
    touched.insert({v.from, v.to});
  }
  for (auto& [to, k] : under) putTake(*Doc::track(p, to), std::move(k), m);
  for (const std::string& id : touched) if (json* t = Doc::track(p, id)) tidyTakes(*t);
}

void moveRange(json& p, const Ids& tracks, double a, double b, double d, bool copy, bool autos, const TimeMap& m) {
  json cb = copyRange(p, tracks, a, b, m, autos, !copy);  // moved parts stay linked
  if (!copy) {  // locked events stay, with what is over and under them
    std::map<std::string, Spans> locked;
    for (const json& t : jx::arr(std::as_const(p), "tracks")) locked[jx::s(t, "id")] = lockedSpans(t, m);
    eraseIf(cb["clips"], [&](const json& e) {
      if (jx::b(e["clip"], "locked")) return true;
      const auto& l = locked[jx::s(e, "track")];
      return e.contains("home") && std::any_of(l.begin(), l.end(), [&](const auto& s) { return a + jx::d(e, "q") < s.second - 1e-6 && a + jx::d(e, "q") + q1(e["clip"], m) - q0(e["clip"], m) > s.first + 1e-6; });
    });
    for (json& e : cb["auto"]) eraseIf(e["points"], [&](const json& pt) { return held(locked[jx::s(e, "track")], a + jx::d(pt, "time")); });
    eraseIf(cb["auto"], [](const json& e) { return e["points"].empty(); });
  }
  for (json& t : jx::arr(p, "tracks")) if (tracks.contains(jx::q(t, "id"))) {
    if (!copy) cutRange(p, t, a, b, autos, m);
    eraseRange(t, -1, a + d, b + d, m);
  }
  paste(p, cb, a + d, "", m);
  for (json& t : jx::arr(p, "tracks")) if (tracks.contains(jx::q(t, "id"))) tidyTakes(t);
}
void cutRange(const json& p, json& t, double a, double b, bool autos, const TimeMap& m) {
  const Spans locked = lockedSpans(t, m);
  if (layered(t)) {
    Spans rest{{a, b}};
    for (const auto& [x, y] : locked) rest = without(rest, x, y);
    const auto events = eventsOf(t, m, [](const json& c) { return !jx::b(c, "locked"); });
    for (const auto& [x, y] : rest) takes(p, t, x, y, false, m, events);
  }
  eraseRange(t, -1, a, b, m);
  if (autos) for (json& l : jx::arr(t, "automation")) eraseIf(jx::arr(l, "points"), [&](const json& pt) { const double q = laneQ(l, jx::d(pt, "time"), m); return q >= a - kEps && q < b - kEps && !held(locked, q); });
}

bool insertsOff(const json& p) {
  auto any = [](const json& t) { for (const json& s : jx::arr(jx::at(t, "fx"), "slots")) if (jx::b(jx::at(s, "extra"), "parked")) return true; return false; };
  return any(jx::at(p, "master")) || std::any_of(jx::arr(p, "tracks").begin(), jx::arr(p, "tracks").end(), any);
}
void toggleInserts(json& p) {
  const bool back = insertsOff(p);
  auto each = [&](json& t) {
    if (!t.is_object() || !t.contains("fx")) return;
    for (json& s : jx::arr(t["fx"], "slots")) {
      if (jx::s(s, "position") == "INPUT" || jx::b(jx::at(std::as_const(s), "extra"), "instrument")) continue;  // instruments go on playing
      if (back) { if (jx::b(jx::at(std::as_const(s), "extra"), "parked")) { s["bypass"] = false; s["extra"].erase("parked"); } }
      else if (!jx::b(s, "bypass")) { s["bypass"] = true; jx::obj(s, "extra")["parked"] = true; }
    }
  };
  if (p.contains("master")) each(p["master"]);
  for (json& t : jx::arr(p, "tracks")) each(t);
}

// ---- time ----
namespace {
void retimeImpl(json& p, const TimeMap& from, const std::function<double(double)>& map, bool tempoEdit) {
  const TimeMap to(p);
  auto pos = [&](json& o, const char* key, bool b) {
    if (!o.is_object() || !o.contains(key) || !o[key].is_number()) return;
    const double v = o[key].get<double>();
    if (b) o[key] = map(v);
    else o[key] = to.sec(map(from.qn(v)));
  };
  for (json& e : jx::arr(p, "markers")) pos(e, "position", beats(e, "TIME"));
  for (json& e : jx::arr(p, "regions")) { pos(e, "start", beats(e, "TIME")); pos(e, "end", beats(e, "TIME")); }
  for (const char* k : {"chords", "keyEvents"}) for (json& e : jx::arr(p, k)) pos(e, "position", beats(e, "BEATS"));
  for (json& e : jx::arr(jx::obj(p, "extra"), "lyrics")) pos(e, "position", true);
  if (tempoEdit)
    for (const char* k : {"loop", "punch", "timeSelection"})
      if (p.contains(k) && p[k].is_object()) { pos(p[k], "start", beats(p[k], "TIME")); pos(p[k], "end", beats(p[k], "TIME")); }
  auto lanes = [&](json& t) {
    for (json& l : jx::arr(t, "automation")) for (json& pt : jx::arr(l, "points")) pos(pt, "time", beats(l, "TIME"));
  };
  if (p.contains("master") && p["master"].is_object()) lanes(p["master"]);
  for (json& t : jx::arr(p, "tracks")) {
    const std::string mode = jx::s(jx::at(t, "extra"), "tempoMode", "follow");
    if (tempoEdit && mode == "fixed") continue;
    lanes(t);
    for (json& c : jx::arr(t, "clips")) {
      const double a = q0(c, from), b = q1(c, from);
      pos(c, "position", beats(c, "TIME"));
      if (!tempoEdit || mode != "stretch" || isMidi(c) || beats(c, "TIME")) continue;
      const double len = jx::d(c, "length"), now = to.sec(b) - to.sec(a);
      if (std::abs(len - now) < 1e-9) continue;
      c["length"] = now;
      for (json& k : jx::arr(c, "takes")) {
        k["playRate"] = jx::d(k, "playRate", 1) * len / now;
        for (json& b2 : jx::arr(k, "stretchMarkers")) b2["dstPos"] = jx::d(b2, "dstPos") * now / len;
      }
      for (json& e : jx::arr(c, "envelopes")) for (json& x : jx::arr(e, "points")) x["time"] = jx::d(x, "time") * now / len;
      for (const char* f : {"fadeIn", "fadeOut"}) if (c.contains(f)) c[f]["length"] = jx::d(c[f], "length") * now / len;
    }
  }
}
}  // namespace
void retime(json& p, const TimeMap& from, const std::function<double(double)>& map) { retimeImpl(p, from, map, false); }

bool isDisabled(const json& t) { return jx::b(jx::at(t, "extra"), "disabled"); }
void disableTracks(json& p, const Ids& tracks, bool off) {
  Ids all;
  for (const QString& id : tracks) for (const QString& k : subtree(p, id)) all.insert(k);
  for (json& t : jx::arr(p, "tracks")) {
    if (!all.contains(jx::q(t, "id")) || jx::s(t, "kind") == "VCA") continue;
    if (!off) { if (t.contains("extra")) t["extra"].erase("disabled"); continue; }
    jx::obj(t, "extra")["disabled"] = true;
    if (jx::b(t, "recArm")) t["recArm"] = false;
    if (jx::b(t, "solo")) t["solo"] = false;
    if (jx::s(t, "monitor", "AUTO") == "ON") t["monitor"] = "AUTO";
  }
}
void soloLayer(json& t, int lane) {
  json& l = jx::arr(t, "lanes");
  if (lane < 0 || lane >= int(l.size())) return;
  const bool on = !jx::b(l[size_t(lane)], "solo");
  const int home = homeOf(t, lane);
  for (int i = 0; i < int(l.size()); ++i) if (on && homeOf(t, i) == home) l[size_t(i)]["solo"] = true; else l[size_t(i)].erase("solo");  // with the takes that wait for it
}
void endLayerSolo(json& t) { for (json& l : jx::arr(t, "lanes")) l.erase("solo"); }
bool layerSolo(const json& t) { const json& l = jx::arr(t, "lanes"); return std::any_of(l.begin(), l.end(), [](const json& x) { return jx::b(x, "solo"); }); }
bool isFrozen(const json& t) { return jx::at(jx::at(t, "extra"), "frozen").is_object(); }
json unfreeze(json& t) {
  if (!isFrozen(t)) return nullptr;
  json& x = jx::obj(t, "extra");
  json f = std::move(x["frozen"]), rest = json::array();
  x.erase("frozen");
  // What was put on the track while it was frozen stays, copies of the rendering too: only the event freezing made goes.
  json& now = jx::arr(t, "clips");
  const std::string print = jx::s(f, "clipId"), media = jx::s(f, "mediaId");
  auto mine = std::find_if(now.begin(), now.end(), [&](const json& c) { return !print.empty() && jx::s(c, "id") == print; });
  if (mine == now.end()) mine = std::find_if(now.begin(), now.end(), [&](const json& c) {  // older sessions, duplicated tracks
    const json* k = activeTake(c);
    return jx::b(c, "locked") && (media.empty() || (k && jx::s(jx::at(*k, "source"), "mediaId") == media));
  });
  for (auto it = now.begin(); it != now.end(); ++it) if (it != mine) rest.push_back(std::move(*it));
  json inserts = jx::arr(jx::obj(t, "fx"), "slots"), lanes = jx::arr(t, "lanes");
  for (const char* k : {"kind", "clips", "fx", "lanes"}) if (f.contains(k)) t[k] = std::move(f[k]); else t.erase(k);
  for (json& s : inserts) jx::arr(jx::obj(t, "fx"), "slots").push_back(std::move(s));  // after the old ones, as it was heard
  if (rest.empty()) return nullptr;
  json* home = &t;
  json extra;
  if (jx::s(t, "kind", "AUDIO") != "AUDIO") {  // audio cannot stay on an instrument track
    extra = newTrack("AUDIO", jx::q(t, "name") + " audio", 0);
    for (const char* k : {"color", "volume", "pan", "output", "parentId"}) if (t.contains(k)) extra[k] = t[k];
    home = &extra;
  }
  const int base = int(jx::arr(*home, "lanes").size());
  for (json& l : lanes) (*home)["lanes"].push_back(std::move(l));
  for (json& c : rest) { if (jx::i(c, "lane", -1) >= 0) c["lane"] = jx::i(c, "lane") + base; jx::arr(*home, "clips").push_back(std::move(c)); }
  return extra;
}
void unfreeze(json& p, const std::function<bool(const json&)>& which) {
  std::vector<std::pair<std::string, json>> more;
  for (json& t : jx::arr(p, "tracks")) if (isFrozen(t) && which(t)) if (json x = unfreeze(t); x.is_object()) more.push_back({jx::s(t, "id"), std::move(x)});
  for (auto& [id, x] : more) insertTrack(p, std::move(x), id);
}
// A rendering cannot follow a change of tempo or time inside it, so the track goes back to its events, which do.
static void thaw(json& p, const TimeMap& m, const std::function<bool(double end)>& touched) {
  unfreeze(p, [&](const json& t) {
    double end = 0;
    for (const json* l : {&jx::arr(t, "clips"), &jx::arr(t["extra"]["frozen"], "clips")}) for (const json& c : *l) end = std::max(end, q1(c, m));
    return touched(end);
  });
}
constexpr double kGlideEnd = .001;  // a glide that is cut off reaches its value this much before the next tempo
static bool moved(const TimeMap& a, const TimeMap& b, double end) {
  for (double q = 0; q < end; q += .25) if (std::abs(a.sec(q) - b.sec(q)) > 1e-6) return true;
  return std::abs(a.sec(end) - b.sec(end)) > 1e-6;
}
json thawed(json p, double from) { thaw(p, TimeMap(p), [&](double end) { return end > from + kEps; }); return p; }

void insertTime(json& p, double at, double len) {
  const TimeMap m(p);
  thaw(p, m, [&](double end) { return at < end - kEps; });
  Ids all;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) for (const json& c : jx::arr(t, "clips")) if (!jx::b(c, "locked")) all.insert(jx::q(c, "id"));
  splitAt(p, all, at, m);
  json& tm = jx::obj(p, "tempoMap");
  bool first = true;
  for (json& t : jx::arr(tm, "tempi")) { if (!first && jx::d(t, "qn") >= at - kEps) t["qn"] = jx::d(t, "qn") + len; first = false; }
  const int bar = m.bar(at), n = m.bar(at + len) - bar;
  if (std::abs(m.barQn(bar) - at) < 1e-6 && std::abs(m.barQn(bar + n) - at - len) < 1e-6)
    for (json& s : jx::arr(tm, "timeSigs")) if (jx::i(s, "bar") > 0 && jx::i(s, "bar") >= bar) s["bar"] = jx::i(s, "bar") + n;
  std::vector<std::pair<size_t, json>> closed;  // a section that ends here does not grow into the new time
  json& regions = jx::arr(p, "regions");
  for (size_t i = 0; i < regions.size(); ++i) if (const double e = jx::d(regions[i], "end"); std::abs((beats(regions[i], "TIME") ? e : m.qn(e)) - at) < 1e-6) closed.push_back({i, regions[i]["end"]});
  retime(p, m, [&](double q) { return q >= at - 1e-6 ? q + len : q; });
  for (const auto& [i, end] : closed) p["regions"][i]["end"] = end;
}

void removeTime(json& p, double a, double b) {
  const TimeMap m(p);
  const double len = b - a;
  if (len <= 0) return;
  thaw(p, m, [&](double end) { return a < end - kEps; });
  for (json& t : jx::arr(p, "tracks")) {
    std::set<int> lanes;
    for (const json& c : jx::arr(t, "clips")) lanes.insert(jx::i(c, "lane", -1));
    for (int l : lanes) eraseRange(t, l, a, b, m);
  }
  auto autos = [&](json& t) { for (json& l : jx::arr(t, "automation")) eraseAuto(l, laneT(l, a, m), laneT(l, b, m)); };
  autos(p["master"]);
  for (json& t : jx::arr(p, "tracks")) autos(t);
  auto inside = [&](const json& e, const char* def) { const double x = jx::d(e, "position"), q = beats(e, def) ? x : m.qn(x); return q >= a - kEps && q < b - kEps; };
  eraseIf(jx::arr(p, "markers"), [&](const json& e) { return inside(e, "TIME"); });
  for (const char* k : {"chords", "keyEvents"}) eraseIf(jx::arr(p, k), [&](const json& e) { return inside(e, "BEATS"); });
  eraseIf(jx::arr(jx::obj(p, "extra"), "lyrics"), [&](const json& e) { return inside(e, "BEATS"); });
  json& tm = jx::obj(p, "tempoMap");
  json& tempi = jx::arr(tm, "tempi");
  const double after = m.bpm(b);
  const bool had = std::any_of(tempi.begin(), tempi.end(), [&](const json& t) { const double q = jx::d(t, "qn"); return q >= a && q < b; });
  eraseIf(tempi, [&](const json& t) { const double q = jx::d(t, "qn"); return q >= a && q < b; });
  for (json& t : tempi) if (jx::d(t, "qn") >= b - kEps) t["qn"] = jx::d(t, "qn") - len;
  if (had && std::none_of(tempi.begin(), tempi.end(), [&](const json& t) { return std::abs(jx::d(t, "qn") - a) < 1e-6; })) tempi.push_back({{"qn", a}, {"bpm", after}});
  std::sort(tempi.begin(), tempi.end(), [](const json& x, const json& y) { return jx::d(x, "qn") < jx::d(y, "qn"); });
  const int ba = m.bar(a), bb = m.bar(b);
  if (std::abs(m.barQn(ba) - a) < 1e-6 && std::abs(m.barQn(bb) - b) < 1e-6 && bb > ba) {
    json& sigs = jx::arr(tm, "timeSigs");
    const TimeMap::Sig next = m.sig(b);
    eraseIf(sigs, [&](const json& s) { return jx::i(s, "bar") >= ba && jx::i(s, "bar") < bb; });
    for (json& s : sigs) if (jx::i(s, "bar") >= bb) s["bar"] = jx::i(s, "bar") - (bb - ba);
    if (std::none_of(sigs.begin(), sigs.end(), [&](const json& s) { return jx::i(s, "bar") == ba; }) && (ba == 0 || m.sig(a - 1e-3).num != next.num || m.sig(a - 1e-3).den != next.den))
      sigs.push_back({{"bar", ba}, {"num", next.num}, {"den", next.den}});
    std::sort(sigs.begin(), sigs.end(), [](const json& x, const json& y) { return jx::i(x, "bar") < jx::i(y, "bar"); });
  }
  retime(p, m, [&](double q) { return q >= b - 1e-6 ? q - len : std::min(q, a); });
  eraseIf(jx::arr(p, "regions"), [](const json& r) { return jx::d(r, "end") - jx::d(r, "start") < 1e-6; });
}

void editTempo(json& p, const std::function<void(json&)>& fn) {
  const TimeMap before(p);
  json& tm = jx::obj(p, "tempoMap");
  fn(tm);
  json& t = jx::arr(tm, "tempi");
  std::stable_sort(t.begin(), t.end(), [](const json& x, const json& y) { return jx::d(x, "qn") < jx::d(y, "qn"); });
  if (t.empty()) t.push_back({{"qn", 0.0}, {"bpm", 120.0}});
  { const TimeMap now(p); thaw(p, before, [&](double end) { return moved(before, now, end); }); }
  retimeImpl(p, before, [](double q) { return q; }, true);
}
void setTempoAt(json& p, double q, double bpm) {
  editTempo(p, [&](json& tm) {
    json& t = jx::arr(tm, "tempi");
    json* cur = nullptr;
    for (json& e : t) if (jx::d(e, "qn") <= q + 1e-6) cur = &e;
    if (cur) (*cur)["bpm"] = std::clamp(bpm, 10.0, 999.0);
    else t.insert(t.begin(), json{{"qn", 0.0}, {"bpm", bpm}});
  });
}
void setSignature(json& p, int bar, int num, int den) {
  json& s = jx::arr(jx::obj(p, "tempoMap"), "timeSigs");
  eraseIf(s, [&](const json& e) { return jx::i(e, "bar") == bar; });
  s.push_back({{"bar", bar}, {"num", num}, {"den", den}});
  std::sort(s.begin(), s.end(), [](const json& x, const json& y) { return jx::i(x, "bar") < jx::i(y, "bar"); });
}

bool fitBar(json& p, double bar, double sec, double since) {
  const TimeMap m(p);
  json l = jx::arr(jx::at(p, "tempoMap"), "tempi");
  std::stable_sort(l.begin(), l.end(), [](const json& x, const json& y) { return jx::d(x, "qn") < jx::d(y, "qn"); });
  if (l.empty()) l.push_back({{"qn", 0.0}, {"bpm", 120.0}});
  size_t i = 0;
  while (i + 1 < l.size() && jx::d(l[i + 1], "qn") < bar - 1e-6) ++i;
  if (i + 1 >= l.size() || jx::d(l[i + 1], "qn") > bar + 1e-6) { json k = l[i]; k["qn"] = bar; k["bpm"] = m.bpm(bar); l.insert(l.begin() + i + 1, k); }
  if (since >= 0) {
    eraseIf(l, [&](const json& k) { return jx::d(k, "qn") > since + 1e-6 && jx::d(k, "qn") < bar - 1e-6; });
    for (i = 0; i + 1 < l.size() && jx::d(l[i + 1], "qn") < bar - 1e-6;) ++i;
    if (jx::d(l[i], "qn") < since - 1e-6) { json k = l[i]; k["qn"] = since; k["bpm"] = m.bpm(since); l.insert(l.begin() + ++i, k); }
  }
  const double from = i ? jx::d(l[i], "qn") : 0, len = sec - m.sec(from), bpm = len > 0 ? (bar - from) * 60 / len : 0;
  if (bar <= from + 1e-6 || bpm < 10 || bpm > 999) return false;
  l[i]["bpm"] = bpm;
  l[i]["shape"] = "STEP";  // a glide has no one tempo to set
  if (i && jx::s(l[i - 1], "shape", "STEP") != "STEP") l.insert(l.begin() + i, json{{"qn", from - kGlideEnd}, {"bpm", m.bpm(from - kGlideEnd)}, {"shape", "STEP"}});  // the glide into this tempo keeps where it was going
  p = thawed(std::move(p), from);  // its events, not the rendering, are what stays in time
  // Tracks with audio stay in time as a whole: events and automation.
  std::map<std::string, double> at;
  std::map<std::pair<std::string, std::string>, std::vector<double>> points;
  auto holds = [](const json& t) { const json& c = jx::arr(t, "clips"); return jx::s(jx::at(t, "extra"), "tempoMode", "follow") == "follow" && std::any_of(c.begin(), c.end(), [](const json& k) { return !isMidi(k); }); };
  for (const json& t : jx::arr(std::as_const(p), "tracks")) if (holds(t)) {
    for (const json& c : jx::arr(t, "clips")) if (!isMidi(c)) at[jx::s(c, "id")] = secStart(c, m);
    for (const json& k : jx::arr(t, "automation")) for (const json& pt : jx::arr(k, "points")) points[{jx::s(t, "id"), jx::s(k, "target")}].push_back(m.sec(laneQ(k, jx::d(pt, "time"), m)));
  }
  editTempo(p, [&](json& t) { t["tempi"] = l; });
  const TimeMap now(p);
  for (json& t : jx::arr(p, "tracks")) if (holds(t)) {
    for (json& c : jx::arr(t, "clips")) if (const auto k = at.find(jx::s(c, "id")); k != at.end()) c["position"] = beats(c, "TIME") ? now.qn(k->second) : k->second;
    for (json& k : jx::arr(t, "automation")) if (const auto was = points.find({jx::s(t, "id"), jx::s(k, "target")}); was != points.end())
      for (size_t n = 0; n < was->second.size(); ++n) k["points"][n]["time"] = laneT(k, now.qn(was->second[n]), now);
  }
  return true;
}
bool followBeats(json& p, const std::vector<double>& sec, bool each) {
  const TimeMap m(p);
  const double first = m.qn(sec.front()), last = double(sec.size()) - 1;
  int bar = m.bar(first);
  if (first - m.barQn(bar) > m.barQn(bar + 1) - first) ++bar;
  if (m.barQn(bar) <= 0 && sec.front() > .02) ++bar;  // the start of the song stays where it is, so what is not on it goes to the next bar line
  const double q0 = m.barQn(bar);
  std::vector<double> at;
  if (q0 > 0) at.push_back(0);  // the song begins where it begins: a first bar takes up what is before the first beat
  if (each) for (double x = 1; x <= last; ++x) at.push_back(x);
  else for (int b = bar + 1; m.barQn(b) - q0 <= last + 1e-6; ++b) at.push_back(m.barQn(b) - q0);
  if (at.empty() || at.back() < last - 1e-6) at.push_back(last);
  double since = q0 > 0 ? -1 : 0;
  for (double x : at) {
    const size_t i = std::min(size_t(x + 1e-9), sec.size() - 2);
    if (!fitBar(p, q0 + x, sec[i] + (x - double(i)) * (sec[i + 1] - sec[i]), since)) return false;
    since = q0 + x;
  }
  return true;
}
// Tempo and signatures of a song put together from stretches {from, to} of another; the last one has no end.
static json rejoined(const json& map, const TimeMap& m, const std::vector<std::pair<double, double>>& all) {
  std::vector<std::pair<double, double>> l;
  for (const auto& [s, e] : all) if (e > s + 1e-6) { if (!l.empty() && std::abs(l.back().second - s) < 1e-6) l.back().second = e; else l.push_back({s, e}); }
  json out = map;
  const json& old = jx::arr(map, "tempi");
  if (old.size() > 1) {
    json t = json::array();
    auto glides = [&](size_t i) { return i + 1 < old.size() && jx::s(old[i], "shape", "STEP") != "STEP"; };
    auto add = [&](json k, double q, double bpm, const json* shape) {
      k["qn"] = q; k["bpm"] = bpm;
      if (shape) k["shape"] = *shape; else k.erase("shape");
      if (shape || t.empty() || t.back().contains("shape") || std::abs(jx::d(t.back(), "bpm") - bpm) > 1e-9) t.push_back(std::move(k));
    };
    double q = 0;
    for (const auto& [s, e] : l) {
      size_t i = 0;
      while (i + 1 < old.size() && jx::d(old[i + 1], "qn") <= s + 1e-6) ++i;
      add(json::object(), q, m.bpm(s), glides(i) ? &old[i]["shape"] : nullptr);
      while (i + 1 < old.size() && jx::d(old[i + 1], "qn") < e - 1e-6) { ++i; add(old[i], q + jx::d(old[i], "qn") - s, jx::d(old[i], "bpm", 120), glides(i) ? &old[i]["shape"] : nullptr); }
      if (std::isfinite(e) && glides(i)) add(json::object(), q + e - s - kGlideEnd, m.bpm(e - kGlideEnd), nullptr);  // where it was going is no longer next to it
      q += e - s;
    }
    out["tempi"] = std::move(t);
  }
  const json& sigs = jx::arr(map, "timeSigs");
  auto line = [&](double q) { return std::abs(m.barQn(m.bar(q + 1e-6)) - q) < 1e-6; };
  if (sigs.size() > 1 && std::all_of(l.begin(), l.end(), [&](const auto& k) { return line(k.first) && (!std::isfinite(k.second) || line(k.second)); })) {
    json t = json::array();
    auto add = [&](int bar, int num, int den) { if (t.empty() || jx::i(t.back(), "num") != num || jx::i(t.back(), "den") != den) t.push_back({{"bar", bar}, {"num", num}, {"den", den}}); };
    int bar = 0;
    for (const auto& [s, e] : l) {
      const int from = m.bar(s + 1e-6), to = std::isfinite(e) ? m.bar(e + 1e-6) : 1 << 24;
      add(bar, m.sig(s + 1e-6).num, m.sig(s + 1e-6).den);
      for (const json& k : sigs) if (const int b = jx::i(k, "bar"); b > from && b < to) add(bar + b - from, jx::i(k, "num", 4), jx::i(k, "den", 4));
      bar += to - from;
    }
    out["timeSigs"] = std::move(t);
  }
  return out;
}
void moveSection(json& p, const std::string& id, double at, bool copy) {
  const TimeMap m(p);
  const json was = jx::arr(std::as_const(p), "regions"), speeds = jx::at(p, "tempoMap");
  size_t n = 0;
  while (n < was.size() && jx::s(was[n], "id") != id) ++n;
  if (n == was.size()) return;
  json reg = was[n];
  auto edge = [&](const json& r, const char* k) { return beats(r, "TIME") ? jx::d(r, k) : m.qn(jx::d(r, k)); };
  const double a = edge(reg, "start"), b = edge(reg, "end"), len = b - a, end = INFINITY;
  if (len <= 0 || at < 0 || (!copy && std::abs(at - a) < 1e-6)) return;
  p = thawed(std::move(p), std::min(a, at));
  // A locked event goes along, and is locked again where it lands.
  if (!copy) for (json& t : jx::arr(p, "tracks")) for (json& c : jx::arr(t, "clips")) if (jx::b(c, "locked") && q0(c, m) < b - 1e-6 && q1(c, m) > a + 1e-6) { c.erase("locked"); c["_locked"] = true; }
  Ids all;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) all.insert(jx::q(t, "id"));
  json events = copyRange(p, all, a, b, m, true, !copy, true);
  if (p.contains("master")) {
    json main = p["master"];
    main["id"] = "master";
    const json rides = copyRange({{"tracks", json::array({main})}}, {"master"}, a, b, m, true);
    for (const json& l : rides["auto"]) events["auto"].push_back(l);
  }
  // the global tracks go along: {list, what is in the section, with its place as beats from the start of the section}
  auto place = [&](const json& e, const char* def) { return beats(e, def) ? jx::d(e, "position") : m.qn(jx::d(e, "position")); };
  std::vector<std::pair<const char*, json>> along;
  for (const char* k : {"markers", "chords", "keyEvents", "lyrics"}) {
    const json& from = !std::strcmp(k, "lyrics") ? jx::arr(jx::at(p, "extra"), k) : jx::arr(std::as_const(p), k);
    json l = json::array();
    for (json e : from) if (const double q = place(e, !std::strcmp(k, "markers") ? "TIME" : "BEATS"); q >= a - kEps && q < b - kEps) { e["_q"] = q - a; l.push_back(e); }
    along.push_back({k, l});
  }
  std::vector<json> inner;
  for (size_t i = 0; i < was.size(); ++i) if (const double s = edge(was[i], "start"), e = edge(was[i], "end"); i != n && s >= a - kEps && e <= b + kEps) { json k = was[i]; k["_a"] = s - a; k["_b"] = e - a; inner.push_back(k); }
  auto song = [&](const std::vector<std::pair<double, double>>& l) {  // everything keeps its beat; what is stored in seconds follows
    const TimeMap before(p);
    p["tempoMap"] = rejoined(speeds, m, l);
    retime(p, before, [](double q) { return q; });
  };
  if (!copy) { removeTime(p, a, b); song({{0, a}, {b, end}}); }
  insertTime(p, at, len);
  if (copy) song({{0, at}, {a, b}, {at, end}});
  else if (at < a) song({{0, at}, {a, b}, {at, a}, {b, end}});
  else song({{0, a}, {b, at + len}, {a, b}, {at + len, end}});
  const TimeMap now(p);
  paste(p, events, at, "", now);
  for (json& t : jx::arr(p, "tracks")) for (json& c : jx::arr(t, "clips")) if (c.contains("_locked")) { c.erase("_locked"); c["locked"] = true; }
  for (auto& [k, l] : along) for (json& e : l) {
    const double q = at + jx::d(e, "_q");
    e.erase("_q");
    if (copy) e["id"] = newId(!std::strcmp(k, "markers") ? "mrk" : !std::strcmp(k, "chords") ? "chd" : "evt");
    e["position"] = beats(e, !std::strcmp(k, "markers") ? "TIME" : "BEATS") ? q : now.sec(q);
    jx::arr(!std::strcmp(k, "lyrics") ? jx::obj(p, "extra") : p, k).push_back(std::move(e));
  }
  auto at0 = [&](const json& x) { return beats(x, "BEATS") ? jx::d(x, "position") : now.qn(jx::d(x, "position")); };
  json& keys = jx::arr(p, "keyEvents");
  std::stable_sort(keys.begin(), keys.end(), [&](const json& x, const json& y) { return at0(x) < at0(y); });
  json& regs = jx::arr(p, "regions");
  for (json& k : inner) {
    eraseIf(regs, [&](const json& o) { return !copy && jx::s(o, "id") == jx::s(k, "id"); });
    if (copy) k["id"] = newId("reg");
    k["timeBase"] = "BEATS"; k["start"] = at + jx::d(k, "_a"); k["end"] = at + jx::d(k, "_b"); k.erase("_a"); k.erase("_b");
    regs.push_back(std::move(k));
  }
  if (copy) reg["id"] = newId("reg");
  reg["timeBase"] = "BEATS"; reg["start"] = at; reg["end"] = at + len;
  regs.insert(regs.begin() + long(std::min(regs.size(), n + (copy ? 1 : 0))), std::move(reg));  // its place in the list gives it its colour
}

// ---- tracks ----
double tempoInName(const QString& n) {
  static const QRegularExpression re("(?<![\\d.,])(\\d{2,3}(?:[.,]\\d{1,3})?)[ _-]*bpm", QRegularExpression::CaseInsensitiveOption);
  const auto x = re.match(n);
  const double v = x.hasMatch() ? x.captured(1).replace(',', '.').toDouble() : 0;
  return v >= 20 && v <= 400 ? v : 0;
}
bool fitTempo(const json& p, json& c, const TimeMap& m) {
  const json* t = activeTake(std::as_const(c));
  if (!t || isMidi(c) || jx::b(c, "locked")) return false;
  const std::string id = jx::s(jx::at(*t, "source"), "mediaId");
  double file = 0;
  for (const json& s : jx::arr(jx::at(p, "pool"), "sources")) if (jx::s(s, "id") == id) file = jx::d(s, "bpm");
  if (file <= 0) return false;
  const double a = q0(c, m), was = jx::d(*t, "playRate", 1), rate = m.bpm(a) / file;
  if (std::abs(rate - was) < 1e-9) return false;
  stretch(c, m.qn(m.sec(a) + secLen(c, m) * was / rate), m);
  return true;
}
std::pair<double, double> room(const json& p, const json& k, const TimeMap& m) {
  const double b = q1(k, m), src = sourceSeconds(p, k);
  const json* t = activeTake(k);
  if (!t || isMidi(k) || jx::b(k, "loopSource") || jx::b(*t, "reverse") || src <= 0) return {0, 1e18};
  const double rate = jx::d(*t, "playRate", 1), off = jx::d(*t, "startOffset"), s0 = secStart(k, m);
  return {std::max(0.0, m.qn(std::max(0.0, s0 - off / rate))), std::max(b, m.qn(s0 + (src - off) / rate))};
}
json newTrack(const char* k, const QString& name, int index) {
  static const quint32 palette[] = {0xffc98b5a, 0xff7fa86f, 0xff6a9fb0, 0xffb5746e, 0xffa79a55, 0xff8a7fb5, 0xff5f9c8a, 0xffc2a16b, 0xff93825f, 0xffb0708f};
  json t = {{"id", newId("trk")}, {"name", name.toStdString()}, {"kind", k}, {"color", jx::toArgb(palette[std::max(0, index) % 10])}, {"height", 76.0},
            {"volume", 1.0}, {"pan", 0.0}, {"clips", json::array()}, {"fx", {{"slots", json::array()}}}, {"sends", json::array()}, {"automation", json::array()}};
  if (std::string(k) == "AUDIO") t["input"] = {{"kind", "AUDIO_HW"}, {"hw", {{"start", 0}, {"count", 2}}}};
  if (std::string(k) == "INSTRUMENT" || std::string(k) == "MIDI") t["input"] = {{"kind", "MIDI_ALL"}};
  return t;
}
QStringList subtree(const json& p, const QString& id) {
  QStringList out{id};
  for (int i = 0; i < out.size(); ++i)
    for (const json& t : jx::arr(p, "tracks")) if (jx::q(t, "parentId") == out[i] && !out.contains(jx::q(t, "id"))) out << jx::q(t, "id");
  return out;
}
bool inFolder(const json& p, const json& track, const std::string& folder) {
  std::string at = jx::s(track, "parentId");
  for (int guard = 0; !at.empty() && guard < 64; ++guard) {
    if (at == folder) return true;
    const json* t = Doc::track(p, at);
    at = t ? jx::s(*t, "parentId") : "";
  }
  return false;
}
void insertTrack(json& p, json t, const std::string& after) {
  json& tracks = jx::arr(p, "tracks");
  size_t at = tracks.size();
  if (const json* a = after.empty() ? nullptr : Doc::track(std::as_const(p), after); a && after != "master") {
    if (auto par = jx::s(*a, "parentId"); !par.empty() && !t.contains("parentId")) t["parentId"] = par;
    const QStringList sub = subtree(p, QString::fromStdString(after));
    for (size_t i = 0; i < tracks.size(); ++i) if (sub.contains(jx::q(tracks[i], "id"))) at = i + 1;
  }
  tracks.insert(tracks.begin() + at, std::move(t));
}
// Takes out what points at tracks that are not (or will not be) in the project.
static void detach(json& t, const std::function<bool(const std::string&)>& gone) {
  eraseIf(jx::arr(t, "sends"), [&](const json& s) { return gone(jx::s(s, "targetTrackId")); });
  if (t.contains("output") && gone(jx::s(t["output"], "targetTrackId"))) t["output"] = {{"kind", "PARENT"}};
  if (t.contains("input") && gone(jx::s(t["input"], "sourceTrackId"))) t["input"] = {{"kind", "NONE"}};
  if (t.contains("vcaIds")) eraseIf(jx::arr(t, "vcaIds"), [&](const json& v) { return v.is_string() && gone(v); });
  if (t.contains("fx")) for (json& f : jx::arr(jx::obj(t, "fx"), "slots")) if (gone(jx::s(f, "sidechainSource"))) f.erase("sidechainSource");
}
void removeTracks(json& p, const Ids& ids) {
  json& tracks = jx::arr(p, "tracks");
  std::map<std::string, std::string> parent;
  for (const json& t : tracks) if (ids.contains(jx::q(t, "id"))) parent[jx::s(t, "id")] = jx::s(t, "parentId");
  eraseIf(tracks, [&](const json& t) { return ids.contains(jx::q(t, "id")); });
  auto gone = [&](const std::string& s) { return parent.count(s) > 0; };
  if (p.contains("master")) detach(p["master"], gone);
  for (json& t : tracks) {
    std::string up = jx::s(t, "parentId");
    if (gone(up)) {
      while (gone(up)) up = parent[up];
      if (up.empty()) t.erase("parentId"); else t["parentId"] = up;
    }
    detach(t, gone);
  }
}
// New ids for everything in these pieces, with the references among them following.
static void renew(const std::vector<json*>& all, bool groups = false) {
  std::map<std::string, std::string> re;
  std::function<void(json&)> collect = [&](json& j) {
    if (j.is_object() && j.contains("id") && j["id"].is_string()) { const std::string o = j["id"]; re[o] = newId(o.substr(0, o.find('_')).substr(0, 4).c_str()); }
    if (groups && j.is_object() && !jx::s(j, "groupId").empty()) if (const std::string o = j["groupId"]; !re.count(o)) re[o] = newId("grp");
    if (j.is_structured()) for (json& e : j) collect(e);
  };
  std::function<void(json&)> apply = [&](json& j) {
    if (j.is_structured()) { for (json& e : j) apply(e); return; }
    if (!j.is_string()) return;
    const std::string v = j;
    if (auto it = re.find(v); it != re.end()) { j = it->second; return; }
    for (const char* pre : {"fx:", "send:"})
      if (v.rfind(pre, 0) == 0) {
        const size_t n = std::string(pre).size(), e = v.find(':', n);
        if (auto it = re.find(v.substr(n, e == std::string::npos ? e : e - n)); it != re.end()) j = pre + it->second + (e == std::string::npos ? "" : v.substr(e));
      }
  };
  for (json* c : all) collect(*c);
  for (json* c : all) apply(*c);
}
Ids duplicateTracks(json& p, const Ids& ids, bool events) {
  Ids made;
  std::vector<json> copies;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) if (ids.contains(jx::q(t, "id"))) {
    copies.push_back(t);
    if (!events) { unfreeze(copies.back()); for (const char* k : {"clips", "lanes", "automation"}) copies.back()[k] = json::array(); }
    for (json& c : jx::arr(copies.back(), "clips")) separate(p, c);
  }
  std::string after;
  for (const json& c : copies) after = jx::s(c, "id");
  std::vector<json*> all;
  for (json& c : copies) all.push_back(&c);
  renew(all);
  for (json& c : copies) {
    c["name"] = jx::s(c, "name") + " copy";
    c["recArm"] = false;
    made.insert(jx::q(c, "id"));
    const std::string id = jx::s(c, "id");
    insertTrack(p, std::move(c), after);
    after = id;
  }
  return made;
}
std::set<std::string> mediaOf(const json& j, const char* key) {
  std::set<std::string> out;
  if (j.is_object()) if (const std::string id = jx::s(j, key); !id.empty()) out.insert(id);
  if (j.is_structured()) for (const json& e : j) if (e.is_structured()) out.merge(mediaOf(e, key));
  return out;
}
Ids importTracks(json& p, json from, const ImportWhat& w) {
  // The other session first goes through a change to this one's tempo, so its bars stay bars; or this one to the other's.
  if (w.tempo && from.contains("tempoMap")) editTempo(p, [&](json& t) { t = from["tempoMap"]; });
  else {
    const TimeMap theirs(from);
    from["tempoMap"] = p.contains("tempoMap") ? p["tempoMap"] : json::object();
    { const TimeMap now(from); thaw(from, theirs, [&](double end) { return moved(theirs, now, end); }); }
    retimeImpl(from, theirs, [](double q) { return q; }, true);
  }
  std::map<std::string, std::string> parent;
  for (const json& t : jx::arr(from, "tracks")) parent[jx::s(t, "id")] = jx::s(t, "parentId");
  auto gone = [&](const std::string& s) { return !s.empty() && s != "master" && !w.tracks.contains(QString::fromStdString(s)); };
  std::vector<json> tracks, sources, midi, marks, chords, maps;
  for (json& t : jx::arr(from, "tracks")) {
    if (gone(jx::s(t, "id"))) continue;
    json more;
    if (!(w.events && w.layers && w.inserts && w.instruments)) more = unfreeze(t);  // only the thawed track can be taken in pieces
    std::string up = jx::s(t, "parentId");
    while (gone(up)) up = parent[up];
    if (up.empty()) t.erase("parentId"); else t["parentId"] = up;
    detach(t, gone);
    t.erase("groupIds");  // track groups belong to the other session
    t["recArm"] = t["solo"] = false;
    if (!w.events || !w.layers) eraseIf(jx::arr(t, "clips"), [&](const json& c) { return jx::i(c, "lane", -1) < 0 ? !w.events : !w.layers; });
    if (!w.layers) t["lanes"] = json::array();
    if (!w.levels) { t["volume"] = 1.0; t["pan"] = 0.0; }
    if (!w.sends) t["sends"] = json::array();
    json& slots_ = jx::arr(jx::obj(t, "fx"), "slots");
    eraseIf(slots_, [&](const json& f) { return jx::s(f, "position") == "INPUT" ? !w.instruments : !w.inserts; });
    if (!w.automation) t["automation"] = json::array();
    std::set<std::string> have;
    for (const json& f : slots_) have.insert("fx:" + jx::s(f, "id"));
    for (const json& s : jx::arr(t, "sends")) have.insert("send:" + jx::s(s, "id"));
    eraseIf(jx::arr(t, "automation"), [&](const json& l) { const std::string g = jx::s(l, "target"); const size_t e = g.find(':'); return e != std::string::npos && (g.rfind("fx:", 0) == 0 || g.rfind("send:", 0) == 0) && !have.count(g.substr(0, g.find(':', e + 1))); });
    if (more.is_object() && w.events) {
      for (const char* k : {"output", "parentId", "volume", "pan"}) if (t.contains(k)) more[k] = t[k]; else more.erase(k);
      if (!w.layers) { eraseIf(jx::arr(more, "clips"), [](const json& c) { return jx::i(c, "lane", -1) >= 0; }); more["lanes"] = json::array(); }
    } else more = nullptr;
    tracks.push_back(std::move(t));
    if (more.is_object()) tracks.push_back(std::move(more));
  }
  std::set<std::string> media, pooled;
  for (const json& t : tracks) { media.merge(mediaOf(t, "mediaId")); pooled.merge(mediaOf(t, "midiId")); }
  for (const json& s : jx::arr(jx::obj(from, "pool"), "sources")) if (media.count(jx::s(s, "id"))) sources.push_back(s);
  for (const json& s : jx::arr(from, "midiPool")) if (pooled.count(jx::s(s, "id"))) midi.push_back(s);
  for (const json& k : jx::arr(from, "drumMaps")) if (std::any_of(tracks.begin(), tracks.end(), [&](const json& t) { return jx::s(t, "drumMapId") == jx::s(k, "id"); })) maps.push_back(k);
  if (w.markers) for (const json& k : jx::arr(from, "markers")) marks.push_back(k);
  if (w.chords) for (const json& k : jx::arr(from, "chords")) chords.push_back(k);
  std::vector<json*> all;
  for (auto* v : {&tracks, &sources, &midi, &marks, &chords, &maps}) for (json& k : *v) all.push_back(&k);
  std::function<void(json&)> plain = [&](json& j) {  // what ties a piece to its place in a .song file does not hold here
    if (j.is_object() && j.contains("extra") && j["extra"].is_object()) j["extra"].erase("song");
    if (j.is_structured()) for (json& e : j) if (e.is_structured()) plain(e);
  };
  for (json* k : all) plain(*k);
  renew(all, true);
  Ids made;
  for (json& s : sources) jx::arr(jx::obj(p, "pool"), "sources").push_back(std::move(s));
  for (json& s : midi) jx::arr(p, "midiPool").push_back(std::move(s));
  for (json& k : maps) jx::arr(p, "drumMaps").push_back(std::move(k));
  for (json& t : tracks) { made.insert(jx::q(t, "id")); jx::arr(p, "tracks").push_back(std::move(t)); }
  for (json& k : marks) jx::arr(p, "markers").push_back(std::move(k));
  for (json& k : chords) {
    eraseIf(jx::arr(p, "chords"), [&](const json& o) { return std::abs(jx::d(o, "position") - jx::d(k, "position")) < 1e-6; });
    p["chords"].push_back(std::move(k));
  }
  return made;
}
void moveTrack(json& p, const std::string& id, const std::string& before, const std::string& parent) {
  const QStringList sub = subtree(p, QString::fromStdString(id));
  if (sub.contains(QString::fromStdString(before)) || sub.contains(QString::fromStdString(parent))) return;
  json& tracks = jx::arr(p, "tracks");
  json moved = json::array(), rest = json::array();
  for (json& t : tracks) (sub.contains(jx::q(t, "id")) ? moved : rest).push_back(std::move(t));
  for (json& t : moved) if (jx::s(t, "id") == id) { if (parent.empty()) t.erase("parentId"); else t["parentId"] = parent; }
  json out = json::array();
  bool placed = false;
  for (json& t : rest) {
    if (!placed && jx::s(t, "id") == before) { for (json& k : moved) out.push_back(std::move(k)); placed = true; }
    out.push_back(std::move(t));
  }
  if (!placed) for (json& k : moved) out.push_back(std::move(k));
  tracks = std::move(out);
}

bool holdsEvents(const json& t) { const std::string k = jx::s(t, "kind", "AUDIO"); return k == "AUDIO" || k == "INSTRUMENT" || k == "MIDI"; }
QStringList sources(const json& p, const QString& id) {
  const json* t = Doc::track(p, id.toStdString());
  if (!t || jx::s(*t, "kind") != "FOLDER") return {id};
  QStringList out;
  for (const QString& k : subtree(p, id)) if (const json* x = Doc::track(p, k.toStdString()); x && holdsEvents(*x)) out << k;
  return out;
}
std::vector<Passage> passages(const json& p, const std::string& folder, const TimeMap& m) {
  std::vector<Passage> all, out;
  const QStringList in = sources(p, QString::fromStdString(folder));
  for (const json& t : jx::arr(p, "tracks")) if (in.contains(jx::q(t, "id"))) for (const json& c : jx::arr(t, "clips")) if (jx::i(c, "lane", -1) < 0) all.push_back({q0(c, m), q1(c, m), {jx::q(c, "id")}});
  std::sort(all.begin(), all.end(), [](const Passage& x, const Passage& y) { return x.a < y.a; });
  for (Passage& k : all) if (!out.empty() && k.a < out.back().b - 1e-6) { out.back().b = std::max(out.back().b, k.b); out.back().clips += k.clips; } else out.push_back(std::move(k));
  return out;
}
static void withFolders(const json& p, Ids& ids) {  // the folders they are in, or a folder of theirs would hide them
  for (const QString& id : QStringList(ids.begin(), ids.end())) for (const json* t = Doc::track(p, id.toStdString()); t;) {
    const QString up = jx::q(*t, "parentId");
    if (up.isEmpty() || ids.contains(up)) break;
    ids.insert(up);
    t = Doc::track(p, up.toStdString());
  }
}
bool showOnly(json& p, const Ids& tracks) {
  Ids show;
  for (const QString& id : tracks) if (Doc::track(p, id.toStdString())) for (const QString& k : subtree(p, id)) show.insert(k);
  if (show.isEmpty()) return false;
  withFolders(p, show);
  for (json& t : jx::arr(p, "tracks")) if (show.contains(jx::q(t, "id"))) t.erase("hidden"); else t["hidden"] = true;
  return true;
}
void hideEmpty(json& p) {
  Ids full;
  for (const json& t : jx::arr(std::as_const(p), "tracks")) if (jx::s(t, "kind") != "FOLDER" && (!holdsEvents(t) || !jx::arr(t, "clips").empty())) full.insert(jx::q(t, "id"));
  withFolders(p, full);
  for (json& t : jx::arr(p, "tracks")) if (!full.contains(jx::q(t, "id"))) t["hidden"] = true;
}
Ids named(const json& p, const QString& filter) {
  Ids out;
  for (const QString& w : filter.split(',', Qt::SkipEmptyParts)) if (const QString x = w.trimmed(); !x.isEmpty())
    for (const json& t : jx::arr(p, "tracks")) if (jx::q(t, "name").contains(x, Qt::CaseInsensitive)) out.insert(jx::q(t, "id"));
  return out;
}
std::set<std::string> hiddenTracks(const json& p) {
  std::set<std::string> out;
  for (const json& t : jx::arr(p, "tracks")) if (jx::b(t, "hidden")) for (const QString& id : subtree(p, jx::q(t, "id"))) out.insert(id.toStdString());
  return out;
}
QString inputCode(const json& t) {
  const json& i = jx::at(t, "input");
  if (jx::s(i, "kind") == "TRACK") return "ch:" + jx::q(i, "sourceTrackId");
  if (jx::s(i, "kind") == "MIDI_DEVICE") return "midi:" + jx::q(i, "midiDeviceId");
  return jx::s(i, "kind", "NONE") == "AUDIO_HW" ? QStringLiteral("hw:%1:%2").arg(jx::i(jx::at(i, "hw"), "start")).arg(jx::i(jx::at(i, "hw"), "count", 2)) : jx::q(i, "kind", "NONE");
}
QString midiPortName(const QString& id) { return id == "keyboard" ? QObject::tr("Computer keyboard") : id.startsWith("in:") ? id.mid(3) : id; }
void setMidiChannel(json& t, int channel) {
  json& i = jx::obj(t, "input");
  if (channel > 0 && jx::s(i, "kind").rfind("MIDI", 0) == 0) i["midiChannel"] = std::min(channel, 16); else i.erase("midiChannel");
}
void setInput(json& t, const QString& code) {
  const QStringList x = code.split(':');
  if (code.startsWith("ch:")) { t["input"] = {{"kind", "TRACK"}, {"sourceTrackId", code.mid(3).toStdString()}}; t["channels"] = 2; }
  else if (code == "MIDI_ALL" || code.startsWith("midi:")) {
    const int channel = jx::i(jx::at(t, "input"), "midiChannel");
    t["input"] = {{"kind", code == "MIDI_ALL" ? "MIDI_ALL" : "MIDI_DEVICE"}};
    if (code != "MIDI_ALL") t["input"]["midiDeviceId"] = code.mid(5).toStdString();
    setMidiChannel(t, channel);
  }
  else if (x.size() == 3) { t["input"] = {{"kind", "AUDIO_HW"}, {"hw", {{"start", x[1].toInt()}, {"count", x[2].toInt()}}}}; t["channels"] = x[2].toInt(); }
  else t["input"] = {{"kind", code.toStdString()}};
}

QStringList linked(const json& p, const QString& id, const char* param) {
  QStringList out{id};
  const json* me = Doc::track(p, id.toStdString());
  if (!me) return out;
  for (const json& g : jx::arr(p, "groups")) {
    const json& ps = jx::arr(g, "params");
    if (!jx::b(g, "active", true) || std::find(ps.begin(), ps.end(), param) == ps.end()) continue;
    const json gid = jx::at(g, "id");
    auto has = [&](const json& t) { const json& a = jx::arr(t, "groupIds"); return std::find(a.begin(), a.end(), gid) != a.end(); };
    if (!has(*me)) continue;
    for (const json& t : jx::arr(p, "tracks")) if (has(t) && !out.contains(jx::q(t, "id"))) out << jx::q(t, "id");
  }
  return out;
}

double srcAt(const json& take, double t, double len) {
  const double rate = jx::d(take, "playRate", 1), off = jx::d(take, "startOffset");
  if (jx::b(take, "reverse")) return off + (len - t) * rate;
  const json& m = jx::arr(take, "stretchMarkers");
  double s0 = off, d0 = 0;
  for (const json& k : m) {
    const double s1 = jx::d(k, "srcPos"), d1 = jx::d(k, "dstPos");
    if (s1 <= s0 || d1 <= d0) continue;  // crossed markers are skipped, as the engine does
    if (t < d1) return s0 + (t - d0) * (s1 - s0) / (d1 - d0);
    s0 = s1; d0 = d1;
  }
  return s0 + (t - d0) * rate;
}
bool isTape(const json& track, const json& take) {
  const std::string own = jx::s(take, "stretchAlgo", "DEFAULT");
  return (own == "DEFAULT" ? jx::s(jx::at(track, "extra"), "stretchAlgo") : own) == "REPITCH";
}
std::vector<double> heardTimes(const json& p, const json& c, double src, double len) {
  const json& k = *activeTake(c);
  const double rate = std::max(1e-3, jx::d(k, "playRate", 1)), turn = jx::b(c, "loopSource") ? sourceSeconds(p, c) / rate : 0;
  std::vector<double> at;
  if (turn <= 1e-3) { if (const double u = heardAt(k, src, len); u >= 0 && u < len) at.push_back(u); return at; }
  double u = (src - jx::d(k, "startOffset")) / rate;
  if (jx::b(k, "reverse")) u = len - u;
  for (u -= std::floor(u / turn) * turn; u < len; u += turn) at.push_back(u);
  return at;
}
double heardAt(const json& take, double src, double len) {
  const double rate = std::max(1e-3, jx::d(take, "playRate", 1)), off = jx::d(take, "startOffset");
  if (jx::b(take, "reverse")) return len - (src - off) / rate;
  double s0 = off, d0 = 0;
  for (const json& k : jx::arr(take, "stretchMarkers")) {
    const double s1 = jx::d(k, "srcPos"), d1 = jx::d(k, "dstPos");
    if (s1 <= s0 || d1 <= d0) continue;
    if (src < s1) return d0 + (src - s0) * (d1 - d0) / (s1 - s0);
    s0 = s1; d0 = d1;
  }
  return d0 + (src - s0) / rate;
}

// ---- audio parts ----
double fadeGain(const std::string& shape, double x) {
  x = std::clamp(x, 0.0, 1.0);
  if (shape == "FAST") return 1 - (1 - x) * (1 - x);
  if (shape == "SLOW") return x * x;
  if (shape == "SMOOTH") return x * x * (3 - 2 * x);
  if (shape == "SHARP") return x <= 0 ? 0 : std::pow(10, (x - 1) * 3);
  if (shape == "EQUAL_POWER") return std::sin(x * M_PI / 2);
  return x;
}
// Multiplies the gain curve of an event by a fade of its part: from second `a` (silent) to second `b` (full), either way round.
static void bakeFade(json& c, const json& fade, double a, double b, double len) {
  json& lanes = jx::arr(c, "envelopes");
  auto it = std::find_if(lanes.begin(), lanes.end(), [](const json& l) { return jx::s(l, "target") == "clip:gain"; });
  if (it == lanes.end()) { lanes.push_back({{"target", "clip:gain"}, {"points", json::array()}}); it = lanes.end() - 1; }
  const json was = *it;
  const bool flat = jx::arr(was, "points").empty() || jx::b(was, "bypass");  // the fade is to be heard, and what is bypassed is not
  it->erase("bypass");
  std::set<double> at{0.0, len};
  for (const json& k : jx::arr(was, "points")) at.insert(jx::d(k, "time"));
  for (int i = 0; i <= 24; ++i) if (const double t = a + (b - a) * i / 24; t > 0 && t < len) at.insert(t);
  json pts = json::array();
  for (const double t : at) pts.push_back({{"time", t}, {"value", (flat ? 1.0 : autoValue(was, t)) * std::pow(fadeGain(jx::s(fade, "shape", "LINEAR"), (t - a) / (b - a)), std::exp2(-2 * jx::d(fade, "curve")))}});
  (*it)["points"] = std::move(pts);
}
std::vector<json> partEvents(const json& c, const TimeMap& m) {
  std::vector<json> out;
  const json* t = activeTake(c);
  if (!t || !isPart(c)) return out;
  static const TimeMap flat;  // events inside a part are placed in seconds, whatever the tempo
  const double start = secStart(c, m), len = secLen(c, m), off = jx::d(*t, "startOffset"), rate = std::max(1e-3, jx::d(*t, "playRate", 1));
  int i = -1;
  for (json k : jx::arr(jx::at(*t, "source"), "clips")) {
    ++i;
    const double a = (jx::d(k, "position") - off) / rate, l = jx::d(k, "length") / rate, b = a + l;
    if (b <= 1e-6 || a >= len - 1e-6 || l <= 0) continue;
    const double back = std::max(0.0, -a);  // room for an event that begins before its part does
    k["position"] = a + back;
    k["length"] = l;
    if (rate != 1) {
      for (json& x : jx::arr(k, "takes")) { x["playRate"] = jx::d(x, "playRate", 1) * rate; for (json& b2 : jx::arr(x, "stretchMarkers")) b2["dstPos"] = jx::d(b2, "dstPos") / rate; }
      for (json& e : jx::arr(k, "envelopes")) for (json& x : jx::arr(e, "points")) x["time"] = jx::d(x, "time") / rate;
      for (const char* f : {"fadeIn", "fadeOut"}) if (k.contains(f)) k[f]["length"] = jx::d(k[f], "length") / rate;
    }
    const double x = std::max(0.0, a), y = std::min(b, len);
    if (a < -1e-6 || b > len + 1e-6) setBounds(k, flat.qn(x + back), flat.qn(y + back), flat);
    if (a < -1e-6) k.erase("fadeIn");
    if (b > len + 1e-6) k.erase("fadeOut");
    k["position"] = start + x;
    k["id"] = jx::s(c, "id") + "/" + std::to_string(i);
    k["gain"] = jx::d(k, "gain", 1) * jx::d(c, "gain", 1) * jx::d(*t, "gain", 1);
    if (jx::b(c, "mute")) k["mute"] = true;
    if (c.contains("lane")) k["lane"] = c["lane"];
    if (c.contains("color") && !k.contains("color")) k["color"] = c["color"];
    for (json& tk : jx::arr(k, "takes")) {
      if (const double p = jx::d(*t, "pitchSemis")) tk["pitchSemis"] = jx::d(tk, "pitchSemis") + p;
      if (jx::b(*t, "phaseInvert")) tk["phaseInvert"] = !jx::b(tk, "phaseInvert");
      if (!jx::b(*t, "preservePitch", true)) tk["preservePitch"] = false;
    }
    for (const bool in : {true, false}) {
      const char* key = in ? "fadeIn" : "fadeOut";
      if (!c.contains(key)) continue;
      const json& f = c[key];
      const double n = jx::d(f, "length");
      const bool edge = in ? x < 1e-6 : y > len - 1e-6;
      const bool over = jx::b(f, "over");  // a crossfade already measured: it takes the place of a shorter fade inside
      if (edge && (jx::b(f, "auto") || (n <= y - x + 1e-9 && (!k.contains(key) || (over && (jx::b(k[key], "auto") || n >= jx::d(k[key], "length"))))))) { k[key] = f; k[key].erase("over"); continue; }
      if (n <= 0 || jx::b(f, "auto")) continue;
      if (in && x < n) bakeFade(k, f, -x, n - x, y - x);
      if (!in && y > len - n) bakeFade(k, f, len - x, len - n - x, y - x);
    }
    out.push_back(std::move(k));
  }
  return out;
}
bool hasParts(const json& p) {
  for (const json& t : jx::arr(p, "tracks")) for (const json& c : jx::arr(t, "clips")) if (isPart(c)) return true;
  return false;
}
json flattened(json p) {
  if (!hasParts(p)) return p;
  const TimeMap m(p);
  for (json& t : p["tracks"]) {
    json& l = jx::arr(t, "clips");
    json out = json::array();
    for (json& c : l)  // an automatic crossfade may reach over several events of the part, so its length is settled here
      if (isPart(c))
        for (const bool in : {true, false}) {
          const char* key = in ? "fadeIn" : "fadeOut";
          if (!jx::b(jx::at(c, key), "auto")) continue;
          const double a = secStart(c, m), b = a + secLen(c, m);
          double n = 0;
          for (const json& o : l) {
            if (&o == &c || !o.is_object() || isMidi(o) || jx::b(o, "mute") || jx::i(o, "lane", -1) != jx::i(c, "lane", -1)) continue;
            const double x = secStart(o, m), y = x + secLen(o, m);
            if (in && x < a && y > a) n = std::max(n, std::min(y, b) - a);
            if (!in && x > a && x < b) n = std::max(n, b - x);
          }
          c[key] = {{"length", n}, {"shape", "EQUAL_POWER"}, {"over", true}};
        }
    for (json& c : l) if (isPart(c)) for (json& k : partEvents(c, m)) out.push_back(std::move(k)); else out.push_back(std::move(c));
    l = std::move(out);
  }
  return p;
}
Ids dissolve(json& p, const Ids& ids, const TimeMap& m) {
  Ids made;
  for (json& t : jx::arr(p, "tracks")) {
    json& l = jx::arr(t, "clips");
    json out = json::array();
    for (json& c : l) {
      if (!ids.contains(jx::q(c, "id")) || !isPart(c) || jx::b(c, "locked")) { out.push_back(std::move(c)); continue; }
      for (json& k : partEvents(c, m)) { refreshIds(k); made.insert(jx::q(k, "id")); out.push_back(std::move(k)); }
    }
    l = std::move(out);
  }
  return made;
}
static json makePart(const std::vector<json>& v, const TimeMap& m) {  // sorted by start, on one lane
  std::vector<json> in;
  for (const json& c : v) if (isPart(c)) for (json& k : partEvents(c, m)) { refreshIds(k); in.push_back(std::move(k)); } else in.push_back(c);
  double a = 1e18, b = 0;
  for (const json& c : v) { a = std::min(a, secStart(c, m)); b = std::max(b, secStart(c, m) + secLen(c, m)); }
  json g = newAudioClip("", a, b - a, jx::s(v[0], "name"));
  json list = json::array();
  for (json& c : in) {
    const double s = secStart(c, m), l = secLen(c, m);
    c["position"] = s - a; c["length"] = l; c["timeBase"] = "TIME";
    for (const char* k : {"lane", "groupId"}) c.erase(k);
    list.push_back(std::move(c));
  }
  g["takes"][0]["source"] = {{"kind", "PART"}, {"clips", std::move(list)}};
  for (const char* k : {"color", "groupId"}) if (v[0].contains(k)) g[k] = v[0][k];
  return g;
}

// ---- layers ----
int addLayer(json& t, const std::string& name) {
  json& l = jx::arr(t, "lanes");
  l.push_back({{"id", newId("lan")}, {"name", name.empty() ? "Layer " + std::to_string(l.size() + 1) : name}, {"muted", true}});
  return int(l.size()) - 1;
}
void compFromLayer(json& t, int lane, double a, double b, const TimeMap& m, const Ids& keep) {
  eraseRange(t, -1, a, b, m, keep);
  const Spans locked = lockedSpans(t, m);
  json add = json::array();
  for (const json& c : jx::arr(std::as_const(t), "clips")) {
    if (jx::i(c, "lane", -1) != lane) continue;
    const double x = std::max(a, q0(c, m)), y = std::min(b, q1(c, m));
    if (y <= x + 1e-6) continue;
    Spans free{{x, y}};
    for (const auto& [u, v] : locked) free = without(free, u, v);
    for (const auto& [u, v] : free) {
      json k = c;
      refreshIds(k);
      setBounds(k, u, v, m);
      k["lane"] = -1;
      if (!isMidi(k)) for (const auto& [cut, key] : {std::pair{u > q0(c, m) + 1e-6, "fadeIn"}, {v < q1(c, m) - 1e-6, "fadeOut"}})
        if (cut || jx::d(jx::at(c, key), "length") <= 0) k[key] = {{"length", 0.005}, {"shape", "EQUAL_POWER"}};  // declick at the comp seams
      jx::obj(k, "extra")["fromLayer"] = lane;
      add.push_back(std::move(k));
    }
  }
  for (json& k : add) t["clips"].push_back(std::move(k));
}
namespace {
// An event without what does not tell takes apart: ids, lane, the short fades of a comp, rounding.
json bare(json c, bool fades) {
  for (const char* k : {"id", "lane", "color", "groupId"}) c.erase(k);
  if (c.contains("extra")) { c["extra"].erase("fromLayer"); if (c["extra"].empty()) c.erase("extra"); }
  for (const char* k : {"fadeIn", "fadeOut"}) if (!fades || jx::d(jx::at(c, k), "length") <= .0051) c.erase(k);
  for (json& t : jx::arr(c, "takes")) { t.erase("id"); if (json& s = jx::obj(t, "source"); s.contains("midi") && s["midi"].is_object()) s["midi"].erase("id"); }
  std::function<void(json&)> round = [&](json& x) { if (x.is_number()) x = std::round(x.get<double>() * 1e5) / 1e5; else if (x.is_structured()) for (json& y : x) round(y); };
  round(c);
  return c;
}
// Is there a layer with exactly this on it?
bool inLayer(const json& t, const std::vector<json>& main, const TimeMap& m, bool fades) {
  double a = 1e18, b = 0;
  std::vector<std::string> want;
  for (const json& c : main) { a = std::min(a, q0(c, m)); b = std::max(b, q1(c, m)); want.push_back(bare(c, fades).dump()); }
  std::sort(want.begin(), want.end());
  for (int l = 0; l < int(jx::arr(t, "lanes").size()); ++l) {
    json trial = {{"clips", json::array()}};
    for (const json& c : jx::arr(t, "clips")) if (jx::i(c, "lane", -1) == l) trial["clips"].push_back(c);
    compFromLayer(trial, l, a, b, m);
    std::vector<std::string> has;
    for (const json& c : trial["clips"]) if (jx::i(c, "lane", -1) < 0) has.push_back(bare(c, fades).dump());
    std::sort(has.begin(), has.end());
    if (has == want) return true;
  }
  return false;
}
void keepInLayer(json& t, const std::vector<json>& main, const TimeMap& m, bool fades = true) {
  if (main.empty() || inLayer(t, main, m, fades)) return;
  const int l = addLayer(t, "Comp " + std::to_string(jx::arr(t, "lanes").size() + 1));
  for (json c : main) { refreshIds(c); c["lane"] = l; if (c.contains("extra")) c["extra"].erase("fromLayer"); t["clips"].push_back(std::move(c)); }
}
}  // namespace
void useLayer(json& t, int lane, double end, const TimeMap& m) {
  std::vector<json> main;
  for (const json& c : jx::arr(std::as_const(t), "clips")) if (jx::i(c, "lane", -1) < 0 && !jx::b(c, "locked")) main.push_back(c);
  keepInLayer(t, main, m);
  compFromLayer(t, lane, 0, end, m);
}
Ids swapTakes(json& p, const Ids& ids, int dir, const TimeMap& m) {
  Ids made;
  for (json& t : jx::arr(p, "tracks")) {
    std::vector<json> chosen;
    for (const json& c : jx::arr(std::as_const(t), "clips")) if (ids.contains(jx::q(c, "id")) && jx::i(c, "lane", -1) < 0 && !jx::b(c, "locked")) chosen.push_back(c);
    const int n = int(jx::arr(t, "lanes").size());
    for (const json& c : chosen) {
      const double a = q0(c, m), b = q1(c, m);
      const json& from = jx::at(jx::at(c, "extra"), "fromLayer");
      const int now = from.is_number() && from.get<int>() >= 0 && from.get<int>() < n ? from.get<int>() : -1;
      int lane = -1;
      for (int k = 1; k <= n && lane < 0; ++k) {  // the next one with something all along the event
        const int l = (((now < 0 && dir < 0 ? 0 : now) + dir * k) % n + n) % n;
        if (l == now) continue;
        Spans rest{{a, b}};
        for (const json& o : jx::arr(std::as_const(t), "clips")) if (jx::i(o, "lane", -1) == l) rest = without(rest, q0(o, m), q1(o, m));
        if (rest.empty()) lane = l;
      }
      if (lane < 0) continue;
      keepInLayer(t, {c}, m, false);  // edited since it was taken, or from nowhere: no layer has it. Its fades stay in the place
      bool own = c.contains("color");  // a colour given to the event stays in the place; that of its take goes with the take
      for (const json& o : jx::arr(std::as_const(t), "clips")) if (now >= 0 && jx::i(o, "lane", -1) == now && q0(o, m) < b - 1e-6 && q1(o, m) > a + 1e-6) { own = jx::at(o, "color") != jx::at(c, "color"); break; }
      Ids others;
      for (const json& o : jx::arr(std::as_const(t), "clips")) if (jx::q(o, "id") != jx::q(c, "id")) others.insert(jx::q(o, "id"));
      compFromLayer(t, lane, a, b, m, others);
      for (json& o : jx::arr(t, "clips")) {
        const QString id = jx::q(o, "id");
        if (others.contains(id) || jx::i(o, "lane", -1) >= 0) continue;
        made.insert(id);
        if (c.contains("groupId")) o["groupId"] = c["groupId"]; else o.erase("groupId");
        if (own) { if (c.contains("color")) o["color"] = c["color"]; else o.erase("color"); }
        for (const auto& [edge, key] : {std::pair{std::abs(q0(o, m) - a) < 1e-6, "fadeIn"}, {std::abs(q1(o, m) - b) < 1e-6, "fadeOut"}}) if (edge) { if (c.contains(key)) o[key] = c[key]; else o.erase(key); }
      }
    }
  }
  return made;
}
void removeLayer(json& t, int lane) {
  json& l = jx::arr(t, "lanes");
  if (lane < 0 || lane >= int(l.size())) return;
  l.erase(l.begin() + lane);
  eraseIf(jx::arr(t, "clips"), [&](const json& c) { return jx::i(c, "lane", -1) == lane; });
  for (json& c : t["clips"]) {
    if (jx::i(c, "lane", -1) > lane) c["lane"] = jx::i(c, "lane") - 1;
    if (c.contains("extra")) if (const json& from = jx::at(c["extra"], "fromLayer"); from.is_number()) { const int n = from.get<int>(); if (n == lane) c["extra"].erase("fromLayer"); else if (n > lane) c["extra"]["fromLayer"] = n - 1; }
  }
}

// ---- automation ----
void autoRange(const std::string& g, double* lo, double* hi, double* def) {
  auto ends = [&](const char* s) { const std::string e(s); return g.size() >= e.size() && g.compare(g.size() - e.size(), e.size(), e) == 0; };
  const bool send = g.rfind("send:", 0) == 0;
  *lo = 0; *hi = 1; *def = 0;
  if (g == "volume" || g == "trim" || g == "clip:gain" || (send && ends(":level"))) { *hi = 2; *def = 1; }
  else if (g == "pan" || g == "panR" || (send && ends(":pan"))) { *lo = -1; }
  else if (g == "width") { *hi = 2; *def = 1; }
}
void targetRange(const json& t, const std::string& g, double* lo, double* hi, double* def) {
  autoRange(g, lo, hi, def);
  const size_t c = g.rfind(':');
  if (g.rfind("fx:", 0) != 0 || c < 4) return;
  const std::string fx = g.substr(3, c - 3), what = g.substr(c + 1);
  if (what == "wet") { *def = 1; return; }
  if (what == "bypass") return;
  for (const json& x : jx::arr(jx::at(t, "fx"), "slots")) {
    if (jx::s(x, "id") != fx) continue;
    if (auto pr = sonora::ProcessorRegistry::create(jx::s(x, "pluginId")))
      for (int i = 0; i < pr->paramCount(); ++i) if (const auto pi = pr->paramInfo(i); std::to_string(pi.id) == what || (pi.name && what == pi.name)) { *lo = pi.min; *hi = pi.max; *def = pi.def; return; }
  }
}
json* autoLane(json& t, const std::string& target, bool create) {
  json& a = jx::arr(t, "automation");
  for (json& l : a) if (jx::s(l, "target") == target) return &l;
  if (!create) return nullptr;
  double lo, hi, def;
  targetRange(t, target, &lo, &hi, &def);
  a.push_back({{"id", newId("aut")}, {"target", target}, {"points", json::array()}, {"timeBase", "BEATS"}, {"visible", true}, {"height", 56.0},
               {"min", lo}, {"max", hi}, {"default", def}});
  return &a.back();
}
double autoValue(const json& l, double t) {
  const json& p = jx::arr(l, "points");
  if (p.empty()) return jx::d(l, "default");
  if (t <= jx::d(p.front(), "time")) return jx::d(p.front(), "value");
  if (t >= jx::d(p.back(), "time")) return jx::d(p.back(), "value");
  size_t lo = 0, hi = p.size() - 1;
  while (hi - lo > 1) { const size_t m = (lo + hi) / 2; if (jx::d(p[m], "time") <= t) lo = m; else hi = m; }
  const double t0 = jx::d(p[lo], "time"), t1 = jx::d(p[hi], "time"), a = jx::d(p[lo], "value"), b = jx::d(p[hi], "value");
  const double u = t1 == t0 ? 1 : (t - t0) / (t1 - t0);
  const std::string s = jx::s(p[lo], "shape", "LINEAR");
  const double f = s == "SQUARE" ? 0 : s == "SLOW" ? u * u * u : s == "FAST" ? 1 - std::pow(1 - u, 3)
                 : s == "BEZIER" ? u + std::clamp(jx::d(p[lo], "tension"), -1.0, 1.0) * u * (1 - u) : u;
  return a + (b - a) * f;
}
void shiftAuto(json& l, double a, double b, const std::function<double(double)>& fn) {
  const json was = l;
  const double e = 1e-4;
  if (b - a < 4 * e) return;
  json& pts = jx::arr(l, "points");
  for (const double at : {a, b}) for (size_t i = 0; i + 1 < pts.size(); ++i) {  // a curve that is cut is written out, so that both parts keep their course
    const double t0 = jx::d(pts[i], "time"), t1 = jx::d(pts[i + 1], "time");
    const std::string s = jx::s(pts[i], "shape", "LINEAR");
    if (t0 >= at || t1 <= at || (s != "SLOW" && s != "FAST" && s != "BEZIER")) continue;
    pts[i]["shape"] = "LINEAR"; pts[i].erase("tension");
    for (int k = 1; k < 16; ++k) { const double t = t0 + (t1 - t0) * k / 16; pts.insert(pts.begin() + long(i) + k, json{{"time", t}, {"value", autoValue(was, t)}, {"shape", "LINEAR"}}); }
    break;
  }
  const json flat = l;
  auto shapeAt = [&](double t) { std::string s = "LINEAR"; for (const json& k : jx::arr(flat, "points")) if (jx::d(k, "time") <= t) s = jx::s(k, "shape", "LINEAR"); return s == "SQUARE" ? s : "LINEAR"; };
  json out = json::array();
  auto there = [&](double from, double to) { for (const json& k : jx::arr(flat, "points")) if (const double t = jx::d(k, "time"); t >= from && t < to) return true; return false; };
  auto edge = [&](double t, bool in) { out.push_back({{"time", t}, {"value", in ? fn(autoValue(flat, t)) : autoValue(flat, t)}, {"shape", shapeAt(t)}}); };
  const double h = e / 2;  // what is at a goes along, what is at b stays: a step on either side holds the rest where it was
  if (a > e && !there(a - e - h, a - h)) edge(a - e, false);
  if (!there(a - h, a + h)) edge(a, true);
  if (!there(b - e - h, b - h)) edge(b - e, true);
  if (!there(b - h, b + h)) edge(b, false);
  for (json k : jx::arr(flat, "points")) { if (const double t = jx::d(k, "time"); t >= a - h && t < b - h) k["value"] = fn(jx::d(k, "value")); out.push_back(k); }
  std::stable_sort(out.begin(), out.end(), [](const json& x, const json& y) { return jx::d(x, "time") < jx::d(y, "time"); });
  pts = std::move(out);
}
double laneQ(const json& l, double t, const TimeMap& m) { return beats(l, "TIME") ? t : m.qn(t); }
double laneT(const json& l, double q, const TimeMap& m) { return beats(l, "TIME") ? q : m.sec(q); }
void eraseAuto(json& l, double t0, double t1) {
  eraseIf(jx::arr(l, "points"), [&](const json& p) { const double t = jx::d(p, "time"); return t >= t0 - kEps && t < t1 - kEps; });
}
void addPoint(json& l, double t, double v, const char* shape, double tension) {
  json& p = jx::arr(l, "points");
  json pt = {{"time", std::max(0.0, t)}, {"value", v}};
  if (std::string(shape) != "LINEAR") pt["shape"] = shape;
  if (tension != 0) pt["tension"] = tension;
  auto it = std::lower_bound(p.begin(), p.end(), t, [](const json& e, double x) { return jx::d(e, "time") < x - kEps; });
  if (it != p.end() && std::abs(jx::d(*it, "time") - t) < kEps) *it = std::move(pt);
  else p.insert(it, std::move(pt));
}
}  // namespace tram::ops
