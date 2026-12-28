// Engine::Impl: shared by engine.cpp (control/JSON), build.cpp (graph build), process.cpp (audio thread),
// disk.cpp (disk streaming thread), record.cpp (record writer thread), render.cpp (offline bounce).
#pragma once
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include "graph.h"
#include "json.hpp"
#include "sonora/engine_api.h"

namespace sonora {

using json = nlohmann::json;

enum class TState { Stopped, Seeking, CountIn, Rolling };

struct TCmd {
  enum Type { Play, Pause, Stop, Record, Locate, Loop, Punch, Metro, Speed, Shuttle, LatencyTest, Panic, StopAt, Jump, Go } type;
  double a = 0, b = 0;
  int i = 0;
};

struct RtEvent {
  enum Type { XRun, Transport, MidiAct, Latency, AutoWrite, RecStart, RecStop, DiskUnderrun } type;
  void* ptr = nullptr;  // TrackRT*
  int64_t frame = 0;    // capture frame index (rec) / misc
  double t = 0;         // timeline samples
  double v = 0;
  int a = 0, b = 0, c = 0;
  int64_t abs = 0;      // absolute audio frame (rtFrames + offset): orders MIDI vs RecStart/RecStop
};

struct MidiInMsg { uint32_t port; uint32_t trackHash; uint8_t b[3]; uint8_t len; int64_t ts; };
struct MidiOutMsg { uint8_t b[3]; uint8_t len; int64_t tsNanos; int port = -1; uint32_t block = 0; };  // port: of outPorts, or the one of the clock
struct MidiRecMsg { TrackRT* rt; double t; int64_t abs; uint8_t b[3]; bool early = false; uint32_t gen = 0; bool over = false; };  // early: during the count-in; gen: the run it belongs to; over: held since the pass before

uint32_t hashId(const std::string& s);
int64_t nowNanos();

// Listening to a file outside the project. The control thread hands clips over; the audio thread never frees one.
struct Preview {
  struct Clip { std::vector<float> ch[2]; bool loop = false; double beats = 0; };  // beats: its length when it is to keep step with the song
  std::atomic<Clip*> next{nullptr}, done{nullptr};
  std::atomic<float> gain{.8f}, at{-1.f}, seek{-1.f};  // at: how far it is, 0..1; -1 when silent
  Clip* cur = nullptr;  // audio thread
  size_t pos = 0;
  double last = -1;  // where the song was in the block before
  float level = 0, g = .8f;
  ~Preview() { delete next.load(); delete done.load(); delete cur; }
  void give(Clip* c) { delete done.exchange(nullptr); delete next.exchange(c); }  // control thread
  void mix(float* const* out, int nOut, int n, double sr, double qn) {  // qn: where the song is, -1 when it is not playing
    if (!cur && !next.load(std::memory_order_relaxed)) return;
    const float step = (float)(1.0 / (0.005 * sr));  // 5 ms ramps: no clicks when files are switched
    const float to = gain.load(std::memory_order_relaxed);
    float jump = seek.exchange(-1.f, std::memory_order_relaxed);
    if (cur && cur->beats > 0 && qn >= 0 && (last < 0 || qn < last || qn > last + 1)) { const double f = qn / cur->beats; jump = float(f - std::floor(f)); }  // playback began or went elsewhere: into step
    last = qn;
    for (int i = 0; i < n; ++i) {
      const bool leave = next.load(std::memory_order_acquire) != nullptr;
      if (leave && (!cur || level <= 0) && !done.load(std::memory_order_acquire)) {
        done.store(cur, std::memory_order_release);
        cur = next.exchange(nullptr); pos = 0; level = 0;
        if (cur && cur->beats > 0 && qn >= 0) { const double f = qn / cur->beats; pos = size_t((f - std::floor(f)) * double(cur->ch[0].size())); }
      } else if (i == 0 && jump >= 0 && cur && !leave) { pos = size_t(std::min(jump, .9999f) * float(cur->ch[0].size())); level = 0; }
      if (cur && cur->loop && pos >= cur->ch[0].size()) pos = 0;
      if (!cur || pos >= cur->ch[0].size()) { level = 0; continue; }
      level = std::clamp(level + (leave ? -step : step), 0.f, 1.f);
      g += (to - g) * .002f;
      for (int c = 0; c < std::min(nOut, 2); ++c) if (out[c]) out[c][i] += cur->ch[c][pos] * level * g;
      ++pos;
    }
    at.store(cur && pos < cur->ch[0].size() ? float(double(pos) / double(cur->ch[0].size())) : -1.f, std::memory_order_relaxed);
  }
};

struct LocateInfo {  // audio -> disk; seq is odd while it is being written
  std::atomic<uint32_t> seq{0};
  std::atomic<int64_t> pos{0}, roll{0};  // at roll index `roll` the timeline is at `pos`
  std::atomic<bool> jumpOn{false}, jumpRepeat{false};
  std::atomic<int64_t> jumpAt{0}, jumpTo{0};
  std::atomic<uint32_t> plan{0};          // grows when the jump changes on the way: what was read from planFrom on is read again
  std::atomic<int64_t> planFrom{0};
  std::atomic<int> dir{1};
  std::atomic<bool> loopOn{false};
  std::atomic<int64_t> loopS{0}, loopE{0};
  std::atomic<uint32_t> gen{1};
};

struct SourceInfo { int sr = 0, ch = 0; int64_t frames = 0; bool ok = false; };

class DriverAdapter;

struct Engine::Impl {
  Engine* self = nullptr;
  double sr = 48000;
  int maxBlock = 1024, nIn = 2, nOut = 2;
  bool offline = false;
  bool prepared = false;

  // ---- model (control thread) ----
  std::mutex ctlMx;  // serialises control API calls
  json project;
  std::string root;  // project root for relative media paths
  std::mutex recCfgMx;  // recordDir/Bits/Format: written by control, read by the record thread
  std::string recordDir = "/tmp";
  int recordBits = 24;
  std::string recordFormat = "wav";
  json routing;
  std::map<std::string, std::string> monitorOverride;
  std::map<std::string, std::shared_ptr<TrackRT>> tracks;
  std::vector<std::shared_ptr<TrackRT>> graveyardRt;
  std::map<std::string, std::shared_ptr<FxRT>> fxs;
  std::map<std::string, std::shared_ptr<SendRT>> sends;
  std::map<std::string, SourceInfo> sourceCache;
  std::map<std::string, std::vector<float>> clickCache;
  uint64_t graphVersion = 0;

  // ---- graph handoff ----
  std::shared_ptr<Graph> cur;                  // latest built (control + disk)
  std::vector<std::shared_ptr<Graph>> live;    // possibly referenced by audio thread
  std::atomic<Graph*> pending{nullptr};
  Graph* rtGraph = nullptr;                    // audio thread
  SpscRing<Graph*> retired{64};
  std::mutex graphMx;                          // cur access between control and disk thread (never RT)

  // ---- transport (audio thread state) ----
  MpscRing<TCmd> cmds{1024};   // pushed from UI/Ktor/JNI threads
  int64_t rtFrames = 0;        // frames processed by the audio thread (absolute clock for record events)
  TState tstate = TState::Stopped;
  double rollIdx = 0;          // fractional roll index since locate
  int64_t pos0 = 0;            // locate position (timeline samples)
  int64_t posB = 0, rollB = 0; // where the timeline was when the plan last changed: at roll index rollB
  // A jump that is known beforehand: on reaching `at` the song goes on at `to`, to the sample and without a gap
  struct Jump { bool on = false, repeat = false; int64_t at = 0, to = 0; };
  Jump jump, late, waiting;    // late: too near to be read ahead, done as a move; waiting: asked for while another is about to happen
  bool isWaiting = false;
  uint32_t plan = 0;
  int64_t softTo = -1;         // a move that fades out what sounds first
  bool softIn = false;
  int dir = 1;
  double speed = 1, varispeed = 1;
  uint32_t gen = 1;
  int64_t playStart = 0;       // position to return to on stop
  double position = 0;         // current timeline sample position
  bool recording = false, recordArmed = false;
  bool metronome = false;
  int countInBars = 0;
  double countInPos = 0, countInEnd = 0;  // virtual timeline (samples) during count-in
  int64_t recStartPos = 0;     // with pre-roll: record gate opens here
  int seekWait = 0;
  bool loopOn = false, punchOn = false;
  int64_t loopS = 0, loopE = 0, punchS = 0, punchE = 0;
  bool loopOverride = false, punchOverride = false;
  int64_t stopAtE = -1;        // auto-stop frame when not looping (-1 = off), ReaSet "stop at end of loop"
  int latState = 0; int64_t latCount = 0;
  bool panicPending = false, panicAll = false;  // all: also a pedal a player holds
  float clickFreq = 1000, clickAmp = 0;
  int64_t clickT = -2; bool clickIsAccent = false;
  bool countInPending = false;
  double lastBeatQn = -1e9;
  DelayLine clickPdc;
  // MIDI clock
  std::atomic<bool> tapeMonitor{false};  // an audio track is silent while its input is heard
  std::atomic<bool> chase{true};  // notes that began earlier sound when playback starts in them
  std::atomic<int> recShift{0};        // frames recorded audio is moved by, and ms for MIDI: what a device does not report
  std::atomic<double> recShiftMidi{0};
  std::atomic<bool> clockOut{false}, mtcOut{false};
  std::atomic<int> mtcFps{25};
  double lastClockQn = -1e9, clockPos = -1e18; int mtcQf = 0; int64_t mtcFrame = 0;  // clockPos: timeline position sent up to
  bool wasRolling = false; std::atomic<bool> clocked{false};  // clocked: a start was sent and no stop yet

  // published (any thread)
  std::atomic<double> pubSr{48000};
  std::atomic<int> pubMaxBlock{1024};
  std::atomic<double> pubPos{0};
  std::atomic<int> pubState{0};
  std::atomic<bool> pubRecording{false}, pubLooping{false}, pubMetro{false}, pubCountIn{false};
  std::atomic<int> pubCountBeats{0};  // beats left of the count-in, the one that sounds included
  std::atomic<uint32_t> xruns{0}, diskUnderruns{0};
  std::atomic<float> cpuLoad{0}, diskLoad{0};
  std::atomic<uint32_t> primedGen{0};
  LocateInfo li;

  // RT scratch
  std::vector<double> posArr;
  std::vector<uint8_t> recGate;
  std::vector<float> scratch, scratch2, clickBuf, wetBuf;
  float* sp[kMaxCh];
  float* sp2[kMaxCh];
  float* wp[kMaxCh];
  std::vector<uint8_t> listenOn;
  std::vector<float> vcaGain;
  std::vector<MidiInMsg> blockMidi;
  int blockMidiN = 0;
  std::vector<MidiEvent> fxMidiTmp;

  // ---- events ----
  SpscRing<RtEvent> rtEvents{8192};
  MpscRing<MidiInMsg> midiIn{4096};  // pushed by sendMidi (control) and onMidiInput (MIDI thread)
  SpscRing<MidiOutMsg> midiOut{8192};
  std::multimap<std::pair<uint32_t, int64_t>, MidiOutMsg> dueOut;  // drvMx: taken from the ring, waiting for their time; blocks keep their order, whenever they were asked for
  std::mutex portMx;                          // a leaf: guards outPorts, which only grows
  std::vector<std::string> outPorts;          // ports that tracks play to
  uint32_t outBusy = 0;                       // those that have been played to since they were last silenced (audio thread)
  uint32_t outBlock = 0;                      // counts them (audio thread)
  int64_t outNs = 0;                          // when the first frame of this block is heard (audio thread)
  int outPort(const std::string& id);
  void sendOut(int port, int frame, uint8_t st, uint8_t d1, uint8_t d2);
  void silenceOut(int port);                  // lets go of keys and pedals
  void letGoOutside(TrackRT& rt);             // of what this track holds there
  static bool mutedAt(Graph& g, int k, double pos, bool rolling);  // by its switch, its lane, a VCA or what it plays through
  void midiToOutside(Graph& g, Node& nd, int k, const MidiEvent* ev, int count);
  void flushMidiOut(int64_t upTo);            // drvMx held: sends what is due
  SpscRing<MidiRecMsg> midiRec{16384};
  std::mutex evMx;
  std::vector<json> events;
  void post(json e) { std::lock_guard<std::mutex> l(evMx); events.push_back(std::move(e)); }
  // automation write accumulation (control side)
  std::map<std::string, json> autoWrites;

  // ---- threads ----
  std::atomic<bool> quit{false};
  std::thread diskThread, recThread;
  std::atomic<uint64_t> diskSeenVersion{0};
  uint32_t diskPlan = 0, diskGen = 0;     // disk thread
  int64_t diskFrom = INT64_MAX;           // tracks not gone over yet are read again from here
  std::map<std::string, struct ClipState*> clipStates;  // disk thread only
  void diskLoop();
  void freeClipStates();
  void diskFill(Graph& g, bool sync);
  void recordLoop();
  void recordDrain(bool final);
  struct RecFile {
    std::unique_ptr<AudioWriter> w;
    std::string path;
    double startT = 0;  // timeline samples (uncompensated)
    int comp = 0;       // latency compensation frames
    int take = 0;
    uint32_t gen = 0;      // MIDI: the run it belongs to
    int64_t startAbs = 0;  // MIDI: absolute audio frame of RecStart
    std::set<int> over;                                    // MIDI: keys down since the pass before
    std::map<int, double> early;                           // MIDI: keys down since the count-in, and when they went down
    std::vector<std::pair<MidiRecMsg, double>> countIn;    // MIDI: notes played and released during it
  };
  std::map<TrackRT*, std::unique_ptr<RecFile>> recFiles;   // record thread
  std::map<TrackRT*, std::deque<RtEvent>> recPending;      // record thread
  std::map<TrackRT*, int64_t> recRead;                     // record thread
  SpscRing<RtEvent> recEvents{4096};
  std::map<TrackRT*, std::vector<MidiRecMsg>> midiTakes;   // record thread
  std::atomic<bool> recBusy{false};

  // ---- devices ----
  // drvMx guards driver/adapter/midiDrv/midiClockPort/inDev/outDev/lastError. Lock order: drvMx -> ctlMx.
  // Threads joined while it is held (disk, record) only ever try_lock it.
  std::mutex drvMx;
  std::unique_ptr<IAudioDriver> driver;
  std::unique_ptr<DriverAdapter> adapter;
  std::unique_ptr<IMidiDriver> midiDrv;
  std::string midiClockPort;
  std::string inDev, outDev, lastError;
  std::string drvName, lastCfg;  // driver chosen by the last start(); its config text (transport auto-restart)
  bool startTried = false;       // start() was used: a live engine whose transport needs a running stream
  bool ensureStream(const char* what);  // no locks held by the caller
  std::atomic<int> inLat{0}, outLat{0};
  // hardware I/O helpers (audio thread writes, control reads): per-channel input peak since the last read, test tone
  std::atomic<float> hwInPeak[kMaxCh];
  std::atomic<int> hwInCh{0};
  std::atomic<bool> testTone{false};
  std::atomic<bool> profile{false};   // measure the time each effect takes
  std::atomic<bool> mono{false};      // the main output is heard summed
  std::atomic<bool> preMeter{false};  // meters read before the fader, pan and mute
  double tonePhase = 0;  // audio thread only
  void hwIo(const float* const* in, int nIn, float* const* out, int nOut, int n);
  // MIDI learn / NRPN (MIDI callback thread)
  std::mutex learnMx;
  Preview preview;
  std::string learnPath;
  std::map<int, std::string> ccMap;   // (ch<<8|cc) -> param path
  int nrpnMsb[16], nrpnLsb[16], nrpnVal[16];

  // ---- methods ----
  void initRt();
  void startThreads();
  void stopThreads();
  bool rebuild(std::string* err);
  std::shared_ptr<Graph> build(std::string* err);
  void publish(std::shared_ptr<Graph> g);
  void reclaim();
  void process(const float* const* in, int nIn, float* const* out, int nOut, int n);
  void handleCmd(const TCmd& c);
  void locate(int64_t pos, int direction);
  void setJump(const Jump& j);
  void publishPlan();
  void processNode(Graph& g, int idx, const float* const* in, int nIn, int n, bool rolling);
  int liveSource(const Graph& g, int k) const;
  void sourceBlock(Graph& g, const Node& nd, float** to, int n);
  void runFxRange(Graph& g, Node& nd, int pos, int n, TransportInfo& ti, MidiBuf& mi, MidiBuf& mo);
  void doSends(Graph& g, Node& nd, int point, int n);
  void writeAutos(Node& nd, bool rolling);
  void metronomeBlock(Graph& g, int n);
  void midiClockBlock(Graph& g, int n);
  void recordBlock(Graph& g, const float* const* in, int nIn, int n);
  bool applyParam(const std::string& path, double v, bool updateModel);
  json* findTrackJson(const std::string& id);
  json* findClipJson(const std::string& clipId, json** trackOut = nullptr);
  std::string resolvePath(const std::string& p) const;
  SourceInfo sourceInfo(const std::string& path);
  json pollJson();
  std::string renderImpl(const json& req, std::function<void(double)> progress);
  void onMidiInput(const std::string& port, const uint8_t* d, size_t n, int64_t ts);
};

}  // namespace sonora
