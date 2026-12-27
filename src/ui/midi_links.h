// Links between MIDI controller knobs/faders and parameters. Stored in the session (extra.midiLinks).
#pragma once
#include <QMap>
#include <QSet>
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

  // Buttons and keys of a controller that run a command, kept on this computer. An empty id stops waiting for one.
  void learnCommand(const QString& id);
  QString controlOf(const QString& command) const;  // "CC 20, channel 1", "Note 36, channel 10" or empty
  void forget(const QString& command);

  QList<std::pair<QString, QString>> inputs{{tr("Computer keyboard"), QStringLiteral("keyboard")}};  // {name, id} of what notes can come from
  void refreshInputs();

 signals:
  void message(const QString& text);
  void controlsChanged();

 private:
  void polled(const json& state);
  void buttons(const json& events);
  void storeControls();
  AppContext* ctx_;
  QTimer idle_;
  int ride_ = 0;
  std::string track_, target_;
  QString label_, command_;
  QMap<QString, QString> controls_;  // "cc.<channel>.<number>" or "note.<channel>.<number>" -> command
  QSet<QString> down_;
};
}  // namespace tram
