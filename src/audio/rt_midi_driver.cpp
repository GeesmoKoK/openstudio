// MIDI ports through RtMidi: ALSA sequencer (Linux), CoreMIDI (macOS), WinMM (Windows).
#include <RtMidi.h>
#include <chrono>
#include <map>
#include <mutex>
#include "sonora/audio_driver.h"

namespace tram {
namespace {
class RtMidiDriver : public sonora::IMidiDriver {
 public:
  std::vector<sonora::MidiPortInfo> listPorts() override {
    std::vector<sonora::MidiPortInfo> v;
    try { RtMidiIn in; for (auto& n : names(in)) v.push_back({"in:" + n, n, true, false}); } catch (const RtMidiError&) {}
    try { RtMidiOut out; for (auto& n : names(out)) v.push_back({"out:" + n, n, false, true}); } catch (const RtMidiError&) {}
    return v;
  }

  bool openInput(const std::string& id) override {
    std::lock_guard<std::mutex> l(mx_);
    if (ins_.count(id)) return true;
    try {
      auto p = std::make_unique<In>();
      p->id = id;
      p->owner = this;
      p->midi.setErrorCallback(onError);
      const int n = portOf(p->midi, id, "in:");
      if (n < 0) return false;
      p->midi.setCallback(onMessage, p.get());
      p->midi.ignoreTypes(false, false, true);  // sysex and clock pass, active sensing does not
      p->midi.openPort((unsigned)n, "OpenStudio in");
      if (!p->midi.isPortOpen()) return false;
      ins_[id] = std::move(p);
      return true;
    } catch (const RtMidiError&) { return false; }
  }

  bool openOutput(const std::string& id) override {
    std::lock_guard<std::mutex> l(mx_);
    tried_.erase(id);
    return out(id) != nullptr;
  }

  void closePort(const std::string& id) override {
    std::unique_ptr<In> dead;  // destroyed outside the lock: RtMidi joins its thread
    std::lock_guard<std::mutex> l(mx_);
    if (auto it = ins_.find(id); it != ins_.end()) { dead = std::move(it->second); ins_.erase(it); }
    outs_.erase(id);
  }

  // Waits for a callback in flight, so the previous target can be destroyed afterwards.
  void setInputCallback(InputFn fn) override { std::lock_guard<std::mutex> l(cbMx_); fn_ = std::move(fn); }

  bool send(const std::string& id, const uint8_t* data, size_t n, int64_t) override {
    std::lock_guard<std::mutex> l(mx_);
    RtMidiOut* o = n ? out(id) : nullptr;
    if (!o) return false;
    try { o->sendMessage(data, n); return true; } catch (const RtMidiError&) { return false; }
  }

 private:
  struct In { RtMidiIn midi; std::string id; RtMidiDriver* owner = nullptr; };

  // Port names, made unique ("Keys", "Keys #2") so that they work as ids that survive a restart.
  template <class M> static std::vector<std::string> names(M& m) {
    std::vector<std::string> v;
    std::map<std::string, int> seen;
    for (unsigned i = 0, n = m.getPortCount(); i < n; ++i) {
      std::string s = m.getPortName(i);
#ifdef __linux__  // ALSA appends " <client>:<port>", which changes with every connection
      if (auto sp = s.rfind(' '); sp != std::string::npos && s.find(':', sp) != std::string::npos) s.resize(sp);
#endif
      if (int k = ++seen[s]; k > 1) s += " #" + std::to_string(k);
      v.push_back(s);
    }
    return v;
  }
  template <class M> static int portOf(M& m, const std::string& id, const char* prefix) {
    const auto v = names(m);
    for (size_t i = 0; i < v.size(); ++i) if (prefix + v[i] == id) return (int)i;
    return -1;
  }

  std::map<std::string, std::chrono::steady_clock::time_point> tried_;
  RtMidiOut* out(const std::string& id) {  // opened on first use; mx_ held
    auto it = outs_.find(id);
    if (it != outs_.end()) return it->second.get();
    const auto now = std::chrono::steady_clock::now();
    if (auto t = tried_.find(id); t != tried_.end() && now - t->second < std::chrono::seconds(1)) return nullptr;  // a clock sends dozens a second
    tried_[id] = now;
    try {
      auto o = std::make_unique<RtMidiOut>();
      o->setErrorCallback(onError);
      const int n = portOf(*o, id, "out:");
      if (n < 0) return nullptr;
      o->openPort((unsigned)n, "OpenStudio out");
      if (!o->isPortOpen()) return nullptr;
      return (outs_[id] = std::move(o)).get();
    } catch (const RtMidiError&) { return nullptr; }
  }

  static void onError(RtMidiError::Type, const std::string&, void*) {}  // failures are seen as return values
  static void onMessage(double, std::vector<unsigned char>* msg, void* user) {
    auto* p = static_cast<In*>(user);
    if (!msg || msg->empty()) return;
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::lock_guard<std::mutex> l(p->owner->cbMx_);
    if (p->owner->fn_) p->owner->fn_(p->id, msg->data(), msg->size(), now);
  }

  std::mutex cbMx_, mx_;
  InputFn fn_;
  std::map<std::string, std::unique_ptr<RtMidiOut>> outs_;
  std::map<std::string, std::unique_ptr<In>> ins_;  // last member: its threads stop before the rest goes away
};
}  // namespace
SONORA_REGISTER_MIDI_DRIVER("rtmidi", RtMidiDriver);
}  // namespace tram
