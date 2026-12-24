// Small DSP building blocks used by core: pan laws, fade curves, biquad, envelopes, dither, resampler.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sonora {

constexpr double kPi = 3.14159265358979323846;

// ---------------- pan ----------------
enum class PanLaw { ConstPower3dB = 0, Linear6dB = 1, Compromise4_5dB = 2, Balance0dB = 3 };
enum class PanMode { Stereo = 0, Balance = 1, Dual = 2 };  // stereo = width + pan

// gains for a mono source at pan p in [-1,1]
inline void panGains(PanLaw law, float p, float& l, float& r) {
  double x = (std::clamp(p, -1.f, 1.f) + 1.0) * 0.5;
  switch (law) {
    case PanLaw::ConstPower3dB: l = (float)std::cos(x * kPi / 2); r = (float)std::sin(x * kPi / 2); break;
    case PanLaw::Linear6dB: l = (float)(1 - x); r = (float)x; break;
    case PanLaw::Compromise4_5dB:
      l = (float)std::sqrt((1 - x) * std::cos(x * kPi / 2));
      r = (float)std::sqrt(x * std::sin(x * kPi / 2));
      break;
    case PanLaw::Balance0dB: l = (float)std::min(1.0, 2 * (1 - x)); r = (float)std::min(1.0, 2 * x); break;
  }
}

// ---------------- fades ----------------
// x in [0,1] -> gain for a fade-in (model FadeShape order). Fade-out uses fadeCurve(shape, 1-x).
enum FadeShape { FadeLinear = 0, FadeFast = 1, FadeSlow = 2, FadeSmooth = 3, FadeSharp = 4, FadeEqualPower = 5 };
inline float fadeCurve(int shape, double x) {
  x = std::clamp(x, 0.0, 1.0);
  switch (shape) {
    case FadeFast: return (float)(1 - (1 - x) * (1 - x));
    case FadeSlow: return (float)(x * x);
    case FadeSmooth: return (float)(x * x * (3 - 2 * x));
    case FadeSharp: return x <= 0 ? 0.f : (float)std::pow(10.0, (x - 1) * 3.0);  // dB-linear, -60 dB .. 0 dB
    case FadeEqualPower: return (float)std::sin(x * kPi / 2);
    default: return (float)x;
  }
}

// ---------------- envelope (automation / clip gain), shapes = model CurveShape ----------------
enum EnvShape { EnvLinear = 0, EnvSquare = 1, EnvSlow = 2, EnvFast = 3, EnvBezier = 4 };
struct EnvPoint { double t; double v; int shape; double tension; };  // t in samples once built

class Envelope {
 public:
  std::vector<EnvPoint> pts;  // sorted by t
  double def = 0;
  bool empty() const { return pts.empty(); }
  // Sequential evaluation with a cursor hint (RT-safe, O(1) amortised for forward playback).
  double valueAt(double t, size_t& hint) const {
    if (pts.empty()) return def;
    if (t <= pts.front().t) { hint = 0; return pts.front().v; }
    if (t >= pts.back().t) { hint = pts.size() - 1; return pts.back().v; }
    if (hint >= pts.size() || pts[hint].t > t) hint = upper(t);
    while (hint + 1 < pts.size() && pts[hint + 1].t <= t) ++hint;
    const auto& a = pts[hint];
    const auto& b = pts[hint + 1];
    double u = b.t == a.t ? 1.0 : (t - a.t) / (b.t - a.t);
    return a.v + (b.v - a.v) * shapeCurve(a.shape, a.tension, u);
  }
  double valueAt(double t) const { size_t h = 0; return valueAt(t, h); }
  static double shapeCurve(int shape, double tension, double u) {
    switch (shape) {
      case EnvSquare: return 0;
      case EnvSlow: return u * u * u;
      case EnvFast: return 1 - (1 - u) * (1 - u) * (1 - u);
      case EnvBezier: return u + std::clamp(tension, -1.0, 1.0) * u * (1 - u);
      default: return u;
    }
  }

 private:
  size_t upper(double t) const {
    size_t lo = 0, hi = pts.size();
    while (hi - lo > 1) { size_t m = (lo + hi) / 2; if (pts[m].t <= t) lo = m; else hi = m; }
    return lo;
  }
};

// ---------------- one-pole smoother (de-zipper for user param changes) ----------------
struct Smoother {
  float cur = 0, coef = 0;
  bool init = false;
  void setTime(double sr, double ms) { coef = (float)std::exp(-1.0 / (sr * ms * 0.001)); }
  void set(float v) { cur = v; init = true; }
  float next(float target) {
    if (!init) { cur = target; init = true; }
    cur = target + (cur - target) * coef;
    if (std::fabs(cur - target) < 1e-7f) cur = target;
    return cur;
  }
};

// ---------------- biquad (TDF2) ----------------
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  inline double process(double x) {
    double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void reset() { z1 = z2 = 0; }
};

// ---------------- dither ----------------
struct Dither {
  uint32_t seed = 0x12345678u;
  float err[64] = {0};
  bool shape = false;
  inline float rnd() { seed = seed * 1664525u + 1013904223u; return (float)((seed >> 8) * (1.0 / 16777216.0)) - 0.5f; }
  // returns value quantised to `bits` with TPDF (+1st-order noise shaping if shape)
  inline float process(int ch, float x, int bits) {
    float q = (float)(1 << (bits - 1));
    float v = x * q;
    if (shape) v -= err[ch & 63];
    float d = rnd() + rnd();
    float o = std::round(v + d);
    if (shape) err[ch & 63] = o - v;
    return o / q;
  }
};

// ---------------- windowed-sinc resampler (Kaiser, polyphase table) ----------------
class Resampler {
 public:
  Resampler() = default;
  Resampler(int nch, double inRate, double outRate, int halfTaps = 64, int phases = 512) { init(nch, inRate, outRate, halfTaps, phases); }
  void init(int nch, double inRate, double outRate, int halfTaps = 64, int phases = 512);
  void reset();
  double ratio() const { return step_; }  // input frames per output frame
  // Push planar input; produces up to outCap frames into out (planar). Returns produced frames.
  size_t process(const float* const* in, size_t nIn, float* const* out, size_t outCap);
  // Flush with zeros (end of stream). Produces remaining tail frames.
  size_t flush(float* const* out, size_t outCap);
  // Whole-buffer convenience (offline).
  static std::vector<std::vector<float>> convert(const std::vector<std::vector<float>>& in, double inRate, double outRate);

 private:
  size_t produce(float* const* out, size_t outCap);
  int nch_ = 0, H_ = 64, P_ = 512;
  double step_ = 1, pos_ = 0;
  std::vector<float> table_;                 // h(j/P), j in [0, H*P+1]
  std::vector<std::vector<float>> buf_;       // per-channel input fifo
  size_t inTotal_ = 0;
  double outTotal_ = 0;
};

}  // namespace sonora
