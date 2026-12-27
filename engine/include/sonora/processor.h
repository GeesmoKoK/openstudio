// SONORA processor contract. Owned by engine-core; dsp/io/CLAP hosts implement it.
#pragma once
#include <string>
#include <cstddef>
#include <cstdint>

namespace sonora {

struct AudioBuf { float* ch[64]; int nch; int nframes; };          // planar
struct MidiEvent { uint32_t frame; uint8_t status, d1, d2; const uint8_t* sysex; uint32_t sysexLen; };
struct MidiBuf { MidiEvent* ev; int n; int cap; };
struct ParamInfo { int id; const char* name; const char* unit; float min, max, def; bool stepped; int steps; };
struct TransportInfo { double bpm; int tsNum, tsDen; double ppq; double samplePos; bool playing, recording, looping; };

// Append an event to a MidiBuf; returns false (event dropped) when full. RT-safe.
inline bool midiPush(MidiBuf& b, const MidiEvent& e) {
  if (!b.ev || b.n >= b.cap) return false;
  b.ev[b.n++] = e;
  return true;
}

class Processor {                      // fx, instruments, built-in or CLAP-hosted: all Processors
 public:
  virtual ~Processor() = default;
  virtual void prepare(double sampleRate, int maxBlock) = 0;
  virtual void process(AudioBuf& audio, const AudioBuf* sidechain, const MidiBuf& midiIn, MidiBuf& midiOut, const TransportInfo&) = 0; // RT-safe
  virtual int  paramCount() const = 0;
  virtual ParamInfo paramInfo(int i) const = 0;
  virtual void setParam(int id, float v) = 0;   // thread-safe (atomic)
  virtual float getParam(int id) const = 0;
  virtual int  latencySamples() const { return 0; }
  virtual size_t saveState(uint8_t* buf, size_t cap) const = 0;
  virtual bool  loadState(const uint8_t* buf, size_t n) = 0;
  virtual void  reset() {}
  virtual bool  loadSound(int slot, const std::string& path) { (void)slot; (void)path; return false; }  // sampler: 0, drum machine: the pad; an empty path takes it out, one that cannot be read leaves silence. Control thread.
};

}  // namespace sonora
