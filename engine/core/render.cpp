// Offline bounce/export: renders the project in a private offline Engine (same graph code, synchronous disk
// reads, faster than real time unless settings.realtime), master and/or stems (post-fader, latency aligned),
// then post-processes each file: normalize (LUFS target + peak ceiling), channel count, SRC, dither, encode.
#include <set>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

#include "engine_impl.h"

namespace sonora {

std::string Engine::Impl::renderImpl(const json& req, std::function<void(double)> progress) {
  json S = req.value("settings", json::object());
  double t0 = req.value("startSeconds", 0.0), t1 = req.value("endSeconds", 0.0);
  std::string outPath = resolvePath(req.value("outputPath", ""));  // relative -> project root
  if (outPath.empty()) return json({{"error", "outputPath missing"}}).dump();
  { std::error_code e; std::filesystem::create_directories(std::filesystem::path(outPath).parent_path(), e); }
  std::string fmt = S.value("format", "WAV");
  for (auto& c : fmt) c = (char)tolower(c);
  if (fmt != "wav" && fmt != "flac") return json({{"error", "export format not available in this build: " + fmt}}).dump();
  int outRate = S.value("sampleRate", 0);
  if (outRate <= 0) outRate = (int)sr;
  int bits = S.value("bitDepth", 24);
  int outCh = std::clamp(S.value("channels", 2), 1, 2);
  double tail = S.value("tailSeconds", 0.0);
  bool normalize = S.value("normalize", false), dither = S.value("dither", false), realtime = S.value("realtime", false);
  std::string source = S.value("source", "MASTER");
  const bool click = source == "CLICK";  // the metronome alone, as it is set up
  json projCopy;
  { std::lock_guard<std::mutex> l(ctlMx); projCopy = project; }
  if (t1 <= t0) {  // project bounds: end of last clip
    double end = 0;
    for (auto& t : projCopy.value("tracks", json::array()))
      for (auto& c : t.value("clips", json::array())) end = std::max(end, c.value("position", 0.0) + c.value("length", 0.0));
    t1 = end;
  }
  if (t1 <= t0) return json({{"error", "empty render range"}}).dump();

  Engine off;
  off.d->offline = true;
  off.d->chase.store(chase.load());
  off.d->root = root;
  off.d->routing = json::object();
  off.prepare(sr, 1024, 0, 2);
  // render must not loop/punch; tracks get default hw routing
  projCopy.erase("loop");
  projCopy.erase("punch");
  if (S.value("bypassMasterFx", false) && projCopy.contains("master") && projCopy["master"].contains("fx")) projCopy["master"]["fx"].erase("slots");  // gone, not bypassed: their automation could switch them on
  // Stems do not depend on what is soloed. "solo" names one track to hear alone, with its sends and everything it goes through.
  if (const std::string only = req.value("solo", std::string()); !only.empty() || source == "STEMS")
    for (auto& t : projCopy["tracks"]) { t["solo"] = !only.empty() && t.value("id", "") == only; t["soloMode"] = "IN_PLACE"; t["soloSafe"] = false; }
  if (projCopy.contains("extra") && projCopy["extra"].contains("mixer")) projCopy["extra"]["mixer"].erase("dimSolo");  // only for listening
  if (click) {
    projCopy["tracks"] = json::array();
    if (projCopy.contains("master")) projCopy["master"].erase("fx");
    if (projCopy.contains("transport")) for (const char* k : {"clickDuringRecordOnly", "clickCountInOnly"}) projCopy["transport"].erase(k);
  }
  std::string err;
  if (!off.loadProjectJson(projCopy.dump(), &err)) return json({{"error", err}}).dump();

  // which outputs
  std::vector<std::string> stemIds;
  bool doMaster = source == "MASTER" || source == "MASTER_AND_STEMS" || source == "REGIONS";
  if (source == "STEMS" || source == "MASTER_AND_STEMS" || source == "SELECTED_TRACKS") {
    for (auto& id : req.value("trackIds", json::array())) stemIds.push_back(id.get<std::string>());
    if (stemIds.empty() && source != "SELECTED_TRACKS")
      for (auto& t : projCopy.value("tracks", json::array())) if (t.value("kind", "AUDIO") != "VCA") stemIds.push_back(t.value("id", ""));
  }
  if (!doMaster && stemIds.empty()) doMaster = true;

  std::shared_ptr<Graph> g = off.d->cur;
  struct Out { std::string id, tmp, final; int node; int skip; Meter meter; std::unique_ptr<AudioWriter> w; float peak = 0; };
  std::vector<std::unique_ptr<Out>> outs;
  std::string base = outPath, ext = fmt == "flac" ? ".flac" : ".wav";
  auto dot = base.find_last_of('.');
  if (dot != std::string::npos && base.find('/', dot) == std::string::npos) base = base.substr(0, dot);
  auto addOut = [&](const std::string& id, int node, const std::string& final) {
    auto o = std::make_unique<Out>();
    o->id = id; o->node = node; o->final = final; o->tmp = final + ".render.tmp.wav";
    o->skip = node == g->master ? g->masterLatency : g->nodes[node].outLatency;
    o->meter.prepare(sr);
    WriterSpec ws; ws.channels = g->nodes[node].outCh; ws.sampleRate = (int)sr; ws.bits = 32; ws.floatPcm = true;
    o->w = createAudioWriter(o->tmp, ws, &err);
    if (o->w) outs.push_back(std::move(o));
  };
  if (doMaster) addOut("master", g->master, stemIds.empty() ? outPath : base + "_master" + ext);
  std::set<std::string> taken;  // lower case: some file systems do not tell "Kick" from "kick"
  auto stemPath = [&](const std::string& id, const std::string& name) {
    std::string n = name.empty() ? id : name;
    for (char& c : n) if ((unsigned char)c < 32 || std::strchr("/\\:*?\"<>|", c)) c = '-';
    for (int i = 1;; ++i) {
      std::string p = n + (i > 1 ? " (" + std::to_string(i) + ")" : ""), key = p;
      for (char& c : key) c = (char)std::tolower((unsigned char)c);
      if ((doMaster && key == "master") || !taken.insert(key).second) continue;
      return base + "_" + p + ext;
    }
  };
  size_t wanted = doMaster;
  for (auto& id : stemIds)
    for (int k = 0; k < (int)g->nodes.size(); ++k)
      if (g->nodes[k].id == id) { ++wanted; addOut(id, k, (stemIds.size() == 1 && !doMaster) ? outPath : stemPath(id, g->nodes[k].name)); }
  if (outs.empty() || outs.size() < wanted) {  // a stem that is silently missing is worse than no export
    for (auto& o : outs) { o->w->close(); std::remove(o->tmp.c_str()); }
    return json({{"error", "cannot create output: " + err}}).dump();
  }
  // stems: solo-in-place the selected tracks so the master isn't needed; stem taps are post-fader anyway

  off.setMetronome(click, 0);
  off.seekSeconds(t0);
  off.play();
  const int B = 1024;
  int64_t total = (int64_t)std::llround((t1 - t0 + tail) * sr);
  int maxSkip = 0;
  for (auto& o : outs) maxSkip = std::max(maxSkip, o->skip);
  std::vector<float> ob(2 * B), inter;
  float* op[2] = {ob.data(), ob.data() + B};
  int64_t done = 0;
  double lastProg = -1;
  auto wall0 = std::chrono::steady_clock::now();
  while (done < total + maxSkip) {
    int n = (int)std::min<int64_t>(B, total + maxSkip - done);
    off.processBlock(nullptr, 0, op, 2, n);
    Graph* rg = off.d->rtGraph;
    for (auto& o : outs) {
      Node& nd = rg->nodes[o->node];
      int ch = nd.outCh;
      // take frames [skip, skip+total) of the stream
      int64_t a = std::max<int64_t>(0, o->skip - done), b = std::min<int64_t>(n, o->skip + total - done);
      if (b <= a) continue;
      inter.resize((size_t)(b - a) * ch);
      for (int64_t i = a; i < b; ++i)
        for (int c = 0; c < ch; ++c) {
          float v = click ? off.d->clickBuf[(size_t)i] : nd.b[c][i];
          inter[(size_t)((i - a) * ch + c)] = v;
          o->peak = std::max(o->peak, std::fabs(v));
        }
      const float* mp[kMaxCh];
      for (int c = 0; c < ch; ++c) mp[c] = (click ? off.d->clickBuf.data() : nd.b[c]) + a;
      o->meter.process(mp, ch, (int)(b - a));
      o->w->write(inter.data(), (size_t)(b - a));
    }
    done += n;
    double pr = 0.9 * done / (double)(total + maxSkip);
    if (pr - lastProg > 0.01) {
      lastProg = pr;
      if (progress) progress(pr);
      post({{"type", "RenderProgress"}, {"fraction", pr}});
    }
    if (realtime) std::this_thread::sleep_until(wall0 + std::chrono::nanoseconds((int64_t)(done * 1e9 / sr)));
  }

  // ---- pass 2: post-process each file ----
  json files = json::array();
  double peakDb = -200, lufs = -200;
  for (auto& o : outs) {
    o->w->close();
    double gain = 1.0;
    double lI = o->meter.integrated();
    if (normalize) {
      double target = S.value("normalizeTargetLufs", -14.0), ceil = S.value("normalizePeakDb", -1.0);
      if (lI > -70) gain = std::pow(10.0, (target - lI) / 20.0);
      if (o->peak > 0) gain = std::min(gain, std::pow(10.0, ceil / 20.0) / o->peak);
    }
    auto dec = openAudioFile(o->tmp, &err);
    if (!dec) return json({{"error", err}}).dump();
    WriterSpec ws;
    ws.format = fmt == "flac" ? FileFormat::Flac : FileFormat::Wav;
    ws.channels = outCh; ws.sampleRate = outRate; ws.bits = bits; ws.floatPcm = bits == 32 && ws.format == FileFormat::Wav;
    auto w = createAudioWriter(o->final, ws, &err);
    if (!w) return json({{"error", err}}).dump();
    int sch = dec->channels;
    Resampler rs;
    bool conv = outRate != (int)sr;
    if (conv) rs.init(outCh, sr, outRate);
    Dither dt;
    dt.shape = S.value("extra", json::object()).value("noiseShaping", false);
    std::vector<float> in((size_t)B * sch);
    std::vector<std::vector<float>> pl(outCh, std::vector<float>(B)), po(outCh, std::vector<float>((size_t)B * 8 + 512));
    std::vector<float> il;
    float filePeak = 0;
    auto emit = [&](size_t n, std::vector<std::vector<float>>& src) {
      il.resize(n * outCh);
      for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < outCh; ++c) {
          float v = src[c][i];
          if (dither && bits < 32) v = dt.process(c, v, bits);
          filePeak = std::max(filePeak, std::fabs(v));
          il[i * outCh + c] = v;
        }
      w->write(il.data(), n);
    };
    size_t n;
    std::vector<const float*> ip(outCh);
    std::vector<float*> opp(outCh);
    while ((n = dec->read(in.data(), B)) > 0) {
      for (size_t i = 0; i < n; ++i) {
        if (outCh == 1) { float s = 0; for (int c = 0; c < sch; ++c) s += in[i * sch + c]; pl[0][i] = (float)(s / sch * gain); }
        else for (int c = 0; c < 2; ++c) pl[c][i] = (float)(in[i * sch + std::min(c, sch - 1)] * gain);
      }
      if (!conv) { emit(n, pl); continue; }
      for (int c = 0; c < outCh; ++c) { ip[c] = pl[c].data(); opp[c] = po[c].data(); }
      emit(rs.process(ip.data(), n, opp.data(), po[0].size()), po);
    }
    if (conv) {
      for (int c = 0; c < outCh; ++c) opp[c] = po[c].data();
      size_t got;
      while ((got = rs.flush(opp.data(), po[0].size())) > 0) emit(got, po);
    }
    w->close();
    dec.reset();
    std::remove(o->tmp.c_str());
    files.push_back(o->final);
    if (o->id == "master" || outs.size() == 1) { peakDb = gainToDb(filePeak); lufs = lI + 20 * std::log10(gain); }
  }
  if (progress) progress(1.0);
  post({{"type", "RenderProgress"}, {"fraction", 1.0}});
  return json({{"files", files}, {"peakDb", peakDb}, {"lufsIntegrated", lufs}, {"durationSeconds", (double)total / sr}}).dump();
}

}  // namespace sonora
