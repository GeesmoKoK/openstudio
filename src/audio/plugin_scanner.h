// VST3 catalogue. Every plugin is probed in a child process (tram_vst3scan); results and offenders live in a JSON cache.
#pragma once
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <mutex>
#include <optional>
#include "plughost/vst3_plugin.h"

namespace tram {
class PluginScanner : public QObject {
  Q_OBJECT
 public:
  static PluginScanner& instance();  // reads the cache on first use

  std::vector<pro::PluginInfo> plugins() const;
  std::optional<pro::PluginInfo> find(const std::string& uid) const;  // any thread
  QMap<QString, QString> blocked() const;                             // path -> reason
  void unblock(const QString& path);                                  // probed again by the next scan
  // Probes new and changed plugins only; finished() follows, also when there is nothing to do. No-op while scanning.
  void scan(const QStringList& dirs = defaultDirs());
  bool scanning() const { return scanning_; }
  static QStringList defaultDirs();
  void setCacheFile(const QString& path);                             // default: <AppData>/vst3-cache.json; loads it
  int timeoutMs = 30000;                                              // per plugin

 signals:
  void progress(const QString& path, int index, int count);
  void finished();

 private:
  struct Entry { qint64 stamp = 0; std::vector<pro::PluginInfo> plugins; QString blocked; };
  PluginScanner();
  void load();
  bool save() const;
  void next();
  void probed(const QString& reason);
  void publish();  // engine registry: listProcessors, isInstrument

  mutable std::mutex mx_;           // entries_: the engine looks plugins up from the render thread
  QMap<QString, Entry> entries_;    // by path
  QString cache_;
  QStringList queue_;
  int count_ = 0;
  bool scanning_ = false, timedOut_ = false;
  QProcess* proc_ = nullptr;
  QTimer kill_;
};
}  // namespace tram
