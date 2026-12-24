#include "meter.h"

#include <cmath>

namespace sonora {

static double lufsFromPower(double p) { return p <= 1e-20 ? -200.0 : -0.691 + 10.0 * std::log10(p); }

void Meter::prepare(double sr) {
  sr_ = sr;
  // K-weighting (BS.1770-4), coefficients derived for arbitrary rate (as libebur128).
  double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
  double K = std::tan(kPi * f0 / sr), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
  double a0 = 1.0 + K / Q + K * K;
  Biquad sh;
  sh.b0 = (Vh + Vb * K / Q + K * K) / a0;
  sh.b1 = 2.0 * (K * K - Vh) / a0;
  sh.b2 = (Vh - Vb * K / Q + K * K) / a0;
  sh.a1 = 2.0 * (K * K - 1.0) / a0;
  sh.a2 = (1.0 - K / Q + K * K) / a0;
  f0 = 38.13547087602444; Q = 0.5003270373238773;
  K = std::tan(kPi * f0 / sr);
  Biquad hp;
  hp.b0 = 1.0; hp.b1 = -2.0; hp.b2 = 1.0;
  hp.a1 = 2.0 * (K * K - 1.0) / (1.0 + K / Q + K * K);
  hp.a2 = (1.0 - K / Q + K * K) / (1.0 + K / Q + K * K);
  for (int c = 0; c < 2; ++c) { kShelf_[c] = sh; kHp_[c] = hp; }
  rmsCoef_ = std::exp(-1.0 / (0.3 * sr));
  subLen_ = (int)std::lround(sr * 0.1);
  // true-peak interpolator: 48-tap windowed sinc, 4 phases
  for (int p = 0; p < 4; ++p)
    for (int k = 0; k < 12; ++k) {
      double n = k * 4 + p - 23.5 + 0.5;  // centered
      double t = n / 4.0;
      double s = std::fabs(t) < 1e-9 ? 1.0 : std::sin(kPi * t) / (kPi * t);
      double w = 0.5 + 0.5 * std::cos(kPi * n / 24.5);
      tpCoef_[p][k] = (float)(s * w);
    }
  reset();
}

void Meter::reset() {
  for (int c = 0; c < 2; ++c) {
    kShelf_[c].reset(); kHp_[c].reset(); rmsAcc_[c] = 0;
    peak_[c].store(0); rms_[c].store(0); tp_[c].store(0); tpNow_[c].store(0);
    for (auto& h : tpHist_[c]) h = 0;
  }
  subPos_ = 0; subAcc_ = 0; subIdx_ = 0; subCount_ = 0;
  for (auto& s : subs_) s = 0;
  for (auto& h : hist_) h.store(0, std::memory_order_relaxed);
  lufsM_.store(-200); lufsS_.store(-200);
}

void Meter::process(const float* const* ch, int nch, int n) {
  int mc = nch < 2 ? nch : 2;
  float pk[2] = {0, 0}, tpk[2] = {0, 0};
  for (int i = 0; i < n; ++i) {
    double e = 0;
    for (int c = 0; c < mc; ++c) {
      float x = ch[c][i];
      float a = std::fabs(x);
      if (a > pk[c]) pk[c] = a;
      rmsAcc_[c] = x * x + (rmsAcc_[c] - x * x) * rmsCoef_;
      double k = kHp_[c].process(kShelf_[c].process(x));
      e += k * k;
      // true peak
      tpHist_[c][tpPos_] = x;
      for (int p = 0; p < 4; ++p) {
        float acc = 0;
        for (int k2 = 0; k2 < 12; ++k2) acc += tpCoef_[p][k2] * tpHist_[c][(tpPos_ - k2 + 12) % 12];
        acc = std::fabs(acc);
        if (acc > tpk[c]) tpk[c] = acc;
      }
    }
    if (mc == 1) e *= 2;  // mono counted as dual-mono
    tpPos_ = (tpPos_ + 1) % 12;
    subAcc_ += e;
    if (++subPos_ >= subLen_) {
      subs_[subIdx_] = subAcc_ / subLen_;
      subIdx_ = (subIdx_ + 1) % 30;
      if (subCount_ < 30) ++subCount_;
      subAcc_ = 0; subPos_ = 0;
      double m = 0, s = 0;
      int nm = subCount_ < 4 ? subCount_ : 4;
      for (int k = 0; k < subCount_; ++k) {
        double v = subs_[(subIdx_ - 1 - k + 30) % 30];
        if (k < nm) m += v;
        s += v;
      }
      double lm = lufsFromPower(m / 4), ls = lufsFromPower(s / 30);
      lufsM_.store((float)lm, std::memory_order_relaxed);
      lufsS_.store((float)ls, std::memory_order_relaxed);
      if (subCount_ >= 4 && lm > -70.0) {
        int bin = (int)((lm + 70.0) * 10.0);
        if (bin >= kBins) bin = kBins - 1;
        hist_[bin].fetch_add(1, std::memory_order_relaxed);
      }
    }
  }
  for (int c = 0; c < mc; ++c) {
    float o = peak_[c].load(std::memory_order_relaxed);
    if (pk[c] > o) peak_[c].store(pk[c], std::memory_order_relaxed);
    o = tp_[c].load(std::memory_order_relaxed);
    float t = std::max(tpk[c], pk[c]);
    if (t > o) tp_[c].store(t, std::memory_order_relaxed);
    if (t > tpNow_[c].load(std::memory_order_relaxed)) tpNow_[c].store(t, std::memory_order_relaxed);
    rms_[c].store((float)std::sqrt(rmsAcc_[c]), std::memory_order_relaxed);
  }
}

double Meter::integrated() const {
  double sum = 0; uint64_t cnt = 0;
  uint32_t h[kBins];
  for (int b = 0; b < kBins; ++b) {
    h[b] = hist_[b].load(std::memory_order_relaxed);
    if (!h[b]) continue;
    double l = -70.0 + (b + 0.5) / 10.0;
    sum += h[b] * std::pow(10.0, (l + 0.691) / 10.0);
    cnt += h[b];
  }
  if (!cnt) return -200;
  double rel = lufsFromPower(sum / cnt) - 10.0;
  sum = 0; cnt = 0;
  for (int b = 0; b < kBins; ++b) {
    if (!h[b]) continue;
    double l = -70.0 + (b + 0.5) / 10.0;
    if (l < rel) continue;
    sum += h[b] * std::pow(10.0, (l + 0.691) / 10.0);
    cnt += h[b];
  }
  return cnt ? lufsFromPower(sum / cnt) : -200;
}

MeterSnapshot Meter::snapshot(bool take) {
  MeterSnapshot s{};
  for (int c = 0; c < 2; ++c) {
    s.peak[c] = take ? peak_[c].exchange(0) : peak_[c].load();
    s.rms[c] = rms_[c].load();
    s.truePeak[c] = tp_[c].load();
    s.truePeakNow[c] = take ? tpNow_[c].exchange(0) : tpNow_[c].load();
  }
  s.lufsM = lufsM_.load();
  s.lufsS = lufsS_.load();
  s.lufsI = (float)integrated();
  return s;
}

}  // namespace sonora
