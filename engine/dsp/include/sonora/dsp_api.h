// Public helper API of sonora_dsp (beyond the Processor/TimeStretcher registries).
// dynamic_cast<sonora::dsp::IRLoadable*>(processor) etc. to reach instrument/convolver specific features.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sonora { namespace dsp {

// ---- file / data helpers
struct WavData { std::vector<float> data; int channels = 0; int sampleRate = 0; int frames = 0; };  // interleaved
bool loadWavFile(const std::string& path, WavData& out);                        // PCM8/16/24/32, float32; false on error
bool loadWavMemory(const uint8_t* bytes, size_t n, WavData& out);

// ---- processors that accept impulse responses (sonora.convolver, sonora.convreverb)
struct IRLoadable {
  virtual ~IRLoadable() = default;
  // Thread-safe (call from any non-audio thread). interleaved samples, resampled internally to the engine rate.
  virtual void setIR(const float* interleaved, int frames, int channels, double irSampleRate) = 0;
  virtual bool loadIRFile(const std::string& wavPath) = 0;
};
// ---- instruments that load sample material (sonora.sampler, sonora.drums)
struct SampleLoadable {
  virtual ~SampleLoadable() = default;
  virtual bool loadFile(const std::string& path) = 0;   // sampler: .sfz .sf2 .wav ; drums: .wav (pad index via setPadSample)
};

struct PadLoadable {   // sonora.drums
  virtual ~PadLoadable() = default;
  virtual bool loadPadSample(int pad /*0..15*/, const std::string& wavPath) = 0;
};

// ---- offline analysis (warp / slice / tempo)
struct TransientResult { std::vector<double> timesSec; std::vector<float> strength; };
TransientResult detectTransients(const float* mono, int n, double sr, float sensitivity = 0.5f);
struct TempoResult { double bpm = 0; double confidence = 0; double firstBeatSec = 0; std::vector<double> beatsSec; };
TempoResult estimateTempo(const float* mono, int n, double sr, double minBpm = 60, double maxBpm = 200);
// Single-frame monophonic pitch (YIN). Returns Hz or 0 if unvoiced; conf in 0..1.
float detectPitchYin(const float* x, int n, double sr, float* conf = nullptr, float fmin = 60.f, float fmax = 1200.f);
// Whole-buffer pitch track (pYIN-lite: YIN candidates + Viterbi smoothing). hop in samples; outputs Hz (0 = unvoiced).
std::vector<float> trackPitch(const float* mono, int n, double sr, int hop = 256, float fmin = 60.f, float fmax = 1200.f);

}}  // namespace
