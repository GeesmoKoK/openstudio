// Audio/MIDI device driver contract. io agent implements (Oboe/AAudio, USB UAC direct, USB/BLE MIDI);
// core provides "null" and "file" drivers. Drivers register with SONORA_REGISTER_DRIVER.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sonora {

struct AudioDeviceInfo {
  std::string id;            // stable id, e.g. "aaudio:12", "usb:1234:5678"
  std::string name;
  std::string driver;        // driver name that owns it (DriverRegistry name)
  std::string backend = "AAUDIO";  // model DeviceBackend: AAUDIO | OPENSL | USB_DIRECT | VIRTUAL
  int inChannels = 0, outChannels = 0;
  std::vector<int> sampleRates;    // supported; empty = any
  std::vector<int> bufferSizes;    // suggested; empty = any
  std::vector<std::string> inputChannelNames, outputChannelNames;
  bool isUsb = false, supportsExclusive = false;
  bool directUsbCapable = false;   // libusb UAC path exposes more channels than AAudio
  int minBufferFrames = 64;
};

struct AudioDeviceConfig {
  std::string inputId, outputId;   // empty = default / none
  int sampleRate = 48000;
  int bufferSize = 256;
  int inChannels = 2, outChannels = 2;
  bool exclusive = true, lowLatency = true, preferDirectUsb = false;
  std::string filePath;            // FileDriver: input WAV to read (optional)
  std::string outFilePath;         // FileDriver: output WAV to write (optional)
};

// Implemented by the engine. Called on the driver's RT thread. Buffers are planar float.
class AudioCallback {
 public:
  virtual ~AudioCallback() = default;
  virtual void audioCallback(const float* const* in, int nIn, float* const* out, int nOut, int nframes) = 0;
  virtual void audioDeviceStopped() {}
};

class IAudioDriver {
 public:
  virtual ~IAudioDriver() = default;
  virtual std::string name() const = 0;
  virtual std::vector<AudioDeviceInfo> listDevices() = 0;
  virtual bool open(const AudioDeviceConfig& cfg, AudioCallback* cb) = 0;
  virtual bool start() = 0;
  virtual void stop() = 0;
  virtual void close() = 0;
  virtual bool isRunning() const = 0;
  virtual int sampleRate() const = 0;
  virtual int bufferSize() const = 0;
  virtual int inputChannels() const = 0;
  virtual int outputChannels() const = 0;
  virtual int inputLatencyFrames() const { return 0; }
  virtual int outputLatencyFrames() const { return 0; }
  virtual uint32_t xrunCount() const { return 0; }
  virtual std::string lastError() const { return {}; }
  // Optional: drive N callbacks synchronously (FileDriver/NullDriver for tests). Returns frames rendered.
  virtual int64_t pump(int64_t /*frames*/) { return 0; }
};

// MIDI ports (USB/BLE/virtual). Raw bytes, timestamp in nanoseconds (CLOCK_MONOTONIC).
struct MidiPortInfo { std::string id, name; bool isInput, isOutput; };
class IMidiDriver {
 public:
  using InputFn = std::function<void(const std::string& portId, const uint8_t* data, size_t n, int64_t tsNanos)>;
  virtual ~IMidiDriver() = default;
  virtual std::vector<MidiPortInfo> listPorts() = 0;
  virtual bool openInput(const std::string& id) = 0;
  virtual bool openOutput(const std::string& id) = 0;
  virtual void closePort(const std::string& id) = 0;
  virtual void setInputCallback(InputFn fn) = 0;      // called from driver thread, must be cheap
  virtual bool send(const std::string& id, const uint8_t* data, size_t n, int64_t tsNanos) = 0;
};

class DriverRegistry {
 public:
  struct Entry { std::string name; std::unique_ptr<IAudioDriver> (*factory)(); };
  struct MidiEntry { std::string name; std::unique_ptr<IMidiDriver> (*factory)(); };
  static std::vector<Entry>& audio() { static std::vector<Entry> v; return v; }
  static std::vector<MidiEntry>& midi() { static std::vector<MidiEntry> v; return v; }
  static bool add(Entry e) { audio().push_back(std::move(e)); return true; }
  static bool addMidi(MidiEntry e) { midi().push_back(std::move(e)); return true; }
  static std::unique_ptr<IAudioDriver> create(const std::string& name) {
    for (auto& e : audio()) if (e.name == name) return e.factory();
    return nullptr;
  }
  static std::unique_ptr<IMidiDriver> createMidi(const std::string& name) {
    for (auto& e : midi()) if (e.name == name) return e.factory();
    return nullptr;
  }
};

}  // namespace sonora

#define SONORA_DRV_CAT2(a, b) a##b
#define SONORA_DRV_CAT(a, b) SONORA_DRV_CAT2(a, b)
#define SONORA_REGISTER_DRIVER(name, Class)                                                   \
  static const bool SONORA_DRV_CAT(sonora_drv_reg_, __LINE__) = ::sonora::DriverRegistry::add( \
      {name, []() -> std::unique_ptr<::sonora::IAudioDriver> { return std::unique_ptr<::sonora::IAudioDriver>(new Class()); }})
#define SONORA_REGISTER_MIDI_DRIVER(name, Class)                                                  \
  static const bool SONORA_DRV_CAT(sonora_mdrv_reg_, __LINE__) = ::sonora::DriverRegistry::addMidi( \
      {name, []() -> std::unique_ptr<::sonora::IMidiDriver> { return std::unique_ptr<::sonora::IMidiDriver>(new Class()); }})
