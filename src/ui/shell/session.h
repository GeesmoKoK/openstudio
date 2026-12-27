// Session files: new, open, save, recent list, autosave and crash recovery.
#pragma once
#include <QDateTime>
#include <QLockFile>
#include <QObject>
#include <QTimer>
#include <memory>
#include "ui/arrange/state.h"

namespace tram::shell {
struct Recovery { QString file, path, name; QDateTime saved; };

class Session : public QObject {
  Q_OBJECT
 public:
  Session(AppContext* ctx, QObject* parent);
  ~Session() override;
  QString path;                         // empty until saved
  std::function<void()> beforeSave;     // plugin states -> document

  static QStringList templates();       // ids; templateTitle / templateInfo describe them
  static QString templateTitle(const QString& id);
  static QString templateInfo(const QString& id);
  static json templateProject(const QString& id);
  void create(const QString& templateId);
  // Named copies kept in Versions/ next to the session. Restoring is an ordinary edit: it can be undone, and the session
  // file is untouched until the next save.
  struct Version { QString file, name; QDateTime saved; };
  QString versionDir() const;
  QList<Version> versions() const;     // newest first
  bool saveVersion(const QString& name, QString* error);
  bool restoreVersion(const QString& file, QString* error);
  static QStringList userTemplates();   // names; create("user:<name>")
  static QString userTemplateFile(const QString& name);
  bool saveTemplate(const QString& name, QString* error);  // tracks, inserts and routing, without events or media
  bool open(const QString& file, QString* error);
  static json read(const QString& file, QStringList* warnings, QString* error);  // .tram or .song, with "root" set; null when it cannot be read
  bool save(const QString& file, QString* error);  // .song on request only; see saveSongFile
  void openImported(json project);      // from another format: untitled; project.root says where its media is
  static QString freshRoot();           // folder for the media of a session without a file

  static QStringList recent();          // existing files, most recent first  // the pinned ones first
  static QStringList pinned();
  static void pin(const QString& file, bool on);
  static void remember(const QString& file);
  static QList<Recovery> recoveries();  // left behind by a crash
  bool recover(const Recovery& r, QString* error);
  static void discard(const Recovery& r);
  bool autosave();                      // true when a file was written
  void setAutosave(int seconds);        // 0 = off
  void closeClean();                    // drops this session's recovery file
  static QString recoveryDir();

 signals:
  void opened();                        // another document is in place
  void saved();
  void warnings(const QStringList& list);

 private:
  bool saveSongFile(const QString& file, QString* error);
  bool saveOwn(const QString& file, const QString& dir, QString* error);
  void adopt(json project, const QString& file);
  AppContext* ctx_;
  QTimer timer_;
  QString id_;
  std::unique_ptr<QLockFile> lock_;
  json autosaved_;
};
}  // namespace tram::shell
