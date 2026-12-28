// Internal engine data: persistent runtime objects (survive graph rebuilds, keyed by model ids) and the
// immutable render Graph snapshot built on the control thread and swapped atomically into the audio thread.
#pragma once
#include <map>
#include <set>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "audio_file.h"
#include "dsp_util.h"
#include "meter.h"
#include "rt.h"
#include "sonora/processor.h"
#include "sonora/timestretch.h"
#include "tempo_map.h"

namespace sonora {

constexpr int kMaxCh = 64;
constexpr int kMidiCap = 1024;

enum class Kind { Audio, Midi, Instrument, Bus, Vca, Master, Monitor };
enum class AutoMode { Off, Read, Write, Touch, Latch, Trim };
enum class SoloMode { InPlace, Afl, Pfl };
enum class MonMode { Auto, On, Off };

// ---------------- disk playback ring (per track) ----------------
// Frames indexed by "roll index" i since the last locate (generation). Writer = disk thread, reader = audio thread.
struct PlayRing {
  int nch = 0;
  int64_t cap = 0, mask = 0;
  std::vector<float> buf;  // planar: ch * cap
  std::atomic<int64_t> w{0}, r{0}, base{0};  // valid frames: [base, w)
  std::atomic<uint32_t> rGen{0};            // generation of r (audio thread)
  std::atomic<uint32_t> gen{0xffffffff};
  void init(int ch, int64_t frames) {
    int64_t c = 1;
    while (c < frames) c <<= 1;
    nch = ch; cap = c; mask = c - 1;
    buf.assign((size_t)ch * c, 0.f);
  }
  float* ch(int c) { return buf.data() + (size_t)c * cap; }
};

// ---------------- persistent runtime objects ----------------
struct TouchRT {  // one parameter the user has handled; outlives graph rebuilds
  std::string track, target;
  std::atomic<bool> touching{false};
  bool latched = false;  // audio thread: handled since playback started
};

struct TrackRT {
  std::string id;
  int nch = 2;
  AtomicF volume{1}, pan{0}, panR{0}, width{1}, trim{1};
  std::atomic<bool> mute{false}, solo{false}, soloSafe{false}, recArm{false}, phaseInvert{false};
  std::atomic<int> phaseMask{0}, monitor{0}, soloMode{0};
  std::map<std::string, std::unique_ptr<TouchRT>> touch;  // by target; control thread only, the graph keeps pointers
  Smoother gainSm, panSm, panRSm, widthSm, muteSm;
  float route0 = 1, route1 = 1;   // gain of what it sends on over this block; 0 while it only keys a sidechain (audio thread)
  float pre0 = 1, pre1 = 1;       // the same for its sends before the fader, which the fader cannot silence
  uint8_t wasHeard = 1;
  Meter meter;
  PlayRing ring;
  SpscAudioRing capture;     // record capture (audio thread -> record thread)
  std::vector<float> preRec; // pre-record circular buffer (interleaved), audio thread only
  int64_t preRecPos = 0, preRecFill = 0;
  int64_t capturePushed = 0; // frames pushed to capture (audio thread)
  bool recActive = false;    // audio thread
  double lastRecPos = -1;    // audio thread: last captured timeline position (loop wrap on a block boundary)
  uint64_t activeNotes[16][2] = {};  // note-on bitmap per channel (audio thread)
  uint64_t clipNotes[16][2] = {};    // those started by a part, before transposing (audio thread)
  uint16_t pedal = 0, livePedal = 0, clipPedal = 0;  // channels whose sustain pedal is down: by a part and by a player, as sent, and by a part before remapping (audio thread)
  uint64_t liveKeys[16][2] = {};     // keys a player holds, as played (audio thread)
  uint32_t liveFrom = 0;             // the input it listens to, 0 for none (audio thread)
  uint32_t armedIn = 0;              // the run it was last armed in (audio thread)
  float tape = 1;                    // level of its events while the input is monitored tape style (audio thread)
  uint16_t sent[16][128] = {};       // key and channel a held key was sent as, plus one: its release goes there too, whatever the transposition is by then (audio thread)
  double midiT = -1e18;              // where its parts were played up to, across graphs, and in which run (audio thread)
  uint32_t midiGen = 0;
  int midiOut = -1;                  // port and channel its notes went to last (audio thread)
  uint64_t outKeys[16][2] = {};      // keys and pedals held there, by channel as sent (audio thread)
  uint16_t outPedal = 0;
};

struct FxRT {
  std::string id, pluginId;
  std::unique_ptr<Processor> proc;
  bool isInstrument = false;
  std::atomic<bool> bypass{false};
  AtomicF wet{1};
  std::atomic<float> load{0};  // share of the block it takes, smoothed; only while profiling
  std::map<int, std::string> sounds;  // files it has been given (control thread)
  std::set<int> silent;               // those it could not read
  std::string appliedState;  // last applied stateBase64 (control thread)
};

struct SendRT {
  std::string id;
  AtomicF level{1}, pan{0};
  std::atomic<bool> mute{false};
};

// ---------------- graph snapshot ----------------
struct DelayLine {  // fixed delay, multichannel, graph-owned
  int nch = 0, delay = 0, pos = 0, len = 0;
  std::vector<float> buf;
  void init(int ch, int d, int maxBlock) { nch = ch; delay = d; len = d + maxBlock + 1; buf.assign((size_t)ch * len, 0.f); pos = 0; }
  // process in place
  void process(float* const* x, int n) {
    if (delay <= 0) return;
    for (int c = 0; c < nch; ++c) {
      float* b = buf.data() + (size_t)c * len;
      int p = pos;
      for (int i = 0; i < n; ++i) {
        b[p] = x[c][i];
        int rp = p - delay; if (rp < 0) rp += len;
        x[c][i] = b[rp];
        if (++p >= len) p = 0;
      }
    }
    pos = (pos + n) % len;
  }
};

struct AutoTarget {          // automation envelope bound to a parameter
  enum Type { Volume, Pan, PanR, Width, Trim, Mute, SendLevel, SendPan, SendMute, FxParam, FxBypass, FxWet } type;
  int index = -1;            // send / fx index within the track
  int paramId = 0;
  TouchRT* touch = nullptr;
  bool implicit = false;     // no lane yet: follows the control, and writes only once it is handled
  AutoMode mode = AutoMode::Read;
  Envelope env;              // t in timeline samples
  std::string target;        // model target string (for write events)
  size_t hint = 0;           // audio-thread cursor
  double lastWriteT = -1e18; // write thinning
};

struct FxNode {
  FxRT* rt = nullptr;
  int position = 2;          // 0 INPUT, 1 PRE_FADER, 2 POST_FADER
  int latency = 0;
  int sidechainSrc = -1;     // node index
  float wetInit = 1;
};

struct SendNode {
  SendRT* rt = nullptr;
  int target = -1;           // node index, -1 = hardware
  int point = 2;             // 0 PRE_FX, 1 PRE_FADER, 2 POST_FADER
  bool sidechain = false, phase = false, audio = true, midi = false;
  bool followPan = false;    // panned like the channel, wherever it is tapped
  int srcStart = 0, srcCount = -1, dstStart = 0, hwStart = 0;
  int midiSrcCh = 0, midiDstCh = 0;
  DelayLine pdc;
};

struct AudioClip {           // used by the disk thread
  std::string id, sourcePath;
  int64_t start = 0, len = 0;     // timeline samples
  double srcOffset = 0;           // source frames (at source rate)
  double rate = 1;                // source frames per output frame (playRate * srcSR/projSR)
  double playRate = 1, pitch = 0;
  bool preservePitch = false, reverse = false, loop = false, phase = false;
  int channelMode = 0;            // NORMAL, MONO_DOWNMIX, LEFT, RIGHT, SWAP
  int64_t srcFrames = 0;          // source length
  int64_t fadeIn = 0, fadeOut = 0;
  int fadeInShape = 0, fadeOutShape = 0;
  float fadeInPow = 1, fadeOutPow = 1;  // bends the shape: gain^pow
  float gain = 1, pan = 0;
  Envelope gainEnv;               // t = samples from clip start
  std::string stretchAlgo;
  int64_t envOffset = 0, envLen = 0;  // piece of a bent clip: fades and gainEnv span the whole clip (envLen 0 = not split)
};

struct MidiEv { int64_t t; uint8_t st, d1, d2; };

struct Node {
  std::string id, name;
  Kind kind = Kind::Audio;
  bool off = false;               // disabled: silent, without plug-ins
  TrackRT* rt = nullptr;
  int nch = 2;                    // processing channels
  int outCh = 2;
  int outTarget = -1;             // node index; -1 none; -2 hardware
  int hwOutStart = 0;
  int inKind = 0;                 // 0 none, 1 audio hw, 2 midi dev, 3 midi all, 4 track
  int hwInStart = 0, hwInCount = 0;
  int srcNode = -1;               // inKind 4: the channel that is recorded and monitored
  DelayLine srcPdc;
  std::string midiDev;
  int midiInCh = 0;               // 0 = all
  int midiOut = -1, midiOutCh = 0;  // external instrument: index in outPorts; channel, 0 = as played
  int midiChannelMask = 0;
  int midiTranspose = 0, midiVelocity = 0, midiRemapCh = -1;  // extra.* fields
  bool mpe = false;
  bool cue = false;               // a headphone mix: solo leaves it alone
  int recMode = 0;                // model RecMode ordinal
  int panMode = 0;                // model PanMode: BALANCE, STEREO, DUAL, BINAURAL, MONO
  std::vector<FxNode> fx;
  std::vector<SendNode> sends;
  std::vector<int> vcas;          // node indices of VCA masters
  std::vector<AutoTarget> autos;
  std::vector<AudioClip> clips;
  std::vector<MidiEv> midi;       // sorted timeline events (clip playback)
  std::vector<uint64_t> anc, desc;  // bitsets over nodes (solo propagation)
  // PDC
  int ownLatency = 0, inLatency = 0, outLatency = 0, preFaderLatency = 0;
  DelayLine ownPdc;               // delays own content (clips / hw input) by inLatency
  DelayLine outPdc;               // hw-direct outputs aligned to master
  int64_t playbackOffset = 0;
  // buffers (graph-owned)
  std::vector<float> inBuf, buf, scBuf, tapBuf;
  float* in[kMaxCh];
  float* b[kMaxCh];
  float* sc[kMaxCh];
  float* tap[kMaxCh];
  std::vector<MidiEvent> midiA, midiB, midiIn;  // processing buffers
  int midiInN = 0;
  size_t midiCursor = 0;
  double midiNextT = -1e18;
  bool hasSidechain = false;
};

struct Graph {
  double sr = 48000;
  int maxBlock = 1024;
  std::vector<Node> nodes;  // topological order, master last
  int master = -1, monitor = -1;
  TempoMap tempo;
  PanLaw panLaw = PanLaw::ConstPower3dB;
  bool loopOn = false, punchOn = false;
  int64_t loopS = 0, loopE = 0, punchS = 0, punchE = 0;
  // metronome
  float clickGain = 0.5f, accentGain = 1.f;
  bool clickRecordOnly = false, clickCountInOnly = false;
  int countInBars = 0;
  double preRoll = 0;
  int preRollBars = 0;
  std::vector<float> clickSample, accentSample;
  // routing to hardware outs: (node, srcCh, hwCh)
  struct OutMap { int node, srcCh, hwCh; };
  std::vector<OutMap> outMaps;
  int masterLatency = 0;
  int64_t preRecordFrames = 0;
  std::vector<float> listen[2];
  std::vector<uint8_t> audible;    // per node: 0 no, 1 yes, 2 only as the key of something heard (audio thread scratch, sized at build)
  float soloDim = 0;               // gain of what is not soloed; 0 mutes it
  std::vector<uint64_t> soloSet;   // bitset over nodes (audio thread scratch)
  std::vector<std::shared_ptr<void>> keep;  // keeps persistent objects alive while graph lives
  uint64_t version = 0;
};

}  // namespace sonora
