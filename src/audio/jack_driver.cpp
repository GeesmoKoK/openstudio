#include "jack_driver.h"
#if defined(__linux__)
#include <dlfcn.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include "sonora/audio_driver.h"

namespace tram {
namespace {
constexpr int kMaxCh = 64;
constexpr unsigned kIsInput = 1, kIsOutput = 2, kIsPhysical = 4;   // JackPortFlags
constexpr const char* kAudio = "32 bit float mono audio";
struct Client; struct Port;

// The part of the JACK interface that is used, as its header declares it.
struct Lib {
  void* so = nullptr;
  bool pw = false, running = false;  // running: there is a PipeWire, with or without the library
  Client* (*open)(const char*, int, int*, ...) = nullptr;
  int (*close)(Client*) = nullptr;
  int (*activate)(Client*) = nullptr;
  int (*deactivate)(Client*) = nullptr;
  char* (*clientName)(Client*) = nullptr;
  Port* (*registerPort)(Client*, const char*, const char*, unsigned long, unsigned long) = nullptr;
  const char* (*portName)(const Port*) = nullptr;
  void* (*buffer)(Port*, uint32_t) = nullptr;
  const char** (*ports)(Client*, const char*, const char*, unsigned long) = nullptr;
  const char** (*connections)(const Port*) = nullptr;
  int (*connect)(Client*, const char*, const char*) = nullptr;
  int (*disconnect)(Client*, const char*, const char*) = nullptr;
  void (*free)(void*) = nullptr;
  uint32_t (*rate)(Client*) = nullptr;
  uint32_t (*frames)(Client*) = nullptr;
  int (*setFrames)(Client*, uint32_t) = nullptr;
  int (*onProcess)(Client*, int (*)(uint32_t, void*), void*) = nullptr;
  int (*onXrun)(Client*, int (*)(void*), void*) = nullptr;
  int (*onPort)(Client*, void (*)(uint32_t, int, void*), void*) = nullptr;
  void (*onShutdown)(Client*, void (*)(void*), void*) = nullptr;
  void (*onError)(void (*)(const char*)) = nullptr;
  void (*onInfo)(void (*)(const char*)) = nullptr;

  Lib() {
    const char* run = std::getenv("XDG_RUNTIME_DIR");
    struct stat st;
    if (run && !stat((std::string(run) + "/pipewire-0").c_str(), &st)) {
      running = true;
      for (const char* dir : {"/usr/lib64", "/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu", "/usr/lib"})
        if ((so = dlopen((std::string(dir) + "/pipewire-0.3/jack/libjack.so.0").c_str(), RTLD_NOW | RTLD_LOCAL))) { pw = true; break; }
    }
    if (!so) {
      so = dlopen("libjack.so.0", RTLD_NOW | RTLD_LOCAL);
      Dl_info at;
      if (so && dladdr(dlsym(so, "jack_client_open"), &at) && at.dli_fname) pw = std::strstr(at.dli_fname, "pipewire") != nullptr;
    }
    if (!so) return;
    bool all = true;
    auto get = [&](auto& f, const char* n) { f = reinterpret_cast<std::decay_t<decltype(f)>>(dlsym(so, n)); all &= f != nullptr; };
    get(open, "jack_client_open"); get(close, "jack_client_close"); get(activate, "jack_activate"); get(deactivate, "jack_deactivate");
    get(clientName, "jack_get_client_name"); get(registerPort, "jack_port_register"); get(portName, "jack_port_name"); get(buffer, "jack_port_get_buffer");
    get(ports, "jack_get_ports"); get(connections, "jack_port_get_connections"); get(connect, "jack_connect"); get(disconnect, "jack_disconnect"); get(free, "jack_free");
    get(rate, "jack_get_sample_rate"); get(frames, "jack_get_buffer_size"); get(setFrames, "jack_set_buffer_size");
    get(onProcess, "jack_set_process_callback"); get(onXrun, "jack_set_xrun_callback"); get(onPort, "jack_set_port_registration_callback"); get(onShutdown, "jack_on_shutdown");
    get(onError, "jack_set_error_function"); get(onInfo, "jack_set_info_function");
    if (!all) { so = nullptr; return; }
    onError([](const char*) {});  // no server is not worth a line in the terminal
    onInfo([](const char*) {});
  }
  Client* client(const char* name) const { int status = 0; return so ? open(name, 1 /* never start a server */, &status) : nullptr; }
};
const Lib& lib() { static const Lib l; return l; }

std::string deviceOf(const std::string& port) { return port.substr(0, port.find(':')); }
std::vector<jack::Target> grouped(Client* c, unsigned long flags) {
  std::vector<jack::Target> v;
  const char** p = lib().ports(c, nullptr, kAudio, flags);
  for (const char** i = p; i && *i; ++i) {
    const std::string d = deviceOf(*i);
    auto it = std::find_if(v.begin(), v.end(), [&](auto& t) { return t.name == d; });
    if (it == v.end()) it = v.insert(v.end(), {d, {}});
    it->ports.push_back(*i);
  }
  if (p) lib().free(p);
  return v;
}

class JackDriver;
std::mutex gMx;             // the running driver, for the menu
JackDriver* gRunning = nullptr;

class JackDriver : public sonora::IAudioDriver {
 public:
  ~JackDriver() override { close(); }
  std::string name() const override { return "jack"; }
  static std::string prefix() { return lib().pw ? "pipewire:" : "jack:"; }

  std::vector<sonora::AudioDeviceInfo> listDevices() override {
    std::vector<sonora::AudioDeviceInfo> v;
    Client* c = lib().client("OpenStudio devices");
    if (!c) return v;
    const int rate = int(lib().rate(c));
    auto add = [&](const std::vector<jack::Target>& t, bool in) {
      for (auto& d : t) {
        const std::string id = prefix() + d.name;
        auto it = std::find_if(v.begin(), v.end(), [&](auto& x) { return x.id == id; });
        if (it == v.end()) { it = v.insert(v.end(), sonora::AudioDeviceInfo{}); it->id = id; it->name = d.name; it->driver = "jack"; it->backend = "DESKTOP"; it->sampleRates = {rate}; it->bufferSizes = {64, 128, 256, 512, 1024, 2048}; }
        (in ? it->inChannels : it->outChannels) = std::min<int>(int(d.ports.size()), kMaxCh);
      }
    };
    add(grouped(c, kIsInput | kIsPhysical), false);
    add(grouped(c, kIsOutput | kIsPhysical), true);
    lib().close(c);
    return v;
  }

  bool open(const sonora::AudioDeviceConfig& cfg, sonora::AudioCallback* cb) override {
    close();
    cb_ = cb; err_.clear(); xruns_ = 0; dead_ = false;
    if (!lib().so) return fail("PipeWire's JACK library is not installed");
    c_ = lib().client("OpenStudio");
    if (!c_) return fail(lib().pw ? "PipeWire does not answer" : "the JACK server is not running");
    auto device = [](const std::string& id) { return id.empty() ? id : id.substr(id.find(':') + 1); };
    wantOut_ = device(cfg.outputId); wantIn_ = device(cfg.inputId);
    if (lib().pw) lib().setFrames(c_, uint32_t(std::clamp(cfg.bufferSize, 16, 8192)));  // for this program only; with JACK it would change it for all
    for (int i = 0; i < std::clamp(cfg.outChannels, 0, kMaxCh); ++i) if (Port* p = lib().registerPort(c_, ("out_" + std::to_string(i + 1)).c_str(), kAudio, kIsOutput, 0)) out_.push_back(p);
    for (int i = 0; i < std::clamp(cfg.inChannels, 0, kMaxCh); ++i) if (Port* p = lib().registerPort(c_, ("in_" + std::to_string(i + 1)).c_str(), kAudio, kIsInput, 0)) in_.push_back(p);
    if (out_.empty()) { close(); return fail("no output could be made"); }
    if (!wantOut_.empty() && find(kIsInput | kIsPhysical, wantOut_).empty()) { const std::string w = wantOut_; close(); return fail("output device not available: " + w); }
    lib().onProcess(c_, [](uint32_t n, void* me) { static_cast<JackDriver*>(me)->process(n); return 0; }, this);
    lib().onXrun(c_, [](void* me) { ++static_cast<JackDriver*>(me)->xruns_; return 0; }, this);
    lib().onShutdown(c_, [](void* me) { auto* d = static_cast<JackDriver*>(me); d->dead_ = true; d->cv_.notify_all(); }, this);
    lib().onPort(c_, [](uint32_t, int on, void* me) { if (on) { auto* d = static_cast<JackDriver*>(me); d->news_ = true; d->cv_.notify_all(); } }, this);
    sr_ = int(lib().rate(c_)); frames_ = std::clamp(cfg.bufferSize, 16, 8192);
    if (!lib().pw) frames_ = int(lib().frames(c_));
    if (sr_ != cfg.sampleRate) err_ = std::string(lib().pw ? "PipeWire" : "JACK") + " runs at " + std::to_string(sr_) + " Hz";
    return true;
  }

  bool start() override {
    if (running_) return true;
    if (!c_ || lib().activate(c_)) return fail("could not be started");
    running_ = true; quit_ = false;
    wire(true, true);
    watch_ = std::thread([this] { watch(); });
    std::lock_guard<std::mutex> l(gMx);
    gRunning = this;
    return true;
  }
  void stop() override {
    { std::lock_guard<std::mutex> l(gMx); if (gRunning == this) gRunning = nullptr; }
    { std::lock_guard<std::mutex> l(mx_); quit_ = true; }
    cv_.notify_all();
    if (watch_.joinable()) watch_.join();
    if (running_.exchange(false) && !dead_) lib().deactivate(c_);
  }
  void close() override {
    stop();
    if (c_) lib().close(c_);
    c_ = nullptr;
    out_.clear(); in_.clear();
  }
  bool isRunning() const override { return running_ && !dead_; }
  int sampleRate() const override { return sr_; }
  int bufferSize() const override { return frames_; }
  int inputChannels() const override { return int(in_.size()); }
  int outputChannels() const override { return int(out_.size()); }
  int inputLatencyFrames() const override { return in_.empty() ? 0 : frames_; }
  int outputLatencyFrames() const override { return frames_; }
  uint32_t xrunCount() const override { return xruns_; }
  std::string lastError() const override { return err_; }

  std::vector<std::pair<int, std::string>> links() const {
    std::vector<std::pair<int, std::string>> v;
    for (size_t i = 0; i < out_.size(); ++i) {
      const char** p = lib().connections(out_[i]);
      for (const char** k = p; k && *k; ++k) v.push_back({int(i), *k});
      if (p) lib().free(p);
    }
    return v;
  }
  bool link(int o, const std::string& port, bool on) {
    if (o < 0 || o >= int(out_.size()) || dead_) return false;
    const char* mine = lib().portName(out_[size_t(o)]);
    const int r = on ? lib().connect(c_, mine, port.c_str()) : lib().disconnect(c_, mine, port.c_str());
    return r == 0 || (on && r == 17 /* EEXIST */);
  }
  std::vector<jack::Target> listeners() const {
    auto v = grouped(c_, kIsInput | kIsPhysical);
    const std::string me = lib().clientName(c_);
    for (auto& t : grouped(c_, kIsInput)) if (t.name != me && std::none_of(v.begin(), v.end(), [&](auto& x) { return x.name == t.name; })) v.push_back(t);
    return v;
  }

 private:
  // Its ports; with no name, those of the default device, which come first
  std::vector<std::string> find(unsigned long flags, const std::string& device) const {
    for (auto& t : grouped(c_, flags)) if (device.empty() || t.name == device) return t.ports;
    return {};
  }
  void wire(bool outs, bool ins) {
    if (outs) { const auto to = find(kIsInput | kIsPhysical, wantOut_); for (size_t i = 0; i < std::min(to.size(), out_.size()); ++i) lib().connect(c_, lib().portName(out_[i]), to[i].c_str()); }
    if (ins) { const auto from = find(kIsOutput | kIsPhysical, wantIn_); for (size_t i = 0; i < std::min(from.size(), in_.size()); ++i) lib().connect(c_, from[i].c_str(), lib().portName(in_[i])); }
  }
  bool wired(const std::vector<Port*>& mine, const std::string& device) const {
    for (Port* m : mine) { const char** p = lib().connections(m); bool yes = false; for (const char** k = p; k && *k; ++k) yes |= device.empty() || deviceOf(*k) == device; if (p) lib().free(p); if (yes) return true; }
    return false;
  }
  // A card that was unplugged is connected again when it comes back; whatever else the user has connected is left alone.
  void watch() {
    std::unique_lock<std::mutex> l(mx_);
    while (!quit_) {
      cv_.wait_for(l, std::chrono::milliseconds(500));
      if (quit_) return;
      if (dead_) { l.unlock(); cb_->audioDeviceStopped(); return; }
      if (!news_.exchange(false)) continue;
      l.unlock();
      std::this_thread::sleep_for(std::chrono::milliseconds(150));  // its other ports
      const bool o = !wired(out_, wantOut_), i = !in_.empty() && !wired(in_, wantIn_);
      if (!wantOut_.empty() && o) wire(true, false);
      if (!wantIn_.empty() && i) wire(false, true);
      l.lock();
    }
  }
  void process(uint32_t n) {
    float* out[kMaxCh]; const float* in[kMaxCh];
    float* o0[kMaxCh]; const float* i0[kMaxCh];
    for (size_t c = 0; c < out_.size(); ++c) o0[c] = static_cast<float*>(lib().buffer(out_[c], n));
    for (size_t c = 0; c < in_.size(); ++c) i0[c] = static_cast<const float*>(lib().buffer(in_[c], n));
    for (size_t c = 0; c < out_.size(); ++c) if (!o0[c]) return;
    for (size_t c = 0; c < in_.size(); ++c) if (!i0[c]) return;
    for (uint32_t at = 0; at < n;) {  // the server may ask for more at once than was agreed
      const uint32_t m = std::min<uint32_t>(n - at, 1024);
      for (size_t c = 0; c < out_.size(); ++c) out[c] = o0[c] + at;
      for (size_t c = 0; c < in_.size(); ++c) in[c] = i0[c] + at;
      cb_->audioCallback(in, int(in_.size()), out, int(out_.size()), int(m));
      at += m;
    }
  }
  bool fail(const std::string& e) { err_ = e; return false; }

  Client* c_ = nullptr;
  sonora::AudioCallback* cb_ = nullptr;
  std::vector<Port*> out_, in_;
  std::string wantOut_, wantIn_, err_;
  int sr_ = 48000, frames_ = 256;
  std::atomic<bool> running_{false}, dead_{false}, news_{false};
  std::atomic<uint32_t> xruns_{0};
  std::thread watch_;
  std::mutex mx_;
  std::condition_variable cv_;
  bool quit_ = false;
};
}  // namespace
SONORA_REGISTER_DRIVER("jack", JackDriver);

namespace jack {
bool available() { if (Client* c = lib().client("OpenStudio look")) { lib().close(c); return true; } return false; }
bool missing() { return lib().running && !lib().so; }
bool pipewire() { return lib().pw; }
int outputs() { std::lock_guard<std::mutex> l(gMx); return gRunning ? gRunning->outputChannels() : 0; }
std::vector<Target> targets() { std::lock_guard<std::mutex> l(gMx); return gRunning ? gRunning->listeners() : std::vector<Target>{}; }
std::vector<std::pair<int, std::string>> links() { std::lock_guard<std::mutex> l(gMx); return gRunning ? gRunning->links() : std::vector<std::pair<int, std::string>>{}; }
bool link(int o, const std::string& port, bool on) { std::lock_guard<std::mutex> l(gMx); return gRunning && gRunning->link(o, port, on); }
}  // namespace jack
}  // namespace tram
#else
namespace tram::jack {
bool available() { return false; }
bool missing() { return false; }
bool pipewire() { return false; }
std::vector<Target> targets() { return {}; }
int outputs() { return 0; }
std::vector<std::pair<int, std::string>> links() { return {}; }
bool link(int, const std::string&, bool) { return false; }
}  // namespace tram::jack
#endif
