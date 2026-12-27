#include "midi_links.h"
#include <QApplication>
#include <QMenu>
#include <QSettings>
#include <map>
#include "arrange/ops.h"
#include "mixer/controls.h"
#include "mixer/mixer_ops.h"
#include "mixer/plugin_editor.h"

namespace tram {
using namespace ui;
namespace {
// Moves one parameter to position n (0..1) of its travel, with the taper its on-screen control has.
void place(json& t, const std::string& target, double n) {
  if (target == "mute") { t["mute"] = n >= .5; return; }
  const size_t a = target.find(':'), b = target.rfind(':');
  if (a == std::string::npos || a == b) {
    double lo, hi, def;
    ops::targetRange(t, target, &lo, &hi, &def);
    t[target] = target == "volume" ? toGain(faderDb(n)) : lo + n * (hi - lo);
    return;
  }
  const std::string id = target.substr(a + 1, b - a - 1), what = target.substr(b + 1);
  if (target.rfind("send:", 0) == 0) {
    if (json* x = mix::send(t, id)) { if (what == "mute") (*x)[what] = n >= .5; else (*x)[what] = what == "level" ? toGain(faderDb(n)) : n * 2 - 1; }
    return;
  }
  json* x = mix::slot(t, id);
  if (!x) return;
  if (what == "bypass") (*x)[what] = n >= .5;
  else if (what == "wet") (*x)[what] = n;
  else for (const Param& p : pluginParams(js(*x, "pluginId"))) {
    if (std::to_string(p.id) != what && s(p.name) != what) continue;
    const bool log = (p.unit == "Hz" || p.unit == "ms") && p.min > 0 && p.max / p.min > 50;
    const double v = log ? p.min * std::pow(p.max / p.min, n) : p.min + n * (p.max - p.min);
    setFxParam(*x, p, p.stepped ? std::round(v) : v);
    return;
  }
}
bool same(const json& l, const std::string& track, const std::string& target) { return js(l, "track") == track && js(l, "target") == target; }
}  // namespace

MidiLinks::MidiLinks(AppContext* ctx) : QObject(ctx), ctx_(ctx) {
  ctx->links = this;
  idle_.setSingleShot(true);
  idle_.setInterval(400);  // a controller never says it was let go
  connect(&idle_, &QTimer::timeout, this, [this] { ++ride_; ctx_->doc->endMerge("midi"); });
  connect(ctx->engine, &EngineBridge::polled, this, &MidiLinks::polled);
  const QVariantMap kept = QSettings().value("midiCommands").toMap();
  for (auto it = kept.begin(); it != kept.end(); ++it) controls_[it.key()] = it.value().toString();
  for (auto [id, target, title] : {std::tuple{"midi.link.volume", "volume", tr("Link track volume to a MIDI control")}, {"midi.link.pan", "pan", tr("Link track pan to a MIDI control")}})
    ctx->add({id, "MIDI", title, {}, [this, target = std::string(target), title] {
      if (ctx_->tracks.isEmpty()) emit message(tr("Select a track first"));
      else learn(ctx_->tracks.begin()->toStdString(), target, target == "volume" ? tr("Volume") : tr("Pan"));
    }});
  ctx->add({"midi.link.cancel", "MIDI", tr("Cancel MIDI linking"), {}, [this] { target_.clear(); emit message(tr("Linking cancelled")); }});
}

void MidiLinks::learn(const std::string& track, const std::string& target, const QString& label) {
  track_ = track; target_ = target; label_ = label;
  emit message(tr("Move a knob or fader on your controller to link it to %1").arg(label));
}

QString MidiLinks::controlOf(const std::string& track, const std::string& target) const {
  for (const json& l : ja(jo(ctx_->doc->p(), "extra"), "midiLinks"))
    if (same(l, track, target)) return tr("CC %1, channel %2").arg(jv(l, "cc", 0)).arg(jv(l, "channel", 0) + 1);
  return {};
}

void MidiLinks::remove(const std::string& track, const std::string& target) {
  ctx_->doc->edit(tr("Remove MIDI link"), [&](json& p) {
    json& a = arr(obj(p, "extra"), "midiLinks");
    a.erase(std::remove_if(a.begin(), a.end(), [&](const json& l) { return same(l, track, target); }), a.end());
  });
}

void MidiLinks::storeControls() {
  QVariantMap m;
  for (auto it = controls_.begin(); it != controls_.end(); ++it) m[it.key()] = it.value();
  QSettings().setValue("midiCommands", m);
  emit controlsChanged();
}
void MidiLinks::learnCommand(const QString& id) {
  command_ = id;
  if (!id.isEmpty()) emit message(tr("Press a button or key on your controller to give it \"%1\"").arg(ctx_->commands.value(id).title));
}
QString MidiLinks::controlOf(const QString& command) const {
  const QStringList k = controls_.key(command).split('.');
  if (k.size() != 3) return {};
  return (k[0] == "cc" ? tr("CC %1, channel %2") : tr("Note %1, channel %2")).arg(k[2]).arg(k[1].toInt() + 1);
}
void MidiLinks::forget(const QString& command) { controls_.removeIf([&](auto it) { return it.value() == command; }); storeControls(); }
void MidiLinks::refreshInputs() {
  inputs.resize(1);
  const json r = ctx_->engine->command({{"op", "midiPorts"}});
  for (const json& x : ja(r, "ports")) if (jv(x, "input", false)) inputs << std::pair{jq(x, "name"), jq(x, "id")};
}
// A button runs its command when it goes down; a knob or fader, when it passes the middle on its way up.
void MidiLinks::buttons(const json& events) {
  for (const json& e : events) {
    const int kind = jv(e, "status", 0) & 0xF0, d1 = jv(e, "d1", 0), d2 = jv(e, "d2", 0);
    const bool cc = kind == 0xB0 && d1 < 120, note = kind == 0x90 || kind == 0x80;
    if (js(e, "type") != "MidiActivity" || js(e, "deviceId") == "keyboard" || !(cc || note)) continue;
    const QString key = QStringLiteral("%1.%2.%3").arg(cc ? "cc" : "note").arg(jv(e, "channel", 0)).arg(d1);
    if (!(cc ? d2 >= 64 : kind == 0x90 && d2 > 0)) { down_.remove(key); continue; }
    if (down_.contains(key)) continue;
    down_.insert(key);
    if (!command_.isEmpty()) {
      const QString id = std::exchange(command_, {});
      controls_.removeIf([&](auto it) { return it.value() == id; });
      controls_[key] = id;
      storeControls();
      emit message(tr("%1 runs \"%2\"").arg(controlOf(id), ctx_->commands.value(id).title));
    } else if (const QString id = controls_.value(key); !id.isEmpty() && !learning() && !QApplication::activeModalWidget())
      QMetaObject::invokeMethod(ctx_, [c = ctx_, id] { c->run(id); }, Qt::QueuedConnection);  // it may open a window
  }
}

void MidiLinks::polled(const json& state) {
  buttons(ja(state, "events"));
  std::map<std::pair<int, int>, int> moved;  // last value of each controller in this poll
  // ponytail: 7-bit controllers at the 30 Hz UI rate; use the engine's own CC map if zipper noise or NRPN matter.
  for (const json& e : ja(state, "events"))
    if (js(e, "type") == "MidiActivity" && (jv(e, "status", 0) & 0xF0) == 0xB0 && jv(e, "d1", 0) < 120) moved[{jv(e, "channel", 0), jv(e, "d1", 0)}] = jv(e, "d2", 0);
  if (moved.empty()) return;
  if (learning()) {
    const auto [channel, cc] = moved.begin()->first;
    ctx_->doc->edit(tr("Link MIDI control"), [&, channel = channel, cc = cc](json& p) {  // one control, one parameter
      json& a = arr(obj(p, "extra"), "midiLinks");
      a.erase(std::remove_if(a.begin(), a.end(), [&](const json& l) { return same(l, track_, target_) || (jv(l, "channel", -1) == channel && jv(l, "cc", -1) == cc); }), a.end());
      a.push_back({{"channel", channel}, {"cc", cc}, {"track", track_}, {"target", target_}});
    });
    emit message(tr("%1 linked to %2").arg(label_, controlOf(track_, target_)));
    target_.clear();
  }
  const json links = ja(jo(ctx_->doc->p(), "extra"), "midiLinks");
  std::vector<std::pair<const json*, int>> hits;
  for (const json& l : links) if (auto it = moved.find({jv(l, "channel", -1), jv(l, "cc", -1)}); it != moved.end()) hits.push_back({&l, it->second});
  if (hits.empty()) return;
  auto set = [&](json& p) { for (auto& [l, v] : hits) if (json* t = Doc::track(p, js(*l, "track"))) place(*t, js(*l, "target"), v / 127.0); };
  if (ctx_->doc->held() || (ctx_->doc->inGesture() && !ctx_->doc->inGesture("midi"))) ctx_->doc->amend(set, tr("MIDI control"), QStringLiteral("midi%1").arg(ride_));  // the mouse is dragging something: leave that gesture alone
  else ctx_->doc->edit(tr("MIDI control"), set, "midi");
  idle_.start();
}

void MidiLinks::addTo(QMenu* m, AppContext* ctx, const std::string& track, const std::string& target, const QString& label) {
  MidiLinks* k = ctx->links;
  if (!k) return;
  QObject::connect(m->addAction(tr("Link %1 to a MIDI control").arg(label)), &QAction::triggered, k, [=] { k->learn(track, target, label); });
  if (const QString c = k->controlOf(track, target); !c.isEmpty()) QObject::connect(m->addAction(tr("Unlink %1 (%2)").arg(label, c)), &QAction::triggered, k, [=] { k->remove(track, target); });
  if (k->learning()) QObject::connect(m->addAction(tr("Cancel MIDI linking")), &QAction::triggered, k, [ctx] { ctx->run("midi.link.cancel"); });
}
}  // namespace tram
