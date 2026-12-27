#include "doc.h"

#include <QUuid>

namespace tram {
namespace { constexpr size_t kMaxUndo = 500; }

std::string newId(const char* prefix) {
  return std::string(prefix) + "_" + QUuid::createUuid().toString(QUuid::Id128).left(16).toStdString();
}

json emptyProject() {
  json p = json::parse(R"({"schemaVersion":1,"name":"Untitled","sampleRate":48000,"bitDepth":24,
    "tempoMap":{"tempi":[{"qn":0.0,"bpm":120.0}],"timeSigs":[{"bar":0,"num":4,"den":4}]},
    "tracks":[],"master":{"id":"master","name":"Main","kind":"MASTER","volume":1.0,
      "output":{"kind":"HARDWARE","hw":{"start":0,"count":2}}},
    "markers":[],"regions":[],"chords":[],"keyEvents":[],"pool":{"sources":[]},"midiPool":[],"extra":{}})");
  p["id"] = newId("prj");
  return p;
}

Doc::Doc(QObject* parent) : QObject(parent), cur_(std::make_shared<const json>(emptyProject())), saved_(cur_) {}

void Doc::set(Snap s) {
  const bool was = dirty();
  cur_ = std::move(s);
  emit changed();
  if (was != dirty()) emit dirtyChanged();
}

void Doc::edit(const QString& name, const std::function<void(json&)>& fn, const QString& mergeKey) {
  json next = *cur_;
  fn(next);
  if (next == *cur_) return;
  if (mergeKey.isEmpty() || mergeKey != mergeKey_ || undo_.empty()) undo_.push_back({name, cur_, {}});
  if (undo_.size() > kMaxUndo) undo_.erase(undo_.begin());
  mergeKey_ = mergeKey;
  redo_.clear();
  historic_ = false;
  set(std::make_shared<const json>(std::move(next)));
}

void Doc::amend(const std::function<void(json&)>& fn, const QString& step, const QString& pass) {
  json next = *cur_;
  fn(next);
  if (next == *cur_) return;
  size_t at = undo_.size();
  while (at > 0 && undo_[at - 1].pass != pass) --at;
  if (at == 0) {  // first change of the pass, or its step was undone
    at = undo_.size() - (mergeKey_.isEmpty() || undo_.empty() ? 0 : 1);
    undo_.insert(undo_.begin() + long(at), {step, at < undo_.size() ? undo_[at].snap : cur_, pass});
    ++at;
  }
  for (; at < undo_.size(); ++at) {
    json older = *undo_[at].snap;
    fn(older);
    undo_[at].snap = std::make_shared<const json>(std::move(older));
  }
  if (undo_.size() > kMaxUndo) undo_.erase(undo_.begin());
  redo_.clear();
  historic_ = false;
  emit amended(fn);
  set(std::make_shared<const json>(std::move(next)));
}

void Doc::quiet(const std::function<void(json&)>& fn) {
  json next = *cur_;
  fn(next);
  if (next == *cur_) return;
  const bool clean = !dirty();
  cur_ = std::make_shared<const json>(std::move(next));
  if (clean) saved_ = cur_;
  emit amended(fn);
  emit changed();
}

void Doc::undo() {
  if (undo_.empty()) return;
  Step s = undo_.back();
  undo_.pop_back();
  redo_.push_back({s.name, cur_, {}});
  mergeKey_.clear();
  historic_ = true;
  historicStep_ = s.name;
  set(s.snap);
}

void Doc::cancel() {
  if (undo_.empty()) return;
  Step s = undo_.back();
  undo_.pop_back();
  redo_.clear();
  mergeKey_.clear();
  historic_ = true;
  historicStep_ = s.name;
  set(s.snap);
}

void Doc::redo() {
  if (redo_.empty()) return;
  Step s = redo_.back();
  redo_.pop_back();
  undo_.push_back({s.name, cur_, {}});
  mergeKey_.clear();
  historic_ = true;
  historicStep_ = s.name;
  set(s.snap);
}

QStringList Doc::undoNames() const {
  QStringList l;
  for (const auto& s : undo_) l << s.name;
  return l;
}

void Doc::reset(json project) {
  undo_.clear();
  redo_.clear();
  mergeKey_.clear();
  historic_ = true;
  historicStep_.clear();
  cur_ = saved_ = std::make_shared<const json>(std::move(project));
  emit changed();
  emit dirtyChanged();
}

void Doc::markSaved() {
  saved_ = cur_;
  mergeKey_.clear();
  emit dirtyChanged();
}

const json* Doc::track(const json& p, const std::string& id) {
  if (id == "master") return p.contains("master") ? &p["master"] : nullptr;
  if (p.contains("tracks"))
    for (const auto& t : p["tracks"]) if (t.value("id", "") == id) return &t;
  return nullptr;
}
json* Doc::track(json& p, const std::string& id) { return const_cast<json*>(track(std::as_const(p), id)); }

json* Doc::clip(json& p, const std::string& id, json** owner) {
  for (auto& t : p["tracks"]) {
    if (!t.contains("clips")) continue;
    for (auto& c : t["clips"]) if (c.value("id", "") == id) { if (owner) *owner = &t; return &c; }
  }
  return nullptr;
}
}  // namespace tram
