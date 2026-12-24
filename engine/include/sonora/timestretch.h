// Time-stretch / pitch-shift contract. dsp agent implements and registers algorithms;
// core ships a fallback "varispeed" (resampling, pitch follows rate) used when none is registered.
//
// Streaming pull model (like RubberBand):
//   s->prepare(sr, nch, maxBlock); s->setRatio(timeRatio, pitchSemitones);
//   loop: int need = s->inputRequired(nOut); feed `need` frames via process(in, need, out, nOut)
// timeRatio = outputDuration / inputDuration (2.0 = twice as long / half speed).
// All calls except prepare()/construction must be RT-safe.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace sonora {

class TimeStretcher {
 public:
  virtual ~TimeStretcher() = default;
  virtual void prepare(double sampleRate, int numChannels, int maxBlock) = 0;
  virtual void setRatio(double timeRatio, double pitchSemitones) = 0;
  virtual void setFormantPreserve(bool) {}
  // Input frames needed to produce `outFrames` output frames with the current ratio.
  virtual int inputRequired(int outFrames) const = 0;
  // Consumes exactly inFrames (as returned by inputRequired) and writes exactly outFrames.
  virtual void process(const float* const* in, int inFrames, float* const* out, int outFrames) = 0;
  virtual int latencySamples() const { return 0; }
  virtual void reset() = 0;
  // Exact alignment, for whoever can read ahead. After reset(): prime() with `ahead` input frames that begin `before`
  // frames ahead of the wanted position, pull and drop `skip` output frames; the next one is the wanted position.
  struct Lead { int ahead = 0, skip = 0; double before = 0; };
  virtual Lead lead() const { return {}; }
  virtual void prime(const float* const* /*in*/, int /*frames*/) {}
};

struct TimeStretcherDesc {
  std::string id;            // "sonora.wsola", "sonora.phasevocoder", ...
  std::string displayName;
  bool preservesPitch;
  std::unique_ptr<TimeStretcher> (*factory)();
};

class TimeStretcherRegistry {
 public:
  static std::vector<TimeStretcherDesc>& entries() { static std::vector<TimeStretcherDesc> v; return v; }
  static bool add(TimeStretcherDesc d) { entries().push_back(std::move(d)); return true; }
  // Returns the requested algorithm, else first registered pitch-preserving one, else nullptr.
  static std::unique_ptr<TimeStretcher> create(const std::string& id) {
    for (auto& d : entries()) if (d.id == id) return d.factory();
    for (auto& d : entries()) if (d.preservesPitch) return d.factory();
    return nullptr;
  }
};

// Core fallback: linear-interpolating varispeed (pitch follows speed). Defined in core.
std::unique_ptr<TimeStretcher> makeVarispeedStretcher();

}  // namespace sonora

#define SONORA_TS_CAT2(a, b) a##b
#define SONORA_TS_CAT(a, b) SONORA_TS_CAT2(a, b)
#define SONORA_REGISTER_STRETCHER(id, Class, displayName, preservesPitch)                          \
  static const bool SONORA_TS_CAT(sonora_ts_reg_, __LINE__) = ::sonora::TimeStretcherRegistry::add( \
      {id, displayName, preservesPitch,                                                            \
       []() -> std::unique_ptr<::sonora::TimeStretcher> { return std::unique_ptr<::sonora::TimeStretcher>(new Class()); }})
