#include "engine_bridge.h"
#include <algorithm>
#include "ui/arrange/ops.h"
#include "ui/arrange/jx.h"

namespace tram {
EngineBridge::EngineBridge(Doc* doc, QObject* parent) : QObject(parent), doc_(doc) {
  engine_.prepare(48000, 512);
  push_.setSingleShot(true);
  push_.setInterval(15);  // coalesces drags
  connect(&push_, &QTimer::timeout, this, &EngineBridge::flush);
  connect(doc_, &Doc::changed, this, [this] { push_.start(); });
  connect(&poll_, &QTimer::timeout, this, [this] {
    json s = json::parse(engine_.pollEvents(), nullptr, false);
    if (!s.is_discarded()) emit polled(s);
  });
  letGo_.setSingleShot(true);
  letGo_.setInterval(120);  // long enough for the audio thread to see a single click
  connect(&letGo_, &QTimer::timeout, this, &EngineBridge::letGo);
  connect(doc_, &Doc::gestureEnded, this, [this] { if (!held_.empty()) letGo_.start(); });
  poll_.start(33);
  flush();
}

json EngineBridge::command(const json& c) {
  json r = json::parse(engine_.command(c.dump()), nullptr, false);
  if (r.is_discarded()) r = {{"ok", false}, {"error", "invalid engine reply"}};
  if (!r.value("ok", false)) emit error(QString::fromStdString(r.value("error", "unknown engine error")));
  return r;
}

void EngineBridge::flush() {
  push_.stop();
  const json& p = doc_->p();
  if (p == sent_) return;
  auto heard = [](json j) { if (j.is_object() && j.contains("extra") && j["extra"].is_object()) j["extra"].erase("setlist"); return j; };
  if (sent_.is_object() && jx::at(jx::at(p, "extra"), "setlist") != jx::at(jx::at(sent_, "extra"), "setlist") && heard(p) == heard(sent_)) { sent_ = p; return; }  // the order of the songs is none of the engine's business
  // ponytail: whole-project reload per edit; send updateTrack/updateClip ops if large sessions lag.
  std::string err;
  if (!engine_.loadProjectJson((ops::hasParts(p) ? ops::flattened(p) : p).dump(), &err)) { emit error(QString::fromStdString(err)); return; }
  // Whatever control moved it, a changed parameter is what the user is riding: touch, latch and write record it.
  if (engine_.isPlaying() && !doc_->historic()) {
    for (auto& h : handled(sent_, p)) {
      if (std::find(held_.begin(), held_.end(), h) != held_.end()) continue;
      command({{"op", "touch"}, {"trackId", h.first}, {"target", h.second}});
      held_.push_back(h);
    }
    if (!held_.empty()) { if (doc_->inGesture()) letGo_.stop(); else letGo_.start(); }
  }
  sent_ = p;
}

void EngineBridge::letGo() {
  for (auto& [t, target] : held_) engine_.command(json{{"op", "touch"}, {"trackId", t}, {"target", target}, {"touching", false}}.dump());  // the track may be gone by now
  held_.clear();
}

std::vector<std::pair<std::string, std::string>> EngineBridge::handled(const json& a, const json& b) {
  std::vector<std::pair<std::string, std::string>> out;
  static const json none;
  auto at = [](const json& o, const char* k) -> const json& { if (!o.is_object()) return none; auto i = o.find(k); return i == o.end() ? none : *i; };
  auto id = [&](const json& o) { const json& i = at(o, "id"); return i.is_string() ? i.get<std::string>() : std::string(); };
  auto twin = [&](const json& list, const std::string& key) -> const json& { if (list.is_array()) for (const json& x : list) if (id(x) == key) return x; return none; };
  auto track = [&](const json& t0, const json& t1, const std::string& tid) {
    const json& m = at(t1, "automationMode");
    if (t0 == t1 || !t0.is_object() || !(m == "TOUCH" || m == "LATCH" || m == "WRITE")) return;
    for (const char* k : {"volume", "pan", "panR", "width", "trim", "mute"}) if (at(t0, k) != at(t1, k)) out.push_back({tid, k});
    if (at(t1, "sends").is_array()) for (const json& s : at(t1, "sends")) if (const json& o = twin(at(t0, "sends"), id(s)); o.is_object())
      for (const char* k : {"level", "pan", "mute"}) if (at(o, k) != at(s, k)) out.push_back({tid, "send:" + id(s) + ":" + k});
    const json& chain = at(at(t1, "fx"), "slots");
    if (chain.is_array()) for (const json& s : chain) {
      const json& o = twin(at(at(t0, "fx"), "slots"), id(s));
      if (!o.is_object() || at(o, "pluginId") != at(s, "pluginId")) continue;
      for (const char* k : {"bypass", "wet"}) if (at(o, k) != at(s, k)) out.push_back({tid, "fx:" + id(s) + ":" + k});
      if (at(s, "params").is_object()) for (auto& [k, v] : at(s, "params").items()) if (at(at(o, "params"), k.c_str()) != v) out.push_back({tid, "fx:" + id(s) + ":" + k});
    }
  };
  if (at(b, "tracks").is_array()) for (const json& t : at(b, "tracks")) track(twin(at(a, "tracks"), id(t)), t, id(t));
  track(at(a, "master"), at(b, "master"), "master");
  return out;
}
}  // namespace tram
