#pragma once
#include "base.h"
namespace sonora { namespace dsp {
// Streaming spectrum analyser: windowed FFT every `hop` samples, publishes dB magnitudes (n/2 bins) smoothed.
struct SpecAnalyzer {
  int n = 0, hop = 0, pos = 0; FFT fft; std::vector<float> ring, win, re, im, db; float smoothK = 0.6f;
  void init(int fftSize) {
    n = fftSize; hop = n / 4; fft.init(n); ring.assign(n, 0.f); win.resize(n); re.resize(n); im.resize(n); db.assign(n / 2, -120.f);
    for (int i = 0; i < n; ++i) win[i] = hann(i, n); pos = 0;
  }
  // returns true when `db` was refreshed
  bool push(float x) {
    ring[wp] = x; wp = (wp + 1) % n; if (++pos < hop) return false; pos = 0;
    for (int i = 0; i < n; ++i) { re[i] = ring[(wp + i) % n] * win[i]; im[i] = 0; }
    fft.forward(re.data(), im.data());
    for (int k = 0; k < n / 2; ++k) { float m = std::sqrt(re[k] * re[k] + im[k] * im[k]) * 4.f / n; float d = lin2dB(m); db[k] = db[k] * smoothK + d * (1 - smoothK); }
    return true;
  }
  int wp = 0;
};
}}
