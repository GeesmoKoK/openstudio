// Panels and dialogs of the main window. Each factory returns a self-contained widget that follows the ArrangeState.
#pragma once
#include <QPushButton>
#include <QDialog>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include "session.h"

namespace tram::shell {
// A tool button bound to a command id: runs it, shows its shortcut, mirrors its checked state.
class CommandButton : public QToolButton {
  Q_OBJECT
 public:
  CommandButton(ArrangeState* s, const QString& id, const QString& iconName, QWidget* parent = nullptr);
  void refresh();
 protected:
  void paintEvent(QPaintEvent* e) override;
 private:
  bool second() const;  // the tool that Ctrl borrows
  ArrangeState* s_;
  QString id_;
};

QWidget* createToolbar(ArrangeState*, QWidget* parent);
QWidget* createMacroBar(ArrangeState*, QWidget* parent);  // a button for each macro
QWidget* createTransport(ArrangeState*, QWidget* parent);
QWidget* createInspector(ArrangeState*, QWidget* parent);
QWidget* createBrowser(ArrangeState*, QWidget* parent);

class StartPage : public QWidget {
  Q_OBJECT
 public:
  explicit StartPage(QWidget* parent);
  void refresh();
  QPushButton* back;  // to the session that is open
 signals:
  void openRequested(const QString& file);  // empty: ask
  void createRequested(const QString& templateId);
  void recoverRequested(const tram::shell::Recovery& r);
 private:
  QVBoxLayout *recent_, *recovery_, *mine_;
};

QDialog* createOptions(ArrangeState*, QWidget* parent);   // emits accepted() after storing QSettings
QDialog* createKeyEditor(ArrangeState*, QWidget* parent);
QDialog* createFinder(ArrangeState*, QWidget* parent);  // type a few letters, Enter runs the command
QDialog* createMacroEditor(ArrangeState*, QWidget* parent);
QDialog* createHistory(ArrangeState*, QWidget* parent);
// Renders `request` and encodes the result. WAV and FLAC come from the engine; MP3, OGG, M4A and AIFF need the ffmpeg program.
QString encoderPath();                                               // empty when it is not installed
json exportAudio(sonora::Engine&, json request, const QString& format, int kbps);  // engine reply, or {"error"}
class Session;
QDialog* createVersions(Session*, QWidget* parent);
QDialog* createStripSilence(ArrangeState*, QWidget* parent);
QDialog* createTrackList(ArrangeState*, QWidget* parent);
QDialog* createMarkers(ArrangeState*, QWidget* parent);
QDialog* createPerformance(ArrangeState*, QWidget* parent);
QDialog* createMetronome(ArrangeState*, QWidget* parent);
QDialog* createAddTracks(ArrangeState*, QWidget* parent);
QDialog* createFreeze(ArrangeState*, QWidget* parent, const QStringList& tracks);
QDialog* createImportSession(ArrangeState*, QWidget* parent, json from, const QString& name);  // `from` as given by Session::read
QDialog* createExport(ArrangeState*, QWidget* parent, const QString& suggested, bool stems);

// Shortcuts: overrides kept in QSettings on top of each command's own default.
void applyKeys(AppContext*);
QString keyScope(const QString& id);  // "" = global; panels route their own keys, so "M" may exist once per scope
void resetKeys(AppContext*);
QByteArray keysFile(AppContext*);                       // a mapping to take to another computer
bool loadKeys(AppContext*, const QByteArray& file);     // instead of the present one; false: not such a file, nothing changed
QString keysText(AppContext*);                          // to print
void setKey(AppContext*, const QString& id, const QKeySequence& k);  // also stores it; clears the key elsewhere
QKeySequence defaultKey(AppContext*, const QString& id);
struct Macro { QString id, name; QStringList steps; };
QList<Macro> loadMacros();
void saveMacros(AppContext*, const QList<Macro>& m);                 // stores and registers "macro.<id>" commands
json audioConfig();                                                  // engine start() configuration from QSettings
}  // namespace tram::shell
