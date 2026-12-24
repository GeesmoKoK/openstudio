// Ties hosted plugins to a session: opens their editors, writes what the user does there into the Doc (undoable) and
// follows latency changes. Create one per AppContext, after it.
#pragma once
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include "core/app_context.h"
#include "plugin_editor.h"

namespace tram {
class PluginHost : public QObject {
  Q_OBJECT
 public:
  explicit PluginHost(AppContext* ctx, QObject* parent = nullptr);
  // False if the slot is not a VST3 plugin (show the generic editor) or it has no window (problem() says why).
  bool openEditor(const QString& trackId, const QString& fxId);
  PluginEditor* editor(const QString& trackId, const QString& fxId) const { return open_.value(trackId + "/" + fxId); }
  void captureAll();  // call before saving, rendering or changing the sample rate: plugin states -> Doc

 signals:
  void problem(const QString& message);  // missing plugin, refused state, no editor

 private:
  std::shared_ptr<Vst3Processor> live(const std::string& trackId, const std::string& fxId) const;
  void capture(const QString& key);
  void tick();
  void retryMissing();  // after a scan
  AppContext* ctx_;
  QTimer tick_;
  QHash<QString, QPointer<PluginEditor>> open_;  // "track/fx"
  QSet<QString> edited_;                         // changed at the last tick, captured once it settles
  QHash<QString, QString> reported_;
};
}  // namespace tram
