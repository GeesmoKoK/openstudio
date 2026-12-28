// Engine control surface: project JSON + incremental commands, params, transport commands, devices, events.
#include <filesystem>
#include <set>
#include <algorithm>
#include <cmath>

#include "engine_impl.h"
#include "sonora/processor_registry.h"

namespace sonora {

const char* engineVersion() { return "0.2.0"; }

class DriverAdapter : public AudioCallback {
 public:
  explicit DriverAdapter(Engine::Impl* d) : d_(d) {}
  void audioCallback(const float* const* in, int nIn, float* const* out, int nOut, int n) override { d_->process(in, nIn, out, nOut, n); }
  void audioDeviceStopped() override {  // driver thread, not RT: surface it (state.running also turns false)
    d_->post({{"type", "EngineError"}, {"code", "deviceStopped"}, {"message", "audio device stopped"}});
  }
 private:
  Engine::Impl* d_;
};


// ---------------- lifecycle ----------------
Engine::Engine() : d(new Impl) {
  d->self = this;
  d->project = json::object();
  d->routing = json::object();
  for (int c = 0; c < 16; ++c) d->nrpnMsb[c] = d->nrpnLsb[c] = d->nrpnVal[c] = -1;
  for (auto& p : d->hwInPeak) p.store(0.f);
}

Engine::~Engine() {
  stop();
  {  // the MIDI hub is process-wide and its callback captures Impl*: clear it (waits for an in-flight call)
    std::lock_guard<std::mutex> l(d->drvMx);
    if (d->midiDrv) d->midiDrv->setInputCallback(nullptr);
    d->midiDrv.reset();
  }
  d->stopThreads();
  d->recordDrain(true);
  Graph* p = d->pending.exchange(nullptr);
  (void)p;  // owned by d->live
  d->freeClipStates();
}

void Engine::Impl::initRt() {
  posArr.assign(maxBlock, 0.0);
  recGate.assign(maxBlock, 0);
  scratch.assign((size_t)kMaxCh * maxBlock, 0.f);
  scratch2.assign((size_t)kMaxCh * maxBlock, 0.f);
  wetBuf.assign((size_t)kMaxCh * maxBlock, 0.f);
  for (int c = 0; c < kMaxCh; ++c) {
    sp[c] = scratch.data() + (size_t)c * maxBlock;
    sp2[c] = scratch2.data() + (size_t)c * maxBlock;
    wp[c] = wetBuf.data() + (size_t)c * maxBlock;
  }
  listenOn.assign(1, 0);
  blockMidi.assign(512, MidiInMsg{});
  clickBuf.assign(maxBlock, 0.f);
  clickPdc.init(1, (int)sr, maxBlock);
  clickPdc.delay = 0;
}

void Engine::Impl::startThreads() {
  quit.store(false);
  if (!offline && !diskThread.joinable()) diskThread = std::thread([this] { diskLoop(); });
  if (!recThread.joinable()) recThread = std::thread([this] { recordLoop(); });
}

void Engine::Impl::stopThreads() {
  quit.store(true);
  if (diskThread.joinable()) diskThread.join();
  if (recThread.joinable()) recThread.join();
}

void Engine::prepare(double sampleRate, int maxBlock, int nIn, int nOut) {
  std::lock_guard<std::mutex> l(d->ctlMx);
  d->stopThreads();
  bool srChanged = d->sr != sampleRate;
  d->sr = sampleRate;
  d->maxBlock = std::max(16, maxBlock);
  d->pubSr.store(d->sr); d->pubMaxBlock.store(d->maxBlock);  // for threads outside ctlMx (poll, transport API)
  d->nIn = nIn; d->nOut = nOut;
  if (srChanged) { d->tracks.clear(); d->fxs.clear(); d->sourceCache.clear(); d->clickCache.clear(); }
  d->initRt();
  d->prepared = true;
  std::string err;
  d->rebuild(&err);
  d->startThreads();
}

void Engine::setOfflineMode(bool on) {
  std::lock_guard<std::mutex> l(d->ctlMx);
  d->stopThreads();
  d->offline = on;
  if (d->prepared) d->startThreads();
}

void Engine::processBlock(const float* const* in, int nIn, float* const* out, int nOut, int n) { d->process(in, nIn, out, nOut, n); }

int Engine::latencySamples() const {
  std::lock_guard<std::mutex> l(d->graphMx);
  return d->cur ? d->cur->masterLatency : 0;
}

// ---------------- graph publish ----------------
bool Engine::Impl::rebuild(std::string* err) {
  if (!prepared) { sr = sr > 0 ? sr : 48000; initRt(); prepared = true; startThreads(); }  // disk/record threads run whenever prepared
  auto g = build(err);
  if (!g) return false;
  publish(g);
  return true;
}

void Engine::Impl::publish(std::shared_ptr<Graph> g) {
  reclaim();
  { std::lock_guard<std::mutex> l(graphMx); cur = g; }
  live.push_back(g);
  Graph* old = pending.exchange(g.get(), std::memory_order_acq_rel);
  if (old) live.erase(std::remove_if(live.begin(), live.end(), [&](auto& p) { return p.get() == old; }), live.end());
}

void Engine::Impl::reclaim() {
  Graph* p;
  while (retired.pop(p)) live.erase(std::remove_if(live.begin(), live.end(), [&](auto& q) { return q.get() == p; }), live.end());
}

// ---------------- model helpers ----------------
json* Engine::Impl::findTrackJson(const std::string& id) {
  if (project.contains("tracks"))
    for (auto& t : project["tracks"]) if (t.value("id", "") == id) return &t;
  if (project.contains("master") && (project["master"].value("id", "master") == id || id == "master")) return &project["master"];
  if (project.contains("monitor") && project["monitor"].is_object() && project["monitor"].value("id", "") == id) return &project["monitor"];
  if (id == "master") { project["master"] = {{"id", "master"}, {"kind", "MASTER"}, {"name", "Master"}}; return &project["master"]; }
  return nullptr;
}

json* Engine::Impl::findClipJson(const std::string& clipId, json** trackOut) {
  auto scan = [&](json& t) -> json* {
    if (!t.contains("clips")) return nullptr;
    for (auto& c : t["clips"]) if (c.value("id", "") == clipId) { if (trackOut) *trackOut = &t; return &c; }
    return nullptr;
  };
  if (project.contains("tracks")) for (auto& t : project["tracks"]) if (auto* c = scan(t)) return c;
  return nullptr;
}

static void ensureArr(json& j, const char* k) { if (!j.contains(k) || !j[k].is_array()) j[k] = json::array(); }

bool Engine::Impl::applyParam(const std::string& path, double v, bool updateModel) {
  auto slash = path.find('/');
  if (slash == std::string::npos) return false;
  std::string tid = path.substr(0, slash), tg = path.substr(slash + 1);
  json* tj = findTrackJson(tid);
  if (!tj) return false;
  std::string rid = tid == "master" ? tj->value("id", "master") : tid;
  auto it = tracks.find(rid);
  TrackRT* rt = it == tracks.end() ? nullptr : it->second.get();
  auto setJ = [&](const char* k, json val) { if (updateModel) (*tj)[k] = val; };
  bool b = v > 0.5;
  if (tg == "volume") { setJ("volume", v); if (rt) rt->volume.set((float)v); }
  else if (tg == "pan") { setJ("pan", v); if (rt) rt->pan.set((float)v); }
  else if (tg == "panR") { setJ("panR", v); if (rt) rt->panR.set((float)v); }
  else if (tg == "width") { setJ("width", v); if (rt) rt->width.set((float)v); }
  else if (tg == "trim") { setJ("trim", v); if (rt) rt->trim.set((float)v); }
  else if (tg == "mute") { setJ("mute", b); if (rt) rt->mute.store(b); }
  else if (tg == "solo") { setJ("solo", b); if (rt) rt->solo.store(b); }
  else if (tg == "soloSafe") { setJ("soloSafe", b); if (rt) rt->soloSafe.store(b); }
  else if (tg == "phaseInvert") { setJ("phaseInvert", b); if (rt) rt->phaseInvert.store(b); }
  else if (tg == "recArm") {
    setJ("recArm", b);
    if (rt && (!b || rt->capture.channels() > 0)) rt->recArm.store(b, std::memory_order_release);
    else { std::string e; rebuild(&e); }
  } else if (tg.rfind("send:", 0) == 0) {
    auto p2 = tg.find(':', 5);
    std::string sid = tg.substr(5, p2 - 5), what = p2 == std::string::npos ? "level" : tg.substr(p2 + 1);
    auto sit = sends.find(rid + "/" + sid);
    if (updateModel && tj->contains("sends"))
      for (auto& s : (*tj)["sends"]) if (s.value("id", "") == sid) { if (what == "mute") s["mute"] = b; else s[what] = v; }
    if (sit != sends.end()) {
      if (what == "level") sit->second->level.set((float)v);
      else if (what == "pan") sit->second->pan.set((float)v);
      else if (what == "mute") sit->second->mute.store(b);
    }
  } else if (tg.rfind("fx:", 0) == 0) {
    auto p2 = tg.find(':', 3);
    if (p2 == std::string::npos) return false;
    std::string fid = tg.substr(3, p2 - 3), what = tg.substr(p2 + 1);
    auto fit = fxs.find(rid + "/" + fid);
    if (updateModel && tj->contains("fx") && (*tj)["fx"].contains("slots"))
      for (auto& s : (*tj)["fx"]["slots"])
        if (s.value("id", "") == fid) {
          if (what == "bypass") s["bypass"] = b; else if (what == "wet") s["wet"] = v; else s["params"][what] = v;
        }
    if (fit == fxs.end()) return false;
    FxRT& f = *fit->second;
    if (what == "bypass") f.bypass.store(b);
    else if (what == "wet") f.wet.set((float)v);
    else if (f.proc) {
      char* end = nullptr;
      long id = strtol(what.c_str(), &end, 10);
      if (!(end && *end == 0)) {
        id = -1;
        for (int i = 0; i < f.proc->paramCount(); ++i) { auto pi = f.proc->paramInfo(i); if (pi.name && what == pi.name) id = pi.id; }
      }
      if (id >= 0) f.proc->setParam((int)id, (float)v);
    }
  } else return false;
  return true;
}

std::shared_ptr<Processor> Engine::processor(const std::string& trackId, const std::string& fxId) const {
  std::lock_guard<std::mutex> l(d->ctlMx);
  auto it = d->fxs.find(trackId + "/" + fxId);
  return it == d->fxs.end() || !it->second->proc ? nullptr : std::shared_ptr<Processor>(it->second, it->second->proc.get());
}

void Engine::noteFxState(const std::string& trackId, const std::string& fxId, const std::string& state) {
  std::lock_guard<std::mutex> l(d->ctlMx);
  auto it = d->fxs.find(trackId + "/" + fxId);
  if (it != d->fxs.end()) it->second->appliedState = state;
}

// ---------------- commands ----------------
static json ok(json extra = json::object()) { extra["ok"] = true; return extra; }
static json fail(const std::string& e) { return {{"ok", false}, {"error", e}}; }

bool Engine::loadProjectJson(const std::string& text, std::string* err) try {
  std::lock_guard<std::mutex> l(d->ctlMx);
  json j = json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) { if (err) *err = "invalid JSON"; return false; }
  d->project = std::move(j);
  if (d->project.contains("root") && d->project["root"].is_string())
    d->root = d->project["root"].get<std::string>();
  else if (d->project.contains("extra") && d->project["extra"].contains("root") && d->project["extra"]["root"].is_string())
    d->root = d->project["extra"]["root"].get<std::string>();
  if (d->project.contains("recording") && d->project["recording"].is_object()) {  // Project.recording (setRecordDir overrides later)
    const json& rs = d->project["recording"];
    std::lock_guard<std::mutex> l2(d->recCfgMx);
    std::string dir = rs.value("dir", std::string());
    // A session may come from somebody else: it chooses a folder inside its own, and nothing outside. Other places: setRecordDir.
    const std::filesystem::path in = std::filesystem::path(dir).lexically_normal();
    const bool inside = !dir.empty() && !in.has_root_path() && *in.begin() != "..";
    if (inside && !d->root.empty()) d->recordDir = d->root + "/" + dir;
    else if (!d->root.empty()) d->recordDir = d->root + "/Media";
    std::string f = rs.value("format", std::string("WAV"));
    std::transform(f.begin(), f.end(), f.begin(), ::tolower);
    d->recordFormat = f;
    d->recordBits = rs.value("bits", 24);
  }
  if (!d->prepared) { d->initRt(); d->prepared = true; }
  d->startThreads();  // idempotent: also recovers threads after setRouting/patch made the engine prepared first
  std::string e;
  if (!d->rebuild(&e)) { if (err) *err = e; d->post({{"type", "EngineError"}, {"code", "load"}, {"message", e}}); return false; }
  d->post({{"type", "ProjectLoaded"}});
  return true;
} catch (const std::exception& x) {  // malformed field types (nlohmann type_error) must not escape into JNI
  if (err) *err = std::string("load: ") + x.what();
  return false;
}

// The whole of it `ratio` times as long, at the same pitch; a loop is read round and round, so its ends meet.
static std::vector<std::vector<float>> stretched(const std::vector<std::vector<float>>& in, double sr, double ratio, size_t len, bool loop) {
  auto ts = TimeStretcherRegistry::create("");
  if (!ts) ts = makeVarispeedStretcher();
  constexpr int kBlock = 512;
  ts->prepare(sr, 2, kBlock);
  ts->setRatio(ratio, 0);
  ts->reset();
  const auto lead = ts->lead();
  const int64_t size = (int64_t)in[0].size();
  int64_t at = -(int64_t)std::llround(lead.before);
  std::vector<float> a, b, oa(kBlock), ob(kBlock);
  auto read = [&](int n) {
    a.resize((size_t)std::max(n, 1)); b.resize(a.size());
    for (int i = 0; i < n; ++i, ++at) {
      const int64_t k = loop ? ((at % size) + size) % size : at;
      const bool in_ = k >= 0 && k < size;
      a[(size_t)i] = in_ ? in[0][(size_t)k] : 0.f; b[(size_t)i] = in_ ? in[1][(size_t)k] : 0.f;
    }
  };
  if (lead.ahead > 0) { read(lead.ahead); const float* p[2] = {a.data(), b.data()}; ts->prime(p, lead.ahead); }
  std::vector<std::vector<float>> out(2);
  for (auto& o : out) o.reserve(len);
  for (size_t skip = (size_t)std::max(0, lead.skip); out[0].size() < len;) {
    const int n = (int)std::min<size_t>(kBlock, skip ? skip : len - out[0].size()), need = ts->inputRequired(n);
    read(need);
    const float* p[2] = {a.data(), b.data()};
    float* o[2] = {oa.data(), ob.data()};
    ts->process(p, need, o, n);
    if (skip) { skip -= (size_t)n; continue; }
    out[0].insert(out[0].end(), oa.begin(), oa.begin() + n);
    out[1].insert(out[1].end(), ob.begin(), ob.begin() + n);
  }
  return out;
}

std::string Engine::command(const std::string& text) {
  try { return [&]() -> std::string {  // body below; any json type_error etc. becomes {"ok":false}
  json c = json::parse(text, nullptr, false);
  if (c.is_discarded() || !c.is_object()) return fail("invalid JSON").dump();
  std::string op = c.value("op", "");
  auto num = [&](const char* k, double def = 0) { return c.contains(k) && c[k].is_number() ? c[k].get<double>() : def; };
  auto str = [&](const char* k) { return c.contains(k) && c[k].is_string() ? c[k].get<std::string>() : std::string(); };
  // transport ops (no model lock)
  if (op == "play") { play(); return ok().dump(); }
  if (op == "pause") { pause(); return ok().dump(); }
  if (op == "stop" || op == "stopTransport") { stopTransport(); return ok().dump(); }
  if (op == "record") { record(c.value("armed", c.value("on", true))); return ok().dump(); }
  if (op == "seek") { if (c.contains("qn")) seekQn(num("qn")); else seekSeconds(num("seconds")); return ok().dump(); }
  if (op == "setLoop") { setLoop(num("start"), num("end"), c.value("enabled", true)); return ok().dump(); }
  if (op == "setJump") {  // {at, to, repeat, enabled}: on reaching `at` it goes on at `to`, without a gap
    TCmd t{TCmd::Jump}; const double r = d->pubSr.load();
    t.a = (double)std::llround(num("at") * r); t.b = (double)std::llround(num("to") * r); t.i = (c.value("enabled", true) ? 1 : 0) | (c.value("repeat", false) ? 2 : 0);
    d->cmds.push(t); return ok().dump();
  }
  if (op == "go") {  // {seconds}: a move while playing, with short fades
    TCmd t{TCmd::Go}; t.a = (double)std::llround(num("seconds") * d->pubSr.load()); d->cmds.push(t); return ok().dump();
  }
  if (op == "setPunch") { setPunch(num("start"), num("end"), c.value("enabled", true)); return ok().dump(); }
  if (op == "setMetronome") { setMetronome(c.value("enabled", true), (int)num("countInBars")); return ok().dump(); }
  if (op == "varispeed") { setVarispeed(num("speed", 1)); return ok().dump(); }
  if (op == "shuttle") { shuttle(num("speed")); return ok().dump(); }
  if (op == "sendMidi") { sendMidi(str("trackId"), (int)num("status"), (int)num("d1"), (int)num("d2")); return ok().dump(); }
  if (op == "midiInput") {  // as if a device had sent it
    const uint8_t b[3] = {(uint8_t)num("status"), (uint8_t)((int)num("d1") & 127), (uint8_t)((int)num("d2") & 127)};
    d->onMidiInput("keyboard", b, 3, 0);
    return ok().dump();
  }
  if (op == "measureLatency") { measureRoundTripLatency(); return ok().dump(); }
  if (op == "testTone") { d->testTone.store(c.value("enabled", true)); return ok().dump(); }
  if (op == "monitorMono") { d->mono.store(c.value("on", false)); return ok().dump(); }
  if (op == "setMeterTap") { d->preMeter.store(c.value("preFader", false)); return ok().dump(); }
  if (op == "inputLevels") {  // {"peaks":[linear per hardware input channel since the last call]}
    json pk = json::array();
    for (int k = 0; k < d->hwInCh.load(); ++k) pk.push_back(d->hwInPeak[k].exchange(0.f));
    json r = ok(); r["peaks"] = pk; return r.dump();
  }
  if (op == "midiPorts") {  // {"ports":[{id,name,input}]}; inputs plugged in since the start are opened
    std::lock_guard<std::mutex> l(d->drvMx);
    json r = ok(); r["ports"] = json::array();
    std::unique_ptr<IMidiDriver> own;
    if (!d->midiDrv && !DriverRegistry::midi().empty()) own = DriverRegistry::midi().front().factory();
    if (IMidiDriver* m = d->midiDrv ? d->midiDrv.get() : own.get()) for (auto& p : m->listPorts()) {
      if (p.name.find("OpenStudio") != std::string::npos) continue;  // our own
      if (p.isInput && d->midiDrv) d->midiDrv->openInput(p.id);
      r["ports"].push_back({{"id", p.id}, {"name", p.name}, {"input", p.isInput}});
    }
    return r.dump();
  }
  if (op == "setTapeMonitor") { d->tapeMonitor.store(c.value("enabled", false)); return ok().dump(); }
  if (op == "setChase") { d->chase.store(c.value("enabled", true)); return ok().dump(); }
  if (op == "setRecordOffset") {
    d->recShift.store((int)std::clamp(num("frames"), -96000.0, 96000.0));
    d->recShiftMidi.store(std::clamp(num("midiMs"), -1000.0, 1000.0));
    return ok().dump();
  }
  if (op == "setMidiClock") {  // drvMx, not ctlMx (openOutput takes the MIDI hub lock); port before enabling
    std::lock_guard<std::mutex> l(d->drvMx);
    if (c.contains("port") && str("port") != d->midiClockPort) {
      const bool out = d->midiDrv && !d->midiClockPort.empty();
      d->flushMidiOut(INT64_MAX);  // we are its only reader: the disk thread takes them under this lock
      if (const uint8_t stop = 0xFC; d->clocked.exchange(false) && out) d->midiDrv->send(d->midiClockPort, &stop, 1, nowNanos() + (int64_t)(d->outLat.load() * 1e9 / d->pubSr.load()));  // the next block starts the new one
      d->midiClockPort = str("port");
    }
    if (d->midiDrv && !d->midiClockPort.empty()) d->midiDrv->openOutput(d->midiClockPort);
    d->mtcFps.store((int)num("fps", 25));
    d->mtcOut.store(c.value("mtc", false));
    d->clockOut.store(c.value("enabled", false));
    return ok().dump();
  }
  if (op == "setStopAt") {  // {seconds, enabled}: stop at this position unless looping
    TCmd t{TCmd::StopAt}; t.a = c.value("enabled", true) ? num("seconds") * d->pubSr.load() : -1; d->cmds.push(t); return ok().dump();
  }
  if (op == "render" || op == "freeze") {
    json req = c.contains("request") ? c["request"] : c;
    if (op == "freeze") {
      req["trackIds"] = json::array({str("trackId")});
      if (!req.contains("settings")) req["settings"] = json::object();
      req["settings"]["source"] = "SELECTED_TRACKS";
      if (!req.contains("outputPath")) { std::lock_guard<std::mutex> l(d->recCfgMx); req["outputPath"] = d->recordDir + "/" + str("trackId") + "_freeze.wav"; }
    }
    std::string r = render(req.dump());
    json rj = json::parse(r, nullptr, false);
    if (op == "freeze" && rj.is_object() && !rj.contains("error"))
      d->post({{"type", "Frozen"}, {"trackId", str("trackId")}, {"files", rj["files"]}});
    return r;
  }
  if (op == "importAudio") return importAudio(str("src"), str("dst"));
  if (op == "fxLoad") {  // {enabled} -> {"loads":{effect id: share of the time there is}}
    d->profile.store(c.value("enabled", true));
    std::lock_guard<std::mutex> l(d->ctlMx);
    std::shared_ptr<Graph> g;
    { std::lock_guard<std::mutex> l2(d->graphMx); g = d->cur; }
    json loads = json::object();
    if (g) for (auto& nd : g->nodes) for (auto& f : nd.fx) if (f.rt) loads[f.rt->id] = f.rt->load.load(std::memory_order_relaxed);
    return ok({{"loads", loads}}).dump();
  }
  if (op == "previewGain") { d->preview.gain.store((float)std::clamp(num("gain", .8), 0.0, 4.0)); return ok().dump(); }
  if (op == "previewSeek") { d->preview.seek.store((float)std::clamp(num("at"), 0.0, 1.0)); return ok().dump(); }
  // {path, gain, loop, bpm, fileBpm}; an empty path stops. With both tempos the file is played at `bpm` and in step with
  // the song. Decodes and stretches here: call it from a worker thread
  if (op == "preview") {
    auto clip = std::make_unique<Preview::Clip>();
    if (const std::string path = str("path"); !path.empty()) {
      std::string e;
      auto dec = openAudioFile(d->resolvePath(path), &e);
      if (!dec || dec->channels < 1 || dec->sampleRate < 1) return fail(e.empty() ? "cannot read " + path : e).dump();
      const size_t most = (size_t)dec->sampleRate * 60;  // ponytail: first minute, kept in memory; stream from disk if longer previews matter
      std::vector<std::vector<float>> in(2);
      std::vector<float> buf(4096 * (size_t)dec->channels);
      d->preview.gain.store((float)c.value("gain", 1.0));
      while (in[0].size() < most) {
        const size_t got = dec->read(buf.data(), 4096);
        if (!got) break;
        for (size_t i = 0; i < got; ++i) for (int k = 0; k < 2; ++k) in[k].push_back(buf[i * dec->channels + std::min(k, dec->channels - 1)]);
      }
      const double to = d->pubSr.load();
      if (to != dec->sampleRate) in = Resampler::convert(in, dec->sampleRate, to);
      clip->loop = c.value("loop", false);
      if (const double bpm = num("bpm"), own = num("fileBpm"); bpm > 0 && own > 0 && !in[0].empty()) {
        const double beats = in[0].size() / to * own / 60, whole = std::round(beats);
        const bool fits = whole >= 1 && std::abs(beats - whole) < .1;  // a loop; else a recording that merely has a tempo
        const size_t len = (size_t)std::llround(fits ? whole * 60 / bpm * to : in[0].size() * own / bpm);
        if (std::abs(own / bpm - 1) > 1e-4) in = stretched(in, to, double(len) / in[0].size(), len, clip->loop);
        for (auto& ch : in) ch.resize(len);
        if (fits && clip->loop) clip->beats = whole;
      }
      for (int k = 0; k < 2; ++k) clip->ch[k] = std::move(in[k]);
    }
    const double seconds = clip->ch[0].size() / d->pubSr.load();
    std::lock_guard<std::mutex> l(d->ctlMx);
    d->preview.give(clip.release());
    return ok({{"seconds", seconds}}).dump();
  }
  if (op == "peaks") {
    std::string e;
    bool okk = writePeakFile(d->resolvePath(str("audio")), str("peaks"), (int)num("framesPerPeak", 256), &e);
    return okk ? ok().dump() : fail(e).dump();
  }
  if (op == "listProcessors") {
    json a = json::array();
    bool withParams = c.value("params", false);  // instantiate each processor to report its ParamInfo (control thread only)
    for (auto& p : ProcessorRegistry::list()) {
      json e = {{"id", p.id}, {"category", p.category}, {"name", p.displayName}, {"instrument", p.isInstrument}};
      if (withParams) {
        json ps = json::array();
        if (auto proc = ProcessorRegistry::create(p.id)) {
          for (int i = 0; i < proc->paramCount(); ++i) {
            ParamInfo pi = proc->paramInfo(i);
            ps.push_back({{"id", pi.id}, {"name", pi.name ? pi.name : ""}, {"unit", pi.unit ? pi.unit : ""}, {"min", pi.min}, {"max", pi.max},
                          {"def", pi.def}, {"stepped", pi.stepped}, {"steps", pi.steps}});
          }
        }
        e["params"] = ps;
      }
      a.push_back(e);
    }
    json s = json::array();
    for (auto& t : TimeStretcherRegistry::entries()) s.push_back({{"id", t.id}, {"name", t.displayName}, {"preservesPitch", t.preservesPitch}});
    return ok({{"processors", a}, {"stretchers", s}}).dump();
  }

  std::lock_guard<std::mutex> l(d->ctlMx);
  json& P = d->project;
  bool needRebuild = true;
  if (op == "setParam") {
    if (!d->applyParam(str("path"), num("value"), true)) return fail("unknown param path").dump();
    needRebuild = false;
  } else if (op == "touch") {
    const std::string tg = str("target"), tid = str("trackId");
    json* tj = d->findTrackJson(tid);
    auto it = d->tracks.find(tj && tid == "master" ? tj->value("id", "master") : tid);
    static const std::set<std::string> plain{"volume", "pan", "panR", "width", "trim", "mute"};
    if (!tj || it == d->tracks.end() || !(plain.count(tg) || tg.rfind("send:", 0) == 0 || tg.rfind("fx:", 0) == 0)) return fail("touch: unknown target").dump();
    auto& t = it->second->touch[tg];
    const bool fresh = !t, on = c.value("touching", true);
    if (fresh) { t = std::make_unique<TouchRT>(); t->track = it->first; t->target = tg; }
    t->touching.store(on);
    needRebuild = fresh && on;  // the graph learns about a parameter the first time it is handled
  } else if (op == "addTrack") {
    ensureArr(P, "tracks");
    int idx = (int)num("index", (double)P["tracks"].size());
    idx = std::clamp(idx, 0, (int)P["tracks"].size());
    P["tracks"].insert(P["tracks"].begin() + idx, c["track"]);
  } else if (op == "removeTrack") {
    ensureArr(P, "tracks");
    auto& t = P["tracks"];
    std::string id = str("trackId");
    t.erase(std::remove_if(t.begin(), t.end(), [&](const json& x) { return x.value("id", "") == id; }), t.end());
  } else if (op == "updateTrack") {
    std::string id = c["track"].value("id", "");
    json* tj = d->findTrackJson(id);
    if (!tj) return fail("no such track " + id).dump();
    *tj = c["track"];
  } else if (op == "addClip" || op == "updateClip") {
    json* tj = d->findTrackJson(str("trackId"));
    if (!tj) return fail("no such track").dump();
    json* old = d->findClipJson(c["clip"].value("id", ""));
    if (old && op == "updateClip") *old = c["clip"];
    else { ensureArr(*tj, "clips"); (*tj)["clips"].push_back(c["clip"]); }
  } else if (op == "removeClip") {
    json* tr = nullptr;
    if (!d->findClipJson(str("clipId"), &tr)) return fail("no such clip").dump();
    auto& cl = (*tr)["clips"];
    std::string id = str("clipId");
    cl.erase(std::remove_if(cl.begin(), cl.end(), [&](const json& x) { return x.value("id", "") == id; }), cl.end());
  } else if (op == "moveClip") {
    json* tr = nullptr;
    json* cj = d->findClipJson(str("clipId"), &tr);
    if (!cj) return fail("no such clip").dump();
    json clip = *cj;
    clip["position"] = num("position");
    std::string nt = str("trackId");
    if (!nt.empty() && nt != tr->value("id", "")) {
      json* dst = d->findTrackJson(nt);
      if (!dst) return fail("no such track").dump();
      auto& cl = (*tr)["clips"];
      std::string id = str("clipId");
      cl.erase(std::remove_if(cl.begin(), cl.end(), [&](const json& x) { return x.value("id", "") == id; }), cl.end());
      ensureArr(*dst, "clips");
      (*dst)["clips"].push_back(clip);
    } else *cj = clip;
  } else if (op == "setAutomationPoint" || op == "removeAutomationPoint") {
    json* tj = d->findTrackJson(str("trackId"));
    if (!tj) return fail("no such track").dump();
    ensureArr(*tj, "automation");
    std::string tg = str("target");
    json* lane = nullptr;
    for (auto& a : (*tj)["automation"]) if (a.value("target", "") == tg) lane = &a;
    if (!lane) {
      if (op == "removeAutomationPoint") return ok().dump();
      (*tj)["automation"].push_back({{"target", tg}, {"points", json::array()}});
      lane = &(*tj)["automation"].back();
    }
    ensureArr(*lane, "points");
    auto& pts = (*lane)["points"];
    double t = op == "setAutomationPoint" ? c["point"].value("time", 0.0) : num("time");
    pts.erase(std::remove_if(pts.begin(), pts.end(), [&](const json& p) { return std::fabs(p.value("time", 0.0) - t) < 1e-9; }), pts.end());
    if (op == "setAutomationPoint") {
      auto pos = std::find_if(pts.begin(), pts.end(), [&](const json& p) { return p.value("time", 0.0) > t; });
      pts.insert(pos, c["point"]);
    }
  } else if (op == "setTempoMap") {
    P["tempoMap"] = c["tempoMap"];
  } else if (op == "setPlugin") {
    json* tj = d->findTrackJson(str("trackId"));
    if (!tj) return fail("no such track").dump();
    if (!tj->contains("fx") || !(*tj)["fx"].is_object()) (*tj)["fx"] = json::object();
    ensureArr((*tj)["fx"], "slots");
    auto& slots = (*tj)["fx"]["slots"];
    std::string id = c["plugin"].value("id", "");
    bool found = false;
    for (auto& s : slots) if (s.value("id", "") == id) { s = c["plugin"]; found = true; }
    if (!found) slots.push_back(c["plugin"]);
  } else if (op == "removePlugin") {
    json* tj = d->findTrackJson(str("trackId"));
    if (!tj || !tj->contains("fx")) return fail("no such track/fx").dump();
    auto& slots = (*tj)["fx"]["slots"];
    std::string id = str("pluginId");
    slots.erase(std::remove_if(slots.begin(), slots.end(), [&](const json& x) { return x.value("id", "") == id; }), slots.end());
  } else if (op == "patch") {
    P.merge_patch(c["patch"]);
  } else if (op == "setProjectRoot") {
    d->root = str("dir");
  } else if (op == "setRecordDir") {
    std::lock_guard<std::mutex> l2(d->recCfgMx);
    d->recordDir = str("dir");
    if (c.contains("format")) d->recordFormat = str("format");
    if (c.contains("bits")) d->recordBits = (int)num("bits", 24);
    needRebuild = false;
  } else if (op == "setPanLaw") {
    P["panLaw"] = str("law");
  } else if (op == "midiLearn") {
    std::lock_guard<std::mutex> l2(d->learnMx);
    d->learnPath = str("path");
    needRebuild = false;
  } else if (op == "midiLearnCancel") {
    std::lock_guard<std::mutex> l2(d->learnMx);
    d->learnPath.clear();
    needRebuild = false;
  } else if (op == "midiMap" || op == "midiUnmap") {
    std::lock_guard<std::mutex> l2(d->learnMx);
    int key = ((int)num("channel") & 15) << 8 | ((int)num("cc") & 127);
    if (c.value("nrpn", false)) key = (1 << 20) | (((int)num("channel") & 15) << 14) | ((int)num("param") & 16383);
    if (op == "midiMap") d->ccMap[key] = str("path"); else d->ccMap.erase(key);
    needRebuild = false;
  } else {
    return fail("unknown op: " + op).dump();
  }
  if (needRebuild) {
    std::string e;
    if (!d->rebuild(&e)) return fail(e).dump();
  }
  return ok().dump();
  }(); } catch (const std::exception& x) { return fail(std::string("exception: ") + x.what()).dump(); }
}

// ---------------- transport ----------------
static void push(Engine::Impl* d, TCmd c) { d->cmds.push(c); }
// Transport commands are applied by the audio callback. Once start() has been used (live engine) and the stream is not
// running, retry the last start config once; if that fails too, surface a clear error instead of queueing silently.
// Host-driven engines (tests/render call processBlock themselves, start() never called) are unaffected.
bool Engine::Impl::ensureStream(const char* what) {
  std::string cfg;
  {
    std::lock_guard<std::mutex> l(drvMx);
    if (!startTried || (driver && driver->isRunning())) return true;
    cfg = lastCfg;
  }
  self->start(cfg);
  std::lock_guard<std::mutex> l(drvMx);
  if (driver && driver->isRunning()) return true;
  std::string why = lastError.empty() ? std::string("no audio device open") : lastError;
  lastError = std::string(what) + ": audio stream not running (" + why + ")";
  post({{"type", "EngineError"}, {"code", "noStream"}, {"message", lastError}});
  return false;
}
void Engine::play() { if (d->ensureStream("play")) push(d.get(), {TCmd::Play}); }
void Engine::pause() { push(d.get(), {TCmd::Pause}); }
void Engine::stopTransport() { push(d.get(), {TCmd::Stop}); }
void Engine::record(bool armed) {
  if (armed && !d->ensureStream("record")) return;
  TCmd c{TCmd::Record}; c.i = armed; push(d.get(), c);
}
void Engine::seekSeconds(double s) {  // no restart (scrubbing would block): queued, applied when the stream (re)starts
  TCmd c{TCmd::Locate}; c.a = std::llround(s * d->pubSr.load()); push(d.get(), c);
}
void Engine::seekQn(double qn) {
  double s;
  { std::lock_guard<std::mutex> l(d->graphMx); s = d->cur ? d->cur->tempo.secondsAt(qn) : qn * 0.5; }
  seekSeconds(s);
}
void Engine::setLoop(double a, double b, bool en) {
  { std::lock_guard<std::mutex> l(d->ctlMx); d->project["loop"] = {{"start", a}, {"end", b}, {"enabled", en}, {"timeBase", "TIME"}}; }
  TCmd c{TCmd::Loop}; c.a = std::llround(a * d->pubSr.load()); c.b = std::llround(b * d->pubSr.load()); c.i = en; push(d.get(), c);
}
void Engine::setPunch(double a, double b, bool en) {
  { std::lock_guard<std::mutex> l(d->ctlMx); d->project["punch"] = {{"start", a}, {"end", b}, {"enabled", en}, {"timeBase", "TIME"}}; }
  TCmd c{TCmd::Punch}; c.a = std::llround(a * d->pubSr.load()); c.b = std::llround(b * d->pubSr.load()); c.i = en; push(d.get(), c);
}
void Engine::setMetronome(bool en, int bars) { TCmd c{TCmd::Metro}; c.i = en; c.a = bars; push(d.get(), c); }
void Engine::setVarispeed(double s) { TCmd c{TCmd::Speed}; c.a = s; push(d.get(), c); }
void Engine::shuttle(double s) { TCmd c{TCmd::Shuttle}; c.a = s; push(d.get(), c); }
void Engine::measureRoundTripLatency() { push(d.get(), {TCmd::LatencyTest}); }
double Engine::positionSeconds() const { return d->pubPos.load() / d->pubSr.load(); }
bool Engine::isPlaying() const { return d->pubState.load() == (int)TState::Rolling; }

void Engine::setParam(const std::string& path, double v) {
  std::lock_guard<std::mutex> l(d->ctlMx);
  d->applyParam(path, v, true);
}

void Engine::sendMidi(const std::string& trackId, int st, int d1, int d2) {
  MidiInMsg m{};
  m.trackHash = hashId(trackId);
  m.b[0] = (uint8_t)st; m.b[1] = (uint8_t)d1; m.b[2] = (uint8_t)d2;
  m.len = 3;
  m.ts = 0;
  d->midiIn.push(m);
}

// ---------------- MIDI input (driver thread) ----------------
void Engine::Impl::onMidiInput(const std::string& port, const uint8_t* data, size_t n, int64_t ts) {
  uint32_t ph = hashId(port);
  size_t i = 0;
  while (i < n) {
    uint8_t st = data[i];
    if (st < 0x80 || st == 0xF0) { ++i; continue; }  // ponytail: running status / sysex not parsed
    int len = (st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0 ? 2 : st >= 0xF8 ? 1 : 3;
    if (i + len > n) break;
    uint8_t d1 = len > 1 ? data[i + 1] : 0, d2 = len > 2 ? data[i + 2] : 0;
    int ch = st & 15;
    if ((st & 0xF0) == 0xB0) {
      std::string path;
      double val = d2 / 127.0;
      int key = ch << 8 | d1;
      // NRPN state machine
      if (d1 == 99) nrpnMsb[ch] = d2;
      else if (d1 == 98) nrpnLsb[ch] = d2;
      else if ((d1 == 6 || d1 == 38) && nrpnMsb[ch] >= 0 && nrpnLsb[ch] >= 0) {
        nrpnVal[ch] = d1 == 6 ? (d2 << 7) | (nrpnVal[ch] >= 0 ? nrpnVal[ch] & 127 : 0) : ((nrpnVal[ch] >= 0 ? nrpnVal[ch] : 0) & ~127) | d2;
        key = (1 << 20) | (ch << 14) | (nrpnMsb[ch] << 7 | nrpnLsb[ch]);
        val = nrpnVal[ch] / 16383.0;
      }
      {
        std::lock_guard<std::mutex> l(learnMx);
        if (!learnPath.empty() && d1 != 99 && d1 != 98) {
          ccMap[key] = learnPath;
          json e = {{"type", "MidiLearned"}, {"path", learnPath}, {"channel", ch}};
          if (key & (1 << 20)) { e["nrpn"] = key & 16383; } else e["cc"] = d1;
          post(e);
          learnPath.clear();
        }
        auto it = ccMap.find(key);
        if (it != ccMap.end()) path = it->second;
      }
      if (!path.empty()) {
        std::lock_guard<std::mutex> l(ctlMx);
        applyParam(path, val, true);
      }
    }
    {
      std::lock_guard<std::mutex> l(evMx);
      if (events.size() < 256) events.push_back({{"type", "MidiActivity"}, {"deviceId", port}, {"channel", ch}, {"status", st}, {"d1", d1}, {"d2", d2}});
    }
    MidiInMsg m{};
    m.port = ph; m.trackHash = 0; m.b[0] = st; m.b[1] = d1; m.b[2] = d2; m.len = (uint8_t)len; m.ts = ts > 0 ? ts : nowNanos();
    midiIn.push(m);
    i += len;
  }
}

// ---------------- devices ----------------
static json devJson(const AudioDeviceInfo& d) {
  return {{"id", d.id}, {"name", d.name}, {"backend", d.backend}, {"inputChannels", d.inChannels}, {"outputChannels", d.outChannels},
          {"sampleRates", d.sampleRates}, {"inputChannelNames", d.inputChannelNames}, {"outputChannelNames", d.outputChannelNames},
          {"isUsb", d.isUsb}, {"directUsbCapable", d.directUsbCapable}, {"minBufferFrames", d.minBufferFrames}, {"extra", {{"driver", d.driver}}}};
}

std::string Engine::listDevices() {
  json a = json::array();
  for (auto& e : DriverRegistry::audio()) {
    if (e.name == "file") continue;
    auto drv = e.factory();
    if (!drv) continue;
    for (auto& dv : drv->listDevices()) { auto x = dv; if (x.driver.empty()) x.driver = e.name; a.push_back(devJson(x)); }
  }
  return a.dump();
}

static void stopDriverLocked(Engine::Impl* d) {  // caller holds drvMx
  if (!d->driver) return;
  d->driver->stop(); d->driver->close(); d->driver.reset();
  ++d->outBlock;  // the audio thread is gone: this comes after all it left, and nobody else would send it
  for (int p = 0; p < 32; ++p) if (d->outBusy >> p & 1) d->silenceOut(p);
  if (d->clocked.exchange(false)) d->midiOut.push(MidiOutMsg{{0xFC, 0, 0}, 1, d->outNs, -1, d->outBlock});
  d->flushMidiOut(INT64_MAX);
}

static bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// Driver for a config without "driver": the owner of the requested device id, else "oboe", else any other real
// driver, else "null". "usb" (direct libusb) only when asked for: preferDirectUsb or a "usb:" device id.
// (Registration order is link order null, file, usb, oboe, so "first real driver" used to pick usb and fail.)
static std::string pickDriver(const AudioDeviceConfig& cfg) {
  bool usbOk = cfg.preferDirectUsb || startsWith(cfg.outputId, "usb:") || startsWith(cfg.inputId, "usb:");
  auto skip = [&](const std::string& n) { return n == "file" || n == "null" || n == "jack" || (n == "usb" && !usbOk); };
  for (const char* p : {"pipewire:", "jack:"}) if (startsWith(cfg.outputId, p) || startsWith(cfg.inputId, p)) return "jack";
  if (!cfg.outputId.empty() || !cfg.inputId.empty())
    for (auto& e : DriverRegistry::audio()) {
      if (skip(e.name)) continue;
      auto drv = e.factory();
      if (!drv) continue;
      for (auto& dv : drv->listDevices()) if (dv.id == cfg.outputId || dv.id == cfg.inputId) return e.name;
    }
  bool hasUsb = false, hasOboe = false;
  for (auto& e : DriverRegistry::audio()) { hasUsb |= e.name == "usb"; hasOboe |= e.name == "oboe"; }
  if (hasUsb && (startsWith(cfg.outputId, "usb:") || startsWith(cfg.inputId, "usb:"))) return "usb";
  if (hasOboe) return "oboe";
  for (auto& e : DriverRegistry::audio()) if (!skip(e.name) && e.name != "usb") return e.name;
  return "null";
}

bool Engine::start(const std::string& cfgText) {
  std::lock_guard<std::mutex> lk(d->drvMx);
  d->startTried = true;
  d->lastCfg = cfgText;
  d->lastError.clear();
  try {
  json c = json::parse(cfgText, nullptr, false);
  if (c.is_discarded() || !c.is_object()) c = json::object();
  stopDriverLocked(d.get());
  auto sv = [&](const char* k) { return c.contains(k) && c[k].is_string() ? c[k].get<std::string>() : std::string(); };  // null -> ""
  AudioDeviceConfig cfg;
  cfg.inputId = sv("inputDeviceId");
  cfg.outputId = sv("outputDeviceId");
  cfg.sampleRate = c.value("sampleRate", 48000);
  cfg.bufferSize = c.value("bufferFrames", 256);
  cfg.exclusive = c.value("exclusive", true);
  cfg.lowLatency = c.value("lowLatency", true);
  cfg.preferDirectUsb = c.value("preferDirectUsb", false);
  cfg.inChannels = c.value("inputChannels", 2);
  cfg.outChannels = c.value("outputChannels", 2);
  cfg.filePath = sv("filePath");
  cfg.outFilePath = sv("outFilePath");
  std::string drvName = sv("driver");
  if (drvName.empty()) drvName = pickDriver(cfg);
  d->drvName = drvName;
  auto drv = DriverRegistry::create(drvName);
  if (!drv) { d->lastError = "no audio driver " + drvName; d->post({{"type", "EngineError"}, {"code", "driver"}, {"message", d->lastError}}); return false; }
  d->adapter = std::make_unique<DriverAdapter>(d.get());
  if (!drv->open(cfg, d->adapter.get())) {
    d->lastError = drvName + ": " + (drv->lastError().empty() ? std::string("open failed") : drv->lastError());
    d->post({{"type", "EngineError"}, {"code", "open"}, {"message", d->lastError}});
    return false;
  }
  prepare(drv->sampleRate(), std::max(1024, drv->bufferSize()), drv->inputChannels(), drv->outputChannels());
  d->inDev = cfg.inputId; d->outDev = cfg.outputId;
  d->driver = std::move(drv);
  if (!d->midiDrv && !DriverRegistry::midi().empty()) {
    d->midiDrv = DriverRegistry::midi().front().factory();
    if (d->midiDrv) {
      Impl* dp = d.get();
      d->midiDrv->setInputCallback([dp](const std::string& port, const uint8_t* b, size_t n, int64_t ts) { dp->onMidiInput(port, b, n, ts); });
      for (auto& p : d->midiDrv->listPorts()) if (p.isInput && p.name.find("OpenStudio") == std::string::npos) d->midiDrv->openInput(p.id);
      if (!d->midiClockPort.empty()) d->midiDrv->openOutput(d->midiClockPort);  // setMidiClock before start
    }
  }
  if (!d->driver->start()) {
    d->lastError = drvName + ": " + (d->driver->lastError().empty() ? std::string("start failed") : d->driver->lastError());
    d->post({{"type", "EngineError"}, {"code", "start"}, {"message", d->lastError}});
    return false;
  }
  d->lastError = d->driver->lastError();  // non-fatal warning (e.g. input could not be opened), shown with running=true
  d->inLat.store(d->driver->inputLatencyFrames());  // only meaningful once the streams run
  d->outLat.store(d->driver->outputLatencyFrames());
  return true;
  } catch (const std::exception& x) {
    d->lastError = std::string("start: ") + x.what();
    d->post({{"type", "EngineError"}, {"code", "start"}, {"message", d->lastError}});
    return false;
  }
}

void Engine::stop() {
  std::lock_guard<std::mutex> lk(d->drvMx);
  stopDriverLocked(d.get());
}

void Engine::setRouting(const std::string& r) {
  std::lock_guard<std::mutex> l(d->ctlMx);
  json j = json::parse(r, nullptr, false);
  d->routing = j.is_discarded() ? json::object() : j;
  std::string e;
  d->rebuild(&e);
}

void Engine::setInputMonitoring(const std::string& trackId, const std::string& mode) {
  std::lock_guard<std::mutex> l(d->ctlMx);
  d->monitorOverride[trackId] = mode;
  if (json* tj = d->findTrackJson(trackId)) (*tj)["monitor"] = mode;
  auto it = d->tracks.find(trackId);
  if (it != d->tracks.end()) it->second->monitor.store(mode == "ON" ? 1 : mode == "OFF" ? 2 : 0);
}

std::string Engine::importAudio(const std::string& src, const std::string& dst) {
  std::string e;
  double secs = 0;
  if (!importAudioFile(src, dst, (int)d->pubSr.load(), 32, &e, &secs)) return json({{"error", e}}).dump();
  std::string pk = dst + ".peaks";
  writePeakFile(dst, pk, 256, &e);
  return json({{"path", dst}, {"seconds", secs}, {"peaks", pk}, {"sampleRate", (int)d->pubSr.load()}}).dump();
}

std::string Engine::render(const std::string& req, std::function<void(double)> progress) {
  json r = json::parse(req, nullptr, false);
  if (r.is_discarded()) return json({{"error", "invalid JSON"}}).dump();
  return d->renderImpl(r, std::move(progress));
}

// ---------------- events ----------------
json Engine::Impl::pollJson() {
  const double sr = pubSr.load();  // shadow: prepare() may write the members concurrently
  const int maxBlock = pubMaxBlock.load();
  {  // retired ring + `live` belong to the control thread: reclaim only under ctlMx (publish() reclaims too)
    std::unique_lock<std::mutex> l(ctlMx, std::try_to_lock);
    if (l.owns_lock()) reclaim();
  }
  bool running = false;
  int bufFrames = maxBlock;
  uint32_t drvX = 0;
  std::string inD, outD, lastE, drvN;
  {  // start()/stop() replace the driver under drvMx
    std::lock_guard<std::mutex> l(drvMx);
    if (driver) { running = driver->isRunning(); bufFrames = driver->bufferSize(); drvX = driver->xrunCount(); drvN = drvName; }
    inD = inDev; outD = outDev; lastE = lastError;
  }
  json ev = json::array();
  {
    std::lock_guard<std::mutex> l(evMx);
    for (auto& e : events) ev.push_back(std::move(e));
    events.clear();
  }
  RtEvent e;
  std::map<std::string, json> aw;
  while (rtEvents.pop(e)) {
    if (e.type == RtEvent::Latency) ev.push_back({{"type", "LatencyMeasured"}, {"roundTripMs", e.v < 0 ? -1.0 : e.v * 1000.0 / sr}});
    else if (e.type == RtEvent::AutoWrite) {
      auto* t = (TouchRT*)e.ptr;
      auto& j = aw[t->track + "|" + t->target];
      if (j.is_null()) j = {{"type", "AutomationWrite"}, {"trackId", t->track}, {"target", t->target}, {"points", json::array()}};
      j["points"].push_back({{"time", e.t / sr}, {"value", e.v}});
    }
  }
  for (auto& [k, j] : aw) ev.push_back(j);
  static thread_local uint32_t lastX = 0;
  uint32_t x = xruns.load() + diskUnderruns.load() + drvX;
  if (x != lastX) { ev.push_back({{"type", "XRun"}, {"total", x}}); lastX = x; }

  double pos = pubPos.load();
  std::shared_ptr<Graph> g;
  { std::lock_guard<std::mutex> l(graphMx); g = cur; }
  double qn = g ? g->tempo.qnAt(pos / sr) : 0;
  json tr = {{"playing", pubState.load() == (int)TState::Rolling || pubState.load() == (int)TState::Seeking}, {"recording", pubRecording.load()},
             {"looping", pubLooping.load()}, {"positionSeconds", pos / sr}, {"positionQn", qn}, {"samplePos", (int64_t)pos},
             {"bpm", g ? g->tempo.bpmAtQn(qn) : 120.0}, {"metronome", pubMetro.load()}, {"countingIn", pubCountIn.load()}, {"countInBeats", pubCountIn.load() ? pubCountBeats.load() : 0}};
  json st = {{"running", running}, {"sampleRate", (int)sr}, {"bufferFrames", bufFrames},
             {"inputLatencyMs", inLat.load() * 1000.0 / sr}, {"outputLatencyMs", outLat.load() * 1000.0 / sr}, {"cpuLoad", cpuLoad.load()},
             {"diskLoad", diskLoad.load()}, {"xruns", x}, {"latencySamples", g ? g->masterLatency : 0}};
  if (!inD.empty()) st["inputDevice"] = inD;
  if (!outD.empty()) st["outputDevice"] = outD;
  if (!lastE.empty()) st["error"] = lastE;
  if (!drvN.empty()) st["driver"] = drvN;
  st["directUsb"] = drvN == "usb";
  st["preview"] = preview.at.load();
  json meters = json::object();
  float lufsI = -200;
  if (g)
    for (auto& nd : g->nodes) {
      if (nd.kind == Kind::Vca) continue;
      auto s = nd.rt->meter.snapshot(true);
      int ch = std::min(2, nd.outCh);
      json pk = json::array(), rm = json::array(), tp = json::array();
      bool clip = false;
      for (int c = 0; c < ch; ++c) { pk.push_back(s.peak[c]); rm.push_back(s.rms[c]); tp.push_back(s.truePeak[c]); clip |= s.truePeakNow[c] >= 1.0f; }
      std::string id = nd.kind == Kind::Master ? "master" : nd.id;
      meters[id] = {{"peak", pk}, {"rms", rm}, {"truePeak", tp}, {"clip", clip}, {"lufsMomentary", s.lufsM}, {"lufsShort", s.lufsS}, {"lufsIntegrated", s.lufsI}};
      if (nd.kind == Kind::Master) lufsI = s.lufsI;
    }
  return {{"transport", tr}, {"state", st}, {"meters", meters}, {"lufsIntegrated", lufsI}, {"timeNanos", nowNanos()}, {"events", ev}};
}

std::string Engine::pollEvents() { return d->pollJson().dump(); }

}  // namespace sonora
