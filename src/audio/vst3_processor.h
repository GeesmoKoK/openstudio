// VST3 plugin as an engine Processor, id "vst3:<uid>". A plugin that is not installed keeps its state and passes audio.
#pragma once
#include <mutex>
#include "plughost/vst3_plugin.h"
#include "sonora/processor.h"

namespace tram {
class Vst3Processor : public sonora::Processor {
 public:
  explicit Vst3Processor(std::string uid) : uid_(std::move(uid)) {}
  ~Vst3Processor() override;

  void prepare(double sampleRate, int maxBlock) override;  // loads the plugin the first time
  void process(sonora::AudioBuf& audio, const sonora::AudioBuf* sidechain, const sonora::MidiBuf& in, sonora::MidiBuf& out,
               const sonora::TransportInfo& t) override;
  int paramCount() const override { return (int)visible_.size(); }
  sonora::ParamInfo paramInfo(int i) const override;       // id = VST3 ParamID, values normalized 0..1
  void setParam(int id, float v) override { if (plugin_) plugin_->setParam((uint32_t)id, v); }
  float getParam(int id) const override { return plugin_ ? (float)plugin_->getParam((uint32_t)id) : 0.f; }
  int latencySamples() const override { return latency_; }
  size_t saveState(uint8_t* buf, size_t cap) const override;
  bool loadState(const uint8_t* buf, size_t n) override;   // also takes the contents of a .vstpreset
  void reset() override { if (plugin_) plugin_->requestAllNotesOff(); }

  // ---- control thread ----
  pro::Vst3Plugin* plugin() const { return plugin_.get(); }  // null when missing
  const std::string& error() const { return error_; }        // why it is not running / its state was refused; "" if all is well
  bool ownsState() const { return plugin_ && !useKept_; }    // false: saveState() only returns what loadState() was given
  bool takeEdited();                                         // edited in its own window since the last call
  bool serviceRestart();                                     // handles restartComponent; true = latency changed, rebuild the graph

 private:
  std::string uid_, error_;
  std::unique_ptr<pro::Vst3Plugin> plugin_;
  std::vector<int> visible_;    // indices into plugin_->params()
  double sr_ = 0;
  int latency_ = 0;
  pro::Blob kept_;              // state of a plugin that is missing or did not accept it
  bool useKept_ = true;
  mutable std::mutex saveMx_;
  mutable pro::Blob saved_;     // between the size query and the copy
  static constexpr int kMidi = 2048;
  pro::MidiMsg in_[kMidi], out_[256];
};
}  // namespace tram
