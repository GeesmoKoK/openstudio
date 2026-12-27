// Record writer thread: drains per-track capture rings into WAV/FLAC take files, one file per contiguous
// capture segment (punch-in/out and loop passes => separate takes), applies record-latency compensation
// to the reported start position, assembles recorded MIDI into notes.
#include <filesystem>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>

#include "engine_impl.h"

namespace sonora {

void Engine::Impl::recordLoop() {
  while (!quit.load()) {
    recordDrain(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

static std::string stamp() {
  std::time_t t = std::time(nullptr);
  char b[32];
  std::strftime(b, sizeof b, "%Y%m%d-%H%M%S", std::localtime(&t));
  return b;
}

// What stands at that moment, by what it is about: keys down, controllers and bend away from rest. up(down, release) for each key let go before.
template <class Up> static std::map<int, MidiRecMsg> standing(const std::vector<MidiRecMsg>& v, int64_t abs, uint32_t gen, Up up) {
  std::map<int, MidiRecMsg> m;
  for (const MidiRecMsg& x : v) {
    if (x.abs >= abs || x.gen != gen) continue;
    const int type = x.b[0] & 0xF0, chn = x.b[0] & 15;
    if (type == 0xB0 && x.b[1] < 120) { if (x.b[2]) m[1 << 16 | chn << 8 | x.b[1]] = x; else m.erase(1 << 16 | chn << 8 | x.b[1]); }
    if (type == 0xE0) { if (x.b[1] || x.b[2] != 64) m[2 << 16 | chn] = x; else m.erase(2 << 16 | chn); }
    if (type != 0x80 && type != 0x90) continue;
    const int key = chn << 8 | x.b[1];
    if (type == 0x90 && x.b[2]) { m[key] = x; continue; }
    if (auto it = m.find(key); it != m.end()) { up(it->second, x); m.erase(it); }
  }
  return m;
}

void Engine::Impl::recordDrain(bool final) {
  RtEvent e;
  while (recEvents.pop(e)) recPending[(TrackRT*)e.ptr].push_back(e);
  // recEvents are drained first: every MIDI message pushed before a RecStop/RecStart is visible below.
  // Messages are booked into takes by absolute audio frame (abs), not by drain order.
  MidiRecMsg m;
  while (midiRec.pop(m)) midiTakes[m.rt].push_back(m);
  for (auto& [rt, v] : midiTakes) if (v.size() > 4096 && !recFiles[rt] && recPending[rt].empty()) {  // played without recording: only what is held matters
    const auto held = standing(v, v.back().abs + 1, v.back().gen, [](auto&, auto&) {});
    v.clear();
    for (const auto& [key, x] : held) v.push_back(x);
  }
  std::vector<float> buf;
  static int takeCounter = 0;
  for (auto& [rt, q] : recPending) {
    int ch = rt->capture.channels();
    auto& readCount = recRead[rt];
    while (true) {
      auto& rf = recFiles[rt];
      int64_t boundary = q.empty() ? INT64_MAX : q.front().frame;
      // write data (or discard if no file open) up to boundary
      size_t avail = rt->capture.readable();
      int64_t take = std::min<int64_t>((int64_t)avail, boundary - readCount);
      if (take > 0 && ch > 0) {
        buf.resize((size_t)take * ch);
        size_t got = rt->capture.readInterleaved(buf.data(), (size_t)take);
        if (rf && rf->w) rf->w->write(buf.data(), got);
        readCount += (int64_t)got;
      }
      if (q.empty() || readCount < q.front().frame) break;
      RtEvent ev = q.front();
      q.pop_front();
      if (ev.type == RtEvent::RecStart) {
        rf = std::make_unique<RecFile>();
        rf->startT = ev.t;
        rf->take = ++takeCounter;
        int lat = 0;
        { std::lock_guard<std::mutex> l(graphMx); lat = cur ? cur->masterLatency : 0; }
        {  // re-query device latency at take start (never block: start()/stop() hold drvMx while joining us)
          std::unique_lock<std::mutex> l(drvMx, std::try_to_lock);
          if (l.owns_lock() && driver) { inLat.store(driver->inputLatencyFrames()); outLat.store(driver->outputLatencyFrames()); }
        }
        // INPUT: device round trip + PDC. OUTPUT (ev.b 1): timeline aligned, 0. OUTPUT_LATENCY_COMP (2): PDC only.
        rf->comp = ev.b >= 3 ? ev.c + (ev.b == 3 ? 0 : outLat.load() + lat + (ev.b == 4 ? inLat.load() : 0)) : ev.b == 1 ? 0 : ev.b == 2 ? lat : inLat.load() + outLat.load() + lat;
        if (ev.b == 0 || ev.b == 4) rf->comp -= recShift.load();
        rf->startAbs = ev.abs;
        std::string recordDir, recordFormat;
        int recordBits;
        { std::lock_guard<std::mutex> l(recCfgMx); recordDir = this->recordDir; recordFormat = this->recordFormat; recordBits = this->recordBits; }
        if (ev.a == 0) {  // audio
          WriterSpec ws;
          ws.channels = ch; ws.sampleRate = (int)sr; ws.bits = recordBits; ws.floatPcm = recordBits == 32;
          ws.format = formatFromString(recordFormat);
          std::string id = rt->id;  // comes from the session: no separators or drive letters in the file name
          for (char& c : id) if (!std::isalnum((unsigned char)c) && c != '-' && c != '_') c = '_';
          rf->path = recordDir + "/" + id + "_" + stamp() + "_take" + std::to_string(rf->take) + (ws.format == FileFormat::Flac ? ".flac" : ".wav");
          std::string err;
          std::error_code e;
          std::filesystem::create_directories(recordDir, e);  // e.g. <root>/Media on first take
          rf->w = createAudioWriter(rf->path, ws, &err);
          if (!rf->w) post({{"type", "EngineError"}, {"code", "record"}, {"message", err}});
          else post({{"type", "RecordStarted"}, {"trackId", rt->id}, {"path", rf->path}});
        } else {
          rf->gen = (uint32_t)ev.v;
          auto& v = midiTakes[rt];  // drop what was played before the take opened (pre-roll, punch gap), but a key still down belongs to it
          auto was = standing(v, ev.abs, (uint32_t)ev.v, [&](const MidiRecMsg& on, const MidiRecMsg& off) { if (on.early) rf->countIn.push_back({on, off.t}); });
          v.erase(std::remove_if(v.begin(), v.end(), [&](const MidiRecMsg& x) { return x.abs < ev.abs; }), v.end());
          for (auto& [key, x] : was) {  // keys come first here, so that the controllers end up before them
            if (key < 1 << 16) { if (x.early) rf->early[key] = x.t; if (x.over) rf->over.insert(key); }
            x.t = ev.t; x.abs = ev.abs; v.insert(v.begin(), x);
          }
          post({{"type", "RecordStarted"}, {"trackId", rt->id}, {"path", ""}});
        }
      } else if (ev.type == RtEvent::RecStop && rf) {
        double start = (rf->startT - rf->comp) / sr;
        if (rf->w) {
          rf->w->close();
          post({{"type", "RecordStopped"}, {"trackId", rt->id}, {"path", rf->path}, {"frames", rf->w->framesWritten},
                {"startSeconds", start}, {"take", rf->take}, {"latencyCompensationFrames", rf->comp}});
        } else {
          // MIDI take: pair note on/off
          json notes = json::array(), evs = json::array();
          std::map<int, std::pair<double, int>> on;
          std::shared_ptr<Graph> g;
          { std::lock_guard<std::mutex> l(graphMx); g = cur; }
          auto qn = [&](double t) { return g ? g->tempo.qnAt(t / sr) : t / sr * 2; };
          double q0 = qn(rf->startT);
          auto& msgs = midiTakes[rt];
          const double late = recShiftMidi.load() * sr / 1000;
          auto place = [&](double t) { return t <= rf->startT ? 0 : std::max(0.0, qn(t + late) - q0); };  // what stood when the take opened stays there
          auto put = [&](int key, const std::pair<double, int>& n, double end) {
            const double a = place(n.first), b = std::max(qn(end + late) - q0, late < 0 && a <= 0 ? qn(end) - qn(n.first) : 0.);  // moved to before the take: it opens it
            if (rf->over.erase(key) && b - a < .25) return;  // the tail of the pass before, let go just after the loop went round
            notes.push_back({{"pitch", key & 127}, {"velocity", n.second}, {"startQn", a}, {"lengthQn", std::max(1e-3, b - a)}, {"channel", key >> 8}});
            if (auto it = rf->early.find(key); it != rf->early.end()) { notes.back()["early"] = q0 - qn(it->second); rf->early.erase(it); }  // how long before the downbeat it was played
          };
          std::map<int, bool> foot;
          for (auto& x : msgs) {
            if (x.abs < rf->startAbs || x.abs >= ev.abs) continue;  // belongs to another pass
            double t = x.t; int st = x.b[0], d1 = x.b[1], d2 = x.b[2];
            int type = st & 0xF0, c = st & 15;
            int key = c << 8 | d1;
            if (type == 0xB0 && d1 == 64) foot[c] = d2 >= 64;
            if (type == 0x90 && d2 > 0) on[key] = {t, d2};
            else if (type == 0x80 || type == 0x90) {
              auto it = on.find(key);
              if (it == on.end()) continue;
              put(key, it->second, t);
              on.erase(it);
            } else if (type == 0xB0) evs.push_back({{"kind", "CC"}, {"positionQn", place(t)}, {"channel", c}, {"data1", d1}, {"value", d2}});
            else if (type == 0xE0) evs.push_back({{"kind", "PITCH_BEND"}, {"positionQn", place(t)}, {"channel", c}, {"value", (d2 << 7 | d1) - 8192}});
          }
          const double end = rf->startT + (double)(ev.abs - rf->startAbs);
          for (const auto& [key, n] : on) put(key, n, end);  // still down at the end of the take
          for (const auto& [c, down] : foot) if (down) evs.push_back({{"kind", "CC"}, {"positionQn", qn(end) - q0}, {"channel", c}, {"data1", 64}, {"value", 0}});
          json before = json::array();
          for (const auto& [x, end] : rf->countIn) before.push_back({{"pitch", x.b[1]}, {"velocity", x.b[2]}, {"startQn", qn(x.t) - q0}, {"lengthQn", std::max(1e-3, qn(end) - qn(x.t))}, {"channel", x.b[0] & 15}});
          post({{"type", "MidiRecorded"}, {"trackId", rt->id}, {"startSeconds", rf->startT / sr}, {"startQn", q0}, {"notes", notes}, {"countIn", before}, {"events", evs}, {"take", rf->take}});
          const auto held = msgs.empty() ? std::map<int, MidiRecMsg>() : standing(msgs, ev.abs, rf->gen, [](auto&, auto&) {});
          msgs.erase(std::remove_if(msgs.begin(), msgs.end(), [&](const MidiRecMsg& x) { return x.abs < ev.abs; }), msgs.end());
          for (auto [key, x] : held) { x.early = false; x.over = true; msgs.insert(msgs.begin(), x); }  // the next pass begins with it
        }
        rf.reset();
      }
    }
    if (final) {
      auto& rf = recFiles[rt];
      if (rf && rf->w) rf->w->close();
      rf.reset();
    }
  }
}

}  // namespace sonora
