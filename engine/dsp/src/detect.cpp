// Offline detection: YIN / pitch track (pYIN-lite), transients, tempo/beats
#include "base.h"
#include "sonora/dsp_api.h"
namespace sonora { namespace dsp {
float detectPitchYin(const float* x, int n, double sr, float* conf, float fmin, float fmax) {
  int tmax = std::min((int)(sr / fmin), n / 2), tmin = std::max(2, (int)(sr / fmax)); if (tmax <= tmin + 2) { if (conf) *conf = 0; return 0; }
  std::vector<float> d(tmax + 1, 0.f); int W = n - tmax; if (W < 16) { if (conf) *conf = 0; return 0; }
  for (int t = 1; t <= tmax; ++t) { double s = 0; for (int i = 0; i < W; ++i) { float df = x[i] - x[i + t]; s += df * df; } d[t] = (float)s; }
  double run = 0; d[0] = 1; for (int t = 1; t <= tmax; ++t) { run += d[t]; d[t] = run > 0 ? (float)(d[t] * t / run) : 1.f; }
  int best = -1; for (int t = tmin; t < tmax; ++t) if (d[t] < 0.15f) { while (t + 1 < tmax && d[t + 1] < d[t]) ++t; best = t; break; }
  if (best < 0) { float m = 1e9f; for (int t = tmin; t < tmax; ++t) if (d[t] < m) { m = d[t]; best = t; } if (m > 0.4f) { if (conf) *conf = 0; return 0; } }
  float a = d[best - 1], b = d[best], c = d[best + 1 <= tmax ? best + 1 : best], den = a - 2 * b + c, off = std::fabs(den) > 1e-9f ? 0.5f * (a - c) / den : 0.f;
  if (conf) *conf = clampf(1.f - d[best], 0.f, 1.f); return (float)(sr / (best + off));
}
std::vector<float> trackPitch(const float* x, int n, double sr, int hop, float fmin, float fmax) {
  int win = (int)(sr / fmin * 2.2); int frames = n > win ? (n - win) / hop + 1 : 0; std::vector<float> f0(frames, 0.f), cf(frames, 0.f);
  for (int i = 0; i < frames; ++i) f0[i] = detectPitchYin(x + (size_t)i * hop, win, sr, &cf[i], fmin, fmax);
  // Viterbi over semitone states (+ unvoiced), transition cost ~ |dSemi|
  const int S = 12 * 6 * 2 + 1; if (!frames) return f0; auto state = [&](float f) { return f > 0 ? (int)std::lround((hz2midi(f) - 24.f) * 2.f) : -1; };
  std::vector<std::vector<float>> cost(frames, std::vector<float>(S + 1, 1e9f)); std::vector<std::vector<int16_t>> bp(frames, std::vector<int16_t>(S + 1, 0));
  for (int i = 0; i < frames; ++i) {
    std::vector<float> obs(S + 1, 1.5f); obs[S] = f0[i] > 0 ? 1.0f - 0.5f * cf[i] + 0.5f : 0.3f;
    if (f0[i] > 0) for (int s = 0; s < S; ++s) { float e = std::fabs((float)s - (hz2midi(f0[i]) - 24.f) * 2.f); obs[s] = std::min(1.5f, 0.2f + e * 0.4f) * (1.4f - cf[i]); }
    for (int s = 0; s <= S; ++s) { if (!i) { cost[i][s] = obs[s]; continue; } float bst = 1e9f; int bi = 0; int lo = s == S ? 0 : std::max(0, s - 6), hi = s == S ? S : std::min(S - 1, s + 6);
      for (int q = lo; q <= hi; ++q) { float c = cost[i - 1][q] + (q == s ? 0.f : 0.05f * std::abs(q - s)); if (c < bst) { bst = c; bi = q; } }
      float cu = cost[i - 1][S] + (s == S ? 0.f : 0.5f), cv = (s == S) ? 1e9f : 1e9f; if (s != S) { float cc = cost[i - 1][S] + 0.5f; if (cc < bst) { bst = cc; bi = S; } } if (s == S) { for (int q = 0; q < S; ++q) { float c = cost[i - 1][q] + 0.5f; if (c < bst) { bst = c; bi = q; } } if (cu < bst) { bst = cu; bi = S; } } (void)cv;
      cost[i][s] = bst + obs[s]; bp[i][s] = (int16_t)bi; } }
  int s = (int)(std::min_element(cost[frames - 1].begin(), cost[frames - 1].end()) - cost[frames - 1].begin()); std::vector<float> out(frames, 0.f);
  for (int i = frames - 1; i >= 0; --i) { if (s != S && f0[i] > 0) { out[i] = f0[i]; (void)state; } s = bp[i][s]; } return out;
}
// The spectral flux only says in which window something begins. The attack itself is where the signal first rises clearly
// above what was there before; in a dense mix without such a rise the first estimate stands.
static double attackAt(const float* x, int n, double sr, double sec) {
  const int at = (int)(sec * sr), a = std::max(0, at - 256), b = std::min(n, at + 1280);
  float before = 0, top = 0;
  for (int i = std::max(0, a - 512); i < a; ++i) before = std::max(before, std::fabs(x[i]));
  for (int i = a; i < b; ++i) top = std::max(top, std::fabs(x[i]));
  if (before > 0.5f * top) return sec;
  const float level = before + 0.1f * (top - before);
  for (int i = a; i < b; ++i) if (std::fabs(x[i]) > level) return i / sr;
  return sec;
}
TransientResult detectTransients(const float* x, int n, double sr, float sens) {
  TransientResult r; const int N = 1024, H = 256; FFT fft(N); std::vector<float> re(N), im(N), prev(N / 2, 0.f), flux; for (int s = 0; s + N <= n; s += H) { for (int i = 0; i < N; ++i) { re[i] = x[s + i] * hann(i, N); im[i] = 0; } fft.forward(re.data(), im.data()); float f = 0; for (int k = 1; k < N / 2; ++k) { float m = std::log1p(10.f * std::sqrt(re[k] * re[k] + im[k] * im[k])); f += std::max(0.f, m - prev[k]); prev[k] = m; } flux.push_back(f); }
  int F = (int)flux.size(); int w = std::max(3, (int)(0.1 * sr / H)); float mult = 2.2f - 1.4f * clampf(sens, 0.f, 1.f);
  for (int i = 1; i + 1 < F; ++i) { float mean = 0; int c = 0; for (int j = std::max(0, i - w); j < std::min(F, i + w + 1); ++j) { mean += flux[j]; ++c; } mean /= c; if (flux[i] > flux[i - 1] && flux[i] >= flux[i + 1] && flux[i] > mean * mult + 0.5f) { double t = (double)(i * H + N / 4) / sr; if (r.timesSec.empty() || t - r.timesSec.back() > 0.03) { r.timesSec.push_back(t); r.strength.push_back(flux[i] / (mean + 1e-6f)); } } }
  for (double& s : r.timesSec) s = attackAt(x, n, sr, s);
  return r;
}
TempoResult estimateTempo(const float* x, int n, double sr, double minB, double maxB) {
  TempoResult t; const int H = 256, N = 1024; FFT fft(N); std::vector<float> re(N), im(N), prev(N / 2, 0.f), env; for (int s = 0; s + N <= n; s += H) { for (int i = 0; i < N; ++i) { re[i] = x[s + i] * hann(i, N); im[i] = 0; } fft.forward(re.data(), im.data()); float f = 0; for (int k = 1; k < N / 2; ++k) { float m = std::log1p(10.f * std::sqrt(re[k] * re[k] + im[k] * im[k])); f += std::max(0.f, m - prev[k]); prev[k] = m; } env.push_back(f); }
  int F = (int)env.size(); if (F < 64) return t; double fr = sr / H; float mean = 0; for (float v : env) mean += v; mean /= F; for (float& v : env) v = std::max(0.f, v - mean);
  int lmin = std::max(1, (int)(fr * 60 / maxB)), lmax = std::min(F / 2, (int)(fr * 60 / minB)); std::vector<double> ac(lmax + 2, 0.0); double e0 = 1e-9; for (float v : env) e0 += (double)v * v;
  for (int l = lmin; l <= lmax; ++l) { double s = 0; for (int i = 0; i + l < F; ++i) s += (double)env[i] * env[i + l]; ac[l] = s / e0; }
  // tempo-prior-weighted peak with octave check
  double bestS = -1; int bl = lmin; for (int l = lmin; l <= lmax; ++l) { double bpm = fr * 60 / l, w = std::exp(-0.5 * std::pow(std::log2(bpm / 120.0) / 1.0, 2)); double sc = (ac[l] + 0.5 * (2 * l <= lmax ? ac[2 * l] : 0) + 0.25 * (l / 2 >= lmin ? ac[l / 2] : 0)) * (0.5 + 0.5 * w); if (sc > bestS) { bestS = sc; bl = l; } }
  double l2 = bl; if (bl > lmin && bl < lmax) { double a = ac[bl - 1], b = ac[bl], c = ac[bl + 1], d = a - 2 * b + c; if (std::fabs(d) > 1e-12) l2 += 0.5 * (a - c) / d; }
  t.bpm = fr * 60 / l2; t.confidence = clampf((float)(ac[bl] * 2), 0.f, 1.f);
  // beat phase: best offset of comb over onset envelope
  double per = l2; int off = 0; double bo = -1; for (int o = 0; o < (int)per; ++o) { double s = 0; for (double p = o; p < F; p += per) s += env[(int)p]; if (s > bo) { bo = s; off = o; } }
  t.firstBeatSec = off / fr; for (double p = off; p < F; p += per) t.beatsSec.push_back(p / fr); return t;
}
}}
