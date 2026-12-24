// SONORA dsp: shared primitives. Header-only, RT-safe (no alloc in process paths after prepare()).
#pragma once
#include "sonora/processor.h"
#include "sonora/processor_registry.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#if defined(__SSE__) || defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace sonora { namespace dsp {

constexpr float  kPi  = 3.14159265358979323846f;
constexpr double kPiD = 3.14159265358979323846;
constexpr int kMaxCh = 8;

inline float dB2lin(float d) { return std::pow(10.f, d * 0.05f); }
inline float lin2dB(float l) { return 20.f * std::log10(std::max(l, 1e-9f)); }
inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
inline float midi2hz(float n) { return 440.f * std::pow(2.f, (n - 69.f) / 12.f); }
inline float hz2midi(float f) { return 69.f + 12.f * std::log2(f / 440.f); }
inline float fastTanh(float x) { if (x > 3.f) return 1.f; if (x < -3.f) return -1.f; float x2 = x * x; return x * (27.f + x2) / (27.f + 9.f * x2); }
inline float undenorm(float x) { return (std::fabs(x) < 1e-20f) ? 0.f : x; }

// Enable flush-to-zero / denormals-are-zero on the calling thread (cheap, call at process() start).
struct DenormGuard {
  DenormGuard() {
#if defined(__SSE__) || defined(__x86_64__) || defined(_M_X64)
    old_ = _mm_getcsr(); _mm_setcsr(old_ | 0x8040);
#elif defined(__aarch64__)
    uint64_t f; asm volatile("mrs %0, fpcr" : "=r"(f)); old_ = f; f |= (1ull << 24); asm volatile("msr fpcr, %0" ::"r"(f));
#endif
  }
  ~DenormGuard() {
#if defined(__SSE__) || defined(__x86_64__) || defined(_M_X64)
    _mm_setcsr((unsigned)old_);
#elif defined(__aarch64__)
    uint64_t f = old_; asm volatile("msr fpcr, %0" ::"r"(f));
#endif
  }
  uint64_t old_ = 0;
};

// One-pole parameter smoother.
struct Smooth {
  float cur = 0, tgt = 0, a = 0.001f; bool init = false;
  void setTime(float sec, double sr) { a = 1.f - std::exp(-1.f / std::max(1e-5f, sec * (float)sr)); }
  void set(float t) { tgt = t; if (!init) { cur = t; init = true; } }
  void snap(float t) { cur = tgt = t; init = true; }
  inline float next() { cur += a * (tgt - cur); return cur; }
};

// Extra analysis feeds (meters, spectra, gain reduction ...). dynamic_cast a Processor* to FeedSource.
struct FeedSource {
  virtual ~FeedSource() = default;
  virtual int feedCount() const = 0;
  virtual const char* feedName(int idx) const = 0;
  // copies up to cap floats, returns number copied. Safe to call from UI thread.
  virtual int readFeed(int idx, float* out, int cap) const = 0;
};
// Lock-free-ish float array published by audio thread (relaxed atomics; tearing across elements is harmless for meters).
template <int N> struct Feed {
  std::atomic<float> v[N];
  Feed() { for (auto& x : v) x.store(0.f, std::memory_order_relaxed); }
  void put(const float* in, int n) { for (int i = 0; i < n && i < N; ++i) v[i].store(in[i], std::memory_order_relaxed); }
  void put1(int i, float x) { v[i].store(x, std::memory_order_relaxed); }
  int get(float* out, int cap) const { int n = std::min(cap, N); for (int i = 0; i < n; ++i) out[i] = v[i].load(std::memory_order_relaxed); return n; }
};

// ---------------------------------------------------------------- Processor base (param table, atomics, state)
class Base : public Processor {
 public:
  static constexpr int kMaxParams = 160;
  void prepare(double sr, int maxBlock) override { sr_ = sr; maxBlock_ = maxBlock; onPrepare(); reset(); }
  int paramCount() const override { return np_; }
  ParamInfo paramInfo(int i) const override { return (i >= 0 && i < np_) ? info_[i] : ParamInfo{-1, "", "", 0, 0, 0, false, 0}; }
  void setParam(int id, float v) override { if (id >= 0 && id < np_) v_[id].store(clampf(v, info_[id].min, info_[id].max), std::memory_order_relaxed); }
  float getParam(int id) const override { return (id >= 0 && id < np_) ? v_[id].load(std::memory_order_relaxed) : 0.f; }
  // State: 'SNR1' | u32 nparams | floats | u32 extraLen | extra. Returns required size; writes only if cap suffices (else returns 0).
  size_t saveState(uint8_t* buf, size_t cap) const override {
    std::vector<uint8_t> ex; saveExtra(ex);
    size_t need = 8 + 4 * (size_t)np_ + 4 + ex.size();
    if (!buf || cap < need) return buf ? 0 : need;
    uint32_t magic = 0x31524e53, n = np_, el = (uint32_t)ex.size();
    std::memcpy(buf, &magic, 4); std::memcpy(buf + 4, &n, 4);
    for (int i = 0; i < np_; ++i) { float f = getParam(i); std::memcpy(buf + 8 + 4 * i, &f, 4); }
    std::memcpy(buf + 8 + 4 * np_, &el, 4);
    if (el) std::memcpy(buf + 12 + 4 * np_, ex.data(), el);
    return need;
  }
  bool loadState(const uint8_t* buf, size_t n) override {
    if (!buf || n < 12) return false;
    uint32_t magic, cnt; std::memcpy(&magic, buf, 4); std::memcpy(&cnt, buf + 4, 4);
    if (magic != 0x31524e53 || n < 8 + 4 * (size_t)cnt + 4) return false;
    for (uint32_t i = 0; i < cnt && (int)i < np_; ++i) { float f; std::memcpy(&f, buf + 8 + 4 * i, 4); setParam((int)i, f); }
    uint32_t el; std::memcpy(&el, buf + 8 + 4 * cnt, 4);
    if (el && 12 + 4 * (size_t)cnt + el <= n) return loadExtra(buf + 12 + 4 * cnt, el);
    return true;
  }
  double sampleRate() const { return sr_; }
 protected:
  int add(const char* name, const char* unit, float mn, float mx, float df, bool stepped = false, int steps = 0) {
    int id = np_++; info_[id] = ParamInfo{id, name, unit, mn, mx, df, stepped, steps}; v_[id].store(df); return id;
  }
  float p(int id) const { return v_[id].load(std::memory_order_relaxed); }
  bool pb(int id) const { return p(id) >= 0.5f; }
  int pi(int id) const { return (int)std::lround(p(id)); }
  virtual void onPrepare() {}
  virtual void saveExtra(std::vector<uint8_t>&) const {}
  virtual bool loadExtra(const uint8_t*, size_t) { return true; }
  static int chans(const AudioBuf& a) { return std::min(a.nch, kMaxCh); }
  double sr_ = 48000; int maxBlock_ = 512;
 private:
  int np_ = 0; ParamInfo info_[kMaxParams]; std::atomic<float> v_[kMaxParams];
};

// Convenience for string-bearing state blobs.
inline void putU32(std::vector<uint8_t>& o, uint32_t x) { for (int i = 0; i < 4; ++i) o.push_back((x >> (8 * i)) & 255); }
inline uint32_t getU32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// ---------------------------------------------------------------- FFT (radix-2, in place, split complex)
class FFT {
 public:
  FFT() {}
  explicit FFT(int n) { init(n); }
  void init(int n) {
    n_ = n; cs_.resize(n / 2); sn_.resize(n / 2); rev_.resize(n);
    int lg = 0; while ((1 << lg) < n) ++lg;
    for (int i = 0; i < n; ++i) { int r = 0; for (int b = 0; b < lg; ++b) if (i & (1 << b)) r |= 1 << (lg - 1 - b); rev_[i] = r; }
    for (int i = 0; i < n / 2; ++i) { cs_[i] = (float)std::cos(2 * kPiD * i / n); sn_[i] = (float)std::sin(2 * kPiD * i / n); }
  }
  int size() const { return n_; }
  void forward(float* re, float* im) const { run(re, im, -1.f); }
  void inverse(float* re, float* im) const { run(re, im, 1.f); const float s = 1.f / n_; for (int i = 0; i < n_; ++i) { re[i] *= s; im[i] *= s; } }
 private:
  void run(float* re, float* im, float sgn) const {
    const int n = n_;
    for (int i = 0; i < n; ++i) { int j = rev_[i]; if (j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); } }
    for (int len = 2; len <= n; len <<= 1) {
      int half = len >> 1, step = n / len;
      for (int i = 0; i < n; i += len)
        for (int k = 0; k < half; ++k) {
          float wr = cs_[k * step], wi = sgn * sn_[k * step];
          int a = i + k, b = a + half;
          float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
          re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
        }
    }
  }
  int n_ = 0; std::vector<float> cs_, sn_; std::vector<int> rev_;
};

// ---------------------------------------------------------------- Biquad (double precision state)
struct BiquadCoef { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
enum class FT { Lowpass, Highpass, Bandpass, Notch, Peak, LowShelf, HighShelf, Allpass, LP1, HP1 };
inline BiquadCoef makeBiquad(FT t, double sr, double f, double q, double gainDb = 0) {
  f = std::min(std::max(f, 5.0), sr * 0.49); q = std::max(q, 0.05);
  double w = 2 * kPiD * f / sr, cw = std::cos(w), sw = std::sin(w), al = sw / (2 * q), A = std::pow(10.0, gainDb / 40), b0, b1, b2, a0, a1, a2;
  switch (t) {
    case FT::Lowpass: b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case FT::Highpass: b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case FT::Bandpass: b0 = al; b1 = 0; b2 = -al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case FT::Notch: b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case FT::Peak: b0 = 1 + al * A; b1 = -2 * cw; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * cw; a2 = 1 - al / A; break;
    case FT::LowShelf: { double s = 2 * std::sqrt(A) * al; b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s);
      a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s; break; }
    case FT::HighShelf: { double s = 2 * std::sqrt(A) * al; b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s);
      a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s; break; }
    case FT::Allpass: b0 = 1 - al; b1 = -2 * cw; b2 = 1 + al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
    case FT::LP1: { double k = std::tan(w / 2); b0 = k / (1 + k); b1 = b0; b2 = 0; a0 = 1; a1 = (k - 1) / (k + 1); a2 = 0; break; }
    case FT::HP1: default: { double k = std::tan(w / 2); b0 = 1 / (1 + k); b1 = -b0; b2 = 0; a0 = 1; a1 = (k - 1) / (k + 1); a2 = 0; break; }
  }
  BiquadCoef c; c.b0 = b0 / a0; c.b1 = b1 / a0; c.b2 = b2 / a0; c.a1 = a1 / a0; c.a2 = a2 / a0; return c;
}
struct Biquad {
  BiquadCoef c; double z1 = 0, z2 = 0;
  inline float process(float x) {
    double y = c.b0 * x + z1; z1 = c.b1 * x - c.a1 * y + z2; z2 = c.b2 * x - c.a2 * y;
    if (std::fabs(z1) < 1e-25) z1 = 0; if (std::fabs(z2) < 1e-25) z2 = 0;
    return (float)y;
  }
  void reset() { z1 = z2 = 0; }
  void set(FT t, double sr, double f, double q, double g = 0) { c = makeBiquad(t, sr, f, q, g); }
  // magnitude response at normalised w (rad/sample)
  double mag(double w) const {
    double cw = std::cos(w), sw = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    double nr = c.b0 + c.b1 * cw + c.b2 * c2, ni = -(c.b1 * sw + c.b2 * s2), dr = 1 + c.a1 * cw + c.a2 * c2, di = -(c.a1 * sw + c.a2 * s2);
    return std::sqrt((nr * nr + ni * ni) / std::max(1e-30, dr * dr + di * di));
  }
};
// Butterworth cascade (order 1..16) low/high pass
struct ButterCascade {
  static constexpr int kMaxSec = 8; Biquad s[kMaxSec][kMaxCh]; int nsec = 0;
  void design(bool hp, double sr, double f, int order) {
    order = std::max(1, std::min(16, order)); nsec = 0;
    if (order & 1) { BiquadCoef c = makeBiquad(hp ? FT::HP1 : FT::LP1, sr, f, 0.7); for (int ch = 0; ch < kMaxCh; ++ch) s[nsec][ch].c = c; ++nsec; }
    for (int k = 0; k < order / 2; ++k) {
      double q = 1.0 / (2.0 * std::cos(kPiD * (2 * k + 1) / (2.0 * order)));
      BiquadCoef c = makeBiquad(hp ? FT::Highpass : FT::Lowpass, sr, f, q);
      for (int ch = 0; ch < kMaxCh; ++ch) s[nsec][ch].c = c; ++nsec;
    }
  }
  inline float process(int ch, float x) { for (int i = 0; i < nsec; ++i) x = s[i][ch].process(x); return x; }
  double mag(double w) const { double m = 1; for (int i = 0; i < nsec; ++i) m *= s[i][0].mag(w); return m; }
  void reset() { for (auto& r : s) for (auto& b : r) b.reset(); }
};

// ---------------------------------------------------------------- Delay line w/ fractional (cubic Hermite) read
class DelayLine {
 public:
  void init(int maxSamples) { int n = 1; while (n < maxSamples + 4) n <<= 1; buf_.assign(n, 0.f); mask_ = n - 1; w_ = 0; }
  void clear() { std::fill(buf_.begin(), buf_.end(), 0.f); }
  inline void push(float x) { buf_[w_] = x; w_ = (w_ + 1) & mask_; }
  inline float tap(int d) const { return buf_[(w_ - 1 - d) & mask_]; }  // d>=0 samples back (0 = last pushed)
  inline float read(float d) const {
    int i = (int)d; float f = d - i;
    float y0 = tap(std::max(i - 1, 0)), y1 = tap(i), y2 = tap(i + 1), y3 = tap(i + 2);
    if (i < 1) y0 = y1 + (y1 - y2);
    float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
  }
  int size() const { return (int)buf_.size(); }
 private:
  std::vector<float> buf_; int mask_ = 1, w_ = 0;
};

// ---------------------------------------------------------------- LFO
struct LFO {
  float ph = 0;
  static float shape(int type, float p) {  // 0 sine 1 tri 2 saw 3 square 4 s&h-ish (handled by caller)
    switch (type) {
      case 0: return std::sin(2 * kPi * p);
      case 1: return 4.f * std::fabs(p - 0.5f) - 1.f;
      case 2: return 2.f * p - 1.f;
      default: return p < 0.5f ? 1.f : -1.f;
    }
  }
  inline float tick(int type, float hz, double sr, float phaseOff = 0) {
    float v = shape(type, std::fmod(ph + phaseOff, 1.f)); ph += hz / (float)sr; if (ph >= 1.f) ph -= std::floor(ph); return v;
  }
};

// ---------------------------------------------------------------- Envelope follower
struct EnvFollower {
  float env = 0, ac = 0, rc = 0;
  void set(float attMs, float relMs, double sr) { ac = std::exp(-1.f / (std::max(0.01f, attMs) * 0.001f * (float)sr)); rc = std::exp(-1.f / (std::max(0.01f, relMs) * 0.001f * (float)sr)); }
  inline float process(float x) { x = std::fabs(x); env = x > env ? ac * (env - x) + x : rc * (env - x) + x; return env; }
};

// Sliding-window maximum (monotone deque) for lookahead limiter / true-peak.
class SlidingMax {
 public:
  void init(int win) { win_ = std::max(1, win); n_ = 1; while (n_ < win_ + 2) n_ <<= 1; val_.assign(n_, 0.f); idx_.assign(n_, 0); head_ = tail_ = 0; t_ = 0; }
  float push(float x) {
    while (tail_ != head_ && val_[(tail_ - 1) & (n_ - 1)] <= x) --tail_;
    val_[tail_ & (n_ - 1)] = x; idx_[tail_ & (n_ - 1)] = t_; ++tail_;
    while (idx_[head_ & (n_ - 1)] <= t_ - win_) ++head_;
    ++t_; return val_[head_ & (n_ - 1)];
  }
  void clear() { head_ = tail_ = 0; t_ = 0; }
 private:
  int win_ = 1, n_ = 2, head_ = 0, tail_ = 0; long t_ = 0; std::vector<float> val_; std::vector<long> idx_;
};

// 4x polyphase-ish oversampler: simple 2x stages with a long-ish half-band FIR (31 taps). Latency reported.
class Oversampler2x {
 public:
  Oversampler2x() { design(); reset(); }
  static constexpr int kTaps = 31;  // latency (kTaps-1)/2 samples at the 2x rate => ~ 7.5 base samples per 2x pair; reported as 8
  void reset() { std::memset(up_, 0, sizeof up_); std::memset(dn_, 0, sizeof dn_); pu_ = pd_ = 0; }
  // upsample one sample -> two
  inline void up(float x, float& o0, float& o1) {
    up_[pu_] = x; // polyphase: even outputs from h[2k], odd from h[2k+1] (taps pre-scaled by 2)
    float a = 0, b = 0;
    for (int k = 0; k < (kTaps + 1) / 2; ++k) { a += h_[2 * k] * up_[(pu_ - k) & 15]; }
    for (int k = 0; k < kTaps / 2; ++k) { b += h_[2 * k + 1] * up_[(pu_ - k) & 15]; }
    pu_ = (pu_ + 1) & 15; o0 = a * 2.f; o1 = b * 2.f;
  }
  inline float down(float x0, float x1) {
    dn_[pd_ & 63] = x0; dn_[(pd_ + 1) & 63] = x1; pd_ = (pd_ + 2) & 63;
    float y = 0; for (int k = 0; k < kTaps; ++k) y += h_[k] * dn_[(pd_ - 1 - k) & 63];
    return y;
  }
  static int latency() { return 15; }
 private:
  void design() {
    const int M = (kTaps - 1) / 2; double s = 0;
    for (int i = 0; i < kTaps; ++i) {
      double n = i - M, w = 0.42 - 0.5 * std::cos(2 * kPiD * i / (kTaps - 1)) + 0.08 * std::cos(4 * kPiD * i / (kTaps - 1));
      double sinc = n == 0 ? 0.5 : std::sin(kPiD * n * 0.5) / (kPiD * n); h_[i] = (float)(sinc * w); s += h_[i];
    }
    for (int i = 0; i < kTaps; ++i) h_[i] = (float)(h_[i] / s);
  }
  float h_[kTaps], up_[16], dn_[64]; int pu_ = 0, pd_ = 0;
};

// ---------------------------------------------------------------- Partitioned FFT convolver (uniform partitions, mono IR -> mono stream)
class PartConvolver {
 public:
  // blockSize: power of 2 (partition length). IR is copied. Not RT-safe to call setIR (do it off-thread or pre-process).
  void init(int blockSize, const float* ir, int irLen) {
    B_ = blockSize; fft_.init(2 * B_);
    np_ = std::max(1, (irLen + B_ - 1) / B_);
    fr_.assign((size_t)np_ * B_ * 2, 0.f); fi_.assign((size_t)np_ * B_ * 2, 0.f);
    std::vector<float> re(2 * B_), im(2 * B_);
    for (int p = 0; p < np_; ++p) {
      std::fill(re.begin(), re.end(), 0.f); std::fill(im.begin(), im.end(), 0.f);
      for (int i = 0; i < B_; ++i) { int s = p * B_ + i; if (s < irLen) re[i] = ir[s]; }
      fft_.forward(re.data(), im.data());
      std::memcpy(&fr_[(size_t)p * 2 * B_], re.data(), 2 * B_ * 4); std::memcpy(&fi_[(size_t)p * 2 * B_], im.data(), 2 * B_ * 4);
    }
    xr_.assign((size_t)np_ * 2 * B_, 0.f); xi_.assign((size_t)np_ * 2 * B_, 0.f);
    ar_.assign(2 * B_, 0.f); ai_.assign(2 * B_, 0.f); in_.assign(2 * B_, 0.f); out_.assign(B_, 0.f); tr_.assign(2 * B_, 0.f); ti_.assign(2 * B_, 0.f);
    pos_ = 0; head_ = 0;
  }
  bool ready() const { return np_ > 0 && B_ > 0; }
  int block() const { return B_; }
  void reset() { std::fill(xr_.begin(), xr_.end(), 0.f); std::fill(xi_.begin(), xi_.end(), 0.f); std::fill(in_.begin(), in_.end(), 0.f); std::fill(out_.begin(), out_.end(), 0.f); pos_ = 0; head_ = 0; }
  // Process one sample; adds B_ samples of latency.
  inline float tick(float x) {
    in_[B_ + pos_] = x; float y = out_[pos_]; ++pos_;
    if (pos_ == B_) { runBlock(); pos_ = 0; }
    return y;
  }
 private:
  void runBlock() {
    std::memcpy(tr_.data(), in_.data(), 2 * B_ * 4); std::fill(ti_.begin(), ti_.end(), 0.f);
    fft_.forward(tr_.data(), ti_.data());
    head_ = (head_ + np_ - 1) % np_;
    std::memcpy(&xr_[(size_t)head_ * 2 * B_], tr_.data(), 2 * B_ * 4); std::memcpy(&xi_[(size_t)head_ * 2 * B_], ti_.data(), 2 * B_ * 4);
    std::fill(ar_.begin(), ar_.end(), 0.f); std::fill(ai_.begin(), ai_.end(), 0.f);
    for (int p = 0; p < np_; ++p) {
      const float *xr = &xr_[(size_t)((head_ + p) % np_) * 2 * B_], *xi = &xi_[(size_t)((head_ + p) % np_) * 2 * B_];
      const float *fr = &fr_[(size_t)p * 2 * B_], *fi = &fi_[(size_t)p * 2 * B_];
      for (int k = 0; k < 2 * B_; ++k) { ar_[k] += xr[k] * fr[k] - xi[k] * fi[k]; ai_[k] += xr[k] * fi[k] + xi[k] * fr[k]; }
    }
    fft_.inverse(ar_.data(), ai_.data());
    std::memcpy(out_.data(), ar_.data() + B_, B_ * 4);
    std::memcpy(in_.data(), in_.data() + B_, B_ * 4);
  }
  FFT fft_; int B_ = 0, np_ = 0, pos_ = 0, head_ = 0;
  std::vector<float> fr_, fi_, xr_, xi_, ar_, ai_, in_, out_, tr_, ti_;
};

inline float hann(int i, int n) { return 0.5f - 0.5f * std::cos(2 * kPi * i / n); }

}}  // namespace
namespace sonora { namespace dsp {
// Tempo-sync divisions: 0 free, 1..14 note values (1/1 .. 1/16T). Returns length in beats (0 = free).
inline float syncBeats(int i) { static const float b[15] = {0, 4, 2, 1, .5f, .25f, .125f, 3, 1.5f, .75f, .375f, 4.f / 3, 2.f / 3, 1.f / 3, 1.f / 6}; return b[std::max(0, std::min(14, i))]; }
inline float syncHz(int div, float freeHz, double bpm) { float b = syncBeats(div); return b > 0 ? (float)((bpm > 1 ? bpm : 120.0) / 60.0 / b) : freeHz; }
// Stateful DC blocker
struct DCBlock { float x1 = 0, y1 = 0; inline float tick(float x) { float y = x - x1 + 0.9975f * y1; x1 = x; y1 = std::fabs(y) < 1e-20f ? 0.f : y; return y1; } };
}}
