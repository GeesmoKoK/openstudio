// SONORA engine control API. C++ mirror of Kotlin com.sonora.model.EngineController (JNI: engine/jni).
// All methods are called from control (non-RT) threads; the audio callback only touches lock-free state.
//
// JSON in:  loadProjectJson(model Project JSON, SonoraJson schema), command({"op":...} EngineCommands + extras, see docs/engine.md)
// JSON out: pollEvents() -> {"transport":{...},"state":{...},"meters":{"<trackId>":{...}},"events":[{"type":...}]}
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "audio_driver.h"
#include "processor.h"

namespace sonora {

class Engine {
 public:
  Engine();
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // ---- project ----
  bool loadProjectJson(const std::string& json, std::string* err = nullptr);
  std::string command(const std::string& json);  // returns {"ok":true,...} | {"ok":false,"error":"..."}
  std::string pollEvents();

  // ---- transport ----
  void play();
  void pause();
  void stopTransport();
  void record(bool armed);
  void seekSeconds(double s);
  void seekQn(double qn);
  void setLoop(double startSec, double endSec, bool enabled);
  void setPunch(double startSec, double endSec, bool enabled);
  void setMetronome(bool enabled, int countInBars);
  void setVarispeed(double speed);   // 0.25 .. 4, pitch follows
  void shuttle(double speed);        // negative = reverse, 0 = stop
  double positionSeconds() const;
  bool isPlaying() const;

  // ---- params / MIDI ----
  void setParam(const std::string& path, double value);  // "trk1/volume", "trk1/fx:fx1:3", "master/pan", ...
  void sendMidi(const std::string& trackId, int status, int d1, int d2);
  // Live instance of an FX slot (plugin editors, state capture); null if there is none. Keeps the instance alive.
  std::shared_ptr<Processor> processor(const std::string& trackId, const std::string& fxId) const;
  // Declares that the live instance already is in this stateBase64, so that loading it in the project does not recreate it.
  void noteFxState(const std::string& trackId, const std::string& fxId, const std::string& stateBase64);

  // ---- devices ----
  std::string listDevices();                       // JSON array of model AudioDeviceInfo
  bool start(const std::string& audioConfigJson);  // model AudioConfig (+ optional "driver")
  void stop();
  void setRouting(const std::string& routingJson); // model AudioRouting
  void setInputMonitoring(const std::string& trackId, const std::string& mode);  // AUTO | ON | OFF
  void measureRoundTripLatency();                  // result arrives as LatencyMeasured event

  // ---- offline ----
  // Render (export / bounce / stems / freeze). Request JSON: {settings: RenderSettings, startSeconds, endSeconds,
  // outputPath, trackIds[]}. Blocking; returns model RenderResult JSON or {"error":...}.
  std::string render(const std::string& requestJson, std::function<void(double)> progress = {});
  std::string importAudio(const std::string& src, const std::string& dst);  // -> {"path","seconds","peaks"} | {"error"}

  // ---- direct drive (tests, FileDriver, custom hosts) ----
  void prepare(double sampleRate, int maxBlock, int nIn = 2, int nOut = 2);  // without a driver
  void processBlock(const float* const* in, int nIn, float* const* out, int nOut, int nframes);  // RT
  void setOfflineMode(bool on);  // disk reads done synchronously inside processBlock (render / tests)
  int latencySamples() const;    // total output latency added by PDC

  struct Impl;
 private:
  std::unique_ptr<Impl> d;
};

const char* engineVersion();

}  // namespace sonora
