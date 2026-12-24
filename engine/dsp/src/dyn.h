#pragma once
#include "base.h"
namespace sonora { namespace dsp {
// Static gain computer (dB domain): returns gain reduction in dB (>=0) for input level, soft knee.
inline float compGR(float lvl, float thr, float ratio, float knee) {
  float over = lvl - thr, slope = 1.f - 1.f / std::max(ratio, 1.f);
  if (knee > 0.01f && 2 * over > -knee && 2 * over < knee) { float x = over + knee * 0.5f; return slope * x * x / (2 * knee); }
  return over > 0 ? slope * over : 0.f;
}
inline float expGR(float lvl, float thr, float ratio, float range) {  // downward expander GR in dB (>=0, capped at range)
  float under = thr - lvl; return under > 0 ? std::min(under * (ratio - 1.f), range) : 0.f;
}
// Smooths a dB value with separate attack (rising) and release (falling) coefficients.
struct AR {
  float v = 0, a = 0, r = 0;
  void set(float aMs, float rMs, double sr) { a = std::exp(-1.f / (std::max(0.01f, aMs) * 0.001f * (float)sr)); r = std::exp(-1.f / (std::max(0.01f, rMs) * 0.001f * (float)sr)); }
  inline float tick(float x) { float c = x > v ? a : r; v = c * v + (1 - c) * x; return v; }
};
}}
namespace sonora { namespace dsp {
// 4x true-peak estimator (8-tap windowed sinc at 3 fractional phases). push() returns max(|x|, interpolated peaks).
struct TruePeak {
  float h[8] = {}, k[3][8];
  TruePeak() { for (int ph = 0; ph < 3; ++ph) { float f = 0.25f * (ph == 0 ? 2 : ph == 1 ? 1 : 3), sum = 0; for (int i = 0; i < 8; ++i) { float x = i - 3 - f, sinc = std::fabs(x) < 1e-6f ? 1.f : std::sin(kPi * x) / (kPi * x); float u = (x + 4.f) / 8.f; float w = 0.35875f - 0.48829f * std::cos(2 * kPi * u) + 0.14128f * std::cos(4 * kPi * u) - 0.01168f * std::cos(6 * kPi * u); k[ph][i] = sinc * w; sum += k[ph][i]; } for (int i = 0; i < 8; ++i) k[ph][i] /= sum; } }
  inline float push(float x) { for (int i = 0; i < 7; ++i) h[i] = h[i + 1]; h[7] = x; float m = std::fabs(h[3]); for (int ph = 0; ph < 3; ++ph) { float s = 0; for (int i = 0; i < 8; ++i) s += k[ph][i] * h[i]; m = std::max(m, std::fabs(s)); } return m; }
};
// TPT state-variable filter
struct SVF {
  float ic1 = 0, ic2 = 0, g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0;
  void set(double sr, float f, float q) { g = std::tan(kPi * clampf(f, 10.f, (float)sr * 0.49f) / (float)sr); k = 1.f / std::max(q, 0.1f); a1 = 1.f / (1.f + g * (g + k)); a2 = g * a1; a3 = g * a2; }
  // outputs: lp, bp, hp
  inline void tick(float x, float& lp, float& bp, float& hp) { float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3; ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2; lp = v2; bp = v1; hp = x - k * v1 - v2; }
  void reset() { ic1 = ic2 = 0; }
};
}}
