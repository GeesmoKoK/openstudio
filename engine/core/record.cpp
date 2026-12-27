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

void Engine::Impl::recordDrain(bool final) {
  RtEvent e;
  while (recEvents.pop(e)) recPending[(TrackRT*)e.ptr].push_back(e);
  // recEvents are drained first: every MIDI message pushed before a RecStop/RecStart is visible below.
  // Messages are booked into takes by absolute audio frame (abs), not by drain order.
  MidiRecMsg m;
  while (midiRec.pop(m)) midiTakes[m.rt].push_back(m);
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
          auto& v = midiTakes[rt];  // drop what was played before the take opened (pre-roll, punch gap)
          v.erase(std::remove_if(v.begin(), v.end(), [&](const MidiRecMsg& x) { return x.abs < ev.abs; }), v.end());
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
          for (auto& x : msgs) {
            if (x.abs < rf->startAbs || x.abs >= ev.abs) continue;  // belongs to another pass
            double t = x.t; int st = x.b[0], d1 = x.b[1], d2 = x.b[2];
            int type = st & 0xF0, c = st & 15;
            int key = c << 8 | d1;
            if (type == 0x90 && d2 > 0) on[key] = {t, d2};
            else if (type == 0x80 || type == 0x90) {
              auto it = on.find(key);
              if (it == on.end()) continue;
              double a = qn(it->second.first) - q0, b = qn(t) - q0;
              notes.push_back({{"pitch", d1}, {"velocity", it->second.second}, {"startQn", a}, {"lengthQn", std::max(1e-3, b - a)}, {"channel", c}});
              on.erase(it);
            } else if (type == 0xB0) evs.push_back({{"kind", "CC"}, {"positionQn", qn(t) - q0}, {"channel", c}, {"data1", d1}, {"value", d2}});
            else if (type == 0xE0) evs.push_back({{"kind", "PITCH_BEND"}, {"positionQn", qn(t) - q0}, {"channel", c}, {"value", (d2 << 7 | d1) - 8192}});
          }
          post({{"type", "MidiRecorded"}, {"trackId", rt->id}, {"startSeconds", rf->startT / sr}, {"startQn", q0}, {"notes", notes}, {"events", evs}, {"take", rf->take}});
          msgs.erase(std::remove_if(msgs.begin(), msgs.end(), [&](const MidiRecMsg& x) { return x.abs < ev.abs; }), msgs.end());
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
