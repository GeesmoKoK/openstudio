// Links between MIDI controller knobs/faders and parameters. Stored in the session (extra.midiLinks).
#pragma once
#include <QTimer>
#include "core/app_context.h"

class QMenu;

namespace tram {
class MidiLinks : public QObject {
  Q_OBJECT
 public:
  explicit MidiLinks(AppContext* ctx);  // registers itself as ctx->links
  // The next controller that moves is linked to the parameter; `target` is written as in an automation lane.
  void learn(const std::string& track, const std::string& target, const QString& label);
  bool learning() const { return !target_.empty(); }
  QString controlOf(const std::string& track, const std::string& target) const;  // "CC 7, channel 1" or empty
  void remove(const std::string& track, const std::string& target);
  // Adds "link", "remove" or "cancel" for one parameter.
  static void addTo(QMenu* m, AppContext* ctx, const std::string& track, const std::string& target, const QString& label);

 signals:
  void message(const QString& text);

 private:
  void polled(const json& state);
  AppContext* ctx_;
  QTimer idle_;
  int ride_ = 0;
  std::string track_, target_;
  QString label_;
};
}  // namespace tram
