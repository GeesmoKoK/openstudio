// Core drivers: "null" (real-time paced silence, no hardware) and "file" (reads input WAV, writes output WAV,
// runs as fast as possible or via pump(); used by tests and headless rendering).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "audio_file.h"
#include "sonora/audio_driver.h"

namespace sonora {
namespace {

class ThreadedDriver : public IAudioDriver {
 public:
  ~ThreadedDriver() override { close(); }
  bool open(const AudioDeviceConfig& cfg, AudioCallback* cb) override {
    cfg_ = cfg; cb_ = cb;
    nIn_ = std::min(cfg.inChannels, 64); nOut_ = std::min(cfg.outChannels, 64);  // ip_/op_ hold 64
    in_.assign((size_t)std::max(1, nIn_) * cfg.bufferSize, 0.f);
    out_.assign((size_t)std::max(1, nOut_) * cfg.bufferSize, 0.f);
    for (int c = 0; c < nIn_; ++c) ip_[c] = in_.data() + (size_t)c * cfg.bufferSize;
    for (int c = 0; c < nOut_; ++c) op_[c] = out_.data() + (size_t)c * cfg.bufferSize;
    return openImpl();
  }
  bool start() override {
    if (running_) return true;
    running_ = true;
    if (threaded()) th_ = std::thread([this] { loop(); });
    return true;
  }
  void stop() override {
    running_ = false;
    if (th_.joinable()) th_.join();
  }
  void close() override { stop(); closeImpl(); }
  bool isRunning() const override { return running_; }
  int sampleRate() const override { return cfg_.sampleRate; }
  int bufferSize() const override { return cfg_.bufferSize; }
  int inputChannels() const override { return nIn_; }
  int outputChannels() const override { return nOut_; }
  int64_t pump(int64_t frames) override {
    int64_t done = 0;
    while (done < frames && cycle()) done += cfg_.bufferSize;
    return done;
  }

 protected:
  virtual bool openImpl() { return true; }
  virtual void closeImpl() {}
  virtual bool threaded() const { return true; }
  virtual bool cycle() {
    cb_->audioCallback(ip_, nIn_, op_, nOut_, cfg_.bufferSize);
    return true;
  }
  virtual void loop() {
    auto period = std::chrono::nanoseconds((int64_t)(1e9 * cfg_.bufferSize / cfg_.sampleRate));
    auto next = std::chrono::steady_clock::now();
    while (running_) {
      cycle();
      next += period;
      std::this_thread::sleep_until(next);
    }
  }
  AudioDeviceConfig cfg_;
  AudioCallback* cb_ = nullptr;
  int nIn_ = 0, nOut_ = 0;
  std::vector<float> in_, out_;
  const float* ip_[64] = {};
  float* op_[64] = {};
  std::atomic<bool> running_{false};
  std::thread th_;
};

class NullDriver : public ThreadedDriver {
 public:
  std::string name() const override { return "null"; }
  std::vector<AudioDeviceInfo> listDevices() override {
    AudioDeviceInfo d;
    d.id = "null"; d.name = "No audio device (null)"; d.driver = "null"; d.backend = "VIRTUAL";
    d.inChannels = 2; d.outChannels = 2; d.sampleRates = {44100, 48000, 88200, 96000, 176400, 192000};
    return {d};
  }
};

class FileDriver : public ThreadedDriver {
 public:
  std::string name() const override { return "file"; }
  std::vector<AudioDeviceInfo> listDevices() override {
    AudioDeviceInfo d;
    d.id = "file"; d.name = "File (offline)"; d.driver = "file"; d.backend = "VIRTUAL";
    d.inChannels = 64; d.outChannels = 64;
    return {d};
  }
  std::string lastError() const override { return err_; }

 protected:
  bool openImpl() override {
    if (!cfg_.filePath.empty()) {
      dec_ = openAudioFile(cfg_.filePath, &err_);
      if (!dec_) return false;
      nIn_ = dec_->channels;
      if (cfg_.sampleRate <= 0) cfg_.sampleRate = dec_->sampleRate;
      in_.assign((size_t)nIn_ * cfg_.bufferSize, 0.f);
      for (int c = 0; c < nIn_; ++c) ip_[c] = in_.data() + (size_t)c * cfg_.bufferSize;
      inter_.resize((size_t)nIn_ * cfg_.bufferSize);
    }
    if (!cfg_.outFilePath.empty()) {
      WriterSpec ws; ws.channels = nOut_; ws.sampleRate = cfg_.sampleRate; ws.bits = 32; ws.floatPcm = true;
      w_ = createAudioWriter(cfg_.outFilePath, ws, &err_);
      if (!w_) return false;
      oi_.resize((size_t)nOut_ * cfg_.bufferSize);
    }
    return true;
  }
  void closeImpl() override { if (w_) w_->close(); w_.reset(); dec_.reset(); }
  bool cycle() override {
    int B = cfg_.bufferSize;
    if (dec_) {
      size_t n = dec_->read(inter_.data(), B);
      if (n == 0 && !w_) return false;
      for (int c = 0; c < nIn_; ++c) for (int i = 0; i < B; ++i) in_[(size_t)c * B + i] = i < (int)n ? inter_[(size_t)i * nIn_ + c] : 0.f;
      if (n == 0) { eof_ = true; return false; }
    }
    cb_->audioCallback(ip_, nIn_, op_, nOut_, B);
    if (w_) {
      for (int i = 0; i < B; ++i) for (int c = 0; c < nOut_; ++c) oi_[(size_t)i * nOut_ + c] = out_[(size_t)c * B + i];
      w_->write(oi_.data(), B);
    }
    return true;
  }
  void loop() override { while (running_ && cycle()) {} running_ = false; }

 private:
  std::unique_ptr<AudioDecoder> dec_;
  std::unique_ptr<AudioWriter> w_;
  std::vector<float> inter_, oi_;
  std::string err_;
  bool eof_ = false;
};

}  // namespace

SONORA_REGISTER_DRIVER("null", NullDriver);
SONORA_REGISTER_DRIVER("file", FileDriver);

}  // namespace sonora
