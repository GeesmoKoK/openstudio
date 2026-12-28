// Control thread: model JSON -> immutable render Graph (topological order, PDC, buffers, clip/MIDI schedules).
#include <filesystem>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include "engine_impl.h"
#include "sonora/processor_registry.h"

namespace sonora {

template <class T>
static T jv(const json& j, const char* k, T def) {
  auto it = j.find(k);
  if (it == j.end() || it->is_null()) return def;
  try { return it->get<T>(); } catch (...) { return def; }
}
static std::string js(const json& j, const char* k, const std::string& def = "") { return jv<std::string>(j, k, def); }
static const json& jo(const json& j, const char* k) {
  static const json empty = json::object();
  auto it = j.find(k);
  return (it == j.end() || it->is_null()) ? empty : *it;
}
// First-class model field, falling back to the legacy `extra` location (older JSON / engine tests).
static const json& jx(const json& o, const char* k) { return o.contains(k) ? o : jo(o, "extra"); }
static const json& ja(const json& j, const char* k) {
  static const json empty = json::array();
  auto it = j.find(k);
  return (it == j.end() || !it->is_array()) ? empty : *it;
}

static Kind kindOf(const std::string& k) {
  if (k == "MIDI") return Kind::Midi;
  if (k == "INSTRUMENT") return Kind::Instrument;
  if (k == "BUS" || k == "GROUP" || k == "FOLDER" || k == "AUX") return Kind::Bus;
  if (k == "VCA") return Kind::Vca;
  if (k == "MASTER") return Kind::Master;
  if (k == "MONITOR") return Kind::Monitor;
  return Kind::Audio;
}
static AutoMode autoModeOf(const std::string& m, AutoMode def) {
  if (m == "OFF") return AutoMode::Off;
  if (m == "READ") return AutoMode::Read;
  if (m == "WRITE") return AutoMode::Write;
  if (m == "TOUCH") return AutoMode::Touch;
  if (m == "LATCH") return AutoMode::Latch;
  if (m == "TRIM") return AutoMode::Trim;
  return def;
}
static int ordinal(const std::string& v, std::initializer_list<const char*> names, int def = 0) {
  int i = 0;
  for (auto n : names) { if (v == n) return i; ++i; }
  return def;
}
static int curveShape(const std::string& s) { return ordinal(s, {"LINEAR", "SQUARE", "SLOW", "FAST", "BEZIER"}); }
static int fadeShape(const std::string& s) { return ordinal(s, {"LINEAR", "FAST", "SLOW", "SMOOTH", "SHARP", "EQUAL_POWER"}); }

static TempoMap buildTempo(const json& tm) {
  TempoMap m;
  std::vector<TempoPoint> pts;
  for (auto& p : ja(tm, "tempi")) {
    std::string sh = js(p, "shape", "STEP");
    pts.push_back({jv<double>(p, "qn", 0), jv<double>(p, "bpm", 120),
                   sh == "LINEAR" ? TempoShape::Linear : sh == "CURVE" ? TempoShape::Curve : TempoShape::Step, jv<double>(p, "tension", 0)});
  }
  std::vector<TimeSigPoint> sigs;
  for (auto& s : ja(tm, "timeSigs")) sigs.push_back({jv<int>(s, "bar", 0), std::max(1, jv<int>(s, "num", 4)), std::max(1, jv<int>(s, "den", 4)), 0});
  m.setPoints(pts, sigs);
  return m;
}

uint32_t hashId(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) { h ^= c; h *= 16777619u; }
  return h ? h : 1;
}

std::string Engine::Impl::resolvePath(const std::string& p) const {
  if (p.empty() || std::filesystem::path(p).is_absolute() || root.empty()) return p;
  return root + "/" + p;
}

SourceInfo Engine::Impl::sourceInfo(const std::string& path) {
  auto it = sourceCache.find(path);
  if (it != sourceCache.end() && it->second.ok) return it->second;
  SourceInfo si;
  if (auto d = openAudioFile(path)) { si.sr = d->sampleRate; si.ch = d->channels; si.frames = d->frames; si.ok = true; }
  sourceCache[path] = si;
  return si;
}

static int resolveParamId(Processor* p, const std::string& key) {
  if (!p) return -1;
  char* end = nullptr;
  long v = strtol(key.c_str(), &end, 10);
  if (!key.empty() && end && *end == 0) return (int)v;
  for (int i = 0; i < p->paramCount(); ++i) {
    auto pi = p->paramInfo(i);
    std::string n = pi.name ? pi.name : "";
    if (n.size() == key.size() && std::equal(n.begin(), n.end(), key.begin(), [](char a, char b) { return tolower(a) == tolower(b); })) return pi.id;
  }
  return -1;
}

static std::vector<uint8_t> b64decode(const std::string& s) {
  static const std::string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<uint8_t> out;
  uint32_t acc = 0; int bits = 0;
  for (char c : s) {
    auto p = tbl.find(c);
    if (p == std::string::npos) continue;
    acc = (acc << 6) | (uint32_t)p; bits += 6;
    if (bits >= 8) { bits -= 8; out.push_back((uint8_t)(acc >> bits)); }
  }
  return out;
}

std::shared_ptr<Graph> Engine::Impl::build(std::string* err) {
  auto g = std::make_shared<Graph>();
  g->sr = sr;
  g->maxBlock = maxBlock;
  g->version = ++graphVersion;
  const json& P = project;
  g->tempo = buildTempo(jo(P, "tempoMap"));
  auto toSec = [&](double v, const std::string& base) { return base == "BEATS" ? g->tempo.secondsAt(v) : v; };
  auto toSmp = [&](double v, const std::string& base) { return (int64_t)std::llround(toSec(v, base) * sr); };

  // ---- collect tracks ----
  std::vector<const json*> tj;
  for (auto& t : ja(P, "tracks")) tj.push_back(&t);
  json masterDefault = {{"id", "master"}, {"kind", "MASTER"}, {"name", "Master"}};
  const json& mj = P.contains("master") && P["master"].is_object() ? P["master"] : masterDefault;
  tj.push_back(&mj);
  if (P.contains("monitor") && P["monitor"].is_object()) tj.push_back(&P["monitor"]);
  std::map<std::string, int> idx;
  for (size_t i = 0; i < tj.size(); ++i) {
    std::string id = js(*tj[i], "id");
    if (tj[i] == &mj) id = id.empty() ? "master" : id;
    idx[id] = (int)i;
  }
  int N = (int)tj.size();
  int masterI = N - 1 - ((P.contains("monitor") && P["monitor"].is_object()) ? 1 : 0);
  int monitorI = masterI + 1 < N ? masterI + 1 : -1;
  std::string masterId = js(mj, "id", "master");

  std::vector<Node> nodes(N);
  std::vector<std::vector<int>> edges(N);   // audio/ordering edges u -> v
  auto edge = [&](int u, int v) { if (u >= 0 && v >= 0 && u != v) edges[u].push_back(v); };

  for (int i = 0; i < N; ++i) {
    const json& t = *tj[i];
    Node& nd = nodes[i];
    nd.id = i == masterI ? masterId : js(t, "id");
    nd.name = js(t, "name");
    nd.kind = i == masterI ? Kind::Master : i == monitorI ? Kind::Monitor : kindOf(js(t, "kind", "AUDIO"));
    nd.nch = std::clamp(jv<int>(t, "channels", 2), 1, kMaxCh);
    nd.outCh = nd.nch == 1 ? 2 : nd.nch;
    // persistent runtime
    auto& rt = tracks[nd.id];
    if (!rt || rt->nch != nd.nch) {
      if (rt) graveyardRt.push_back(rt);  // record thread may still hold the raw pointer
      rt = std::make_shared<TrackRT>();
      rt->id = nd.id;
      rt->nch = nd.nch;
      rt->meter.prepare(sr);
      rt->ring.init(nd.nch, 1 << 17);
      double sm = 5;
      rt->gainSm.setTime(sr, sm); rt->panSm.setTime(sr, sm); rt->panRSm.setTime(sr, sm); rt->widthSm.setTime(sr, sm); rt->muteSm.setTime(sr, 3);
    }
    nd.rt = rt.get();
    g->keep.push_back(rt);
    rt->volume.set((float)jv<double>(t, "volume", 1));
    rt->pan.set((float)jv<double>(t, "pan", 0));
    rt->panR.set((float)jv<double>(t, "panR", 0));
    rt->width.set((float)jv<double>(t, "width", 1));
    rt->trim.set((float)jv<double>(t, "trim", 1));
    nd.off = nd.kind != Kind::Vca && nd.kind != Kind::Master && nd.kind != Kind::Monitor && jv<bool>(jo(t, "extra"), "disabled", false);
    rt->mute.store(nd.off || jv<bool>(t, "mute", false));
    rt->solo.store(!nd.off && jv<bool>(t, "solo", false));
    rt->soloSafe.store(jv<bool>(t, "soloSafe", false));
    bool arm = !nd.off && jv<bool>(t, "recArm", false);
    if (arm && rt->capture.channels() == 0) {  // first arm: allocate before the audio thread can see recArm
      double pre = jv<double>(jx(jo(P, "transport"), "preRecordSeconds"), "preRecordSeconds", 0);
      rt->capture.init(nd.nch, (size_t)(sr * (4 + pre)));
      if (pre > 0) rt->preRec.assign((size_t)(sr * pre) * nd.nch, 0.f);
    }
    rt->recArm.store(arm && rt->capture.channels() > 0);
    rt->phaseInvert.store(jv<bool>(t, "phaseInvert", false));
    rt->phaseMask.store(jv<int>(t, "phaseMask", 0));
    rt->soloMode.store(ordinal(js(t, "soloMode"), {"IN_PLACE", "AFL", "PFL"}));
    std::string mon = monitorOverride.count(nd.id) ? monitorOverride[nd.id] : js(t, "monitor", "AUTO");
    rt->monitor.store(ordinal(mon, {"AUTO", "ON", "OFF"}));
    nd.panMode = ordinal(js(t, "panMode"), {"BALANCE", "STEREO", "DUAL", "BINAURAL", "MONO"});
    nd.recMode = ordinal(js(t, "recMode"), {"INPUT", "OUTPUT", "OUTPUT_LATENCY_COMP", "MIDI_OVERDUB", "MIDI_REPLACE", "MIDI_TOUCH_REPLACE", "DISABLED"});
    nd.midiChannelMask = jv<int>(t, "midiChannelMask", 0);
    nd.playbackOffset = (int64_t)std::llround(jv<double>(t, "playbackOffset", 0) * sr);
    nd.midiTranspose = jv<int>(jx(t, "midiTranspose"), "midiTranspose", 0);
    nd.midiVelocity = std::clamp(jv<int>(jx(t, "midiVelocity"), "midiVelocity", 0), -100, 100);  // percent
    nd.midiRemapCh = jv<int>(jx(t, "midiRemapChannel"), "midiRemapChannel", -1);
    nd.mpe = jv<bool>(jx(t, "mpe"), "mpe", false);
    // input
    const json& in = jo(t, "input");
    std::string ik = js(in, "kind", "NONE");
    nd.inKind = ordinal(ik, {"NONE", "AUDIO_HW", "MIDI_DEVICE", "MIDI_ALL", "TRACK"});
    const json& hw = jo(in, "hw");
    nd.hwInStart = jv<int>(hw, "start", 0);
    nd.hwInCount = jv<int>(hw, "count", nd.nch);
    nd.midiDev = js(in, "midiDeviceId");
    nd.midiInCh = jv<int>(in, "midiChannel", 0);
    if (const json& o = jo(jo(t, "extra"), "midiOut"); !nd.off && !js(o, "port").empty()) { nd.midiOut = outPort(js(o, "port")); nd.midiOutCh = std::clamp(jv<int>(o, "channel", 0), 0, 16); }
    if (nd.inKind == 4 && idx.count(js(in, "sourceTrackId"))) nd.srcNode = idx[js(in, "sourceTrackId")];
    if (nd.srcNode == i) nd.srcNode = -1;
    edge(nd.srcNode, i);
  }
  // routing.inputs overrides track hw inputs
  for (auto& m : ja(routing, "inputs")) {
    std::string tid = js(m, "trackId");
    if (!idx.count(tid)) continue;
    Node& nd = nodes[idx[tid]];
    int hwc = jv<int>(m, "hwChannel", 0), tc = jv<int>(m, "trackChannel", 0);
    nd.inKind = 1;
    if (tc == 0) { nd.hwInStart = hwc; nd.hwInCount = 1; } else nd.hwInCount = std::max(nd.hwInCount, tc + 1);
  }

  // ---- outputs, sends, sidechains, vca ----
  for (int i = 0; i < N; ++i) {
    const json& t = *tj[i];
    Node& nd = nodes[i];
    nd.cue = jv<bool>(jo(t, "extra"), "cue", false);
    if (nd.kind == Kind::Vca) { nd.outTarget = -1; }
    else if (i == masterI || i == monitorI) {
      nd.outTarget = -2;
      nd.hwOutStart = jv<int>(jo(jo(t, "output"), "hw"), "start", 0);
    } else {
      const json& o = jo(t, "output");
      std::string ok = js(o, "kind", "PARENT");
      std::string parent = js(t, "parentId");
      if (ok == "NONE") nd.outTarget = -1;
      else if (ok == "HARDWARE") { nd.outTarget = -2; nd.hwOutStart = jv<int>(jo(o, "hw"), "start", 0); }
      else if (ok == "TRACK" && idx.count(js(o, "targetTrackId"))) nd.outTarget = idx[js(o, "targetTrackId")];
      else if (ok == "PARENT" && !parent.empty() && idx.count(parent)) nd.outTarget = idx[parent];
      else nd.outTarget = masterI;
      if (nd.outTarget >= 0) edge(i, nd.outTarget);
    }
    for (auto& v : ja(t, "vcaIds")) if (v.is_string() && idx.count(v.get<std::string>())) { int vi = idx[v.get<std::string>()]; nd.vcas.push_back(vi); edge(vi, i); }
    for (auto& s : ja(t, "sends")) {
      if (nd.off) break;
      SendNode sn;
      std::string sid = js(s, "id");
      auto& srt = sends[nd.id + "/" + sid];
      if (!srt) { srt = std::make_shared<SendRT>(); srt->id = sid; }
      srt->level.set((float)jv<double>(s, "level", 1));
      srt->pan.set((float)jv<double>(s, "pan", 0));
      srt->mute.store(jv<bool>(s, "mute", false));
      g->keep.push_back(srt);
      sn.rt = srt.get();
      std::string tgt = js(s, "targetTrackId");
      sn.target = idx.count(tgt) ? idx[tgt] : -1;
      if (sn.target < 0 && jo(s, "hwOut").is_object() && !jo(s, "hwOut").empty()) sn.hwStart = jv<int>(jo(s, "hwOut"), "start", 0);
      else if (sn.target < 0) continue;
      sn.point = ordinal(js(s, "point", "POST_FADER"), {"PRE_FX", "PRE_FADER", "POST_FADER"}, 2);
      std::string k = js(s, "kind", "AUDIO");
      sn.audio = k != "MIDI"; sn.midi = k != "AUDIO";
      sn.sidechain = jv<bool>(s, "sidechain", false);
      sn.phase = jv<bool>(s, "phaseInvert", false);
      sn.followPan = jv<bool>(s, "followPan", false);
      if (jo(s, "srcChannels").is_object() && !jo(s, "srcChannels").empty()) { sn.srcStart = jv<int>(jo(s, "srcChannels"), "start", 0); sn.srcCount = jv<int>(jo(s, "srcChannels"), "count", 2); }
      if (jo(s, "dstChannels").is_object() && !jo(s, "dstChannels").empty()) sn.dstStart = jv<int>(jo(s, "dstChannels"), "start", 0);
      sn.midiSrcCh = jv<int>(s, "midiSrcChannel", 0);
      sn.midiDstCh = jv<int>(s, "midiDstChannel", 0);
      if (sn.target >= 0) edge(i, sn.target);
      nd.sends.push_back(std::move(sn));
    }
    // FX chain
    const json& fxc = jo(t, "fx");
    bool chainBypass = jv<bool>(fxc, "bypass", false);
    if (nd.off) std::erase_if(fxs, [&](const auto& x) { return x.first.rfind(nd.id + "/", 0) == 0; });  // a disabled track lets go of its plug-ins
    for (auto& p : ja(fxc, "slots")) {
      if (nd.off || !jv<bool>(p, "enabled", true)) continue;
      std::string fid = js(p, "id"), pid = js(p, "pluginId");
      std::string state = js(p, "stateBase64");
      auto& frt = fxs[nd.id + "/" + fid];
      if (!frt || frt->pluginId != pid || frt->appliedState != state) {
        auto n = std::make_shared<FxRT>();
        n->id = fid; n->pluginId = pid;
        n->proc = ProcessorRegistry::create(pid);
        if (auto* desc = ProcessorRegistry::find(pid)) n->isInstrument = desc->isInstrument;
        if (n->proc) {
          n->proc->prepare(sr, maxBlock);
          if (!state.empty()) { auto bytes = b64decode(state); n->proc->loadState(bytes.data(), bytes.size()); }
        } else {
          post({{"type", "EngineError"}, {"code", "pluginMissing"}, {"message", "plugin not available: " + pid}});
        }
        n->appliedState = state;
        frt = n;
      }
      if (frt->proc) {
        std::map<int, std::string> want;  // fx.samples: {"<pad>": {"mediaId"}}
        for (auto& [k, v] : jo(p, "samples").items()) for (auto& m : ja(jo(P, "pool"), "sources")) if (js(m, "id") == js(v, "mediaId")) want[std::atoi(k.c_str())] = resolvePath(js(m, "path"));
        std::set<int> all;
        for (auto* m : {&want, &frt->sounds}) for (auto& [k, v] : *m) all.insert(k);
        for (int k : all) {
          const std::string file = want.count(k) ? want[k] : "", had = frt->sounds.count(k) ? frt->sounds[k] : "";
          if (file == had && !frt->silent.count(k)) continue;
          if (file.empty()) frt->sounds.erase(k); else frt->sounds[k] = file;
          if (frt->proc->loadSound(k, file)) { frt->silent.erase(k); continue; }
          if (file != had) post({{"type", "EngineError"}, {"code", "soundMissing"}, {"message", "sound cannot be read: " + file}});
          frt->silent.insert(k);
        }
      }
      g->keep.push_back(frt);
      frt->bypass.store(chainBypass || jv<bool>(p, "bypass", false));
      frt->wet.set((float)jv<double>(p, "wet", 1));
      if (frt->proc)
        for (auto& [k, v] : jo(p, "params").items())
          if (v.is_number()) { int id = resolveParamId(frt->proc.get(), k); if (id >= 0) frt->proc->setParam(id, v.get<float>()); }
      FxNode fn;
      fn.rt = frt.get();
      fn.position = ordinal(js(p, "position", "POST_FADER"), {"INPUT", "PRE_FADER", "POST_FADER"}, 2);
      fn.latency = frt->proc ? frt->proc->latencySamples() : 0;
      std::string scs = js(p, "sidechainSource");
      if (!scs.empty() && idx.count(scs)) { fn.sidechainSrc = idx[scs]; edge(fn.sidechainSrc, i); nd.hasSidechain = true; }
      nd.fx.push_back(fn);
    }
    std::stable_sort(nd.fx.begin(), nd.fx.end(), [](auto& a, auto& b) { return a.position < b.position; });
  }
  for (auto& nd : nodes) for (auto& s : nd.sends) if (s.sidechain && s.target >= 0) nodes[s.target].hasSidechain = true;

  // ---- topological sort ----
  std::vector<int> indeg(N, 0), order;
  for (int u = 0; u < N; ++u) for (int v : edges[u]) ++indeg[v];
  std::vector<int> q;
  for (int u = 0; u < N; ++u) if (!indeg[u]) q.push_back(u);
  while (!q.empty()) {
    // keep master/monitor last among ready nodes for determinism
    int u = q.front(); q.erase(q.begin());
    order.push_back(u);
    for (int v : edges[u]) if (--indeg[v] == 0) q.push_back(v);
  }
  if ((int)order.size() != N) { if (err) *err = "routing feedback loop detected"; return nullptr; }
  std::vector<int> pos(N);
  for (int k = 0; k < N; ++k) pos[order[k]] = k;
  auto remap = [&](int x) { return x >= 0 ? pos[x] : x; };
  g->nodes.resize(N);
  for (int k = 0; k < N; ++k) {
    Node nd = std::move(nodes[order[k]]);
    nd.outTarget = remap(nd.outTarget);
    nd.srcNode = remap(nd.srcNode);
    for (auto& v : nd.vcas) v = remap(v);
    for (auto& s : nd.sends) s.target = remap(s.target);
    for (auto& f : nd.fx) f.sidechainSrc = remap(f.sidechainSrc);
    g->nodes[k] = std::move(nd);
  }
  g->master = pos[masterI];
  g->monitor = monitorI >= 0 ? pos[monitorI] : -1;
  std::vector<std::vector<int>> ed(N);
  for (int u = 0; u < N; ++u) for (int v : edges[u]) ed[pos[u]].push_back(pos[v]);

  // ---- solo propagation bitsets (audio edges only: outputs + sends, not VCA) ----
  int W = (N + 63) / 64;
  for (auto& nd : g->nodes) { nd.anc.assign(W, 0); nd.desc.assign(W, 0); }
  for (int u = N - 1; u >= 0; --u) {
    auto& nd = g->nodes[u];
    std::vector<int> outs;
    if (nd.outTarget >= 0) outs.push_back(nd.outTarget);
    for (auto& s : nd.sends) if (s.target >= 0 && !s.sidechain) outs.push_back(s.target);  // a key is not heard in what it keys
    for (int v : outs) {
      nd.desc[v / 64] |= 1ull << (v % 64);
      for (int w = 0; w < W; ++w) nd.desc[w] |= g->nodes[v].desc[w];
    }
  }
  for (int u = 0; u < N; ++u)
    for (int v = 0; v < N; ++v)
      if (g->nodes[u].desc[v / 64] >> (v % 64) & 1) g->nodes[v].anc[u / 64] |= 1ull << (u % 64);

  // ---- PDC: arrival latency at each node input, then per-edge alignment delays ----
  for (int u = 0; u < N; ++u) {
    auto& nd = g->nodes[u];
    int pre = 0, all = 0;
    for (auto& f : nd.fx) { all += f.latency; if (f.position < 2) pre += f.latency; }
    nd.ownLatency = all;
    nd.preFaderLatency = pre;
  }
  auto tapLatency = [&](Node& s, int point) { return s.inLatency + (point == 0 ? 0 : point == 1 ? s.preFaderLatency : s.ownLatency); };
  for (int u = 0; u < N; ++u) {  // in topo order: all inputs of u are already final
    auto& nd = g->nodes[u];
    if (nd.srcNode >= 0) nd.inLatency = std::max(nd.inLatency, g->nodes[nd.srcNode].outLatency);
    nd.outLatency = nd.inLatency + nd.ownLatency;
    if (nd.outTarget >= 0) { auto& t = g->nodes[nd.outTarget]; t.inLatency = std::max(t.inLatency, nd.outLatency); }
    for (auto& s : nd.sends) if (s.target >= 0 && !s.sidechain) { auto& t = g->nodes[s.target]; t.inLatency = std::max(t.inLatency, tapLatency(nd, s.point)); }
  }
  for (int u = 0; u < N; ++u) {  // inLatency of u may have grown after u computed outLatency -> recompute forward
    auto& nd = g->nodes[u];
    if (nd.srcNode >= 0) nd.inLatency = std::max(nd.inLatency, g->nodes[nd.srcNode].outLatency);
    nd.outLatency = nd.inLatency + nd.ownLatency;
    if (nd.outTarget >= 0) { auto& t = g->nodes[nd.outTarget]; t.inLatency = std::max(t.inLatency, nd.outLatency); }
    for (auto& s : nd.sends) if (s.target >= 0 && !s.sidechain) { auto& t = g->nodes[s.target]; t.inLatency = std::max(t.inLatency, tapLatency(nd, s.point)); }
  }
  g->masterLatency = g->nodes[g->master].outLatency;
  for (int u = 0; u < N; ++u) {
    auto& nd = g->nodes[u];
    int och = nd.outCh;
    nd.ownPdc.init(nd.nch, nd.inLatency, maxBlock);
    if (nd.srcNode >= 0) nd.srcPdc.init(nd.nch, std::max(0, nd.inLatency - g->nodes[nd.srcNode].outLatency), maxBlock);
    if (nd.outTarget >= 0) nd.outPdc.init(och, g->nodes[nd.outTarget].inLatency - nd.outLatency, maxBlock);
    else if (nd.outTarget == -2 && u != g->master && (int)u != g->monitor) nd.outPdc.init(och, std::max(0, g->masterLatency - nd.outLatency), maxBlock);
    for (auto& s : nd.sends) {
      int d = 0;
      if (s.target >= 0 && !s.sidechain) d = g->nodes[s.target].inLatency - tapLatency(nd, s.point);
      s.pdc.init(och, std::max(0, d), maxBlock);
    }
  }

  // ---- buffers ----
  for (auto& nd : g->nodes) {
    int ch = std::max(nd.nch, nd.outCh);
    nd.inBuf.assign((size_t)ch * maxBlock, 0.f);
    nd.buf.assign((size_t)ch * maxBlock, 0.f);
    nd.tapBuf.assign((size_t)ch * maxBlock, 0.f);
    if (nd.hasSidechain) nd.scBuf.assign((size_t)ch * maxBlock, 0.f);
    for (int c = 0; c < ch; ++c) {
      nd.in[c] = nd.inBuf.data() + (size_t)c * maxBlock;
      nd.b[c] = nd.buf.data() + (size_t)c * maxBlock;
      nd.tap[c] = nd.tapBuf.data() + (size_t)c * maxBlock;
      nd.sc[c] = nd.hasSidechain ? nd.scBuf.data() + (size_t)c * maxBlock : nullptr;
    }
    nd.midiA.resize(kMidiCap); nd.midiB.resize(kMidiCap); nd.midiIn.resize(kMidiCap);
  }

  // ---- clips, MIDI, automation ----
  std::map<std::string, const json*> pool, midiPool;
  for (auto& s : ja(jo(P, "pool"), "sources")) pool[js(s, "id")] = &s;
  for (auto& s : ja(P, "midiPool")) midiPool[js(s, "id")] = &s;
  for (auto& nd : g->nodes) {
    const json& t = *tj[idx[nd.id == masterId ? masterId : nd.id]];
    struct Foot { const json* clip; int ch; int64_t a, b; };
    std::vector<Foot> feet;                            // while a part holds the sustain pedal down
    std::vector<std::pair<const json*, MidiEv>> lifts;  // and where it lets go
    std::unordered_map<std::string, std::vector<std::pair<double, double>>> bends;  // clip -> {timeline samples from its start, source frame}
    // lanes (comping)
    std::vector<bool> laneOk;
    bool anyLaneSolo = false;
    for (auto& l : ja(t, "lanes")) anyLaneSolo |= jv<bool>(l, "solo", false);
    for (auto& l : ja(t, "lanes")) laneOk.push_back(anyLaneSolo ? jv<bool>(l, "solo", false) : !jv<bool>(l, "muted", false));  // solo wins over mute
    for (auto& c : ja(t, "clips")) {
      if (nd.off || jv<bool>(c, "mute", false)) continue;
      int lane = jv<int>(c, "lane", -1);
      if (lane >= 0 && lane < (int)laneOk.size() && !laneOk[lane]) continue;
      if (lane < 0 && anyLaneSolo) continue;  // auditioning a layer silences the main lane
      std::string base = js(c, "timeBase", "TIME");
      double posS = toSec(jv<double>(c, "position", 0), base);
      double endS = base == "BEATS" ? g->tempo.secondsAt(jv<double>(c, "position", 0) + jv<double>(c, "length", 0)) : posS + jv<double>(c, "length", 0);
      const auto& takes = ja(c, "takes");
      int at = jv<int>(c, "activeTake", 0);
      if (at < 0 || at >= (int)takes.size()) continue;
      const json& tk = takes[at];
      const json& src = jo(tk, "source");
      std::string sk = js(src, "kind", "EMPTY");
      if (sk == "AUDIO") {
        std::string mid = js(src, "mediaId");
        if (!pool.count(mid)) continue;
        AudioClip ac;
        ac.id = js(c, "id");
        ac.sourcePath = resolvePath(js(*pool[mid], "path"));
        SourceInfo si = sourceInfo(ac.sourcePath);
        if (!si.ok) { post({{"type", "EngineError"}, {"code", "mediaMissing"}, {"message", ac.sourcePath}}); continue; }
        ac.start = (int64_t)std::llround(posS * sr) + nd.playbackOffset;
        ac.len = std::max<int64_t>(0, (int64_t)std::llround((endS - posS) * sr));
        ac.playRate = std::max(0.01, jv<double>(tk, "playRate", 1));
        ac.pitch = jv<double>(tk, "pitchSemis", 0);
        ac.preservePitch = jv<bool>(tk, "preservePitch", true);
        ac.rate = ac.playRate * si.sr / sr;
        ac.srcOffset = jv<double>(tk, "startOffset", 0) * si.sr;
        ac.srcFrames = si.frames;
        ac.reverse = jv<bool>(tk, "reverse", false);
        ac.loop = jv<bool>(c, "loopSource", false);
        ac.phase = jv<bool>(tk, "phaseInvert", false);
        ac.channelMode = ordinal(js(tk, "channelMode"), {"NORMAL", "MONO_DOWNMIX", "LEFT", "RIGHT", "SWAP"});
        ac.gain = (float)(jv<double>(c, "gain", 1) * jv<double>(tk, "gain", 1));
        ac.pan = (float)jv<double>(tk, "pan", 0);
        ac.stretchAlgo = js(tk, "stretchAlgo", "DEFAULT");
        if (ac.stretchAlgo == "DEFAULT") ac.stretchAlgo = js(jo(t, "extra"), "stretchAlgo", "DEFAULT");  // that of the track
        const json& fi = jo(c, "fadeIn");
        const json& fo = jo(c, "fadeOut");
        ac.fadeIn = (int64_t)(jv<double>(fi, "length", 0) * sr);
        ac.fadeOut = (int64_t)(jv<double>(fo, "length", 0) * sr);
        ac.fadeInShape = fadeShape(js(fi, "shape"));
        ac.fadeOutShape = fadeShape(js(fo, "shape"));
        ac.fadeInPow = (float)std::exp2(-2 * std::clamp(jv<double>(fi, "curve", 0), -1.0, 1.0));
        ac.fadeOutPow = (float)std::exp2(-2 * std::clamp(jv<double>(fo, "curve", 0), -1.0, 1.0));
        if (jv<bool>(fi, "auto", false)) ac.fadeIn = -1;   // resolved below (auto crossfade)
        if (jv<bool>(fo, "auto", false)) ac.fadeOut = -1;
        for (auto& e : ja(c, "envelopes"))
          if (js(e, "target") == "clip:gain" && !jv<bool>(e, "bypass", false))
            for (auto& p : ja(e, "points"))
              ac.gainEnv.pts.push_back({jv<double>(p, "time", 0) * sr, jv<double>(p, "value", 1), curveShape(js(p, "shape")), jv<double>(p, "tension", 0)});
        ac.gainEnv.def = 1;
        std::sort(ac.gainEnv.pts.begin(), ac.gainEnv.pts.end(), [](auto& a, auto& b) { return a.t < b.t; });
        for (auto& m : ja(tk, "stretchMarkers"))
          if (!ac.reverse && !ac.loop) bends[ac.id].push_back({jv<double>(m, "dstPos", 0) * sr, jv<double>(m, "srcPos", 0) * si.sr});
        nd.clips.push_back(std::move(ac));
      } else if (sk == "MIDI") {
        const json* ms = nullptr;
        if (src.contains("midi") && src["midi"].is_object()) ms = &src["midi"];
        else if (midiPool.count(js(src, "midiId"))) ms = midiPool[js(src, "midiId")];
        if (!ms) continue;
        double cq0 = base == "BEATS" ? jv<double>(c, "position", 0) : g->tempo.qnAt(posS);
        double cq1 = g->tempo.qnAt(endS);
        double off = jv<double>(tk, "startOffset", 0);
        double srcLen = std::max(1e-6, jv<double>(*ms, "lengthQn", 4));
        bool loop = jv<bool>(c, "loopSource", false);
        auto smp = [&](double qn) { return (int64_t)std::llround(g->tempo.secondsAt(qn) * sr) + nd.playbackOffset; };
        int reps = loop ? (int)std::ceil((cq1 - cq0 + off) / srcLen) + 1 : 1;
        std::map<int, std::vector<std::pair<double, int>>> foot;  // sustain pedal by channel: when it moved, and where to
        for (int r = 0; r < reps; ++r) {
          double shift = cq0 - off + r * (loop ? srcLen : 0);
          for (auto& n : ja(*ms, "notes")) {
            if (jv<bool>(n, "muted", false)) continue;
            double s = jv<double>(n, "startQn", 0), l = jv<double>(n, "lengthQn", 0.25);
            if (loop && (s >= srcLen)) continue;
            double a = s + shift, b = a + l;
            if (a < cq0 - 1e-9 || a >= cq1) continue;
            b = std::min(b, cq1);
            int ch = jv<int>(n, "channel", 0) & 15;
            int p = jv<int>(n, "pitch", 60) + (int)std::lround(jv<double>(tk, "pitchSemis", 0));
            if (p < 0 || p > 127) continue;  // transposed out of the MIDI range
            nd.midi.push_back({smp(a), (uint8_t)(0x90 | ch), (uint8_t)p, (uint8_t)std::clamp((int)std::lround(jv<int>(n, "velocity", 100) * (1 + jv<double>(tk, "velocityOffset", 0))), 1, 127)});
            nd.midi.push_back({smp(b) - 1, (uint8_t)(0x80 | ch), (uint8_t)p, (uint8_t)std::clamp(jv<int>(n, "releaseVelocity", 64), 0, 127)});
          }
          for (auto& e : ja(*ms, "events")) {
            if (jv<bool>(e, "muted", false)) continue;
            double a = jv<double>(e, "positionQn", 0) + shift;
            if (js(e, "kind") == "CC" && jv<int>(e, "data1", 0) == 64) { if (a < cq1) foot[jv<int>(e, "channel", 0) & 15].push_back({a, jv<int>(e, "value", 0) & 127}); continue; }
            if (a < cq0 - 1e-9 || a >= cq1) continue;
            int ch = jv<int>(e, "channel", 0) & 15, d1 = jv<int>(e, "data1", 0), v = jv<int>(e, "value", 0);
            std::string k = js(e, "kind");
            MidiEv m{smp(a), 0, 0, 0};
            if (k == "CC") { m.st = 0xB0 | ch; m.d1 = d1 & 127; m.d2 = v & 127; }
            else if (k == "PITCH_BEND") { int pb = std::clamp(v + 8192, 0, 16383); m.st = 0xE0 | ch; m.d1 = pb & 127; m.d2 = pb >> 7; }
            else if (k == "CHANNEL_PRESSURE") { m.st = 0xD0 | ch; m.d1 = v & 127; }
            else if (k == "POLY_PRESSURE") { m.st = 0xA0 | ch; m.d1 = d1 & 127; m.d2 = v & 127; }
            else if (k == "PROGRAM") { m.st = 0xC0 | ch; m.d1 = v & 127; }
            else continue;  // ponytail: sysex/text/meta not scheduled
            nd.midi.push_back(m);
          }
        }
        for (auto& [ch, moves] : foot) {
          std::stable_sort(moves.begin(), moves.end(), [](auto& x, auto& y) { return x.first < y.first; });
          const uint8_t st = (uint8_t)(0xB0 | ch);
          int last = 0;  // pressed in what is cut off, it is down where the part begins
          size_t k = 0;
          for (; k < moves.size() && moves[k].first < cq0 - 1e-9; ++k) last = moves[k].second;
          int64_t since = smp(cq0);
          if (last >= 64) nd.midi.push_back({since, st, 64, (uint8_t)last});
          for (; k < moves.size(); ++k) {
            const int64_t t = smp(moves[k].first);
            const int v = moves[k].second;
            if (v >= 64) { nd.midi.push_back({t, st, 64, (uint8_t)v}); if (last < 64) since = t; }
            else { lifts.push_back({&c, {t + (last >= 64 && t == since), st, 64, (uint8_t)v}}); if (last >= 64) feet.push_back({&c, ch, since, t}); }
            last = v;
          }
          if (last >= 64) { lifts.push_back({&c, {smp(cq1) - 1, st, 64, 0}}); feet.push_back({&c, ch, since, smp(cq1)}); }
        }
      }
    }
    for (const auto& [clip, x] : lifts)  // a part leaves the pedal up, unless another holds it there or goes on with it
      if (std::none_of(feet.begin(), feet.end(), [&, clip = clip, &x = x](const Foot& h) { return h.clip != clip && h.ch == (x.st & 15) && h.a <= x.t + 1 && h.b > x.t + 1; })) nd.midi.push_back(x);
    // auto crossfades: overlap with neighbour
    std::sort(nd.clips.begin(), nd.clips.end(), [](auto& a, auto& b) { return a.start < b.start; });
    for (size_t k = 0; k < nd.clips.size(); ++k) {
      auto& c = nd.clips[k];
      int64_t ovIn = 0, ovOut = 0;
      for (size_t m = 0; m < nd.clips.size(); ++m) {
        if (m == k) continue;
        auto& o = nd.clips[m];
        if (o.start < c.start && o.start + o.len > c.start) ovIn = std::max(ovIn, std::min(o.start + o.len, c.start + c.len) - c.start);
        if (o.start > c.start && o.start < c.start + c.len) ovOut = std::max(ovOut, c.start + c.len - o.start);
      }
      if (c.fadeIn < 0) { c.fadeIn = ovIn; c.fadeInShape = FadeEqualPower; c.fadeInPow = 1; }
      if (c.fadeOut < 0) { c.fadeOut = ovOut; c.fadeOutShape = FadeEqualPower; c.fadeOutPow = 1; }
    }
    // bend markers: one piece per span, each at the speed that makes its ends land on the markers
    if (!bends.empty()) {
      std::vector<AudioClip> pieces;
      for (auto& c : nd.clips) {
        auto it = bends.find(c.id);
        if (it == bends.end()) { pieces.push_back(std::move(c)); continue; }
        auto& b = it->second;
        std::sort(b.begin(), b.end());
        int64_t u0 = 0;
        double s0 = c.srcOffset;
        auto piece = [&](int64_t u1, double rate) {
          AudioClip x = c;
          x.id += "#" + std::to_string(u0);
          x.start = c.start + u0; x.len = u1 - u0;
          x.srcOffset = s0;
          x.playRate = std::clamp(c.playRate * rate / c.rate, 0.05, 20.0);
          x.rate = c.rate / c.playRate * x.playRate;
          x.envOffset = u0; x.envLen = c.len;
          pieces.push_back(std::move(x));
        };
        for (auto& [dst, src] : b) {
          int64_t u1 = (int64_t)std::llround(dst);
          if (u1 <= u0 || src <= s0) continue;  // crossed markers cannot play backwards
          double rate = (src - s0) / (double)(u1 - u0);
          piece(std::min(u1, c.len), rate);
          u0 = u1; s0 = src;
          if (u0 >= c.len) break;
        }
        if (u0 < c.len) piece(c.len, c.rate);
      }
      nd.clips = std::move(pieces);
    }
    std::stable_sort(nd.midi.begin(), nd.midi.end(), [](const MidiEv& a, const MidiEv& b) {
      if (a.t != b.t) return a.t < b.t;
      auto rank = [](const MidiEv& x) { return (x.st & 0xF0) == 0x80 ? 0 : (x.st & 0xF0) == 0xB0 && x.d1 == 64 && x.d2 < 64 ? 1 : 2; };
      return rank(a) < rank(b);  // at the same time: note-offs, then the pedal up, then the rest
    });
    // automation
    AutoMode tmode = autoModeOf(js(t, "automationMode", "READ"), AutoMode::Read);
    json lanes = nd.off ? json::array() : ja(t, "automation");
    if (tmode == AutoMode::Touch || tmode == AutoMode::Latch || tmode == AutoMode::Write)  // handled controls without a lane
      for (auto& [target, x] : nd.rt->touch)
        if (std::none_of(lanes.begin(), lanes.end(), [&](const json& l) { return js(l, "target") == target; })) lanes.push_back({{"target", target}, {"implicit", true}});
    for (auto& l : lanes) {
      AutoTarget at;
      at.target = js(l, "target");
      at.implicit = jv<bool>(l, "implicit", false);
      std::string tg = at.target;
      auto colon = [&](int n) { size_t p = 0; for (int k = 0; k < n; ++k) { p = tg.find(':', p); if (p == std::string::npos) return std::string(); ++p; } size_t e = tg.find(':', p); return tg.substr(p, e == std::string::npos ? std::string::npos : e - p); };
      if (tg == "volume") { at.type = AutoTarget::Volume; }
      else if (tg == "pan") { at.type = AutoTarget::Pan; }
      else if (tg == "panR") { at.type = AutoTarget::PanR; }
      else if (tg == "width") { at.type = AutoTarget::Width; }
      else if (tg == "trim") { at.type = AutoTarget::Trim; }
      else if (tg == "mute") { at.type = AutoTarget::Mute; }
      else if (tg.rfind("send:", 0) == 0) {
        std::string sid = colon(1), what = colon(2);
        int si = -1;
        for (size_t k = 0; k < nd.sends.size(); ++k) if (nd.sends[k].rt->id == sid) si = (int)k;
        if (si < 0) continue;
        at.index = si;
        at.type = what == "pan" ? AutoTarget::SendPan : what == "mute" ? AutoTarget::SendMute : AutoTarget::SendLevel;
      } else if (tg.rfind("fx:", 0) == 0) {
        std::string fid = colon(1), what = colon(2);
        int fi = -1;
        for (size_t k = 0; k < nd.fx.size(); ++k) if (nd.fx[k].rt->id == fid) fi = (int)k;
        if (fi < 0) continue;
        at.index = fi;
        if (what == "bypass") at.type = AutoTarget::FxBypass;
        else if (what == "wet") at.type = AutoTarget::FxWet;
        else { at.type = AutoTarget::FxParam; at.paramId = resolveParamId(nd.fx[fi].rt->proc.get(), what); if (at.paramId < 0) continue; }
      } else continue;  // tempo / midi:cc lanes handled elsewhere (ponytail: midi:cc lanes not played)
      at.mode = l.contains("mode") && l["mode"].is_string() ? autoModeOf(l["mode"].get<std::string>(), tmode) : tmode;
      std::string lb = js(l, "timeBase", "TIME");
      for (auto& p : ja(l, "points"))
        at.env.pts.push_back({toSec(jv<double>(p, "time", 0), lb) * sr, jv<double>(p, "value", 0), curveShape(js(p, "shape")), jv<double>(p, "tension", 0)});
      std::sort(at.env.pts.begin(), at.env.pts.end(), [](auto& a, auto& b) { return a.t < b.t; });
      at.env.def = jv<double>(l, "default", 0);
      if (at.env.empty() && at.mode == AutoMode::Read) continue;
      auto& touch = nd.rt->touch[at.target];
      if (!touch) { touch = std::make_unique<TouchRT>(); touch->track = nd.id; touch->target = at.target; }
      at.touch = touch.get();
      nd.autos.push_back(std::move(at));
    }
  }

  // ---- transport settings ----
  auto range = [&](const json& r, bool& on, int64_t& s, int64_t& e) {
    if (!r.is_object() || r.empty()) { on = false; return; }
    std::string b = js(r, "timeBase", "TIME");
    s = toSmp(jv<double>(r, "start", 0), b);
    e = toSmp(jv<double>(r, "end", 0), b);
    on = jv<bool>(r, "enabled", true) && e > s;
  };
  range(jo(P, "loop"), g->loopOn, g->loopS, g->loopE);
  range(jo(P, "punch"), g->punchOn, g->punchS, g->punchE);
  const json& tr = jo(P, "transport");
  g->clickGain = (float)jv<double>(tr, "clickGain", 0.5);
  g->accentGain = (float)jv<double>(tr, "clickAccentGain", 1.0);
  g->clickRecordOnly = jv<bool>(tr, "clickDuringRecordOnly", false);
  g->clickCountInOnly = jv<bool>(tr, "clickCountInOnly", false);
  g->countInBars = jv<int>(tr, "countInBars", 0);
  g->preRoll = jv<double>(tr, "preRollSeconds", 0);
  g->preRollBars = jv<int>(tr, "preRollBars", 0);
  g->preRecordFrames = (int64_t)(jv<double>(jx(tr, "preRecordSeconds"), "preRecordSeconds", 0) * sr);
  auto loadClick = [&](const std::string& p, std::vector<float>& out) {
    if (p.empty()) return;
    auto rp = resolvePath(p);
    auto it = clickCache.find(rp);
    if (it == clickCache.end()) {
      std::vector<std::vector<float>> ch; int csr = 0;
      std::vector<float> mono;
      if (readWholeFile(rp, ch, csr) && !ch.empty()) {
        if (csr != (int)sr) ch = Resampler::convert(ch, csr, sr);
        mono = ch[0];
      }
      it = clickCache.emplace(rp, mono).first;
    }
    out = it->second;
  };
  loadClick(js(jx(tr, "clickSample"), "clickSample"), g->clickSample);
  loadClick(js(jx(tr, "clickAccentSample"), "clickAccentSample"), g->accentSample);
  std::string law = js(jx(P, "panLaw"), "panLaw", "CONST_POWER_3DB");
  g->panLaw = (PanLaw)ordinal(law, {"CONST_POWER_3DB", "LINEAR_6DB", "COMPROMISE_4_5DB", "BALANCE_0DB"});

  // ---- hardware output map ----
  bool masterMapped = false;
  std::map<std::string, int> byId;
  for (int k = 0; k < N; ++k) byId[g->nodes[k].id] = k;
  for (auto& m : ja(routing, "outputs")) {
    std::string sid = js(m, "sourceId");
    if (sid == "master") sid = masterId;
    if (!byId.count(sid)) continue;
    int ni = byId[sid];
    if (ni == g->master) masterMapped = true;
    g->outMaps.push_back({ni, jv<int>(m, "sourceChannel", 0), jv<int>(m, "hwChannel", 0)});
  }
  for (int k = 0; k < N; ++k) {
    auto& nd = g->nodes[k];
    if (nd.outTarget != -2) continue;
    if (k == g->master && masterMapped) continue;
    for (int c = 0; c < nd.outCh; ++c) g->outMaps.push_back({k, c, nd.hwOutStart + c});
  }
  g->listen[0].assign(maxBlock, 0.f);
  g->listen[1].assign(maxBlock, 0.f);
  g->audible.assign(g->nodes.size(), 1);
  if (const json& mx = jo(jo(P, "extra"), "mixer"); jv<bool>(mx, "dimSolo", false)) g->soloDim = (float)std::pow(10.0, std::clamp(jv<double>(mx, "dimSoloDb", -12), -60.0, 0.0) / 20);
  g->soloSet.assign((g->nodes.size() + 63) / 64, 0);
  return g;
}

}  // namespace sonora
