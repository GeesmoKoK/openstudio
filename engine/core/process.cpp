// Audio thread: transport, graph rendering, mixing, solo/mute, sends, FX, PDC, metronome, MIDI, record capture.
// RT rules: no allocation, no locks, no syscalls besides clock reads. Tests assert this via an operator-new hook.
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>

#include "engine_impl.h"

namespace sonora {

int64_t nowNanos() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static inline double mapPos(const Engine::Impl& d, double r) {
  double p = d.posB + d.dir * (r - d.rollB);
  if (d.dir > 0 && d.loopOn && d.loopE > d.loopS && d.posB < d.loopE && p >= d.loopE)
    p = d.loopS + std::fmod(p - d.loopE, (double)(d.loopE - d.loopS));
  else if (d.dir > 0 && !d.loopOn && d.jump.on && d.posB < d.jump.at && p >= d.jump.at)
    p = d.jump.to + (d.jump.repeat && d.jump.to < d.jump.at ? std::fmod(p - d.jump.at, (double)(d.jump.at - d.jump.to)) : p - d.jump.at);
  return p;
}
// whether frame i of the block follows the one before it on the timeline
static inline bool follows(const std::vector<double>& pos, int i, double speed) { return pos[i] >= pos[i - 1] && pos[i] - pos[i - 1] < speed + 1.5; }

constexpr int64_t kAhead = 8192;  // what is already read is played as it was planned: changes count from here on

void Engine::Impl::publishPlan() {
  li.seq.fetch_add(1);
  li.pos.store(posB); li.roll.store(rollB); li.dir.store(dir); li.loopOn.store(loopOn); li.loopS.store(loopS); li.loopE.store(loopE);
  li.jumpOn.store(jump.on); li.jumpRepeat.store(jump.repeat); li.jumpAt.store(jump.at); li.jumpTo.store(jump.to);
  li.planFrom.store(rollB + kAhead); li.plan.store(plan); li.gen.store(gen);
  li.seq.fetch_add(1);
}

void Engine::Impl::setJump(const Jump& j) {
  isWaiting = false;
  late.on = false;
  if (tstate != TState::Rolling) {
    jump = j;
    if (tstate != TState::Stopped) locate((int64_t)position, dir);
    return;
  }
  const double ahead = kAhead * std::max(1., speed);
  auto near = [&](const Jump& x) { return x.on && position < (double)x.at && (double)x.at - position <= ahead; };
  if (jump.on == j.on && (!j.on || (jump.at == j.at && jump.to == j.to && jump.repeat == j.repeat && posB < jump.at))) return;
  if (near(jump) && posB < jump.at) { waiting = j; isWaiting = true; return; }  // the one that is about to happen has been read
  const int64_t r = (int64_t)std::floor(rollIdx), p = (int64_t)std::llround(mapPos(*this, (double)r));
  posB = p; rollB = r;
  jump = j;
  if (near(j)) { late = j; jump.on = false; }
  ++plan;
  publishPlan();
}

void Engine::Impl::locate(int64_t p, int direction) {
  pos0 = posB = p;
  rollB = 0;
  dir = direction;
  rollIdx = 0;
  position = (double)p;
  ++gen;
  publishPlan();
  seekWait = 0;
  panicPending = true;
  if (tstate != TState::Stopped) tstate = TState::Seeking;
}

void Engine::Impl::handleCmd(const TCmd& c) {
  switch (c.type) {
    case TCmd::Play:
      if (tstate != TState::Stopped) break;
      playStart = (int64_t)position;
      recStartPos = (int64_t)position;
      recording = recordArmed;
      tstate = TState::Seeking;
      if (recording && rtGraph && rtGraph->preRollBars > 0) {
        const TempoMap& tm = rtGraph->tempo;
        const double q = tm.qnAt(position / sr);
        locate((int64_t)std::llround(std::max(0.0, tm.secondsAt(std::max(0.0, q - rtGraph->preRollBars * TempoMap::barLen(tm.sigAtQn(q)))) * sr)), 1);
      } else if (recording && rtGraph && rtGraph->preRoll > 0) locate((int64_t)(position - rtGraph->preRoll * sr), 1);
      else locate((int64_t)position, 1);
      countInPending = false;
      if (recording && (countInBars > 0 || (rtGraph && rtGraph->countInBars > 0))) {
        int bars = countInBars > 0 ? countInBars : rtGraph->countInBars;
        double q = rtGraph->tempo.qnAt(position / sr);
        auto& sig = rtGraph->tempo.sigAtQn(q);
        double start = rtGraph->tempo.secondsAt(q - bars * TempoMap::barLen(sig)) * sr;
        countInPos = start; countInEnd = position; countInPending = true;
      }
      break;
    case TCmd::Pause:
      tstate = TState::Stopped; recording = false; panicPending = true;
      break;
    case TCmd::Stop:
      tstate = TState::Stopped; recording = false;
      locate(playStart, 1);
      break;
    case TCmd::Record:
      recordArmed = c.i != 0;
      if (tstate == TState::Rolling) { recording = recordArmed; recStartPos = (int64_t)position; }
      if (!recordArmed) recording = false;
      break;
    case TCmd::Locate: locate((int64_t)c.a, dir); break;
    case TCmd::Loop:
      loopOverride = true; loopS = (int64_t)c.a; loopE = (int64_t)c.b; loopOn = c.i && loopE > loopS;
      locate((int64_t)position, dir);
      break;
    case TCmd::Punch:
      punchOverride = true; punchS = (int64_t)c.a; punchE = (int64_t)c.b; punchOn = c.i && punchE > punchS;
      break;
    case TCmd::Metro: metronome = c.i != 0; countInBars = (int)c.a; break;
    case TCmd::Speed: varispeed = std::clamp(c.a, 0.1, 4.0); if (dir > 0) speed = varispeed; break;
    case TCmd::Shuttle: {
      if (c.a == 0) { tstate = TState::Stopped; panicPending = true; break; }
      int nd = c.a < 0 ? -1 : 1;
      speed = std::clamp(std::fabs(c.a), 0.1, 8.0);
      if (tstate == TState::Stopped) tstate = TState::Seeking;
      locate((int64_t)position, nd);
      break;
    }
    case TCmd::LatencyTest: latState = 1; latCount = 0; break;
    case TCmd::Panic: panicPending = panicAll = true; break;
    case TCmd::StopAt: stopAtE = (int64_t)c.a; break;
    case TCmd::Jump: { Jump j; j.on = c.i & 1; j.repeat = c.i & 2; j.at = (int64_t)c.a; j.to = (int64_t)c.b; setJump(j); break; }
    case TCmd::Go: if (tstate == TState::Rolling && !offline) softTo = (int64_t)c.a; else locate((int64_t)c.a, dir); break;
  }
}

// true while the control, not the lane, drives the parameter (and its movement is recorded)
static inline bool writing(const AutoTarget& a, bool rolling) {
  TouchRT& t = *a.touch;
  const bool touching = t.touching.load(std::memory_order_relaxed);
  if (!rolling) t.latched = false;
  else if (touching) t.latched = true;
  if (!rolling) return false;
  return a.mode == AutoMode::Touch ? touching : a.mode == AutoMode::Latch ? t.latched : a.mode == AutoMode::Write && (!a.implicit || t.latched);
}

// value of an automated parameter at frame i; `user` = current user (atomic) value
static inline double autoVal(AutoTarget& a, double pos, double user, bool rolling) {
  if (a.mode == AutoMode::Off || writing(a, rolling) || a.implicit) return user;
  if (a.mode == AutoMode::Trim) {
    const bool gain = a.type == AutoTarget::Volume || a.type == AutoTarget::Trim || a.type == AutoTarget::SendLevel;
    const double e = a.env.empty() ? (gain ? 1.0 : 0.0) : a.env.valueAt(pos, a.hint);
    return gain ? e * user : e + user;
  }
  return a.env.valueAt(pos, a.hint);
}

// Handled parameters -> events, thinned to ~20 ms.
void Engine::Impl::writeAutos(Node& nd, bool rolling) {
  const TrackRT& rt = *nd.rt;
  for (auto& a : nd.autos) {
    if (!writing(a, rolling)) continue;
    if (posArr[0] - a.lastWriteT < 0.02 * sr && posArr[0] >= a.lastWriteT) continue;
    a.lastWriteT = posArr[0];
    double v = 0;
    switch (a.type) {
      case AutoTarget::Volume: v = rt.volume.get(); break;
      case AutoTarget::Pan: v = rt.pan.get(); break;
      case AutoTarget::PanR: v = rt.panR.get(); break;
      case AutoTarget::Width: v = rt.width.get(); break;
      case AutoTarget::Trim: v = rt.trim.get(); break;
      case AutoTarget::Mute: v = rt.mute.load(std::memory_order_relaxed); break;
      case AutoTarget::SendLevel: v = nd.sends[a.index].rt->level.get(); break;
      case AutoTarget::SendPan: v = nd.sends[a.index].rt->pan.get(); break;
      case AutoTarget::SendMute: v = nd.sends[a.index].rt->mute.load(std::memory_order_relaxed); break;
      case AutoTarget::FxBypass: v = nd.fx[a.index].rt->bypass.load(std::memory_order_relaxed); break;
      case AutoTarget::FxWet: v = nd.fx[a.index].rt->wet.get(); break;
      case AutoTarget::FxParam: v = nd.fx[a.index].rt->proc->getParam(a.paramId); break;
    }
    RtEvent e; e.type = RtEvent::AutoWrite; e.ptr = a.touch; e.t = posArr[0]; e.v = v;
    rtEvents.push(e);
  }
}

// A channel that is not soloed hands its signal on whole to another such channel: the last of them turns it down, or cuts it.
static bool passes(const Graph& g, int target) { return g.audible[target] == 2 || (g.soloDim > 0 && !g.audible[target]); }

void Engine::Impl::doSends(Graph& g, Node& nd, int point, int n) {
  const bool rolling = tstate == TState::Rolling;
  for (auto& s : nd.sends) {
    if (s.point != point) continue;
    double lvl = s.rt->level.get(), pn = s.rt->pan.get();
    bool mute = s.rt->mute.load(std::memory_order_relaxed), follow = s.followPan;
    for (auto& a : nd.autos) {
      if (a.index < 0 || &nd.sends[a.index] != &s) continue;
      double p = posArr[0];
      if (a.type == AutoTarget::SendLevel) lvl = autoVal(a, p, lvl, rolling);
      else if (a.type == AutoTarget::SendPan) { pn = autoVal(a, p, pn, rolling); follow &= a.mode == AutoMode::Off; }
      else if (a.type == AutoTarget::SendMute) mute = autoVal(a, p, mute, rolling) > 0.5;
    }
    if (mute) continue;
    // MIDI send
    if (s.midi && s.target >= 0) {
      Node& t = g.nodes[s.target];
      for (int k = 0; k < nd.midiInN; ++k) {
        MidiEvent e = nd.midiIn[k];
        int ch = e.status & 15;
        if (s.midiSrcCh && ch != s.midiSrcCh - 1) continue;
        if (s.midiDstCh && e.status < 0xF0) e.status = (uint8_t)((e.status & 0xF0) | (s.midiDstCh - 1));
        if (t.midiInN < kMidiCap) t.midiIn[t.midiInN++] = e;
      }
    }
    if (!s.audio) continue;
    int srcCh = point < 2 ? nd.nch : nd.outCh;
    int c0 = s.srcStart, cn = s.srcCount < 0 ? srcCh - c0 : std::min(s.srcCount, srcCh - c0);
    if (cn <= 0) continue;
    float g0 = (float)lvl * (s.phase ? -1.f : 1.f);
    int dstCh;
    float** dst;
    if (s.target >= 0) {
      Node& t = g.nodes[s.target];
      dstCh = std::max(t.nch, t.outCh);
      dst = s.sidechain ? t.sc : t.in;
      if (!dst[0]) continue;
    } else {
      dstCh = 0; dst = nullptr;
    }
    // copy + gain/pan into scratch, PDC, then accumulate
    int och = (cn == 1 && (dstCh >= 2 || !dst)) ? 2 : cn;
    float gl = 1, gr = 1;
    double chanR = nd.rt->panR.get(), wide = nd.rt->width.get();
    if (follow) {  // after the fader the pan is in the signal already
      pn = point == 2 ? 0 : nd.rt->pan.get();
      if (point < 2) for (auto& a : nd.autos) {
        if (a.type == AutoTarget::Pan) pn = autoVal(a, posArr[0], pn, rolling);
        else if (a.type == AutoTarget::PanR) chanR = autoVal(a, posArr[0], chanR, rolling);
        else if (a.type == AutoTarget::Width) wide = autoVal(a, posArr[0], wide, rolling);
      }
    }
    if (cn == 1 && och == 2) panGains(g.panLaw, (float)pn, gl, gr);
    else if (och >= 2) { gl = pn > 0 ? (float)(1 - pn) : 1.f; gr = pn < 0 ? (float)(1 + pn) : 1.f; }
    for (int c = 0; c < och; ++c) {
      const float* src = nd.b[c0 + (cn == 1 ? 0 : c)];
      float gg = g0 * (c == 0 ? gl : c == 1 ? gr : 1.f);
      for (int i = 0; i < n; ++i) sp[c][i] = src[i] * gg;
    }
    if (follow && point < 2 && cn >= 2 && (nd.panMode == 1 || nd.panMode == 2 || nd.panMode == 4)) {  // the other pan modes mix left and right
      float ll = .5f, lr = .5f, rl = .5f, rr = .5f;  // from left to left, from right to left...
      if (nd.panMode == 1) { ll = rr = .5f * (1 + (float)wide); lr = rl = .5f * (1 - (float)wide); }
      if (nd.panMode == 2) { panGains(g.panLaw, (float)pn, ll, rl); panGains(g.panLaw, (float)chanR, lr, rr); gl = gr = 1; }
      const float *l = nd.b[c0], *r = nd.b[c0 + 1];
      for (int i = 0; i < n; ++i) { sp[0][i] = (l[i] * ll + r[i] * lr) * gl * g0; sp[1][i] = (l[i] * rl + r[i] * rr) * gr * g0; }
    }
    const float r0 = point < 2 ? nd.rt->pre0 : nd.rt->route0, r1 = point < 2 ? nd.rt->pre1 : nd.rt->route1;
    if (!s.sidechain && (r0 != 1 || r1 != 1) && !(s.target >= 0 && (g.nodes[s.target].cue || passes(g, s.target))))
      for (int c = 0; c < och; ++c) for (int i = 0; i < n; ++i) sp[c][i] *= r0 + (r1 - r0) * float(i + 1) / float(n);
    if (!s.sidechain && s.pdc.delay > 0) { s.pdc.nch = och; s.pdc.process(sp, n); }
    for (int c = 0; c < och; ++c) {
      if (dst) {
        int dc = s.dstStart + c;
        if (dc >= dstCh) break;
        for (int i = 0; i < n; ++i) dst[dc][i] += sp[c][i];
      }
    }
  }
}

// Whether something played right now is heard in a channel: 1 = from an audio input, 2 = from a keyboard, 0 = no.
int Engine::Impl::liveSource(const Graph& g, int k) const {
  int found = 0;
  for (int u = 0; u < (int)g.nodes.size(); ++u) {
    const Node& nd = g.nodes[u];
    if (u != k && !(g.nodes[k].anc[u / 64] >> (u % 64) & 1)) continue;
    const int mon = nd.rt ? nd.rt->monitor.load(std::memory_order_relaxed) : 2;
    const bool armed = nd.rt && nd.rt->recArm.load(std::memory_order_acquire), on = mon == 1 || (mon == 0 && armed);
    int x = 0;
    if (nd.inKind == 1 && on) x = 1;
    else if ((nd.inKind == 2 || nd.inKind == 3) && (on || armed) && nd.midi.empty()) x = 2;  // one that plays a part is taken as recorded material
    else if (nd.inKind == 4 && nd.srcNode >= 0 && on) x = liveSource(g, nd.srcNode);
    if (x == 1) return 1;
    found = std::max(found, x);
  }
  return found;
}

// What the source channel of a track gives, in as many channels as the track has.
void Engine::Impl::sourceBlock(Graph& g, const Node& nd, float** to, int n) {
  const Node& s = g.nodes[nd.srcNode];
  for (int c = 0; c < nd.nch; ++c)
    for (int i = 0; i < n; ++i) to[c][i] = nd.nch == 1 && s.outCh > 1 ? .5f * (s.b[0][i] + s.b[1][i]) : c < 2 ? s.b[std::min(c, s.outCh - 1)][i] : 0.f;
}

void Engine::Impl::runFxRange(Graph& g, Node& nd, int pos, int n, TransportInfo& ti, MidiBuf& mi, MidiBuf& mo) {
  int ch = pos < 2 ? nd.nch : nd.outCh;
  const bool rolling = tstate == TState::Rolling;
  for (size_t f = 0; f < nd.fx.size(); ++f) {
    FxNode& fx = nd.fx[f];
    if (fx.position != pos) continue;
    FxRT* r = fx.rt;
    if (!r->proc) continue;
    bool bypass = r->bypass.load(std::memory_order_relaxed);
    double wet = r->wet.get();
    for (auto& a : nd.autos) {
      if (a.index != (int)f) continue;
      if (a.type == AutoTarget::FxBypass) bypass = autoVal(a, posArr[0], bypass, rolling) > 0.5;
      else if (a.type == AutoTarget::FxWet) wet = autoVal(a, posArr[0], wet, rolling);
      else if (a.type == AutoTarget::FxParam && a.mode != AutoMode::Off && !a.env.empty() && !writing(a, rolling))
        r->proc->setParam(a.paramId, (float)a.env.valueAt(posArr[0], a.hint));  // ponytail: block-rate plugin params
    }
    if (bypass) { r->load.store(0, std::memory_order_relaxed); continue; }
    AudioBuf ab;
    ab.nch = ch; ab.nframes = n;
    for (int c = 0; c < ch; ++c) ab.ch[c] = nd.b[c];
    AudioBuf scb;
    const AudioBuf* sc = nullptr;
    if (fx.sidechainSrc >= 0) {
      Node& s = g.nodes[fx.sidechainSrc];
      scb.nch = s.outCh; scb.nframes = n;
      for (int c = 0; c < s.outCh; ++c) scb.ch[c] = s.b[c];
      sc = &scb;
    } else if (nd.hasSidechain && nd.sc[0]) {
      scb.nch = std::max(nd.nch, nd.outCh); scb.nframes = n;
      for (int c = 0; c < scb.nch; ++c) scb.ch[c] = nd.sc[c];
      sc = &scb;
    }
    bool mix = wet < 0.999;
    if (mix) for (int c = 0; c < ch; ++c) std::memcpy(wp[c], nd.b[c], sizeof(float) * n);
    mo.n = 0;
    const bool timed = profile.load(std::memory_order_relaxed);
    const auto began = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    r->proc->process(ab, sc, mi, mo, ti);
    if (timed) {
      const float took = float(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() * sr / n), was = r->load.load(std::memory_order_relaxed);
      r->load.store(was + (took - was) * .1f, std::memory_order_relaxed);
    }
    if (mix) {
      float w = (float)std::clamp(wet, 0.0, 1.0);
      for (int c = 0; c < ch; ++c) for (int i = 0; i < n; ++i) nd.b[c][i] = wp[c][i] * (1 - w) + nd.b[c][i] * w;
    }
    if (mo.n > 0 || r->isInstrument) std::swap(mi, mo);  // audio FX without MIDI output: MIDI thru
  }
}

void Engine::Impl::processNode(Graph& g, int k, const float* const* in, int nIn, int n, bool rolling) {
  Node& nd = g.nodes[k];
  TrackRT& rt = *nd.rt;
  if (nd.kind == Kind::Vca) {
    double v = rt.volume.get();
    bool m = rt.mute.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) {
      double vv = v; bool mm = m;
      for (auto& a : nd.autos) {
        if (a.type == AutoTarget::Volume) vv = autoVal(a, posArr[i], v, rolling);
        else if (a.type == AutoTarget::Mute) mm = autoVal(a, posArr[i], m, rolling) > 0.5;
      }
      for (int o : nd.vcas) vv *= g.nodes[o].b[0][i];  // one that controls it comes before it
      nd.b[0][i] = mm ? 0.f : (float)vv;
    }
    writeAutos(nd, rolling);
    return;
  }
  int ch = nd.nch, och = nd.outCh;
  int allCh = std::max(ch, och);
  for (int c = 0; c < allCh; ++c) std::memset(nd.b[c], 0, sizeof(float) * n);

  // ---- own content: disk playback ----
  PlayRing& R = rt.ring;
  int64_t rEnd = (int64_t)std::floor(rollIdx + n * speed);
  if (!nd.clips.empty() && rolling && R.gen.load(std::memory_order_acquire) == gen) {
    int64_t i0 = (int64_t)std::floor(rollIdx), i1 = (int64_t)std::floor(rollIdx + (n - 1) * speed) + 2;
    if (i0 >= R.base.load(std::memory_order_acquire) && i1 <= R.w.load(std::memory_order_acquire)) {
      for (int c = 0; c < ch; ++c) {
        const float* src = R.buf.data() + (size_t)c * R.cap;
        float* d = nd.b[c];
        if (speed == 1.0 && rollIdx == std::floor(rollIdx)) {
          for (int i = 0; i < n; ++i) d[i] = src[(i0 + i) & R.mask];
        } else {
          for (int i = 0; i < n; ++i) {
            double r = rollIdx + i * speed;
            int64_t a = (int64_t)std::floor(r);
            float f = (float)(r - a);
            float x0 = src[a & R.mask], x1 = src[(a + 1) & R.mask];
            d[i] = x0 + (x1 - x0) * f;
          }
        }
      }
    } else {
      diskUnderruns.fetch_add(1, std::memory_order_relaxed);
    }
    if (softTo >= 0 || softIn) for (int c = 0; c < ch; ++c) for (int i = 0; i < n; ++i) nd.b[c][i] *= softTo >= 0 ? float(n - 1 - i) / float(n) : float(i + 1) / float(n);
  }
  if (!nd.clips.empty()) { R.r.store(rolling ? rEnd : (int64_t)std::floor(rollIdx), std::memory_order_release); R.rGen.store(gen, std::memory_order_release); }

  // ---- own content: live input ----
  int mon = rt.monitor.load(std::memory_order_relaxed);
  bool armed = rt.recArm.load(std::memory_order_acquire);
  bool monitorIn = mon == 1 || (mon == 0 && armed && (!rolling || recording));
  if (const float to = monitorIn && tapeMonitor.load(std::memory_order_relaxed) && nd.kind == Kind::Audio && ((nd.inKind == 1 && in) || (nd.inKind == 4 && nd.srcNode >= 0)) ? 0.f : 1.f; to != 1 || rt.tape != 1) {
    for (int c = 0; c < ch; ++c) for (int i = 0; i < n; ++i) nd.b[c][i] *= rt.tape + (to - rt.tape) * float(i + 1) / float(n);
    rt.tape = to;
  }
  if (nd.inKind == 1 && monitorIn && in) {
    for (int c = 0; c < ch && c < nd.hwInCount; ++c) {
      int hc = nd.hwInStart + c;
      if (hc >= nIn || !in[hc]) continue;
      for (int i = 0; i < n; ++i) nd.b[c][i] += in[hc][i];
    }
    if (nd.hwInCount == 1 && ch > 1) std::memcpy(nd.b[1], nd.b[0], sizeof(float) * n);
  }
  float unheard[2] = {0, 0};  // armed and not monitored: the level still has to be seen
  if (nd.inKind == 1 && armed && !monitorIn && in)
    for (int c = 0; c < std::min(2, nd.hwInCount); ++c)
      if (const int hc = nd.hwInStart + c; hc < nIn && in[hc]) for (int i = 0; i < n; ++i) unheard[c] = std::max(unheard[c], std::fabs(in[hc][i]));
  if (nd.hwInCount == 1) unheard[1] = unheard[0];
  if (nd.inLatency > 0) nd.ownPdc.process(nd.b, n);
  if (nd.inKind == 4 && nd.srcNode >= 0 && (monitorIn || armed)) {  // another channel, after its fader; it comes earlier in the order
    sourceBlock(g, nd, sp, n);
    if (monitorIn) {
      if (nd.srcPdc.delay > 0) nd.srcPdc.process(sp, n);
      for (int c = 0; c < std::min(ch, 2); ++c) for (int i = 0; i < n; ++i) nd.b[c][i] += sp[c][i];
    } else for (int c = 0; c < std::min(ch, 2); ++c) for (int i = 0; i < n; ++i) unheard[c] = std::max(unheard[c], std::fabs(sp[c][i]));
  }
  // bus inputs (already latency aligned by senders)
  for (int c = 0; c < ch; ++c) for (int i = 0; i < n; ++i) nd.b[c][i] += nd.in[c][i];

  // ---- MIDI: clip events + live input + sends ----
  MidiBuf mi{nd.midiA.data(), 0, kMidiCap}, mo{nd.midiB.data(), 0, kMidiCap};
  auto pushEv = [&](uint32_t frame, uint8_t st, uint8_t d1, uint8_t d2, bool fromLive) {
    uint8_t type = st & 0xF0;
    int chn = st & 15;
    const bool key = type == 0x90 || type == 0x80, down = type == 0x90 && d2;
    uint16_t* as = key ? &rt.sent[chn][d1 & 127] : nullptr;
    if (key && fromLive) { uint64_t& w = rt.liveKeys[chn][(d1 & 127) >> 6]; const uint64_t bit = 1ull << (d1 & 63); w = down ? w | bit : w & ~bit; }
    if (as && !down && *as) {
      const int to = *as - 1;
      *as = 0;
      rt.activeNotes[to >> 7][(to & 127) >> 6] &= ~(1ull << (to & 63));
      midiPush(mi, MidiEvent{frame, (uint8_t)(type | to >> 7), (uint8_t)(to & 127), d2, nullptr, 0});
      return;
    }
    if (st < 0xF0 && !nd.mpe) {
      if (nd.midiChannelMask && !(nd.midiChannelMask >> chn & 1)) return;
      if (nd.midiRemapCh >= 0) st = (uint8_t)(type | (nd.midiRemapCh & 15));
    }
    if (key && nd.midiTranspose) {
      int p = d1 + nd.midiTranspose;
      if (p < 0 || p > 127) return;
      d1 = (uint8_t)p;
    }
    if (down && nd.midiVelocity) d2 = (uint8_t)std::clamp((int)std::lround(d2 * (1 + nd.midiVelocity / 100.)), 1, 127);
    chn = st & 15;
    if (down && *as && *as != ((chn << 7 | (d1 & 127)) + 1)) {  // the same key again, going elsewhere now: only one of them can be let go later
      const int to = *as - 1;
      rt.activeNotes[to >> 7][(to & 127) >> 6] &= ~(1ull << (to & 63));
      midiPush(mi, MidiEvent{frame, (uint8_t)(0x80 | to >> 7), (uint8_t)(to & 127), 64, nullptr, 0});
    }
    if (type == 0xB0 && d1 == 64) {
      uint16_t &mine = fromLive ? rt.livePedal : rt.pedal, &other = fromLive ? rt.pedal : rt.livePedal;
      mine = (uint16_t)(d2 >= 64 ? mine | 1 << chn : mine & ~(1 << chn));
      if (d2 < 64 && other >> chn & 1) return;  // the other one still holds it
    }
    if (down) { rt.activeNotes[chn][d1 >> 6] |= 1ull << (d1 & 63); *as = (uint16_t)((chn << 7 | (d1 & 127)) + 1); }
    else if (key) rt.activeNotes[chn][d1 >> 6] &= ~(1ull << (d1 & 63));
    midiPush(mi, MidiEvent{frame, st, d1, d2, nullptr, 0});
  };
  auto liftPart = [&](int frame, int channels) {  // the pedal a part holds down
    for (int c = 0; c < 16; ++c) if (rt.clipPedal & channels & 1 << c) pushEv((uint32_t)frame, (uint8_t)(0xB0 | c), 64, 0, false);
    rt.clipPedal = (uint16_t)(rt.clipPedal & ~channels);
  };
  bool held = rt.clipPedal != 0;  // by a part: one that has no notes left still has to let go of them
  for (const auto& c : rt.clipNotes) held |= (c[0] | c[1]) != 0;
  bool hasMidiPath = held || !nd.midi.empty() || nd.inKind == 2 || nd.inKind == 3 || nd.midiInN > 0 || rt.liveFrom;
  if (hasMidiPath || panicPending) {
    if (panicPending) {
      for (int c = 0; c < 16; ++c)
        for (int w = 0; w < 2; ++w)
          for (uint64_t bits = rt.activeNotes[c][w]; bits; bits &= bits - 1) {
            int note = w * 64 + std::countr_zero(bits);
            midiPush(mi, MidiEvent{0, (uint8_t)(0x80 | c), (uint8_t)note, 0, nullptr, 0});
          }
      const int down = rt.pedal | rt.livePedal;
      if (panicAll) rt.livePedal = 0;
      for (int c = 0; c < 16; ++c) if (down >> c & 1) {  // an instrument goes on sounding what its pedal holds; one under a foot is down again for what comes next
        midiPush(mi, MidiEvent{0, (uint8_t)(0xB0 | c), 64, 0, nullptr, 0});
        if (rt.livePedal >> c & 1) midiPush(mi, MidiEvent{0, (uint8_t)(0xB0 | c), 64, 127, nullptr, 0});
      }
      rt.pedal = rt.clipPedal = 0;
      std::memset(rt.activeNotes, 0, sizeof(rt.activeNotes));
      std::memset(rt.clipNotes, 0, sizeof(rt.clipNotes));
      std::memset(rt.sent, 0, sizeof(rt.sent));
      held = false;
    }
    bool replace = recording && armed && (nd.recMode == 4 || nd.recMode == 5);
    if (replace && held) {  // the take goes over the part: what it was playing ends here
      for (int c = 0; c < 16; ++c) for (int p = 0; p < 128; ++p) if (rt.clipNotes[c][p >> 6] >> (p & 63) & 1) pushEv(0, (uint8_t)(0x80 | c), (uint8_t)p, 64, false);
      std::memset(rt.clipNotes, 0, sizeof(rt.clipNotes));
      liftPart(0, 0xFFFF);
    }
    if (rolling && (held || !nd.midi.empty()) && !replace) {
      int a = 0;
      while (a < n) {
        int b = a + 1;
        while (b < n && follows(posArr, b, speed)) ++b;
        double t0 = posArr[a], t1 = posArr[b - 1] + speed;
        if (std::fabs(t0 - nd.midiNextT) > 1.0) {  // discontinuity: binary search
          size_t lo = 0, hi = nd.midi.size();
          while (lo < hi) { size_t m = (lo + hi) / 2; if ((double)nd.midi[m].t < t0) lo = m + 1; else hi = m; }
          nd.midiCursor = lo;
        }
        const bool jump = rt.midiGen != gen || std::fabs(t0 - rt.midiT) > 1.0;
        if (dir > 0 && (jump || nd.midiNextT < -1e17)) {  // started, moved, gone round the loop, or edited meanwhile
          uint8_t vel[16][128] = {};  // ponytail: reads every earlier event, on the audio thread; keep the held notes per bar if songs get that long
          int foot = 0;
          for (size_t e = 0; e < nd.midiCursor; ++e) if (const MidiEv& x = nd.midi[e]; (x.st & 0xF0) == 0xB0 && x.d1 == 64) foot = x.d2 >= 64 ? foot | 1 << (x.st & 15) : foot & ~(1 << (x.st & 15));
            else if ((x.st & 0xE0) == 0x80) vel[x.st & 15][x.d1 & 127] = (x.st & 0xF0) == 0x90 ? x.d2 : 0;
          const bool sound = jump && chase.load(std::memory_order_relaxed);
          liftPart(a, jump ? 0xFFFF : ~foot);
          for (int c = 0; c < 16; ++c) for (int p = 0; p < 128; ++p) {
            uint64_t& on = rt.clipNotes[c][p >> 6];
            const uint64_t bit = 1ull << (p & 63);
            if ((on & bit) && (jump || !vel[c][p])) { pushEv(a, (uint8_t)(0x80 | c), (uint8_t)p, 64, false); on &= ~bit; }
            if (vel[c][p] && sound) { pushEv(a, (uint8_t)(0x90 | c), (uint8_t)p, vel[c][p], false); on |= bit; }
          }
          if (sound) for (int c = 0; c < 16; ++c) if (foot >> c & 1) { pushEv(a, (uint8_t)(0xB0 | c), 64, 127, false); rt.clipPedal |= (uint16_t)(1 << c); }
        }
        while (nd.midiCursor < nd.midi.size() && (double)nd.midi[nd.midiCursor].t < t1) {
          const MidiEv& e = nd.midi[nd.midiCursor++];
          int fr = a + (int)((e.t - t0) / speed);
          pushEv((uint32_t)std::clamp(fr, a, b - 1), e.st, e.d1, e.d2, false);
          if ((e.st & 0xF0) == 0xB0 && e.d1 == 64) rt.clipPedal = (uint16_t)(e.d2 >= 64 ? rt.clipPedal | 1 << (e.st & 15) : rt.clipPedal & ~(1 << (e.st & 15)));
          if ((e.st & 0xE0) != 0x80) continue;
          uint64_t& on = rt.clipNotes[e.st & 15][(e.d1 & 127) >> 6];
          const uint64_t bit = 1ull << (e.d1 & 63);
          if ((e.st & 0xF0) == 0x90 && e.d2) on |= bit; else on &= ~bit;
        }
        nd.midiNextT = rt.midiT = t1;
        rt.midiGen = gen;
        a = b;
      }
    }
    {
      uint32_t myHash = hashId(nd.id);
      uint32_t devHash = nd.midiDev.empty() ? 0 : hashId(nd.midiDev);
      const bool port = nd.inKind == 2 || nd.inKind == 3;
      bool live = port && (armed || mon == 1);
      if (armed) rt.armedIn = gen;
      const bool follow = port && (live || rt.armedIn == gen);  // heard, or disarmed on the way: what is let go meanwhile must not open the next take
      const uint32_t from = live ? ((nd.inKind == 2 ? devHash : 0) * 31u + (uint32_t)nd.midiInCh) << 1 | 1u : 0;
      if (rt.liveFrom && rt.liveFrom != from) {  // it does not hear the releases any more
        for (int c = 0; c < 16; ++c) for (int p = 0; p < 128; ++p) if (rt.liveKeys[c][p >> 6] >> (p & 63) & 1) pushEv(0, (uint8_t)(0x80 | c), (uint8_t)p, 64, true);
        for (int c = 0; c < 16; ++c) if ((rt.livePedal & ~rt.pedal) >> c & 1) midiPush(mi, MidiEvent{0, (uint8_t)(0xB0 | c), 64, 0, nullptr, 0});
        rt.livePedal = 0;
      }
      rt.liveFrom = from;
      for (int k2 = 0; k2 < blockMidiN; ++k2) {
        const MidiInMsg& m = blockMidi[k2];
        bool mine = m.trackHash == myHash;
        if (!mine) {
          if ((!live && !follow) || m.trackHash) continue;
          if (nd.inKind == 2 && devHash && m.port != devHash) continue;
          if (nd.midiInCh && m.b[0] < 0xF0 && (m.b[0] & 15) != nd.midiInCh - 1) continue;
        }
        uint32_t fr = (uint32_t)m.ts;  // frame offset computed at block start
        if (live || mine) pushEv(fr, m.b[0], m.len > 1 ? m.b[1] : 0, m.len > 2 ? m.b[2] : 0, true);
        const bool counting = tstate == TState::CountIn;
        if ((armed || follow) && (rolling || (counting && recording)) && midiRec.size() < midiRec.capacity() - 1)
          midiRec.push(MidiRecMsg{&rt, counting ? std::min(countInEnd, countInPos + fr) : posArr[std::min<int>((int)fr, n - 1)], rtFrames + (int64_t)fr, {m.b[0], m.b[1], m.b[2]}, counting, gen});  // also while not recording: a take may open with it down, or after it was let go
      }
    }
    for (int e = 0; e < nd.midiInN; ++e) midiPush(mi, nd.midiIn[e]);
    // stable order by frame (insertion sort, small n)
    for (int i = 1; i < mi.n; ++i) {
      MidiEvent x = mi.ev[i]; int j = i - 1;
      while (j >= 0 && mi.ev[j].frame > x.frame) { mi.ev[j + 1] = mi.ev[j]; --j; }
      mi.ev[j + 1] = x;
    }
    // keep a copy for MIDI sends
    nd.midiInN = std::min(mi.n, kMidiCap);
    std::memcpy(nd.midiIn.data(), mi.ev, sizeof(MidiEvent) * nd.midiInN);
  }

  TransportInfo ti;
  ti.samplePos = posArr[0];
  ti.ppq = g.tempo.qnAt(posArr[0] / sr);
  ti.bpm = g.tempo.bpmAtQn(ti.ppq);
  auto& sig = g.tempo.sigAtQn(ti.ppq);
  ti.tsNum = sig.num; ti.tsDen = sig.den;
  ti.playing = rolling; ti.recording = recording; ti.looping = loopOn;

  // ---- strip ----
  doSends(g, nd, 0, n);
  runFxRange(g, nd, 0, n, ti, mi, mo);
  // trim + polarity
  {
    double trim = rt.trim.get();
    for (auto& a : nd.autos) if (a.type == AutoTarget::Trim) trim = autoVal(a, posArr[0], trim, rolling);
    int mask = rt.phaseMask.load(std::memory_order_relaxed);
    bool inv = rt.phaseInvert.load(std::memory_order_relaxed);
    for (int c = 0; c < ch; ++c) {
      float gg = (float)trim * (((inv ? 1 : 0) ^ ((mask >> c) & 1)) ? -1.f : 1.f);
      if (gg != 1.f) for (int i = 0; i < n; ++i) nd.b[c][i] *= gg;
    }
  }
  runFxRange(g, nd, 1, n, ti, mi, mo);
  if (nd.midiOut >= 0) {  // what its instrument is given; without one, what its note effects made
    bool tone = false;
    for (const auto& x : nd.fx) tone |= x.rt->isInstrument && x.rt->proc;
    if (tone) midiToOutside(g, nd, k, nd.midiIn.data(), hasMidiPath || panicPending ? nd.midiInN : 0); else midiToOutside(g, nd, k, mi.ev, mi.n);
  }
  doSends(g, nd, 1, n);
  bool soloed = rt.solo.load(std::memory_order_relaxed);
  int sm = rt.soloMode.load(std::memory_order_relaxed);
  if (soloed && sm == 2) {  // PFL
    for (int c = 0; c < 2; ++c) { const float* s = nd.b[std::min(c, ch - 1)]; for (int i = 0; i < n; ++i) g.listen[c][i] += s[i]; }
    listenOn[0] = 1;
  }

  const bool preMeter = this->preMeter.load(std::memory_order_relaxed);
  if (preMeter) { const float* s[2] = {nd.b[0], nd.b[ch > 1 ? 1 : 0]}; rt.meter.process(s, std::min(2, och), n); }

  // ---- fader / pan / mute (sample accurate) ----
  {
    AutoTarget *aVol = nullptr, *aPan = nullptr, *aPanR = nullptr, *aW = nullptr, *aMute = nullptr;
    for (auto& a : nd.autos) {
      if (a.type == AutoTarget::Volume) aVol = &a;
      else if (a.type == AutoTarget::Pan) aPan = &a;
      else if (a.type == AutoTarget::PanR) aPanR = &a;
      else if (a.type == AutoTarget::Width) aW = &a;
      else if (a.type == AutoTarget::Mute) aMute = &a;
    }
    double uv = rt.volume.get(), up = rt.pan.get(), upr = rt.panR.get(), uw = rt.width.get();
    bool um = rt.mute.load(std::memory_order_relaxed);
    float aud = g.audible[k] || g.soloDim > 0 ? 1.f : 0.f;
    float* L = nd.b[0];
    float* Rr = nd.b[och > 1 ? 1 : 0];
    float lastP = 1e9f, gl = 1, gr = 1, lastPR = 1e9f, gl2 = 1, gr2 = 1;
    for (int i = 0; i < n; ++i) {
      double p = posArr[i];
      double v = aVol ? autoVal(*aVol, p, uv, rolling) : uv;
      bool m = aMute ? autoVal(*aMute, p, um, rolling) > 0.5 : um;
      for (int vi : nd.vcas) v *= g.nodes[vi].b[0][i];
      float target = (m ? 0.f : aud);
      float gv;  // automation is sample accurate (no smoothing); user moves are de-zippered
      if (aVol && aVol->mode != AutoMode::Off) { gv = (float)v; rt.gainSm.set(gv); } else gv = rt.gainSm.next((float)v);
      float gain = gv * rt.muteSm.next(target);
      float pn;
      if (aPan && aPan->mode != AutoMode::Off) { pn = (float)autoVal(*aPan, p, up, rolling); rt.panSm.set(pn); } else pn = rt.panSm.next((float)up);
      if (ch == 1) {
        if (pn != lastP) { panGains(g.panLaw, pn, gl, gr); lastP = pn; }
        float x = L[i] * gain;
        L[i] = x * gl; Rr[i] = x * gr;
      } else if (ch >= 2) {
        float l = nd.b[0][i], r = nd.b[1][i];
        if (nd.panMode == 2) {  // DUAL
          float pr = rt.panRSm.next((float)(aPanR ? autoVal(*aPanR, p, upr, rolling) : upr));
          if (pn != lastP) { panGains(g.panLaw, pn, gl, gr); lastP = pn; }
          if (pr != lastPR) { panGains(g.panLaw, pr, gl2, gr2); lastPR = pr; }
          nd.b[0][i] = (l * gl + r * gl2) * gain;  // DUAL: each input channel panned independently
          nd.b[1][i] = (l * gr + r * gr2) * gain;
          continue;
        }
        if (nd.panMode == 1 || nd.panMode == 0) {
          if (nd.panMode == 1) {  // STEREO: width then balance
            float w = rt.widthSm.next((float)(aW ? autoVal(*aW, p, uw, rolling) : uw));
            float M = 0.5f * (l + r), S = 0.5f * (l - r) * w;
            l = M + S; r = M - S;
          }
        } else if (nd.panMode == 4) { float M = 0.5f * (l + r); l = r = M; }
        float bl = pn > 0 ? 1 - pn : 1.f, br = pn < 0 ? 1 + pn : 1.f;
        nd.b[0][i] = l * bl * gain;
        nd.b[1][i] = r * br * gain;
        for (int c = 2; c < ch; ++c) nd.b[c][i] *= gain;
      }
    }
  }

  runFxRange(g, nd, 2, n, ti, mi, mo);
  doSends(g, nd, 2, n);
  writeAutos(nd, rolling);
  if (soloed && sm == 1) {  // AFL
    for (int c = 0; c < 2; ++c) { const float* s = nd.b[std::min(c, och - 1)]; for (int i = 0; i < n; ++i) g.listen[c][i] += s[i]; }
    listenOn[0] = 1;
  }
  for (int c = 0; c < std::max(ch, och); ++c) rt::sanitize(nd.b[c], n);  // NaN/Inf from a plugin stops here
  if (!preMeter) rt.meter.process(nd.b, och, n);
  for (int c = 0; c < std::min(2, och); ++c) if (unheard[c] > 0) rt.meter.raise(c, unheard[c]);

  // ---- output ----
  if (nd.outTarget >= 0) {
    Node& t = g.nodes[nd.outTarget];
    int tch = std::max(t.nch, t.outCh);
    float** src = nd.b;
    const bool cut = (nd.rt->route0 != 1 || nd.rt->route1 != 1) && !passes(g, nd.outTarget);
    if (nd.outPdc.delay > 0 || cut) {
      for (int c = 0; c < och; ++c) std::memcpy(sp[c], nd.b[c], sizeof(float) * n);
      if (cut) for (int c = 0; c < och; ++c) for (int i = 0; i < n; ++i) sp[c][i] *= nd.rt->route0 + (nd.rt->route1 - nd.rt->route0) * float(i + 1) / float(n);
      if (nd.outPdc.delay > 0) nd.outPdc.process(sp, n);
      src = sp;
    }
    for (int c = 0; c < och && c < tch; ++c) for (int i = 0; i < n; ++i) t.in[c][i] += src[c][i];
    if (och == 1 && tch > 1) for (int i = 0; i < n; ++i) t.in[1][i] += src[0][i];
  } else if (nd.outTarget == -2 && k != g.master && k != g.monitor && nd.outPdc.delay > 0) {
    nd.outPdc.process(nd.b, n);
  }
}

void Engine::Impl::metronomeBlock(Graph& g, int n) {
  bool counting = tstate == TState::CountIn;
  bool rolling = tstate == TState::Rolling;
  bool on = (metronome && rolling && !g.clickCountInOnly && (!g.clickRecordOnly || recording)) || counting;
  int trig[16], ntrig = 0;
  bool trigAccent[16];
  if (on) {
    int a = 0;
    while (a < n) {
      int b = a + 1;
      double p0, step;
      if (counting) { p0 = countInPos; step = 1; b = n; }
      else { while (b < n && posArr[b] >= posArr[b - 1]) ++b; p0 = posArr[a]; step = speed; }
      double p1 = p0 + (b - a) * step;
      double q0 = g.tempo.qnAt(p0 / sr), q1 = g.tempo.qnAt(p1 / sr);
      const auto& sig = g.tempo.sigAtQn(q0);
      double bl = TempoMap::beatLen(sig);
      double k = std::ceil((q0 - sig.qn) / bl - 1e-9);
      for (double bq = sig.qn + k * bl; bq < q1 && ntrig < 16; bq += bl) {
        int fr = a + (int)std::floor((g.tempo.secondsAt(bq) * sr - p0) / step + 0.5);
        trig[ntrig] = std::clamp(fr, a, b - 1);
        trigAccent[ntrig++] = g.tempo.bbtAt(bq + 1e-9).beat == 0;
      }
      a = b;
    }
  }
  int ti = 0;
  for (int i = 0; i < n; ++i) {
    while (ti < ntrig && trig[ti] == i) {
      clickT = 0; clickIsAccent = trigAccent[ti];
      clickAmp = clickIsAccent ? g.accentGain : g.clickGain;
      clickFreq = clickIsAccent ? 1500.f : 1000.f;
      ++ti;
    }
    float v = 0;
    if (clickT >= 0) {
      const std::vector<float>& smp = clickIsAccent && !g.accentSample.empty() ? g.accentSample : g.clickSample;
      if (!smp.empty()) { if (clickT < (int64_t)smp.size()) v = smp[clickT]; else clickT = -2; }
      else if (clickT < sr * 0.05) v = (float)(std::sin(2 * kPi * clickFreq * clickT / sr) * std::exp(-clickT / (sr * 0.008)));
      else clickT = -2;
      v *= clickAmp;
      ++clickT;
    }
    clickBuf[i] = v;
  }
  if (counting) {
    const double left = g.tempo.qnAt(countInEnd / sr) - g.tempo.qnAt(countInPos / sr);
    pubCountBeats.store(std::max(1, (int)std::ceil(left / TempoMap::beatLen(g.tempo.sigAtQn(g.tempo.qnAt(countInPos / sr))) - 1e-6)), std::memory_order_relaxed);
    countInPos += n;
    if (countInPos >= countInEnd) { tstate = TState::Rolling; countInPending = false; }
  }
  if (clickPdc.delay > 0) {
    float* cb[1] = {clickBuf.data()};
    clickPdc.process(cb, n);
  }
}

void Engine::Impl::sendOut(int port, int frame, uint8_t st, uint8_t d1, uint8_t d2) {
  midiOut.push(MidiOutMsg{{st, d1, d2}, (uint8_t)((st & 0xE0) == 0xC0 ? 2 : 3), outNs + (int64_t)(frame * 1e9 / sr), port, outBlock});
  outBusy |= 1u << port;
}
void Engine::Impl::silenceOut(int port) {
  for (int c = 0; c < 16; ++c) { sendOut(port, 0, (uint8_t)(0xB0 | c), 64, 0); sendOut(port, 0, (uint8_t)(0xB0 | c), 123, 0); }
  outBusy &= ~(1u << port);
}
void Engine::Impl::letGoOutside(TrackRT& rt) {
  if (rt.midiOut < 0) return;
  const int port = rt.midiOut >> 5;
  for (int c = 0; c < 16; ++c) {
    if (rt.outKeys[c][0] | rt.outKeys[c][1]) for (int d = 0; d < 128; ++d) if (rt.outKeys[c][d >> 6] >> (d & 63) & 1) sendOut(port, 0, (uint8_t)(0x80 | c), (uint8_t)d, 64);
    if (rt.outPedal >> c & 1) sendOut(port, 0, (uint8_t)(0xB0 | c), 64, 0);
    rt.outKeys[c][0] = rt.outKeys[c][1] = 0;
  }
  rt.outPedal = 0;
}
bool Engine::Impl::mutedAt(Graph& g, int k, double pos, bool rolling) {
  auto off = [&](auto& self, Node& nd, int deep) -> bool {
    bool m = nd.rt->mute.load(std::memory_order_relaxed);
    for (auto& a : nd.autos) if (a.type == AutoTarget::Mute) { m = autoVal(a, pos, m, rolling) > 0.5; break; }
    for (size_t v = 0; !m && deep < 16 && v < nd.vcas.size(); ++v) m = self(self, g.nodes[nd.vcas[v]], deep + 1);
    return m;
  };
  for (int guard = 0; k >= 0 && guard < 64; k = g.nodes[k].outTarget, ++guard)
    if (off(off, g.nodes[k], 0)) return true;
  return false;
}
void Engine::Impl::midiToOutside(Graph& g, Node& nd, int k, const MidiEvent* ev, int count) {
  TrackRT& rt = *nd.rt;
  rt.midiOut = nd.midiOut << 5 | nd.midiOutCh;  // a change has let go of the old one when the graph came
  const bool rolling = tstate == TState::Rolling, solo = !g.audible[k] && !(g.soloDim > 0);
  if (solo || mutedAt(g, k, posArr[0], rolling)) letGoOutside(rt);
  for (int i = 0; i < count; ++i) {
    const MidiEvent& e = ev[i];
    if (e.status < 0x80 || e.status >= 0xF0) continue;
    const int c = nd.midiOutCh ? nd.midiOutCh - 1 : e.status & 15, d = e.d1 & 127;
    const bool on = (e.status & 0xF0) == 0x90 && e.d2 > 0;
    if (on && (solo || mutedAt(g, k, posArr[e.frame], rolling))) continue;
    if (on) rt.outKeys[c][d >> 6] |= 1ull << (d & 63);
    else if ((e.status & 0xE0) == 0x80) rt.outKeys[c][d >> 6] &= ~(1ull << (d & 63));
    else if ((e.status & 0xF0) == 0xB0 && d == 64) rt.outPedal = uint16_t(e.d2 >= 64 ? rt.outPedal | 1u << c : rt.outPedal & ~(1u << c));
    sendOut(nd.midiOut, (int)e.frame, (uint8_t)((e.status & 0xF0) | c), e.d1, e.d2);
  }
}

void Engine::Impl::midiClockBlock(Graph& g, int n) {
  bool rolling = tstate == TState::Rolling;
  const int64_t blockNs = outNs;
  auto send = [&](int frame, uint8_t b0, uint8_t b1, uint8_t b2, int len) {
    MidiOutMsg m{{b0, b1, b2}, (uint8_t)len, blockNs + (int64_t)(frame * 1e9 / sr), -1, outBlock};
    midiOut.push(m);
  };
  const bool clock = clockOut.load(std::memory_order_relaxed), code = mtcOut.load(std::memory_order_relaxed);
  if (clocked && !(clock && rolling)) { send(0, 0xFC, 0, 0, 1); clocked = false; }
  for (int a = 0, b; rolling && dir > 0 && (clock || code) && a < n; a = b) {  // one stretch without a jump
    for (b = a + 1; b < n && follows(posArr, b, speed); ++b) {}
    const double p0 = posArr[a];
    double p1 = posArr[b - 1] + speed;
    if (loopOn && loopE > loopS && pos0 < loopE && p0 < loopE) p1 = std::min(p1, (double)loopE);
    const bool start = clock && !clocked, moved = (!wasRolling && a == 0) || std::fabs(p0 - clockPos) > 1;
    if (clock) {
      const double q0 = g.tempo.qnAt(p0 / sr), q1 = g.tempo.qnAt(p1 / sr);
      if (start) {  // from the next sixteenth on: the position is sent in those, and the first clock falls on it
        const int spp = std::clamp((int)std::ceil(q0 * 4 - 1e-6), 0, 16383);
        send(0, 0xF2, spp & 127, (spp >> 7) & 127, 3);
        send(0, spp ? 0xFB : 0xFA, 0, 0, 1);
        lastClockQn = spp / 4.0 - 1.0 / 24;
        clocked = true;
      } else if (moved && loopOn && p0 < clockPos && clockPos >= loopE - 1) lastClockQn -= g.tempo.qnAt(loopE / sr) - g.tempo.qnAt(loopS / sr);  // round the loop: the count goes on
      if (q0 < lastClockQn - .3 || q0 - lastClockQn > 1) lastClockQn = std::ceil(q0 * 24) / 24 - 1.0 / 24;
      for (double t = lastClockQn + 1.0 / 24; t < q1 - 1e-9; t += 1.0 / 24) {
        send(std::clamp(a + (int)((g.tempo.secondsAt(t) * sr - p0) / speed), a, b - 1), 0xF8, 0, 0, 1);
        lastClockQn = t;
      }
    }
    if (code) {  // eight pieces, a quarter frame apart, tell the frame on which the first was sent
      const int fps = mtcFps.load(), rate = fps == 24 ? 0 : fps == 25 ? 1 : fps == 30 ? 3 : 2;
      const double frame = sr / fps;
      auto due = [&] { return (mtcFrame + mtcQf * .25) * frame; };
      if (moved || due() < p0 - frame || due() > p0 + 2 * frame) { mtcFrame = (int64_t)std::ceil(p0 / frame - 1e-6); mtcQf = 0; }
      for (; due() < p1; mtcFrame += mtcQf == 7 ? 2 : 0, mtcQf = (mtcQf + 1) & 7) {
        const int fr = (int)(mtcFrame % fps), s = (int)(mtcFrame / fps % 60), m = (int)(mtcFrame / fps / 60 % 60), h = (int)(mtcFrame / fps / 3600 % 24);
        const int v[8] = {fr & 15, fr >> 4, s & 15, s >> 4, m & 15, m >> 4, h & 15, (h >> 4) | (rate << 1)};
        send(std::clamp(a + (int)((due() - p0) / speed), a, b - 1), 0xF1, (uint8_t)((mtcQf << 4) | v[mtcQf]), 0, 2);
      }
    }
    clockPos = p1;
  }
  wasRolling = rolling;
}

void Engine::Impl::recordBlock(Graph& g, const float* const* in, int nIn, int n) {
  bool rolling = tstate == TState::Rolling;
  for (int i = 0; i < n; ++i) {
    double p = posArr[i];
    recGate[i] = recording && rolling && speed == 1.0 && dir == 1 && p >= recStartPos && (!punchOn || (p >= punchS && p < punchE));
  }
  for (auto& nd : g.nodes) {
    TrackRT& rt = *nd.rt;
    if (!rt.recArm.load(std::memory_order_acquire) || rt.capture.channels() == 0) {
      if (rt.recActive) { RtEvent e; e.type = RtEvent::RecStop; e.ptr = &rt; e.frame = rt.capturePushed; e.abs = rtFrames; recEvents.push(e); rt.recActive = false; }
      continue;
    }
    bool midiTrack = nd.kind == Kind::Midi || nd.kind == Kind::Instrument;
    const float* src[kMaxCh] = {};
    int ch = rt.capture.channels();
    bool useOut = nd.recMode == 1 || nd.recMode == 2;
    for (int c = 0; c < ch; ++c) {
      if (useOut) src[c] = nd.b[std::min(c, nd.outCh - 1)];
      else if (nd.inKind == 1 && in) {
        int hc = nd.hwInStart + std::min(c, std::max(0, nd.hwInCount - 1));
        src[c] = hc < nIn ? in[hc] : nullptr;
      }
    }
    const bool channel = !useOut && nd.inKind == 4 && nd.srcNode >= 0;
    if (channel) { sourceBlock(g, nd, wp, n); for (int c = 0; c < std::min(ch, nd.nch); ++c) src[c] = wp[c]; }
    // pre-record ring (interleaved)
    int64_t preCap = rt.preRec.empty() ? 0 : (int64_t)(rt.preRec.size() / ch);
    if (preCap > 0 && !midiTrack && !rt.recActive) {
      for (int i = 0; i < n; ++i) {
        float* f = &rt.preRec[(size_t)(rt.preRecPos * ch)];
        for (int c = 0; c < ch; ++c) f[c] = src[c] ? src[c][i] : 0.f;
        rt.preRecPos = (rt.preRecPos + 1) % preCap;
      }
      rt.preRecFill = std::min(preCap, rt.preRecFill + n);
    }
    int i = 0;
    while (i < n) {
      if (!recGate[i]) {
        if (rt.recActive) { RtEvent e; e.type = RtEvent::RecStop; e.ptr = &rt; e.frame = rt.capturePushed; e.abs = rtFrames + i; recEvents.push(e); rt.recActive = false; }
        ++i;
        continue;
      }
      int j = i + 1;
      while (j < n && recGate[j] && posArr[j] > posArr[j - 1]) ++j;
      if (rt.recActive && posArr[i] < (i > 0 ? posArr[i - 1] : rt.lastRecPos)) {  // loop wrap (also on a block boundary) -> new take
        RtEvent e; e.type = RtEvent::RecStop; e.ptr = &rt; e.frame = rt.capturePushed; e.abs = rtFrames + i; recEvents.push(e); rt.recActive = false;
      }
      if (!rt.recActive) {
        int64_t pre = midiTrack ? 0 : rt.preRecFill;
        RtEvent e; e.type = RtEvent::RecStart; e.ptr = &rt; e.frame = rt.capturePushed; e.t = posArr[i] - pre;
        e.a = midiTrack ? 1 : 0;
        e.b = nd.recMode == 1 ? 1 : nd.recMode == 2 ? 2 : 0;  // OUTPUT / OUTPUT_LATENCY_COMP: no device latency
        if (channel) { const Node& s = g.nodes[nd.srcNode]; const int live = liveSource(g, nd.srcNode); e.b = 3 + live; e.c = s.outTarget == -2 && nd.srcNode != g.master ? std::max(s.outLatency, g.masterLatency) : s.outLatency; }  // late by the plug-ins before it; by the device too when someone is playing
        e.abs = rtFrames + i;
        e.v = gen;
        recEvents.push(e);
        rt.recActive = true;
        if (pre > 0) {  // flush pre-record buffer first
          float tmp[kMaxCh];
          const float* tp[kMaxCh];
          for (int c = 0; c < ch; ++c) tp[c] = &tmp[c];
          for (int64_t k = 0; k < pre; ++k) {
            int64_t idx = (rt.preRecPos - pre + k + preCap) % preCap;
            for (int c = 0; c < ch; ++c) tmp[c] = rt.preRec[(size_t)(idx * ch + c)];
            rt.capture.write(tp, ch, 1);
          }
          rt.capturePushed += pre;
          rt.preRecFill = 0;
        }
      }
      if (!midiTrack) {
        const float* sp0[kMaxCh];
        for (int c = 0; c < ch; ++c) sp0[c] = src[c] ? src[c] + i : nullptr;
        size_t w = rt.capture.write(sp0, ch, (size_t)(j - i));
        if ((int)w < j - i) xruns.fetch_add(1, std::memory_order_relaxed);
        rt.capturePushed += (int64_t)w;
      }
      rt.lastRecPos = posArr[j - 1];
      i = j;
    }
  }
}

// Settings helpers: input level per hardware channel (max since the control side last read it) and a 1 kHz
// -18 dBFS test tone on outputs 1+2 (written first; the graph adds on top). No locks, no allocation.
void Engine::Impl::hwIo(const float* const* in, int nIn, float* const* out, int nOut, int n) {
  int ni = in ? std::min(nIn, kMaxCh) : 0;
  hwInCh.store(ni, std::memory_order_relaxed);
  for (int c = 0; c < ni; ++c) {
    if (!in[c]) continue;
    float pk = 0;
    for (int i = 0; i < n; ++i) pk = std::max(pk, std::fabs(in[c][i]));
    if (pk > hwInPeak[c].load(std::memory_order_relaxed)) hwInPeak[c].store(pk, std::memory_order_relaxed);
  }
  if (!testTone.load(std::memory_order_relaxed)) return;
  const double inc = 6.283185307179586 * 1000.0 / (sr > 0 ? sr : 48000);
  for (int i = 0; i < n; ++i) {
    float v = 0.125f * (float)std::sin(tonePhase);
    tonePhase += inc;
    if (tonePhase > 6.283185307179586) tonePhase -= 6.283185307179586;
    for (int c = 0; c < std::min(nOut, 2); ++c) if (out[c]) out[c][i] += v;
  }
}

void Engine::Impl::process(const float* const* in, int nInCh, float* const* out, int nOutCh, int n) {
  rt::ScopedRt rs;
  rt::flushDenormals();
  int64_t t0 = nowNanos();
  ++outBlock;
  for (int c = 0; c < nOutCh; ++c) if (out[c]) std::memset(out[c], 0, sizeof(float) * n);
  if (Graph* p = pending.exchange(nullptr, std::memory_order_acq_rel)) {
    if (rtGraph) for (auto& was : rtGraph->nodes) {  // tracks that are gone or play elsewhere now let go of their keys outside
      if (was.rt->midiOut < 0) continue;
      int now = -1;
      for (const auto& nd : p->nodes) if (nd.rt == was.rt && nd.midiOut >= 0) now = nd.midiOut << 5 | nd.midiOutCh;
      if (now != was.rt->midiOut) { letGoOutside(*was.rt); was.rt->midiOut = now; }
    }
    if (rtGraph) retired.push(rtGraph);
    rtGraph = p;
    if (!loopOverride) {
      bool ch = loopOn != p->loopOn || loopS != p->loopS || loopE != p->loopE;
      loopOn = p->loopOn; loopS = p->loopS; loopE = p->loopE;
      if (ch) locate((int64_t)position, dir);
    }
    if (!punchOverride) { punchOn = p->punchOn; punchS = p->punchS; punchE = p->punchE; }
    clickPdc.delay = std::min(p->masterLatency, (int)sr - 1);
  }
  TCmd c;
  while (cmds.pop(c)) handleCmd(c);
  if (isWaiting && tstate == TState::Rolling) setJump(waiting);
  Graph* gp = rtGraph;
  if (!gp || n <= 0) { if (n > 0) hwIo(in, nInCh, out, nOutCh, n); return; }
  Graph& g = *gp;
  int blk = std::min(g.maxBlock, (int)posArr.size());  // RT scratch and graph buffers both hold blk frames
  if (n > blk) {  // split large callbacks
    int done = 0;
    int nI = std::min(nInCh, kMaxCh), nO = std::min(nOutCh, kMaxCh);  // ip/op hold kMaxCh pointers
    while (done < n) {
      int m = std::min(blk, n - done);
      const float* ip[kMaxCh];
      float* op[kMaxCh];
      for (int k = 0; k < nI; ++k) ip[k] = in && in[k] ? in[k] + done : nullptr;
      for (int k = 0; k < nO; ++k) op[k] = out[k] ? out[k] + done : nullptr;
      process(in ? ip : nullptr, nI, op, nO, m);
      done += m;
    }
    return;
  }

  hwIo(in, nInCh, out, nOutCh, n);  // after the split: once per sub-block

  // ---- transport ----
  if (tstate == TState::Seeking) {
    if (offline || primedGen.load(std::memory_order_acquire) == gen || ++seekWait * n > sr * 0.5) {
      tstate = countInPending && countInPos < countInEnd ? TState::CountIn : TState::Rolling;
      if (tstate == TState::Rolling) countInPending = false;
    }
  }
  if (offline) { rt::ScopedNonRt nr; diskFill(g, true); }  // offline render/tests: synchronous disk reads (not RT)
  bool rolling = tstate == TState::Rolling;
  for (int i = 0; i < n; ++i) posArr[i] = rolling ? mapPos(*this, rollIdx + i * speed) : position;

  outNs = nowNanos() + (int64_t)((outLat.load() + g.masterLatency) * 1e9 / sr);  // what is played outside waits for the plug-ins too

  // ---- MIDI input for this block (offset = timestamp mapped into this block, one block late) ----
  blockMidiN = 0;
  {
    MidiInMsg m;
    int64_t blockNs = (int64_t)(n * 1e9 / sr);
    while (blockMidiN < (int)blockMidi.size() && midiIn.pop(m)) {
      int64_t fr = m.ts > 0 ? (int64_t)(((m.ts + blockNs) - t0) * sr / 1e9) : 0;
      m.ts = std::clamp<int64_t>(fr, 0, n - 1);
      blockMidi[blockMidiN++] = m;
    }
  }

  // ---- solo / audibility ----
  int N = (int)g.nodes.size();
  int W = (N + 63) / 64;
  uint64_t* soloSet = g.soloSet.data();  // sized at graph build (W words)
  std::fill(g.soloSet.begin(), g.soloSet.end(), 0);
  bool anySolo = false;
  for (int k = 0; k < N; ++k) {
    TrackRT& r = *g.nodes[k].rt;
    bool on = r.solo.load(std::memory_order_relaxed) && r.soloMode.load(std::memory_order_relaxed) == 0 && g.nodes[k].kind != Kind::Master;
    for (int v : g.nodes[k].vcas) on |= soloSet[v / 64] >> (v % 64) & 1;  // a VCA comes before what it controls
    if (!on) continue;
    soloSet[k / 64] |= 1ull << (k % 64);
    anySolo |= g.nodes[k].kind != Kind::Vca;  // one that controls nothing silences nothing
  }
  for (int k = 0; k < N; ++k) {
    Node& nd = g.nodes[k];
    bool a = true;
    if (anySolo && nd.kind != Kind::Master && nd.kind != Kind::Monitor && nd.kind != Kind::Vca && !nd.cue) {
      a = (soloSet[k / 64] >> (k % 64) & 1) || nd.rt->soloSafe.load(std::memory_order_relaxed);
      for (int w = 0; w < W && !a; ++w) a = (nd.anc[w] & soloSet[w]) || (nd.desc[w] & soloSet[w]);
    }
    g.audible[k] = a;
  }
  for (int k = N - 1; k >= 0; --k) {  // consumers come later in the order, so one pass from the end is enough
    Node& nd = g.nodes[k];
    if (anySolo && !g.audible[k]) {
      if (nd.outTarget >= 0 && g.audible[nd.outTarget] == 2) g.audible[k] = 2;
      for (auto& s : nd.sends) if (s.target >= 0 && (g.audible[s.target] == 2 || (s.sidechain && g.audible[s.target]))) g.audible[k] = 2;
    }
    if (anySolo && g.audible[k]) for (auto& f : nd.fx) if (f.sidechainSrc >= 0 && !g.audible[f.sidechainSrc] && !f.rt->bypass.load(std::memory_order_relaxed)) g.audible[f.sidechainSrc] = 2;
    if (anySolo && g.audible[k] && nd.inKind == 4 && nd.srcNode >= 0 && !g.audible[nd.srcNode]) g.audible[nd.srcNode] = 2;  // heard through the track that takes it in
    const float to = g.audible[k] == 1 ? 1.f : g.soloDim > 0 || g.audible[k] ? g.soloDim : nd.rt->route1;  // on its way to silence it stays as it was
    nd.rt->route0 = rtFrames && nd.rt->wasHeard ? nd.rt->route1 : to;  // at the very start (an export) there is nothing to fade from
    nd.rt->route1 = to;
    nd.rt->wasHeard = g.audible[k] || g.soloDim > 0;
    const float pre = g.audible[k] == 1 ? 1.f : g.soloDim;
    nd.rt->pre0 = rtFrames ? nd.rt->pre1 : pre;
    nd.rt->pre1 = pre;
  }

  for (auto& nd : g.nodes) {
    int ch = std::max(nd.nch, nd.outCh);
    for (int c = 0; c < ch; ++c) { std::memset(nd.in[c], 0, sizeof(float) * n); if (nd.sc[c]) std::memset(nd.sc[c], 0, sizeof(float) * n); }
    nd.midiInN = 0;
  }
  std::memset(g.listen[0].data(), 0, sizeof(float) * n);
  std::memset(g.listen[1].data(), 0, sizeof(float) * n);
  listenOn[0] = 0;
  for (int k = 0; k < N; ++k) processNode(g, k, in, nInCh, n, rolling);
  panicPending = panicAll = false;

  // ---- outputs ----
  bool listenReplace = listenOn[0] && g.monitor < 0;
  for (auto& om : g.outMaps) {
    if (om.hwCh >= nOutCh || !out[om.hwCh]) continue;
    Node& nd = g.nodes[om.node];
    if (om.srcCh >= nd.outCh) continue;
    if (mono.load(std::memory_order_relaxed) && (om.node == g.master || om.node == g.monitor) && nd.outCh >= 2) {  // only for listening: an export has an engine of its own
      const bool hear = listenOn[0] && (listenReplace || om.node == g.monitor);
      const float *a = hear ? g.listen[0].data() : nd.b[0], *b = hear ? g.listen[1].data() : nd.b[1];
      for (int i = 0; i < n; ++i) out[om.hwCh][i] += .5f * (a[i] + b[i]);
      continue;
    }
    const float* s = (listenReplace && om.node == g.master) ? g.listen[std::min(om.srcCh, 1)].data()
                     : (om.node == g.monitor && listenOn[0]) ? g.listen[std::min(om.srcCh, 1)].data() : nd.b[om.srcCh];
    if (nd.rt->route0 != 1 || nd.rt->route1 != 1) for (int i = 0; i < n; ++i) out[om.hwCh][i] += s[i] * (nd.rt->route0 + (nd.rt->route1 - nd.rt->route0) * float(i + 1) / float(n));
    else for (int i = 0; i < n; ++i) out[om.hwCh][i] += s[i];
  }
  metronomeBlock(g, n);
  for (auto& om : g.outMaps)
    if (om.node == g.master && om.hwCh < nOutCh && out[om.hwCh])
      for (int i = 0; i < n; ++i) out[om.hwCh][i] += clickBuf[i];
  for (int c = 0; c < nOutCh; ++c) if (out[c]) rt::sanitize(out[c], n);  // never hand NaN/Inf to the driver
  midiClockBlock(g, n);
  recordBlock(g, in, nInCh, n);
  preview.mix(out, nOutCh, n, sr, tstate == TState::Rolling ? g.tempo.qnAt(posArr[0] / sr) : -1);

  // ---- round-trip latency measurement ----
  if (latState) {
    // latCount = frames from the impulse (frame 0 of the emitting block) to frame 0 of the current block
    if (latState == 1 && nOutCh > 0 && out[0]) { out[0][0] = 0.9f; latState = 2; latCount = n; }
    else if (latState == 2) {
      for (int i = 0; i < n && latState == 2; ++i) {
        if (in && nInCh > 0 && in[0] && std::fabs(in[0][i]) > 0.3f) {
          RtEvent e; e.type = RtEvent::Latency; e.v = (double)(latCount + i); rtEvents.push(e); latState = 0;
        }
      }
      latCount += n;
      if (latState == 2 && latCount > sr) { RtEvent e; e.type = RtEvent::Latency; e.v = -1; rtEvents.push(e); latState = 0; }
    }
  }

  // ---- advance ----
  if (rolling) {
    const double before = position;
    rollIdx += n * speed;
    position = mapPos(*this, rollIdx);
    auto passed = [&](int64_t at) { return before < (double)at && position >= (double)at && position - before < n * speed + 1.5; };
    // auto-stop at the range end (block accurate); ignored when playback started < 50 ms before it (ReaSet pre-roll race)
    if (stopAtE > 0 && !(loopOn && stopAtE > loopS && stopAtE <= loopE) && dir > 0 && passed(stopAtE) && !(pos0 < stopAtE && pos0 >= stopAtE - 0.05 * sr)) {
      tstate = TState::Stopped; recording = false; panicPending = true; position = (double)stopAtE;
    } else if (late.on && passed(late.at)) {
      jump = late; jump.on = late.repeat; late.on = false;
      locate(jump.to, dir);
      softIn = true;
    } else softIn = false;
    if (softTo >= 0) { if (tstate == TState::Rolling) { locate(softTo, dir); softIn = true; } else position = (double)softTo; softTo = -1; }
  }
  pubPos.store(position, std::memory_order_relaxed);
  pubState.store((int)tstate, std::memory_order_relaxed);
  pubRecording.store(recording && rolling, std::memory_order_relaxed);
  pubLooping.store(loopOn, std::memory_order_relaxed);
  pubMetro.store(metronome, std::memory_order_relaxed);
  pubCountIn.store(tstate == TState::CountIn, std::memory_order_relaxed);
  rtFrames += n;
  double el = (double)(nowNanos() - t0), budget = n * 1e9 / sr;
  float load = (float)(el / budget);
  cpuLoad.store(cpuLoad.load(std::memory_order_relaxed) * 0.9f + load * 0.1f, std::memory_order_relaxed);
}

}  // namespace sonora
