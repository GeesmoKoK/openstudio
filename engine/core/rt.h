// Real-time primitives: SPSC ring, RT-context marker (used by tests to assert no malloc), denormals.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace sonora {
namespace rt {

// Marks the current thread as inside the audio callback. Tests hook operator new and assert
// !inRtContext(). Engine::process sets it for the whole callback.
inline bool& rtFlag() { static thread_local bool f = false; return f; }
inline bool inRtContext() { return rtFlag(); }
struct ScopedRt {
  bool prev;
  ScopedRt() : prev(rtFlag()) { rtFlag() = true; }
  ~ScopedRt() { rtFlag() = prev; }
};
// Temporarily allow allocation (non-RT code paths called from tests on the audio thread).
struct ScopedNonRt {
  bool prev;
  ScopedNonRt() : prev(rtFlag()) { rtFlag() = false; }
  ~ScopedNonRt() { rtFlag() = prev; }
};

inline void flushDenormals() {
#if defined(__SSE__) || defined(__x86_64__)
  unsigned csr;
  __asm__ volatile("stmxcsr %0" : "=m"(csr));
  csr |= 0x8040;  // FTZ | DAZ
  __asm__ volatile("ldmxcsr %0" ::"m"(csr));
#elif defined(__aarch64__)
  uint64_t fpcr;
  __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
  fpcr |= (1ull << 24);  // FZ
  __asm__ volatile("msr fpcr, %0" ::"r"(fpcr));
#elif defined(__arm__) && defined(__ARM_FP)
  uint32_t fpscr;  // armeabi-v7a VFP: FZ (NEON always flushes)
  __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
  fpscr |= (1u << 24);
  __asm__ volatile("vmsr fpscr, %0" ::"r"(fpscr));
#endif
}

// Replaces NaN/Inf with 0 (bit test: immune to -ffast-math). Keeps a bad plugin from poisoning meters/driver.
inline void sanitize(float* x, int n) {
  for (int i = 0; i < n; ++i) {
    uint32_t u;
    std::memcpy(&u, &x[i], 4);
    if ((u & 0x7f800000u) == 0x7f800000u) x[i] = 0.f;
  }
}

}  // namespace rt

// Lock-free single-producer single-consumer ring of trivially-copyable T. Capacity rounded to pow2.
template <typename T>
class SpscRing {
 public:
  explicit SpscRing(size_t cap = 1024) { resize(cap); }
  void resize(size_t cap) {  // not thread-safe; call before use
    size_t c = 1;
    while (c < cap) c <<= 1;
    buf_.assign(c, T{});
    mask_ = c - 1;
    head_.store(0);
    tail_.store(0);
  }
  bool push(const T& v) {
    size_t h = head_.load(std::memory_order_relaxed);
    if (h - tail_.load(std::memory_order_acquire) > mask_) return false;
    buf_[h & mask_] = v;
    head_.store(h + 1, std::memory_order_release);
    return true;
  }
  bool pop(T& v) {
    size_t t = tail_.load(std::memory_order_relaxed);
    if (t == head_.load(std::memory_order_acquire)) return false;
    v = buf_[t & mask_];
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }
  size_t size() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }
  size_t capacity() const { return mask_ + 1; }

 private:
  std::vector<T> buf_;
  size_t mask_ = 0;
  alignas(64) std::atomic<size_t> head_{0};
  alignas(64) std::atomic<size_t> tail_{0};
};

// Multi-producer / single-consumer: producers (control, JNI, MIDI threads; never the audio thread)
// serialise on a spinlock, the consumer (audio thread) pops lock-free.
template <typename T>
class MpscRing {
 public:
  explicit MpscRing(size_t cap = 1024) : r_(cap) {}
  bool push(const T& v) {
    while (lock_.test_and_set(std::memory_order_acquire)) std::this_thread::yield();
    bool ok = r_.push(v);
    lock_.clear(std::memory_order_release);
    return ok;
  }
  bool pop(T& v) { return r_.pop(v); }
  size_t size() const { return r_.size(); }

 private:
  SpscRing<T> r_;
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
};

// SPSC ring of float frames (interleaved, fixed channel count) used for record capture.
class SpscAudioRing {
 public:
  void init(int nch, size_t frames) {
    size_t c = 1;
    while (c < frames) c <<= 1;
    nch_ = nch;
    mask_ = c - 1;
    buf_.assign(c * nch, 0.f);
    w_.store(0);
    r_.store(0);
  }
  int channels() const { return nch_; }
  size_t writable() const { return mask_ + 1 - (w_.load(std::memory_order_relaxed) - r_.load(std::memory_order_acquire)); }
  size_t readable() const { return w_.load(std::memory_order_acquire) - r_.load(std::memory_order_relaxed); }
  // planar write; returns frames written
  size_t write(const float* const* ch, int nchIn, size_t n) {
    n = std::min(n, writable());
    size_t w = w_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; ++i) {
      float* f = &buf_[((w + i) & mask_) * nch_];
      for (int c = 0; c < nch_; ++c) f[c] = (c < nchIn && ch[c]) ? ch[c][i] : 0.f;
    }
    w_.store(w + n, std::memory_order_release);
    return n;
  }
  size_t readInterleaved(float* out, size_t n) {
    n = std::min(n, readable());
    size_t r = r_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; ++i) std::memcpy(out + i * nch_, &buf_[((r + i) & mask_) * nch_], sizeof(float) * nch_);
    r_.store(r + n, std::memory_order_release);
    return n;
  }

 private:
  std::vector<float> buf_;
  int nch_ = 0;
  size_t mask_ = 0;
  alignas(64) std::atomic<size_t> w_{0};
  alignas(64) std::atomic<size_t> r_{0};
};

// Atomic float helper.
struct AtomicF {
  std::atomic<float> v;
  AtomicF(float x = 0.f) : v(x) {}
  float get() const { return v.load(std::memory_order_relaxed); }
  void set(float x) { v.store(x, std::memory_order_relaxed); }
};

inline float dbToGain(float db) { return db <= -144.f ? 0.f : std::pow(10.f, db / 20.f); }
inline float gainToDb(float g) { return g <= 1e-8f ? -160.f : 20.f * std::log10(g); }

}  // namespace sonora
