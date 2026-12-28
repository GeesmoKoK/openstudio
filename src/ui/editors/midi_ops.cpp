#include "midi_ops.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <map>
#include <random>
#include "ui/arrange/ops.h"
#include "ui/mixer/controls.h"

namespace tram::ed {
using namespace tram::ui;
namespace {
constexpr double kMinLen = 1.0 / 128;
template <class F> void each(json& m, const Sel& s, F f) {
  json& n = arr(m, "notes");
  for (size_t i = 0; i < n.size(); ++i) if (s.empty() || s.count(noteId(n[i], i))) f(n[i]);
}
double st(const json& n) { return jv(n, "startQn", 0.0); }
double ln(const json& n) { return jv(n, "lengthQn", .25); }
int pt(const json& n) { return jv(n, "pitch", 60); }
int clampVel(double v) { return std::clamp(int(std::lround(v)), 1, 127); }
}  // namespace

const json* findClip(const json& p, const std::string& id, const json** track) {
  for (const auto& t : ja(p, "tracks")) for (const auto& c : ja(t, "clips")) if (js(c, "id") == id) { if (track) *track = &t; return &c; }
  return nullptr;
}
const json* activeTake(const json& c) { const json& t = ja(c, "takes"); const int i = jv(c, "activeTake", 0); return i >= 0 && i < int(t.size()) ? &t[i] : nullptr; }
json* activeTake(json& c) { return const_cast<json*>(activeTake(std::as_const(c))); }
const json* midiOf(const json& p, const std::string& clip) {
  const json* c = findClip(p, clip);
  const json* t = c ? activeTake(*c) : nullptr;
  if (!t || js(jo(*t, "source"), "kind") != "MIDI") return nullptr;
  const json& src = (*t)["source"];
  if (src.contains("midi") && src["midi"].is_object()) return &src["midi"];
  for (const auto& m : ja(p, "midiPool")) if (js(m, "id") == js(src, "midiId")) return &m;
  return nullptr;
}
json* midiOf(json& p, const std::string& clip) { return const_cast<json*>(midiOf(std::as_const(p), clip)); }
std::string noteId(const json& n, size_t i) { const std::string id = js(n, "id"); return id.empty() ? "#" + std::to_string(i) : id; }
void ensureIds(json& m) { json& n = arr(m, "notes"); for (size_t i = 0; i < n.size(); ++i) if (js(n[i], "id").empty()) n[i]["id"] = noteId(n[i], i); }
double clipStartQn(const AppContext* c, const json& x) { const double v = jv(x, "position", 0.0); return js(x, "timeBase", "TIME") == "BEATS" ? v : c->secToQn(v); }
double clipLengthQn(const AppContext* c, const json& x) {
  const double v = jv(x, "position", 0.0), l = jv(x, "length", 0.0);
  return js(x, "timeBase", "TIME") == "BEATS" ? l : c->secToQn(v + l) - c->secToQn(v);
}

// ---------------------------------------------------------------- bars
std::vector<Bar> bars(const json& p, double from, double to) {
  std::vector<Bar> v;
  const json& sg = ja(jo(p, "tempoMap"), "timeSigs");
  int num = 4, den = 4, bar = 0;
  size_t k = 0;
  for (double q = 0; q < to; ++bar) {
    while (k < sg.size() && jv(sg[k], "bar", 0) <= bar) { num = std::max(1, jv(sg[k], "num", 4)); den = std::max(1, jv(sg[k], "den", 4)); ++k; }
    const double len = num * 4.0 / den;
    if (q + len > from) v.push_back({q, len, num, den, bar});
    q += len;
  }
  return v;
}
int keyAt(const json& p, double qn, bool* minor) {
  int root = 0;
  if (minor) *minor = false;
  for (const auto& k : ja(p, "keyEvents")) if (jv(k, "position", 0.0) <= qn + 1e-9) { root = jv(k, "root", 0); if (minor) *minor = js(k, "scale", "major").find("minor") != std::string::npos; }
  return ((root % 12) + 12) % 12;
}

// ---------------------------------------------------------------- theory
const std::vector<Scale>& scales() {
  static const std::vector<Scale> v = {{"major", {0, 2, 4, 5, 7, 9, 11}}, {"minor", {0, 2, 3, 5, 7, 8, 10}}, {"harmonic minor", {0, 2, 3, 5, 7, 8, 11}}, {"melodic minor", {0, 2, 3, 5, 7, 9, 11}},
      {"dorian", {0, 2, 3, 5, 7, 9, 10}}, {"phrygian", {0, 1, 3, 5, 7, 8, 10}}, {"lydian", {0, 2, 4, 6, 7, 9, 11}}, {"mixolydian", {0, 2, 4, 5, 7, 9, 10}}, {"locrian", {0, 1, 3, 5, 6, 8, 10}},
      {"major pentatonic", {0, 2, 4, 7, 9}}, {"minor pentatonic", {0, 3, 5, 7, 10}}, {"blues", {0, 3, 5, 6, 7, 10}}, {"whole tone", {0, 2, 4, 6, 8, 10}}, {"diminished", {0, 2, 3, 5, 6, 8, 9, 11}},
      {"phrygian dominant", {0, 1, 4, 5, 7, 8, 10}}, {"chromatic", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}}};
  return v;
}
static const std::vector<int>& stepsOf(const std::string& name) { for (auto& x : scales()) if (name == x.name) return x.steps; return scales().back().steps; }
bool inScale(int p, int root, const std::string& name) { const auto& v = stepsOf(name); return std::find(v.begin(), v.end(), ((p - root) % 12 + 12) % 12) != v.end(); }
int snapToScale(int p, int root, const std::string& name) { for (int d = 0; d < 12; ++d) for (int t : {p - d, p + d}) if (t >= 0 && t < 128 && inScale(t, root, name)) return t; return p; }
int moveInScale(int p, int deg, int root, const std::string& name) {
  int t = snapToScale(p, root, name);
  while (deg) { const int d = deg > 0 ? 1 : -1; int n = t + d; while (n >= 0 && n < 128 && !inScale(n, root, name)) n += d; if (n < 0 || n > 127) break; t = n; deg -= d; }
  return t;
}
const std::vector<Chord>& chords() {
  static const std::vector<Chord> v = {{"Major", {0, 4, 7}}, {"Minor", {0, 3, 7}}, {"Diminished", {0, 3, 6}}, {"Augmented", {0, 4, 8}}, {"Sus 2", {0, 2, 7}}, {"Sus 4", {0, 5, 7}}, {"Power", {0, 7}},
      {"6", {0, 4, 7, 9}}, {"m6", {0, 3, 7, 9}}, {"7", {0, 4, 7, 10}}, {"maj7", {0, 4, 7, 11}}, {"m7", {0, 3, 7, 10}}, {"m7b5", {0, 3, 6, 10}}, {"dim7", {0, 3, 6, 9}}, {"mMaj7", {0, 3, 7, 11}},
      {"add9", {0, 4, 7, 14}}, {"9", {0, 4, 7, 10, 14}}, {"maj9", {0, 4, 7, 11, 14}}, {"m9", {0, 3, 7, 10, 14}}, {"7sus4", {0, 5, 7, 10}}};
  return v;
}
QString chordName(std::vector<int> p) {
  if (p.size() < 2) return {};
  const int bass = *std::min_element(p.begin(), p.end()) % 12;
  std::set<int> pc;
  for (int x : p) pc.insert(x % 12);
  static const char* n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  static const std::map<std::string, const char*> suffix = {{"Major", ""}, {"Minor", "m"}, {"Diminished", "dim"}, {"Augmented", "aug"}, {"Sus 2", "sus2"}, {"Sus 4", "sus4"}, {"Power", "5"}};
  for (int k = 0; k < 12; ++k) {  // root position first
    const int r = (bass + k) % 12;
    if (!pc.count(r)) continue;
    for (const Chord& c : chords()) {
      std::set<int> w;
      for (int s : c.steps) w.insert((r + s) % 12);
      if (w == pc) { auto it = suffix.find(c.name); return QString(n[r]) + (it == suffix.end() ? c.name : it->second) + (r == bass ? QString() : QString("/") + n[bass]); }
    }
  }
  return {};
}

// ---------------------------------------------------------------- quantize
double quantized(double t, const Quantize& q, double* vel) {
  if (vel) *vel = 1;
  const json& steps = ja(q.groove, "steps");
  if (!steps.empty()) {
    const double L = std::max(1e-3, jv(q.groove, "lengthQn", 4.0)), base = std::floor(t / L) * L;
    double best = t, d = 1e9;
    for (const auto& s : steps) for (int k = -1; k <= 1; ++k) {
      const double x = base + k * L + jv(s, "positionQn", 0.0), y = x + jv(s, "offsetQn", 0.0);
      if (std::fabs(y - t) < d) { d = std::fabs(y - t); best = y; if (vel) *vel = jv(s, "velocityScale", 1.0); }
    }
    return best;
  }
  if (q.grid <= 0) return t;
  // swing 1.0 = the off step lands on the triplet
  double best = t, d = 1e9;
  const auto k0 = int64_t(std::floor(t / q.grid));
  for (int64_t k = k0 - 1; k <= k0 + 2; ++k) { const double y = k * q.grid + (k & 1 ? q.swing * q.grid / 3 : 0); if (std::fabs(y - t) < d) { d = std::fabs(y - t); best = y; } }
  return best;
}
void restoreTiming(json& m, const Sel& s) {
  each(m, s, [](json& n) {
    const json x = jo(jo(n, "extra"), "played");
    if (!x.contains("was")) return;
    if (std::fabs(jv(x, "at", 0.0) - st(n)) < 1e-6) { n["startQn"] = jv(x, "was", 0.0); if (x.contains("len")) n["lengthQn"] = x["len"]; }
    n["extra"].erase("played");
    if (n["extra"].empty()) n.erase("extra");
  });
}
void quantize(json& m, const Sel& s, const Quantize& q, double origin) {
  each(m, s, [&](json& n) {
    const double t = origin + st(n), e = t + ln(n);
    double vs = 1;
    const double to = quantized(t, q, &vs);
    const bool far = q.range > 0 && std::fabs(to - t) > q.range;
    const double nt = far ? t : t + (to - t) * q.strength, was = st(n);
    if (far && !q.ends) return;
    ops::remember(n, was, std::max(0.0, nt - origin), q.ends ? ln(n) : 0);
    n["startQn"] = std::max(0.0, nt - origin);
    if (vs != 1 && !far) n["velocity"] = clampVel(jv(n, "velocity", 100) * (1 + (vs - 1) * q.strength));
    if (q.ends) { Quantize g = q; g.groove = nullptr; const double te = quantized(e, g); double ne = q.range > 0 && std::fabs(te - e) > q.range ? e : e + (te - e) * q.strength; if (ne <= nt + kMinLen) ne = nt + std::max(q.grid, kMinLen); n["lengthQn"] = ne - nt; }
  });
}
json grooveFrom(const json& m, const Sel& s, const std::string& name, double L, double grid, double origin) {
  struct Acc { double off = 0, vel = 0; int n = 0; };
  std::map<int, Acc> acc;
  double velSum = 0;
  int cnt = 0;
  const json& notes = ja(m, "notes");
  const int steps = std::max(1, int(std::lround(L / grid)));
  for (size_t i = 0; i < notes.size(); ++i) {
    if (!s.empty() && !s.count(noteId(notes[i], i))) continue;
    const double t = origin + st(notes[i]), k = std::round(t / grid);
    Acc& a = acc[((int64_t(k) % steps) + steps) % steps];
    a.off += t - k * grid; a.vel += jv(notes[i], "velocity", 100); ++a.n;
    velSum += jv(notes[i], "velocity", 100); ++cnt;
  }
  json g = {{"id", newId("grv")}, {"name", name}, {"lengthQn", L}, {"steps", json::array()}};
  for (int k = 0; k < steps; ++k) {
    auto it = acc.find(k);
    g["steps"].push_back({{"positionQn", k * grid}, {"offsetQn", it == acc.end() ? 0.0 : it->second.off / it->second.n}, {"velocityScale", it == acc.end() ? 1.0 : it->second.vel / it->second.n / (velSum / cnt)}});
  }
  return g;
}

// ---------------------------------------------------------------- notes
std::string addNote(json& m, int pitch, double start, double len, int vel, int ch) {
  const std::string id = newId("nt");
  arr(m, "notes").push_back({{"id", id}, {"pitch", std::clamp(pitch, 0, 127)}, {"startQn", std::max(0.0, start)}, {"lengthQn", std::max(len, kMinLen)}, {"velocity", std::clamp(vel, 1, 127)}, {"channel", ch}});
  return id;
}
std::vector<std::string> addChord(json& m, int root, const Chord& c, int inv, double start, double len, int vel) {
  std::vector<int> p;
  for (int s : c.steps) p.push_back(root + s);
  for (int i = 0; i < inv && !p.empty(); ++i) { auto it = std::min_element(p.begin(), p.end()); *it += 12; }
  std::vector<std::string> ids;
  for (int x : p) if (x >= 0 && x < 128) ids.push_back(addNote(m, x, start, len, vel));
  return ids;
}
void removeNotes(json& m, const Sel& s) { ensureIds(m); json& n = arr(m, "notes"); n.erase(std::remove_if(n.begin(), n.end(), [&](const json& x) { return s.count(js(x, "id")) > 0; }), n.end()); }
void transpose(json& m, const Sel& s, int semis) {
  int lo = 127, hi = 0;  // keep the shape: refuse to squash against the range limits
  each(m, s, [&](json& n) { lo = std::min(lo, pt(n)); hi = std::max(hi, pt(n)); });
  if (lo + semis < 0 || hi + semis > 127) return;
  each(m, s, [&](json& n) { n["pitch"] = pt(n) + semis; });
}
void transposeInScale(json& m, const Sel& s, int deg, int root, const std::string& name) { each(m, s, [&](json& n) { n["pitch"] = moveInScale(pt(n), deg, root, name); }); }
void fitToScale(json& m, const Sel& s, int root, const std::string& name) { each(m, s, [&](json& n) { n["pitch"] = snapToScale(pt(n), root, name); }); }
void legato(json& m, const Sel& s, double gap) {
  std::set<double> starts;
  each(m, s, [&](json& n) { starts.insert(st(n)); });
  each(m, s, [&](json& n) { auto it = starts.upper_bound(st(n) + 1e-6); if (it != starts.end()) n["lengthQn"] = std::max(kMinLen, *it - st(n) - gap); });
}
void humanize(json& m, const Sel& s, double time, int vel, unsigned seed) {
  std::mt19937 rng(seed);
  std::normal_distribution<double> d(0, .5);
  each(m, s, [&](json& n) {
    const double a = std::clamp(d(rng), -1.0, 1.0), b = std::clamp(d(rng), -1.0, 1.0);
    n["startQn"] = std::max(0.0, st(n) + a * time);
    n["velocity"] = clampVel(jv(n, "velocity", 100) + b * vel);
  });
}
void scaleTime(json& m, const Sel& s, double f) {
  double t0 = 1e18;
  each(m, s, [&](json& n) { t0 = std::min(t0, st(n)); });
  each(m, s, [&](json& n) { n["startQn"] = t0 + (st(n) - t0) * f; n["lengthQn"] = std::max(kMinLen, ln(n) * f); });
}
void setLengths(json& m, const Sel& s, double len) { each(m, s, [&](json& n) { n["lengthQn"] = std::max(kMinLen, len); }); }
void scaleVelocity(json& m, const Sel& s, double f, int add) { each(m, s, [&](json& n) { n["velocity"] = clampVel(jv(n, "velocity", 100) * f + add); }); }
void rampVelocity(json& m, const Sel& s, int from, int to) {
  double a = 1e18, b = -1e18;
  each(m, s, [&](json& n) { a = std::min(a, st(n)); b = std::max(b, st(n)); });
  each(m, s, [&](json& n) { n["velocity"] = clampVel(from + (to - from) * (b > a ? (st(n) - a) / (b - a) : 0)); });
}
void retrograde(json& m, const Sel& s) {
  double a = 1e18, b = -1e18;
  each(m, s, [&](json& n) { a = std::min(a, st(n)); b = std::max(b, st(n) + ln(n)); });
  each(m, s, [&](json& n) { n["startQn"] = a + b - st(n) - ln(n); });
}
void invert(json& m, const Sel& s) {
  int lo = 127, hi = 0;
  each(m, s, [&](json& n) { lo = std::min(lo, pt(n)); hi = std::max(hi, pt(n)); });
  each(m, s, [&](json& n) { n["pitch"] = lo + hi - pt(n); });
}
void splitNotes(json& m, const Sel& s, double at) {
  json extra = json::array();
  each(m, s, [&](json& n) {
    const double e = st(n) + ln(n);
    if (at <= st(n) + kMinLen || at >= e - kMinLen) return;
    json r = n; r["id"] = newId("nt"); r["startQn"] = at; r["lengthQn"] = e - at;
    n["lengthQn"] = at - st(n);
    extra.push_back(r);
  });
  for (auto& x : extra) m["notes"].push_back(x);
}
void joinNotes(json& m, const Sel& s) {
  std::map<int, std::pair<std::string, double>> first;  // pitch -> kept note, end
  std::map<int, double> start;
  ensureIds(m);
  each(m, s, [&](json& n) { const int p = pt(n); if (!start.count(p) || st(n) < start[p]) { start[p] = st(n); first[p].first = js(n, "id"); } first[p].second = std::max(first[p].second, st(n) + ln(n)); });
  Sel drop;
  each(m, s, [&](json& n) { const int p = pt(n); if (js(n, "id") == first[p].first) n["lengthQn"] = first[p].second - st(n); else drop.insert(js(n, "id")); });
  if (!drop.empty()) removeNotes(m, drop);
}
Sel duplicate(json& m, const Sel& s, double off) {
  json add = json::array();
  Sel out;
  each(m, s, [&](json& n) { json c = n; c["id"] = newId("nt"); c["startQn"] = std::max(0.0, st(n) + off); out.insert(js(c, "id")); add.push_back(c); });
  for (auto& x : add) m["notes"].push_back(x);
  return out;
}
void toggleMute(json& m, const Sel& s) { bool any = false; each(m, s, [&](json& n) { any |= !jv(n, "muted", false); }); each(m, s, [&](json& n) { n["muted"] = any; }); }
void removeOverlaps(json& m) {
  ensureIds(m);
  json& n = arr(m, "notes");
  std::stable_sort(n.begin(), n.end(), [](const json& a, const json& b) { return st(a) < st(b); });
  std::map<int, json*> last;
  Sel drop;
  for (auto& x : n) {
    json*& l = last[pt(x) * 16 + jv(x, "channel", 0)];
    if (l && st(*l) + ln(*l) > st(x) + 1e-9) { if (st(x) - st(*l) < kMinLen) { drop.insert(js(x, "id")); continue; } (*l)["lengthQn"] = st(x) - st(*l); }
    l = &x;
  }
  if (!drop.empty()) removeNotes(m, drop);
}

// ---------------------------------------------------------------- controller lanes
int laneMin(int c) { return c == 128 ? -8192 : 0; }
int laneMax(int c) { return c == 128 ? 8191 : 127; }
QString laneName(int c) {
  static const std::map<int, const char*> n = {{-1, "Velocity"}, {1, "Modulation"}, {2, "Breath"}, {7, "Volume"}, {10, "Pan"}, {11, "Expression"}, {64, "Sustain"}, {71, "Resonance"}, {74, "Brightness"}, {128, "Pitch bend"}, {129, "Pressure"}};
  auto it = n.find(c);
  if (it == n.end()) return "CC " + QString::number(c);
  return c >= 0 && c < 128 ? QString("%1 (%2)").arg(it->second).arg(c) : QString(it->second);
}
bool onLane(const json& e, int c) { const std::string k = js(e, "kind"); return c == 128 ? k == "PITCH_BEND" : c == 129 ? k == "CHANNEL_PRESSURE" : k == "CC" && jv(e, "data1", 0) == c; }
std::vector<LanePoint> lane(const json& m, int c) {
  std::vector<LanePoint> v;
  for (const auto& e : ja(m, "events")) if (onLane(e, c)) v.push_back({jv(e, "positionQn", 0.0), jv(e, "value", 0)});
  std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.qn < b.qn; });
  return v;
}
void eraseLane(json& m, int c, double a, double b) {
  json& e = arr(m, "events");
  e.erase(std::remove_if(e.begin(), e.end(), [&](const json& x) { const double q = jv(x, "positionQn", 0.0); return onLane(x, c) && q >= a - 1e-9 && q <= b + 1e-9; }), e.end());
}
void drawLane(json& m, int c, LanePoint a, LanePoint b, double step) {
  if (b.qn < a.qn) std::swap(a, b);
  step = std::max(step, 1.0 / 64);
  const double q0 = std::max(0.0, std::round(a.qn / step) * step), q1 = std::max(q0, std::round(b.qn / step) * step);
  eraseLane(m, c, q0, q1);
  int last = INT_MIN;
  for (double q = q0; q <= q1 + 1e-9; q += step) {
    const double u = q1 > q0 ? (q - q0) / (q1 - q0) : 1;
    const int v = std::clamp(int(std::lround(a.value + (b.value - a.value) * u)), laneMin(c), laneMax(c));
    if (v == last) continue;  // no redundant events
    last = v;
    json e = {{"id", newId("ev")}, {"kind", c == 128 ? "PITCH_BEND" : c == 129 ? "CHANNEL_PRESSURE" : "CC"}, {"positionQn", q}, {"value", v}, {"channel", 0}};
    if (c < 128) e["data1"] = c;
    m["events"].push_back(e);
  }
}

json drumMap(const char* preset) {
  json m = {{"id", newId("drm")}, {"entries", json::array()}};
  auto add = [&](int n, const char* name) { m["entries"].push_back({{"note", n}, {"name", name}, {"outNote", n}}); };
  if (!std::strcmp(preset, "pads")) {  // built-in drum machine, base note 36
    m["name"] = "Drum machine pads";
    static const char* p[16] = {"Kick", "Snare", "Closed hat", "Open hat", "Clap", "Low tom", "Mid tom", "High tom", "Rim", "Cowbell", "Crash", "Ride", "Shaker", "Clave", "Kick 2", "Snap"};
    for (int i = 0; i < 16; ++i) add(36 + i, p[i]);
  } else {
    m["name"] = "General MIDI";
    for (auto [n, s] : std::initializer_list<std::pair<int, const char*>>{{35, "Kick 2"}, {36, "Kick"}, {37, "Side stick"}, {38, "Snare"}, {39, "Clap"}, {40, "Snare 2"}, {41, "Floor tom low"}, {42, "Closed hat"}, {43, "Floor tom"}, {44, "Pedal hat"}, {45, "Low tom"}, {46, "Open hat"}, {47, "Mid tom low"}, {48, "Mid tom"}, {49, "Crash"}, {50, "High tom"}, {51, "Ride"}, {52, "China"}, {53, "Ride bell"}, {54, "Tambourine"}, {55, "Splash"}, {56, "Cowbell"}, {57, "Crash 2"}, {59, "Ride 2"}}) add(n, s);
  }
  return m;
}
}  // namespace tram::ed
