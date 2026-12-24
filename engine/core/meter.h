// Per-strip metering: sample peak, RMS (300 ms), true-peak (4x oversampled), EBU R128 loudness
// (momentary 400 ms, short-term 3 s, gated integrated via lock-free histogram).
// Audio thread calls process(); any thread reads snapshot(). ponytail: meters first 2 channels only.
#pragma once
#include <atomic>
#include <cstdint>
#include "dsp_util.h"

namespace sonora {

struct MeterSnapshot {
  float peak[2], rms[2], truePeak[2], truePeakNow[2];  // truePeak since reset, truePeakNow since the last snapshot; linear; peak = max since last snapshot(take=true)
  float lufsM, lufsS, lufsI;           // LUFS, -inf => -200
};

class Meter {
 public:
  void prepare(double sr);
  void reset();
  void process(const float* const* ch, int nch, int n);  // RT
  void raise(int c, float v) {  // RT: a level that is shown but not heard
    for (auto* a : {&peak_[c], &tp_[c], &tpNow_[c]}) { float was = a->load(std::memory_order_relaxed); while (v > was && !a->compare_exchange_weak(was, v, std::memory_order_relaxed)) {} }
  }
  MeterSnapshot snapshot(bool takePeaks = true);          // non-RT (integrated computed here)
  double integrated() const;

 private:
  double sr_ = 48000;
  Biquad kShelf_[2], kHp_[2];
  double rmsAcc_[2] = {0, 0}, rmsCoef_ = 0;
  // true peak polyphase (4 phases x 12 taps)
  float tpCoef_[4][12];
  float tpHist_[2][12];
  int tpPos_ = 0;
  // loudness: 100 ms sub-blocks
  int subLen_ = 4800, subPos_ = 0;
  double subAcc_ = 0;
  double subs_[30] = {0};
  int subIdx_ = 0, subCount_ = 0;
  static constexpr int kBins = 1000;  // -70 .. +30 LUFS in 0.1 LU
  std::atomic<uint32_t> hist_[kBins];
  std::atomic<float> peak_[2], rms_[2], tp_[2], tpNow_[2] = {0.f, 0.f}, lufsM_, lufsS_;
};

}  // namespace sonora
