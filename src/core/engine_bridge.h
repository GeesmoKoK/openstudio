// Keeps sonora::Engine in step with the Doc and republishes its state to the UI.
#pragma once
#include <QObject>
#include <QTimer>
#include "doc.h"
#include "sonora/engine_api.h"

namespace tram {
class EngineBridge : public QObject {
  Q_OBJECT
 public:
  EngineBridge(Doc* doc, QObject* parent = nullptr);
  sonora::Engine& engine() { return engine_; }
  json command(const json& c);
  void flush();  // push pending document changes now (before render / record)
  double positionSeconds() const { return engine_.positionSeconds(); }
  bool playing() const { return engine_.isPlaying(); }
  // Automation targets ("trackId|target") whose control value differs, on tracks in a writing mode.
  static std::vector<std::pair<std::string, std::string>> handled(const json& before, const json& after);

 signals:
  void polled(const tram::json& state);  // ~30 Hz: transport, meters, events (docs/engine.md)
  void error(const QString& message);

 private:
  void letGo();
  Doc* doc_;
  sonora::Engine engine_;
  QTimer push_, poll_, letGo_;
  std::vector<std::pair<std::string, std::string>> held_;
  json sent_;
};
}  // namespace tram
