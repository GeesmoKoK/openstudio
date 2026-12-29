#pragma once
#include <QDialog>
#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include "session.h"

class QLabel;
class QSplitter;
class QStackedWidget;
class QTabWidget;

namespace tram {
namespace arrange { class ArrangeView; }
class PluginHost;
namespace live { class Director; class Server; }

namespace shell {
class StartPage;
class Backdrop;
struct WindowOptions { bool headless = false; };  // headless: no audio device, no dialogs, no autosave

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(WindowOptions o = {}, QWidget* parent = nullptr);
  ~MainWindow() override;
  bool openPath(const QString& file);       // session, MIDI, DAWproject or audio file; reports problems itself
  QDialog* importSession(const QString& file);  // asks which tracks to bring; nullptr when the file cannot be read
  void showStart(bool on);
  void begin(bool opened = false);  // what the options say a start does; opened: files were given and are open
  AppContext* context() const { return ctx_; }
  ArrangeState* state() const { return s_; }
  arrange::ArrangeView* arrangement() const { return view_; }
  Session* session() const { return session_; }
  bool idle() const;                         // no jobs and no waveforms pending
  QStringList lastProblems;                  // what headless runs would have shown in a dialog

 protected:
  void closeEvent(QCloseEvent*) override;

 private:
  class VirtualKeys* keys_ = nullptr;
  void commands();
  void menus();
  void syncActions();
  void panel(const QString& name, bool on);
  bool panelOn(const QString& name) const;
  void detach(const QString& name, bool on);  // "mixer" or "editor" into its own window and back
  bool maybeSave();                          // false: the user wants to stay
  bool save(bool as);
  void openEditorFor(const QString& clipId);
  void openPluginFor(const QString& trackId, const QString& fxId, QDialog* in = nullptr);  // in: the window that shows it instead of what it had
  void complain(const QString& title, const QString& text);
  void applySettings();
  void startAudio();
  void retitle();

  WindowOptions opt_;
  Doc* doc_;
  EngineBridge* bridge_;
  AppContext* ctx_;
  ArrangeState* s_;
  Session* session_;
  PluginHost* host_ = nullptr;
  live::Director* director_;
  live::Server* server_;
  arrange::ArrangeView* view_;
  QWidget *inspector_, *browser_, *mixer_, *editor_;
  Backdrop* workspace_;
  QTabWidget* bottom_;
  QHash<QString, QWidget*> floats_;            // detached panels
  QStackedWidget* stack_;
  StartPage* start_;
  QLabel *status_, *work_;
  QHash<QString, QAction*> actions_;
  QHash<QString, QPointer<QDialog>> dialogs_;
  QWidget* macroBar_ = nullptr;
  QMenu *recentMenu_ = nullptr, *macroMenu_ = nullptr;
  bool syncQueued_ = false;
};
}  // namespace shell
}  // namespace tram
