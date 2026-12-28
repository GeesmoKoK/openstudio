// Disk streaming thread: renders each audio track's clips (decode, offset, playrate/stretch, reverse, loop,
// fades, crossfades, clip gain envelope, take pan/channel mode) in transport order into the track's PlayRing.
// The audio thread only copies/interpolates from the ring. Offline mode calls diskFill(sync=true) inline.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "engine_impl.h"

namespace sonora {

// ---------------- fallback varispeed stretcher (pitch follows rate) ----------------
namespace {
class VarispeedStretcher : public TimeStretcher {  // linear-interp resampler; pitch follows rate
 public:
  void prepare(double, int nch, int) override { fifo_.assign(nch, {}); reset(); }
  void setRatio(double timeRatio, double) override { step_ = 1.0 / std::max(1e-3, timeRatio); }
  int inputRequired(int out) const override {
    int64_t needEnd = (int64_t)std::floor(pos_ + (out - 1) * step_) + 2;
    return (int)std::max<int64_t>(0, needEnd - (int64_t)(fifo_.empty() ? 0 : fifo_[0].size()));
  }
  void process(const float* const* in, int nIn, float* const* out, int nOut) override {
    for (size_t c = 0; c < fifo_.size(); ++c) fifo_[c].insert(fifo_[c].end(), in[c], in[c] + nIn);
    for (int i = 0; i < nOut; ++i) {
      double p = pos_ + i * step_;
      size_t a = (size_t)p;
      float f = (float)(p - a);
      for (size_t c = 0; c < fifo_.size(); ++c) {
        auto& q = fifo_[c];
        float x0 = a < q.size() ? q[a] : 0.f, x1 = a + 1 < q.size() ? q[a + 1] : x0;
        out[c][i] = x0 + (x1 - x0) * f;
      }
    }
    pos_ += nOut * step_;
    size_t drop = (size_t)pos_;
    for (auto& q : fifo_) q.erase(q.begin(), q.begin() + std::min(drop, q.size()));
    pos_ -= drop;
  }
  void reset() override { pos_ = 0; for (auto& q : fifo_) q.clear(); }

 private:
  double step_ = 1, pos_ = 0;
  std::vector<std::vector<float>> fifo_;
};
}  // namespace

std::unique_ptr<TimeStretcher> makeVarispeedStretcher() { return std::make_unique<VarispeedStretcher>(); }

struct ClipState {
  std::unique_ptr<AudioDecoder> dec;
  std::string path;
  int ch = 0;
  std::vector<float> win;
  int64_t winStart = -1, winLen = 0;
  std::unique_ptr<TimeStretcher> ts;
  int64_t nextU = INT64_MIN;
  std::string algo;
  double srcCursor = 0;
  std::vector<std::vector<float>> tin, tout;
  std::vector<const float*> ip;
  std::vector<float*> op;
  uint64_t touched = 0;

  float frame(int64_t f, int c) {
    if (!dec || f < 0 || (dec->frames >= 0 && f >= dec->frames)) return 0.f;
    if (f < winStart || f >= winStart + winLen) {
      const int64_t W = 1 << 15;
      int64_t start = f < winStart ? std::max<int64_t>(0, f - W + 256) : std::max<int64_t>(0, f - 64);
      win.resize((size_t)W * ch);
      dec->seek(start);
      winLen = (int64_t)dec->read(win.data(), (size_t)W);
      winStart = start;
      if (f >= winStart + winLen) return 0.f;
    }
    return win[(size_t)((f - winStart) * ch + c)];
  }
  float interp(double s, int c) {  // cubic Hermite
    int64_t i = (int64_t)std::floor(s);
    double t = s - i;
    if (t < 1e-9) return frame(i, c);
    float y0 = frame(i - 1, c), y1 = frame(i, c), y2 = frame(i + 1, c), y3 = frame(i + 2, c);
    double a = -0.5 * y0 + 1.5 * y1 - 1.5 * y2 + 0.5 * y3, b = y0 - 2.5 * y1 + 2 * y2 - 0.5 * y3, cc = -0.5 * y0 + 0.5 * y2;
    return (float)(((a * t + b) * t + cc) * t + y1);
  }
};

static double srcPosOf(const AudioClip& c, int64_t u) {
  double x = c.reverse ? (double)(c.len - 1 - u) * c.rate : (double)u * c.rate;
  double s = c.srcOffset + x;
  if (c.loop && c.srcFrames > 0) { s = std::fmod(s, (double)c.srcFrames); if (s < 0) s += c.srcFrames; }
  return s;
}

static inline float bent(float g, float p) { return p == 1.f ? g : std::pow(g, p); }
static float clipGainAt(const AudioClip& c, int64_t u, size_t& hint) {
  float g = c.gain;
  const int64_t len = c.envLen ? c.envLen : c.len;
  u += c.envOffset;
  if (c.fadeIn > 0 && u < c.fadeIn) g *= bent(fadeCurve(c.fadeInShape, (double)u / c.fadeIn), c.fadeInPow);
  if (c.fadeOut > 0 && u >= len - c.fadeOut) g *= bent(fadeCurve(c.fadeOutShape, (double)(len - u) / c.fadeOut), c.fadeOutPow);
  if (!c.gainEnv.empty()) g *= (float)c.gainEnv.valueAt((double)u, hint);
  if (c.phase) g = -g;
  return g;
}

// mixes clip into out[0..nch) for timeline positions t0 + dir*k, k in [0,n)
static void renderClip(const AudioClip& c, ClipState& st, int64_t t0, int dir, int n, float* const* out, int nch, double sr) {
  int sc = st.ch;
  if (!sc) return;
  bool stretch = dir > 0 && (std::fabs(c.pitch) > 1e-6 || (c.preservePitch && std::fabs(c.playRate - 1) > 1e-6));
  size_t hint = 0;
  float panL = c.pan > 0 ? 1 - c.pan : 1.f, panR = c.pan < 0 ? 1 + c.pan : 1.f;
  float v[kMaxCh];
  auto emit = [&](int k, const float* sv) {
    int64_t u = t0 + dir * k - c.start;
    float g = clipGainAt(c, u, hint);
    for (int o = 0; o < nch; ++o) {
      float x;
      switch (c.channelMode) {
        case 1: { x = 0; for (int s2 = 0; s2 < sc; ++s2) x += sv[s2]; x /= sc; break; }
        case 2: x = sv[0]; break;
        case 3: x = sv[std::min(1, sc - 1)]; break;
        case 4: x = sv[std::min(o ^ 1, sc - 1)]; break;
        default: x = sv[std::min(o, sc - 1)]; break;
      }
      float pg = nch >= 2 ? (o == 0 ? panL : o == 1 ? panR : 1.f) : 1.f;
      out[o][k] += x * g * pg;
    }
  };
  if (!stretch) {
    for (int k = 0; k < n; ++k) {
      int64_t u = t0 + dir * k - c.start;
      if (u < 0 || u >= c.len) continue;
      double s = srcPosOf(c, u);
      if (!c.loop && (s < 0 || s >= c.srcFrames + 1)) continue;
      for (int s2 = 0; s2 < sc && s2 < kMaxCh; ++s2) v[s2] = st.interp(s, s2);
      emit(k, v);
    }
    return;
  }
  // stretch path: contiguous runs inside the clip
  int k = 0;
  while (k < n) {
    int64_t u = t0 + k - c.start;
    if (u < 0) { k += (int)std::min<int64_t>(-u, n - k); continue; }
    if (u >= c.len) break;
    int m = (int)std::min<int64_t>(n - k, c.len - u);
    if (!st.ts || st.algo != c.stretchAlgo) {
      st.algo = c.stretchAlgo;
      st.ts = c.stretchAlgo == "REPITCH" ? nullptr : TimeStretcherRegistry::create(c.stretchAlgo == "DEFAULT" ? "" : c.stretchAlgo);
      if (!st.ts) st.ts = makeVarispeedStretcher();
      st.ts->prepare(sr, sc, 4096);
      st.nextU = INT64_MIN;
    }
    // the stretcher counts source frames: its time ratio includes the sample rate of the file, and its pitch undoes it
    st.ts->setRatio(1.0 / c.rate, c.pitch + 12.0 * std::log2(c.preservePitch ? c.rate / c.playRate : c.rate));
    auto feed = [&](int need) {
      if ((int)st.tin.size() != sc) st.tin.assign(sc, {});
      st.ip.resize(sc);
      const int64_t base = (int64_t)std::floor(st.srcCursor), last = std::llround(c.srcOffset + (double)(c.len - 1) * c.rate);
      for (int s2 = 0; s2 < sc; ++s2) { st.tin[s2].resize(need); st.ip[s2] = st.tin[s2].data(); }
      for (int i = 0; i < need; ++i) {
        int64_t f = c.reverse ? last - base - i : base + i;
        if (c.loop && c.srcFrames > 0) { f %= c.srcFrames; if (f < 0) f += c.srcFrames; }
        for (int s2 = 0; s2 < sc; ++s2) st.tin[s2][i] = st.frame(f, s2);
      }
      st.srcCursor += need;
    };
    auto pull = [&](int q) {
      const int need = st.ts->inputRequired(q);
      feed(need);
      if ((int)st.tout.size() != sc) st.tout.assign(sc, {});
      st.op.resize(sc);
      for (int s2 = 0; s2 < sc; ++s2) { st.tout[s2].resize(q); st.op[s2] = st.tout[s2].data(); }
      st.ts->process(st.ip.data(), need, st.op.data(), q);
    };
    if (u != st.nextU) {  // discontinuity: start again, lined up with this very sample
      st.ts->reset();
      const auto l = st.ts->lead();
      st.srcCursor = std::floor((c.reverse ? 0. : (double)c.srcOffset) + u * c.rate - l.before + .5);
      if (l.ahead > 0) { feed(l.ahead); st.ts->prime(st.ip.data(), l.ahead); }
      for (int left = l.skip; left > 0;) { const int q = std::min(left, 4096); pull(q); left -= q; }
    }
    pull(m);
    for (int i = 0; i < m; ++i) {
      for (int s2 = 0; s2 < sc && s2 < kMaxCh; ++s2) v[s2] = st.tout[s2][i];
      emit(k + i, v);
    }
    st.nextU = u + m;
    k += m;
  }
}

void Engine::Impl::diskFill(Graph& g, bool sync) {
  uint32_t lgen, lplan, seq;
  int64_t lpos, lroll, lS, lE, jAt, jTo, from;
  int ldir;
  bool lLoop, jOn, jRepeat;
  do {
    seq = li.seq.load();
    lgen = li.gen.load(); lplan = li.plan.load(); from = li.planFrom.load();
    lpos = li.pos.load(); lroll = li.roll.load(); ldir = li.dir.load();
    lLoop = li.loopOn.load(); lS = li.loopS.load(); lE = li.loopE.load();
    jOn = li.jumpOn.load(); jRepeat = li.jumpRepeat.load(); jAt = li.jumpAt.load(); jTo = li.jumpTo.load();
  } while ((seq & 1) || seq != li.seq.load());
  lLoop = lLoop && ldir > 0 && lE > lS && lpos < lE;
  jOn = jOn && ldir > 0 && !lLoop && !li.loopOn.load() && lpos < jAt;
  // where index i is, and how many frames from there on are in one piece
  auto mapP = [&](int64_t i, int64_t* run) -> int64_t {
    int64_t p = lpos + ldir * (i - lroll);
    *run = INT64_MAX;
    if (lLoop) { if (p >= lE) p = lS + (p - lE) % (lE - lS); *run = lE - p; }
    else if (jOn) {
      if (p < jAt) *run = jAt - p;
      else if (jRepeat && jTo < jAt) { p = jTo + (p - jAt) % (jAt - jTo); *run = jAt - p; }
      else p = jTo + (p - jAt);
    }
    return p;
  };
  if (diskGen != lgen) diskFrom = INT64_MAX;
  else if (diskPlan != lplan) diskFrom = std::min(diskFrom, from);
  diskGen = lgen; diskPlan = lplan;
  const bool replan = diskFrom != INT64_MAX;
  bool newVersion = diskSeenVersion.load() != g.version;
  static thread_local uint64_t tick = 0;
  ++tick;
  bool allPrimed = true;
  const int chunk = 4096;
  std::vector<float> tmp;
  std::vector<float*> tp(kMaxCh);
  auto stale = [&] { return !sync && li.seq.load() != seq; };  // it goes on elsewhere now
  // A little of every track first: a move is heard as soon as all have some
  const int64_t steps[] = {int64_t(.25 * sr), int64_t(1. * sr), INT64_MAX};
  for (int step = 0; step < (sync ? 1 : 3); ++step) {
  for (auto& nd : g.nodes) {
    if (nd.clips.empty()) continue;
    if (stale()) return;
    PlayRing& R = nd.rt->ring;
    int nch = R.nch;
    int64_t r = R.rGen.load(std::memory_order_acquire) == lgen ? R.r.load(std::memory_order_acquire) : 0;
    if (step) ;
    else if (R.gen.load(std::memory_order_relaxed) != lgen) {
      int64_t start = r > 0 ? r + 2048 : 0;
      R.base.store(start); R.w.store(start);
      R.gen.store(lgen, std::memory_order_release);
    } else if (newVersion || replan) {
      int64_t w = R.w.load();
      int64_t nw = std::max(R.base.load(), std::min({w, newVersion ? r + 16384 : w, replan ? std::max(diskFrom, r) : w}));
      R.w.store(nw, std::memory_order_release);
    }
    int64_t target = sync ? r + (int64_t)(maxBlock * std::max(1.0, speed)) * 2 + 8 : r + std::min(steps[step], R.cap - 16384);
    tmp.assign((size_t)nch * chunk, 0.f);
    for (int c = 0; c < nch; ++c) tp[c] = tmp.data() + (size_t)c * chunk;
    while (R.w.load(std::memory_order_relaxed) < target) {
      if (stale()) return;
      int64_t w = R.w.load(std::memory_order_relaxed);
      int m = (int)std::min<int64_t>(chunk, target - w);
      std::fill(tmp.begin(), tmp.end(), 0.f);
      // split at loop wraps
      int k = 0;
      while (k < m) {
        int64_t run, p = mapP(w + k, &run);
        int len = (int)std::min<int64_t>(m - k, run);
        if (len <= 0) len = 1;
        float* op[kMaxCh];
        for (int c = 0; c < nch; ++c) op[c] = tp[c] + k;
        int64_t lo = ldir > 0 ? p : p - len + 1, hi = ldir > 0 ? p + len : p + 1;
        for (auto& c : nd.clips) {
          if (c.start + c.len <= lo || c.start >= hi) continue;
          std::string key = nd.id + "/" + c.id;
          auto*& st = clipStates[key];
          if (!st || st->path != c.sourcePath) {
            delete st;
            st = new ClipState();
            st->path = c.sourcePath;
            st->dec = openAudioFile(c.sourcePath);
            st->ch = st->dec ? st->dec->channels : 0;
          }
          st->touched = tick;
          renderClip(c, *st, p, ldir, len, op, nch, sr);
        }
        k += len;
      }
      for (int c = 0; c < nch; ++c) {
        float* dst = R.ch(c);
        for (int i = 0; i < m; ++i) dst[(w + i) & R.mask] = tp[c][i];
      }
      R.w.store(w + m, std::memory_order_release);
    }
    if (!step && R.w.load() < r + (int64_t)(0.2 * sr) && !sync) allPrimed = false;
  }
  if (!step) diskFrom = INT64_MAX;
  if (!step && allPrimed) primedGen.store(lgen, std::memory_order_release);
  }
  diskSeenVersion.store(g.version);
  if (tick % 512 == 0) {  // drop idle clip states
    for (auto it = clipStates.begin(); it != clipStates.end();) {
      if (tick - it->second->touched > 2048) { delete it->second; it = clipStates.erase(it); } else ++it;
    }
  }
}

void Engine::Impl::freeClipStates() {
  for (auto& [k, v] : clipStates) delete v;
  clipStates.clear();
}

int Engine::Impl::outPort(const std::string& id) {
  std::lock_guard<std::mutex> l(portMx);
  const auto it = std::find(outPorts.begin(), outPorts.end(), id);
  if (it != outPorts.end()) return int(it - outPorts.begin());
  if (outPorts.size() >= 32) return -1;
  outPorts.push_back(id);
  return int(outPorts.size()) - 1;
}
void Engine::Impl::flushMidiOut(int64_t upTo) {
  MidiOutMsg m;
  while (midiOut.pop(m)) dueOut.emplace(std::pair{m.block, m.tsNanos}, m);
  for (auto it = dueOut.begin(); it != dueOut.end() && it->first.second <= upTo; it = dueOut.erase(it)) {
    std::string to = midiClockPort;
    if (it->second.port >= 0) { std::lock_guard<std::mutex> l(portMx); to = outPorts[(size_t)it->second.port]; }
    if (midiDrv && !to.empty()) midiDrv->send(to, it->second.b, it->second.len, it->second.tsNanos);
  }
}

void Engine::Impl::diskLoop() {
  while (!quit.load()) {
    auto t0 = std::chrono::steady_clock::now();
    std::shared_ptr<Graph> g;
    { std::lock_guard<std::mutex> l(graphMx); g = cur; }
    if (g) diskFill(*g, false);
    {  // midiDrv/midiClockPort belong to drvMx; try_lock only (start() joins this thread while holding it)
      std::unique_lock<std::mutex> l(drvMx, std::try_to_lock);
      if (l.owns_lock()) flushMidiOut(nowNanos() + 1000000);
    }
    auto el = std::chrono::steady_clock::now() - t0;
    float load = (float)std::chrono::duration<double>(el).count() / 0.002f;
    diskLoad.store(diskLoad.load() * 0.95f + std::min(load, 10.f) * 0.05f);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

}  // namespace sonora
