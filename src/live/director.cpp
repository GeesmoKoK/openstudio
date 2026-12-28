#include "director.h"
#include <algorithm>
#include <cmath>
#include "ui/arrange/ops.h"

namespace tram::live {
static const json kNone;
Director::Director(AppContext* c, QObject* parent) : QObject(parent), ctx_(c) {
  connect(c->doc, &Doc::changed, this, &Director::read);
  timer_.setInterval(25);
  timer_.setTimerType(Qt::PreciseTimer);
  connect(&timer_, &QTimer::timeout, this, &Director::tick);
  wait_.setSingleShot(true);
  connect(&wait_, &QTimer::timeout, this, [this] { if (!playing_) go(position(), true); });
  read();
}
const json& Director::item(int i) const {
  if (i >= 0 && i < int(songs_.size())) for (const json& s : jx::arr(list_, "songs")) if (jx::q(s, "id") == songs_[size_t(i)].id) return s;
  return kNone;
}
bool Director::option(const char* k) const { return jx::b(jx::at(list_, "options"), k, std::string(k) == "autoStop"); }
bool Director::flag(int s, int x, const char* k) const {
  const json& i = item(s);
  return x < 0 ? jx::b(i, k) : jx::b(jx::at(jx::at(i, "sections"), songs_[size_t(s)].sections[size_t(x)].id.toUtf8().constData()), k);
}
double Director::waiting() const { return wait_.isActive() ? wait_.remainingTime() / 1000. : -1; }
double Director::position() const { return target_ >= 0 ? target_ : map_.qn(ctx_->engine->positionSeconds()); }

void Director::read() {
  const json& p = ctx_->doc->p();
  const json &list = jx::at(jx::at(p, "extra"), "setlist"), &regions = jx::arr(p, "regions"), &tempo = jx::at(p, "tempoMap");
  if (list == list_ && regions == seen_ && tempo == tempo_) return;
  list_ = list; seen_ = regions; tempo_ = tempo;
  map_ = TimeMap(p);
  songs_ = songsOf(p);
  if (songs_.empty() && timer_.isActive()) { timer_.stop(); wait_.stop(); queued_.clear(); target_ = -1; song_ = section_ = -1; send({{"op", "setJump"}, {"enabled", false}}); send({{"op", "setStopAt"}}); }
  if (!songs_.empty() && !timer_.isActive()) timer_.start();
  if (int s, x; !queued_.isEmpty() && !find(queued_, &s, &x)) queued_.clear();
  emit listChanged();
  tick();
}
void Director::send(const json& c) {  // only what is new: this is asked many times a second
  std::string& was = jx::s(c, "op") == "setStopAt" ? stop_ : sent_;
  const std::string now = c.dump();
  if (was == now) return;
  was = now;
  ctx_->engine->command(c);
}
bool Director::find(const QString& id, int* s, int* x) const {
  for (int i = 0; i < int(songs_.size()); ++i) {
    *s = i; *x = -1;
    if (songs_[size_t(i)].id == id) return true;
    for (const Part& k : songs_[size_t(i)].sections) { ++*x; if (k.id == id) return true; }
  }
  return false;
}
int Director::next(int s, int by) const { for (int i = s + by; i >= 0 && i < int(songs_.size()); i += by) if (!flag(i, -1, "skip")) return i; return -1; }
double Director::entry(int s) const {
  const Song& k = songs_[size_t(s)];
  double at = k.a;
  for (int i = 0; i < int(k.sections.size()); ++i) if (std::abs(k.sections[size_t(i)].a - at) < 1e-6 && flag(s, i, "skip")) at = k.sections[size_t(i)].b;
  return at < k.b - 1e-6 ? at : k.a;
}

void Director::tick() {
  if (songs_.empty()) return;
  const bool plays = ctx_->engine->playing();
  if (target_ >= 0) if (const double sec = ctx_->engine->positionSeconds(), now = map_.qn(sec); (now >= target_ - .01 && now < target_ + 1) || (plays ? --patience_ < 0 : sec != from_)) target_ = -1;
  const double q = position() + 1e-6;
  int s = -1, x = -1;
  for (int i = 0; i < int(songs_.size()); ++i) if (q >= songs_[size_t(i)].a && q < songs_[size_t(i)].b) s = i;
  if (s >= 0) for (int i = 0; i < int(songs_[size_t(s)].sections.size()); ++i) if (const Part& k = songs_[size_t(s)].sections[size_t(i)]; q >= k.a && q < k.b) x = i;
  const bool ended = playing_ && !plays && target_ < 0 && stopAt_ >= 0 && song_ >= 0 && song_ < int(songs_.size()) && std::abs(q - stopAt_) < .01;
  if (int qs, qx; !queued_.isEmpty() && (s != song_ || x != section_) && find(queued_, &qs, &qx) && s == qs && (qx < 0 || x == qx)) queued_.clear();  // it has come
  const int before = song_;
  const bool news = s != song_ || x != section_ || plays != playing_;
  song_ = s; section_ = x; playing_ = plays;
  if (ended) {  // ready for the next one
    int to = next(before, 1);
    if (int qs, qx; !queued_.isEmpty() && find(queued_, &qs, &qx)) to = qs;
    queued_.clear();
    if (to >= 0) {
      go(entry(to), false);
      const json& i = item(before);
      if (jx::s(i, "atEnd") == "wait") wait_.start(int(std::clamp(jx::d(i, "wait", 5), .1, 600.) * 1000));
      return tick();
    }
  }
  if (plays) wait_.stop();
  plan();
  if (news) emit moved();
}

// The next thing that is not simply playing on, wherever it is: the engine then does it by itself, on the exact sample
void Director::plan() {
  json jump = {{"op", "setJump"}, {"enabled", false}}, stop = {{"op", "setStopAt"}};
  auto to = [&](double at, double there, bool again = false) { if (again || std::abs(at - there) > 1e-6) jump = {{"op", "setJump"}, {"at", map_.sec(at)}, {"to", map_.sec(there)}, {"repeat", again}}; };
  stopAt_ = -1;
  if (song_ >= 0) {
    const Song& k = songs_[size_t(song_)];
    const int n = int(k.sections.size());
    const double q = position() + 1e-6;
    int qs = -1, qx = -1;
    if (!queued_.isEmpty()) find(queued_, &qs, &qx);
    bool done = false;
    double last = k.b;
    if (qs >= 0 && (section_ >= 0 || qs != song_)) {
      const double there = qx < 0 ? entry(qs) : songs_[size_t(qs)].sections[size_t(qx)].a;
      const double at = section_ >= 0 ? k.sections[size_t(section_)].b : k.b;
      to(at, there);
      done = std::abs(at - there) > 1e-6;  // else it is what comes anyway
    }
    for (int i = std::max(0, section_); i < n && !done; ++i) {
      const Part& c = k.sections[size_t(i)];
      if (c.b <= q) continue;
      const bool here = i == section_;
      if (!here && flag(song_, i, "skip")) {
        double end = c.b;
        for (int j = i + 1; j < n && flag(song_, j, "skip") && std::abs(k.sections[size_t(j)].a - end) < 1e-6; ++j) end = k.sections[size_t(j)].b;
        if (end < k.b - 1e-6) { to(c.a, end); done = true; }
        else {  // the song ends there
          last = c.a;
          break;
        }
      } else if (flag(song_, i, "loop") && !(here && qs >= 0)) { to(c.b, c.a, true); done = true; }
    }
    const std::string how = jx::s(item(song_), "atEnd");
    const int after = next(song_, 1);
    const bool on = after >= 0 && (how == "next" || (how != "stop" && how != "wait" && !option("autoStop")));
    if (!done && flag(song_, -1, "loop")) { to(last, entry(song_), true); done = true; }
    if (!done && on) to(last, entry(after));
    if (!done && !on) { stop["seconds"] = map_.sec(last); stopAt_ = last; }
  }
  send(jump);
  send(stop);
}

void Director::go(double q, bool play) {
  wait_.stop();
  target_ = q;
  patience_ = 20;
  from_ = ctx_->engine->positionSeconds();
  sent_.clear(); stop_.clear();
  ctx_->cursorQn = q;
  if (ctx_->engine->playing()) ctx_->engine->command({{"op", "go"}, {"seconds", map_.sec(q)}});
  else ctx_->engine->engine().seekSeconds(map_.sec(q));
  if (play && !ctx_->engine->playing()) { ctx_->engine->flush(); ctx_->engine->engine().play(); }
}
void Director::set(const QString& name, const std::function<void(json&)>& fn) { ctx_->doc->edit(name, [&](json& p) { fn(jx::obj(jx::obj(p, "extra"), "setlist")); }); }

bool Director::command(const json& c) {
  if (songs_.empty()) return false;
  const std::string op = jx::s(c, "op");
  sonora::Engine& e = ctx_->engine->engine();
  const bool plays = ctx_->engine->playing();
  auto start = [&](int s) { queued_.clear(); go(entry(s), plays); };
  if (op == "play" || (op == "toggle" && !plays)) {
    if (plays) return true;
    int s = song_ >= 0 ? song_ : 0;
    if (song_ < 0) { const double q = position(); while (s + 1 < int(songs_.size()) && q > songs_[size_t(s)].a) ++s; if (flag(s, -1, "skip")) if (const int o = next(s, 1); o >= 0) s = o; }
    go(song_ >= 0 ? position() : entry(s), true);
  } else if (op == "pause" || op == "toggle") { wait_.stop(); e.pause(); target_ = -1; }
  else if (op == "stop") { queued_.clear(); wait_.stop(); e.pause(); go(entry(song_ >= 0 ? song_ : 0), false); }
  else if (op == "restart") { if (song_ < 0) return false; start(song_); }
  else if (op == "next") { const int s = next(song_, 1); if (s < 0) return false; start(s); }
  else if (op == "prev") {  // first to the start of this one
    const int s = song_ >= 0 && map_.sec(position()) - map_.sec(entry(song_)) > 2 ? song_ : next(song_ >= 0 ? song_ : int(songs_.size()), -1);
    if (s < 0) return false;
    start(s);
  } else if (op == "nextSection" || op == "prevSection") {
    if (song_ < 0) return false;
    const auto& v = songs_[size_t(song_)].sections;
    const int by = op == "nextSection" ? 1 : -1;
    int from = section_;
    if (int qs, qx; !queued_.isEmpty() && find(queued_, &qs, &qx) && qs == song_ && qx >= 0) from = qx;  // pressed again: one further
    else if (by < 0 && section_ >= 0 && map_.sec(position()) - map_.sec(v[size_t(section_)].a) > 2) ++from;  // first to the start of this one
    int i = from + by;
    while (i >= 0 && i < int(v.size()) && flag(song_, i, "skip")) i += by;
    if (i < 0 || i >= int(v.size())) return false;
    return command({{"op", "go"}, {"id", v[size_t(i)].id.toStdString()}});
  } else if (op == "go") {
    int s, x;
    if (!find(jx::q(c, "id"), &s, &x)) return false;
    const std::string when = jx::s(c, "when", option("queue") ? "end" : "now");
    if (plays && when == "end" && song_ >= 0) queued_ = queued_ == jx::q(c, "id") ? QString() : jx::q(c, "id");  // again: not after all
    else { queued_.clear(); go(x < 0 ? entry(s) : songs_[size_t(s)].sections[size_t(x)].a, plays || jx::b(c, "play", true)); }
  } else if (op == "cue") {
    int s, x;
    if (!find(jx::q(c, "id"), &s, &x)) return false;
    queued_.clear();
    e.pause();
    go(x < 0 ? entry(s) : songs_[size_t(s)].sections[size_t(x)].a, false);
  } else if (op == "cancel") { queued_.clear(); wait_.stop(); }
  else if (op == "loop") {
    if (song_ < 0) return false;
    return command({{"op", "set"}, {"id", (section_ >= 0 ? songs_[size_t(song_)].sections[size_t(section_)].id : songs_[size_t(song_)].id).toStdString()}, {"loop", !flag(song_, section_, "loop")}});
  } else if (op == "set") {
    int s, x;
    if (!find(jx::q(c, "id"), &s, &x)) return false;
    const std::string id = songs_[size_t(s)].id.toStdString(), part = jx::s(c, "id");
    set(tr("Song list"), [&](json& l) {
      for (json& i : jx::arr(l, "songs")) if (jx::s(i, "id") == id) {
        json& o = x < 0 ? i : jx::obj(jx::obj(i, "sections"), part.c_str());
        for (const char* k : {"skip", "loop"}) if (jx::at(c, k).is_boolean()) o[k] = c[k];
        if (x >= 0) continue;
        if (const std::string v = jx::s(c, "atEnd", "-"); v == "" || v == "auto" || v == "next" || v == "stop" || v == "wait") o["atEnd"] = v;
        if (jx::at(c, "wait").is_number()) o["wait"] = std::clamp(jx::d(c, "wait"), 1., 600.);
      }
    });
  } else if (op == "order") {
    set(tr("Order of the songs"), [&](json& l) {
      json out = json::array(), &old = jx::arr(l, "songs");
      for (const json& id : jx::arr(c, "ids")) for (json& i : old) if (i.is_object() && id == jx::at(i, "id")) { out.push_back(std::move(i)); i = nullptr; }
      for (json& i : old) if (i.is_object()) out.push_back(std::move(i));  // what was not named goes last
      old = std::move(out);
    });
  } else if (op == "option") {
    const std::string k = jx::s(c, "key");
    if ((k != "queue" && k != "autoStop") || !jx::at(c, "value").is_boolean()) return false;
    set(tr("Song list"), [&](json& l) { jx::obj(l, "options")[k] = c["value"]; });
  } else return false;
  tick();
  emit moved();
  return true;
}

void Director::addCommands() {
  auto add = [this](const char* id, const QString& title, const json& c) { ctx_->add({QStringLiteral("live.") + id, "Live", title, {}, [this, c] { command(c); }}); };
  add("play", tr("Live: play or pause"), {{"op", "toggle"}});
  add("stop", tr("Live: stop, back to the start of the song"), {{"op", "stop"}});
  add("next", tr("Live: next song"), {{"op", "next"}});
  add("previous", tr("Live: previous song"), {{"op", "prev"}});
  add("nextSection", tr("Live: next section"), {{"op", "nextSection"}});
  add("previousSection", tr("Live: previous section"), {{"op", "prevSection"}});
  add("loop", tr("Live: repeat this section"), {{"op", "loop"}});
  add("cancel", tr("Live: cancel what comes next"), {{"op", "cancel"}});
}
}  // namespace tram::live
