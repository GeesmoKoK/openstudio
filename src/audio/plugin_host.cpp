#include "plugin_host.h"
#include <QByteArray>
#include <QWidget>
#include "plugin_scanner.h"

namespace tram {
namespace {
// Calls fn(trackId, slot) for every VST3 slot of the project.
template <class J, class F> void eachSlot(J& p, F fn) {
  auto track = [&](J& t, const std::string& id) {
    if (!t.is_object() || !t.contains("fx") || !t["fx"].contains("slots")) return;
    for (auto& s : t["fx"]["slots"]) if (s.value("pluginId", "").rfind("vst3:", 0) == 0) fn(id, s);
  };
  if (p.contains("tracks")) for (auto& t : p["tracks"]) track(t, t.value("id", ""));
  if (p.contains("master")) track(p["master"], p["master"].value("id", "master"));
}
QString keyOf(const std::string& t, const std::string& f) { return QString::fromStdString(t + "/" + f); }
}  // namespace

PluginHost::PluginHost(AppContext* ctx, QObject* parent) : QObject(parent), ctx_(ctx) {
  connect(ctx_, &AppContext::openPlugin, this, &PluginHost::openEditor);
  connect(&PluginScanner::instance(), &PluginScanner::finished, this, &PluginHost::retryMissing);
  connect(&tick_, &QTimer::timeout, this, &PluginHost::tick);
  tick_.start(200);
}

std::shared_ptr<Vst3Processor> PluginHost::live(const std::string& t, const std::string& f) const {
  return std::dynamic_pointer_cast<Vst3Processor>(ctx_->engine->engine().processor(t, f));
}

bool PluginHost::openEditor(const QString& trackId, const QString& fxId) {
  const QString key = trackId + "/" + fxId;
  if (auto e = open_.value(key)) { e->raise(); return true; }
  ctx_->engine->flush();  // the slot may have been inserted a moment ago
  auto p = live(trackId.toStdString(), fxId.toStdString());
  if (!p) return false;
  const json* t = Doc::track(ctx_->doc->p(), trackId.toStdString());
  const QString name = p->plugin() ? QString::fromStdString(p->plugin()->info().name) : QString();
  QString why;
  auto* e = PluginEditor::open(p, name + (t ? " - " + QString::fromStdString(t->value("name", "")) : QString()), nullptr, &why);
  if (!e) { emit problem(why); return false; }
  open_[key] = e;
  connect(e, &PluginEditor::closed, this, [this, key, e] { if (open_.value(key) == e) open_.remove(key); });
  return true;
}

void PluginHost::capture(const QString& key) {
  std::vector<std::tuple<std::string, std::string, std::string>> states;
  eachSlot(ctx_->doc->p(), [&](const std::string& t, const json& s) {
    const std::string f = s.value("id", "");
    if (!key.isEmpty() && keyOf(t, f) != key) return;
    auto p = live(t, f);
    if (!p || !p->ownsState()) return;  // missing or refused: the project already has all there is, params included
    std::vector<uint8_t> b(p->saveState(nullptr, 0));
    b.resize(std::min(b.size(), p->saveState(b.data(), b.size())));
    if (b.empty()) return;
    states.emplace_back(t, f, QByteArray::fromRawData((const char*)b.data(), (qsizetype)b.size()).toBase64().toStdString());
  });
  // The running instance is already in this state: say so before the project changes, or the engine would reload it.
  for (auto& [t, f, b] : states) ctx_->engine->engine().noteFxState(t, f, b);
  ctx_->doc->edit("Plug-in settings", [&](json& p) {
    eachSlot(p, [&](const std::string& t, json& s) {
      for (auto& [st, sf, b] : states)
        if (st == t && sf == s.value("id", "")) { s["stateBase64"] = b; s.erase("params"); }  // the state holds every parameter
    });
  }, key.isEmpty() ? QString() : "plugin:" + key);
  ctx_->engine->flush();
}

void PluginHost::retryMissing() {
  bool any = false;
  eachSlot(ctx_->doc->p(), [&](const std::string& t, const json& s) {
    const std::string f = s.value("id", "");
    auto p = live(t, f);
    if (!p || p->plugin() || !PluginScanner::instance().find(s.value("pluginId", "").substr(5))) return;
    ctx_->engine->engine().noteFxState(t, f, "reload");  // differs from the project's: the next rebuild makes a new instance
    any = true;
  });
  if (any) ctx_->engine->command({{"op", "patch"}, {"patch", json::object()}});
}

void PluginHost::captureAll() {
  ctx_->engine->flush();
  edited_.clear();
  capture({});
}

void PluginHost::tick() {
  bool rebuild = false;
  QSet<QString> now, slots_;
  QStringList reopen;
  eachSlot(ctx_->doc->p(), [&](const std::string& t, const json& s) {
    const std::string f = s.value("id", "");
    const QString key = keyOf(t, f);
    slots_ << key;
    auto p = live(t, f);
    if (!p) return;
    if (p->takeEdited()) now << key;
    rebuild |= p->serviceRestart();
    const QString err = QString::fromStdString(p->error());
    if (reported_.value(key) != err) { reported_[key] = err; if (!err.isEmpty()) emit problem(err); }
    // Undo or a new sample rate replaced the instance: follow it.
    if (auto e = open_.value(key); e && e->processor() != p.get()) reopen << key;
  });
  for (const auto& k : open_.keys()) {
    auto e = open_[k];
    if (e && (!slots_.contains(k) || reopen.contains(k))) e->close();
  }
  for (const auto& k : reopen) openEditor(k.section('/', 0, 0), k.section('/', 1));
  if (rebuild) ctx_->engine->command({{"op", "patch"}, {"patch", json::object()}});  // new latency -> new delay compensation
  for (const auto& k : edited_) if (!now.contains(k) && slots_.contains(k)) capture(k);
  edited_ = now;
}
}  // namespace tram
