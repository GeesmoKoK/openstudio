// Audio devices through RtAudio: PulseAudio and ALSA (Linux), CoreAudio (macOS), WASAPI and ASIO (Windows). PipeWire: jack_driver.cpp.
// Device ids are "<api>:<device name>", stable between runs.
#include <RtAudio.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include "sonora/audio_driver.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include "asiosys.h"
#include "asio.h"
#include "asiodrivers.h"
#endif

namespace tram {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kMaxCh = 64;

std::string utf8(const std::string& s) {  // ASIO names come in the code page of the system
#ifdef _WIN32
  std::wstring w(s.size() + 1, 0);
  w.resize(size_t(std::max(0, MultiByteToWideChar(CP_ACP, 0, s.data(), int(s.size()), w.data(), int(w.size())))));
  std::string u(w.size() * 3 + 1, 0);
  u.resize(size_t(std::max(0, WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), u.data(), int(u.size()), nullptr, nullptr))));
  return u;
#else
  return s;
#endif
}
// Only what the registry says: asking each driver for its channels would load them all, and some open windows or fail.
std::vector<sonora::AudioDeviceInfo> asioDevices() {
  std::vector<sonora::AudioDeviceInfo> v;
#ifdef _WIN32
  AsioDriverList list;
  for (long i = 0; i < list.asioGetNumDev(); ++i) {
    char name[32] = {};
    if (list.asioGetDriverName(int(i), name, 32) != 0 || !*name) continue;
    sonora::AudioDeviceInfo d;
    d.name = utf8(name); d.id = "asio:" + d.name; d.driver = "rtaudio"; d.backend = "DESKTOP";
    d.inChannels = d.outChannels = kMaxCh;  // the most; what there is is known once it is open
    d.bufferSizes = {64, 128, 256, 512, 1024, 2048};
    v.push_back(d);
  }
#endif
  return v;
}

struct Dev { RtAudio::DeviceInfo info; std::string id; };

// The APIs of this build in the order in which a default device is looked for.
std::vector<RtAudio::Api> apis() {
  std::vector<RtAudio::Api> have, v;
  RtAudio::getCompiledApi(have);
  for (auto a : {RtAudio::MACOSX_CORE, RtAudio::WINDOWS_WASAPI, RtAudio::WINDOWS_ASIO, RtAudio::LINUX_PULSE, RtAudio::LINUX_ALSA, RtAudio::UNIX_JACK})
    if (std::find(have.begin(), have.end(), a) != have.end()) v.push_back(a);
  return v;
}

std::vector<Dev> devicesOf(RtAudio& rt) {
  const std::string api = RtAudio::getApiName(rt.getCurrentApi());
  std::vector<Dev> v;
  std::map<std::string, int> seen;
  for (unsigned id : rt.getDeviceIds()) {
    Dev d{rt.getDeviceInfo(id), {}};
    if (d.info.inputChannels + d.info.outputChannels == 0) continue;
    if (api == "asio") d.info.name = utf8(d.info.name);
    if (int k = ++seen[d.info.name]; k > 1) d.info.name += " #" + std::to_string(k);
    d.id = api + ":" + d.info.name;
    v.push_back(std::move(d));
  }
  return v;
}

// A device in use may refuse to be probed again (ALSA hw, ASIO): its description is kept while the stream is open.
std::mutex gOpenMx;
std::vector<sonora::AudioDeviceInfo> gOpen;

sonora::AudioDeviceInfo describe(const Dev& d) {
  sonora::AudioDeviceInfo i;
  i.id = d.id; i.name = d.info.name; i.driver = "rtaudio"; i.backend = "DESKTOP";
  i.inChannels = std::min<int>(d.info.inputChannels, kMaxCh);
  i.outChannels = std::min<int>(d.info.outputChannels, kMaxCh);
  i.sampleRates.assign(d.info.sampleRates.begin(), d.info.sampleRates.end());
  i.bufferSizes = {64, 128, 256, 512, 1024, 2048};
  i.supportsExclusive = d.id.rfind("wasapi:", 0) == 0 || d.id.rfind("core:", 0) == 0;
  return i;
}

class RtAudioDriver : public sonora::IAudioDriver {
 public:
  ~RtAudioDriver() override { close(); }
  std::string name() const override { return "rtaudio"; }

  std::vector<sonora::AudioDeviceInfo> listDevices() override {
    std::vector<sonora::AudioDeviceInfo> v, open;
    { std::lock_guard<std::mutex> l(gOpenMx); open = gOpen; }
    for (auto api : apis()) {
      if (api == RtAudio::WINDOWS_ASIO) { for (auto& d : asioDevices()) v.push_back(d); continue; }
      RtAudio rt(api, [](RtAudioErrorType, const std::string&) {});
      for (auto& d : devicesOf(rt)) v.push_back(describe(d));
    }
    for (auto& o : open) {
      auto it = std::find_if(v.begin(), v.end(), [&](auto& d) { return d.id == o.id; });
      if (it == v.end()) v.push_back(o); else *it = o;
    }
    return v;
  }

  bool open(const sonora::AudioDeviceConfig& cfg, sonora::AudioCallback* cb) override {
    close();
    cb_ = cb;
    setError("");
    xruns_ = 0; ioErrors_ = 0; dead_ = false;
    std::string wantOut = cfg.outputId, wantIn = cfg.inputId;
    auto apiOf = [](const std::string& id) { return id.substr(0, id.find(':')); };
    if (!wantOut.empty() && !wantIn.empty() && apiOf(wantOut) != apiOf(wantIn))
      return fail("input and output must use the same audio system (" + apiOf(wantIn) + " / " + apiOf(wantOut) + ")");
    if (apiOf(wantOut) == "asio") wantIn = wantOut;  // one driver at a time, for both ways
    const std::string wantApi = apiOf(wantOut.empty() ? wantIn : wantOut);

    std::vector<Dev> devs;
    for (auto api : apis()) {
      if (!wantApi.empty() && RtAudio::getApiName(api) != wantApi) continue;
      auto rt = std::make_unique<RtAudio>(api, [this](RtAudioErrorType t, const std::string& m) { onError(t, m); });
      devs = devicesOf(*rt);
      if (devs.empty()) continue;
      rt_ = std::move(rt);
      break;
    }
    if (!rt_) return fail(wantApi.empty() ? "no audio device found" : "device not available: " + (wantOut.empty() ? wantIn : wantOut));

    auto pick = [&](const std::string& id, bool in) -> const Dev* {
      const Dev* first = nullptr;
      for (auto& d : devs) {
        if ((in ? d.info.inputChannels : d.info.outputChannels) == 0) continue;
        if (!id.empty() ? d.id == id : in ? d.info.isDefaultInput : d.info.isDefaultOutput) return &d;
        if (!first) first = &d;
      }
      return id.empty() ? first : nullptr;
    };
    const Dev* out = cfg.outChannels > 0 ? pick(wantOut, false) : nullptr;
    const Dev* in = cfg.inChannels > 0 ? pick(wantIn, true) : nullptr;
    std::string warning;
    if (!wantOut.empty() && cfg.outChannels > 0 && !out) return fail("output device not available (unplugged or in use by another program): " + wantOut);
    if (!wantIn.empty() && cfg.inChannels > 0 && !in) warning = "input device not available (unplugged or in use by another program): " + wantIn;
    if (!out && !in) return fail(warning.empty() ? "no usable audio device" : warning);

    sr_ = cfg.sampleRate;
    const auto& rates = (out ? out : in)->info.sampleRates;
    if (!rates.empty() && std::find(rates.begin(), rates.end(), (unsigned)sr_) == rates.end()) {
      const int pref = (int)(out ? out : in)->info.preferredSampleRate;
      sr_ = pref > 0 ? pref : (int)rates.back();
      warning = std::to_string(cfg.sampleRate) + " Hz is not supported by the device, using " + std::to_string(sr_) + " Hz";
    }

    // Exclusive access only on a device chosen by hand, and never as a requirement.
    const bool hog = cfg.exclusive && !wantOut.empty();
    bool ok = tryOpen(out, in, cfg, hog) || (hog && tryOpen(out, in, cfg, false));
    if (!ok && out && in) {
      const std::string why = lastError();
      in = nullptr;
      ok = tryOpen(out, nullptr, cfg, false);
      if (ok) warning = "input could not be opened: " + why;
    }
    if (!ok) { const std::string why = lastError(); rt_.reset(); return fail(why.empty() ? "the device could not be opened" : why); }
    setError(warning);
    std::lock_guard<std::mutex> l(gOpenMx);
    if (out) { gOpen.push_back(describe(*out)); mine_.push_back(out->id); }
    if (in && in != out) { gOpen.push_back(describe(*in)); mine_.push_back(in->id); }
    return true;
  }

  bool start() override {
    if (running_) return true;
    if (!rt_) return fail("no open device");
    lastCb_ = Clock::now().time_since_epoch().count();
    dead_ = false;
    if (rt_->startStream() != RTAUDIO_NO_ERROR) return fail(rt_->getErrorText());
    running_ = true;
    quit_ = false;
    watch_ = std::thread([this] { watch(); });
    return true;
  }

  void stop() override {
    { std::lock_guard<std::mutex> l(watchMx_); quit_ = true; }
    watchCv_.notify_all();
    if (watch_.joinable()) watch_.join();
    running_ = false;
    if (rt_ && rt_->isStreamRunning()) dead_ ? rt_->abortStream() : rt_->stopStream();
  }

  void close() override {
    stop();
    if (rt_ && rt_->isStreamOpen()) rt_->closeStream();
    rt_.reset();
    std::lock_guard<std::mutex> l(gOpenMx);
    for (auto& id : mine_) {
      auto it = std::find_if(gOpen.begin(), gOpen.end(), [&](auto& d) { return d.id == id; });
      if (it != gOpen.end()) gOpen.erase(it);
    }
    mine_.clear();
  }

  bool isRunning() const override { return running_; }
  int sampleRate() const override { return sr_; }
  int bufferSize() const override { return (int)frames_; }
  int inputChannels() const override { return nIn_; }
  int outputChannels() const override { return nOut_; }
  // RtAudio reports one figure for the whole stream; a duplex stream splits it evenly. measureLatency gives the real one.
  int inputLatencyFrames() const override { return nIn_ ? latency() / (nOut_ ? 2 : 1) : 0; }
  int outputLatencyFrames() const override { return nOut_ ? latency() - inputLatencyFrames() : 0; }
  uint32_t xrunCount() const override { return xruns_; }
  std::string lastError() const override { std::lock_guard<std::mutex> l(errMx_); return err_; }

 private:
  bool tryOpen(const Dev* out, const Dev* in, const sonora::AudioDeviceConfig& cfg, bool hog) {
    RtAudio::StreamParameters po, pi;
    if (out) { po.deviceId = out->info.ID; po.nChannels = (unsigned)std::clamp<int>(cfg.outChannels, 1, std::min<int>(out->info.outputChannels, kMaxCh)); }
    if (in) { pi.deviceId = in->info.ID; pi.nChannels = (unsigned)std::clamp<int>(cfg.inChannels, 1, std::min<int>(in->info.inputChannels, kMaxCh)); }
    RtAudio::StreamOptions o;
    o.flags = RTAUDIO_NONINTERLEAVED | RTAUDIO_SCHEDULE_REALTIME | (cfg.lowLatency ? RTAUDIO_MINIMIZE_LATENCY : 0) | (hog ? RTAUDIO_HOG_DEVICE : 0);
    o.priority = 70;
    o.streamName = "OpenStudio";
    frames_ = (unsigned)std::clamp(cfg.bufferSize, 16, 8192);
    if (rt_->openStream(out ? &po : nullptr, in ? &pi : nullptr, RTAUDIO_FLOAT32, (unsigned)sr_, &frames_, &RtAudioDriver::callback, this, &o) != RTAUDIO_NO_ERROR) {
      setError(rt_->getErrorText());
      if (rt_->isStreamOpen()) rt_->closeStream();
      return false;
    }
    sr_ = (int)rt_->getStreamSampleRate();
    nOut_ = out ? (int)po.nChannels : 0;
    nIn_ = in ? (int)pi.nChannels : 0;
    return true;
  }

  int latency() const {
    long l = rt_ && rt_->isStreamOpen() ? rt_->getStreamLatency() : 0;
    if (rt_ && rt_->getCurrentApi() == RtAudio::WINDOWS_WASAPI) l = (long)(l * (double)sr_ / 1e7);  // RtAudio passes on 100 ns units
    const int least = (int)frames_ * ((nIn_ ? 1 : 0) + (nOut_ ? 1 : 0));  // PulseAudio reports 0
    return std::max<int>((int)l, least);
  }

  static int callback(void* outBuf, void* inBuf, unsigned n, double, RtAudioStreamStatus status, void* user) {
    auto& d = *static_cast<RtAudioDriver*>(user);
    if (d.dead_) return 2;  // the device is gone: abort instead of spinning on write errors
    if (status) ++d.xruns_;
    float* out[kMaxCh];
    const float* in[kMaxCh];
    for (int c = 0; c < d.nOut_; ++c) out[c] = static_cast<float*>(outBuf) + (size_t)c * n;
    for (int c = 0; c < d.nIn_; ++c) in[c] = static_cast<const float*>(inBuf) + (size_t)c * n;
    d.cb_->audioCallback(in, d.nIn_, out, d.nOut_, (int)n);
    d.lastCb_.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    return 0;
  }

  // From openStream (control thread) or from the stream thread while running.
  void onError(RtAudioErrorType t, const std::string& m) {
    if (!running_) { if (t != RTAUDIO_WARNING) setError(m); return; }
    if (t == RTAUDIO_WARNING) {
      if (m.find("read error") == std::string::npos && m.find("write error") == std::string::npos) return;
      if (m.find("underrun") != std::string::npos || m.find("overrun") != std::string::npos) return;
      const auto now = Clock::now();
      if (now - lastIoError_ > std::chrono::seconds(1)) ioErrors_ = 0;
      lastIoError_ = now;
      if (++ioErrors_ < 8) return;  // a dead device fails on every block
    }
    if (!dead_.exchange(true)) setError("audio device lost: " + m);
    watchCv_.notify_all();
  }

  // Tells the engine when the device disappears, whether the API reports it or simply stops calling back.
  void watch() {
    std::unique_lock<std::mutex> l(watchMx_);
    while (!quit_) {
      watchCv_.wait_for(l, std::chrono::milliseconds(200));
      if (quit_) return;
      const Clock::duration idle(Clock::now().time_since_epoch().count() - lastCb_.load());
      if (!dead_ && idle > std::chrono::seconds(3)) { dead_ = true; setError("audio device lost: it stopped responding"); }
      if (!dead_) continue;
      running_ = false;
      l.unlock();
      cb_->audioDeviceStopped();
      return;
    }
  }

  void setError(const std::string& e) { std::lock_guard<std::mutex> l(errMx_); err_ = e; }
  bool fail(const std::string& e) { setError(e); return false; }

  std::unique_ptr<RtAudio> rt_;
  sonora::AudioCallback* cb_ = nullptr;
  int sr_ = 48000, nIn_ = 0, nOut_ = 0;
  unsigned frames_ = 256;
  std::vector<std::string> mine_;
  std::atomic<bool> running_{false}, dead_{false};
  int ioErrors_ = 0;  // stream thread
  Clock::time_point lastIoError_{};
  std::atomic<uint32_t> xruns_{0};
  std::atomic<Clock::rep> lastCb_{0};
  mutable std::mutex errMx_;
  std::string err_;
  std::thread watch_;
  std::mutex watchMx_;
  std::condition_variable watchCv_;
  bool quit_ = false;
};
}  // namespace
SONORA_REGISTER_DRIVER("rtaudio", RtAudioDriver);
}  // namespace tram
