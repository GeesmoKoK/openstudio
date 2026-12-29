// Shared UI state: selection, tool, snap, time conversion, command registry. One instance per session window.
#pragma once
#include <QCoreApplication>
#include <QHash>
#include <QKeySequence>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <functional>
#include "doc.h"
#include "engine_bridge.h"

class QWidget;
namespace tram {
// A text of the program in the language of the user. For what reaches the screen through a helper; tr() elsewhere.
inline QString tl(const QString& s) { return s.isEmpty() ? s : QCoreApplication::translate("", s.toUtf8().constData()); }

struct Command { QString id, group, title; QKeySequence key; std::function<void()> run; };

class AppContext : public QObject {
  Q_OBJECT
 public:
  enum Tool { Arrow, Range, Split, Erase, Paint, Mute, Bend, Listen };
  Q_ENUM(Tool)
  AppContext(Doc* d, EngineBridge* e, QObject* parent = nullptr) : QObject(parent), doc(d), engine(e) {}
  Doc* const doc;
  EngineBridge* const engine;
  class MidiLinks* links = nullptr;  // ui/midi_links.h; absent in bare contexts

  QSet<QString> tracks, clips;      // selected ids
  Tool tool = Arrow, secondTool = Range;  bool smartArrow = false, cursorFollows = false;  // cursorFollows: the cursor goes to what is selected
  // second: while Ctrl is held with the arrow
  bool snap = true;
  std::function<QString(QPoint)> folderAt;  // the folder of the browser under a point of the screen, or nothing
  std::function<void(const QString& track, const QString& fx, int pad, const QString& file)> loadSound;  // into a sampler or a drum pad; no file: takes it out
  std::function<bool(const std::string& path)> readable;  // whether a file of the pool is there
  QStringList soloed;               // what "clear the solos, or bring them back" brings back
  QHash<const QWidget*, std::function<double(QPoint)>> timeAt;  // views along the time line: the time under a point, or -1
  double gridQn = 0.25;
  double quantStrength = 1, swing = 0, quantRange = 0;  // Quantize; range: share of a step, what is further off stays (0: nothing does)
  bool quantEnds = false;           // note ends too
  double rangeQn() const { return quantRange * (gridQn > 0 ? gridQn : .25); }
  double cursorQn = 0;              // edit cursor

  // Every user-visible action is registered here; menus, shortcuts, macros and tests all go through it.
  QMap<QString, Command> commands;  // id "group.action", e.g. "transport.play"
  void add(Command c) { c.title = tl(c.title); c.group = tl(c.group); const QString id = c.id; commands[id] = std::move(c); emit commandsChanged(); }
  bool run(const QString& id) { auto it = commands.find(id); if (it == commands.end() || !it->run) return false; it->run(); return true; }

  void select(QSet<QString> t, QSet<QString> c) { tracks = std::move(t); clips = std::move(c); emit selectionChanged(); }
  void setTool(Tool t) { tool = t; emit toolChanged(); }
  double snapQn(double qn) const { return snap && gridQn > 0 ? qRound64(qn / gridQn) * gridQn : qn; }
  double qnToSec(double qn) const;   // follows tempoMap (STEP and LINEAR segments)
  double secToQn(double sec) const;

 signals:
  void selectionChanged();
  void toolChanged();
  void commandsChanged();
  void openEditor(const QString& clipId);              // double-click on an event
  void openPlugin(const QString& trackId, const QString& fxId);
  void message(const QString& text);                   // shown for a moment in the status bar
  void showPanel(const QString& name, bool on);        // "mixer" "editor" "browser" "inspector" "channel"
};
}  // namespace tram
