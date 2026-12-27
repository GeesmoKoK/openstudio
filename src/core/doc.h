// Project document: one immutable JSON snapshot per undo step.
#pragma once
#include <QObject>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <vector>

namespace tram {
using json = nlohmann::json;

std::string newId(const char* prefix);
json emptyProject();

class Doc : public QObject {
  Q_OBJECT
 public:
  explicit Doc(QObject* parent = nullptr);
  const json& p() const { return *cur_; }
  // Runs fn on a copy and pushes one undo step. If fn throws, the project is untouched. Consecutive edits with the
  // same non-empty mergeKey collapse into one step (drags); endMerge() closes the gesture.
  void edit(const QString& name, const std::function<void(json&)>& fn, const QString& mergeKey = {});
  // With a key, only a gesture whose mergeKey starts with it is closed: timers must not cut a drag that began meanwhile.
  void endMerge(const QString& key = {}) { if (!mergeKey_.startsWith(key)) return; mergeKey_.clear(); emit gestureEnded(); }
  bool inGesture(const QString& key = {}) const { return !mergeKey_.isEmpty() && mergeKey_.startsWith(key); }
  bool historic() const { return historic_; }  // the last change came from undo, redo or reset
  const QString& historicStep() const { return historicStep_; }  // which step that was; empty for reset
  // Changes that arrive on their own while the user edits (automation being written, a controller moved during a drag).
  // All changes with the same `pass` are one undo step, placed below the gesture in progress; steps made since then get
  // the change too, so undoing or cancelling them keeps it. Runs fn on every one of those snapshots.
  void amend(const std::function<void(json&)>& fn, const QString& step, const QString& pass);
  // A change that is not a step of the user's: not in the undo history, and the session is as saved as before.
  void quiet(const std::function<void(json&)>& fn);
  // The mouse is down but nothing has changed yet: changes that arrive on their own must not cut the drag to come.
  void hold(bool on) { held_ = on; }
  bool held() const { return held_; }
  void undo();
  void cancel();  // undo that leaves nothing to redo: a drag that was given up
  void redo();
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  QStringList undoNames() const;
  void reset(json project);  // new / open: clears history
  bool dirty() const { return cur_ != saved_; }
  void markSaved();

  static json* track(json& project, const std::string& id);  // also "master"; nullptr if absent
  static const json* track(const json& project, const std::string& id);
  static json* clip(json& project, const std::string& id, json** owner = nullptr);

 signals:
  void changed();
  void dirtyChanged();
  void gestureEnded();
  void amended(const std::function<void(tram::json&)>& fn);  // just before changed()

 private:
  using Snap = std::shared_ptr<const json>;
  struct Step { QString name; Snap snap; QString pass; };
  void set(Snap s);
  Snap cur_, saved_;
  std::vector<Step> undo_, redo_;
  QString mergeKey_;
  bool historic_ = false, held_ = false;
  QString historicStep_;
};
}  // namespace tram
