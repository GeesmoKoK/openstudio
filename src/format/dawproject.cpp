// DAWproject 1.0: a ZIP with project.xml, metadata.xml, audio files and plug-in states.
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include "common.h"
#include "interchange.h"
#include "ui/arrange/ops.h"

namespace tram {
using namespace fmt;
namespace {
json parseColor(const QString& s) {
  bool ok = false;
  const quint32 v = s.mid(1).toUInt(&ok, 16);
  if (!s.startsWith('#') || !ok) return nullptr;
  return s.size() == 7 ? json(qint32(v | 0xFF000000u)) : s.size() == 9 ? json(qint32(v >> 8 | v << 24)) : json(nullptr);  // #rrggbb, #rrggbbaa
}

struct In {
  const Zip& z;
  QString base, mediaDir;
  json p;
  Warnings warn;
  Tempo tempo{json()};
  std::map<QString, Xml*> ids;
  std::map<QString, std::string> channelTrack, trackIds;  // XML id -> track id
  struct Param { std::string track, target; Xml* el; };
  std::map<QString, Param> params;
  std::map<QString, std::string> sources;
  int serial = 0;

  std::string next(const char* pre) { return std::string(pre) + "_" + std::to_string(++serial); }
  json* track(const std::string& id) { if (p["master"]["id"] == id) return &p["master"]; for (auto& t : p["tracks"]) if (t["id"] == id) return &t; return nullptr; }
  double beat(const QString& unit, double x, double origin = 0) { return unit == "seconds" ? tempo.qn(tempo.sec(origin) + x) - origin : x; }

  // Value of a parameter in model units.
  static double value(const Xml& e, double v, const std::string& target, QString unit = {}) {
    if (unit.isEmpty()) unit = e.at("unit", "linear");
    if (target == "pan" || target.ends_with(":pan")) {
      const double lo = e.num("min", unit == "normalized" ? 0 : -1), hi = e.num("max", 1);
      return std::clamp(hi > lo ? (v - lo) / (hi - lo) * 2 - 1 : 0.0, -1.0, 1.0);
    }
    if (target == "mute" || target.ends_with(":mute")) return v >= 0.5;
    return std::max(0.0, unit == "decibel" ? std::pow(10, std::min(v, 60.0) / 20) : v);
  }
  void param(Xml* e, const std::string& track, const std::string& target) { if (e && e->has("id")) params[e->at("id")] = {track, target, e}; }

  json device(Xml& d, const std::string& tid) {
    const QString tag = d.tag, id = d.at("deviceID"), name = d.at("deviceName");
    json f{{"id", next("fx")}, {"name", d.at("name", name).toStdString()}, {"position", "PRE_FADER"}};
    if (Xml* e = d.child("Enabled")) { if (e->at("value") == u"false") f["enabled"] = false; }
    QByteArray state;
    if (Xml* s = d.child("State")) {
      if (const QByteArray* b = z.find(s->at("path"))) state = *b; else warn.add("Saved settings of \"" + name + "\" are missing from the archive");
    }
    QString hex = id;
    hex.remove(QRegularExpression("[{}-]"));
    if (tag == "Vst3Plugin" && hex.size() == 32) {
      f["format"] = "VST3";
      if (state.startsWith("VST3") && state.size() >= 48) hex = QString::fromLatin1(state.mid(8, 32));
      f["pluginId"] = "vst3:" + hex.toUpper().toStdString();
      if (!state.isEmpty()) f["stateBase64"] = state.toBase64().toStdString();
    } else {
      const bool clap = tag == "ClapPlugin";
      f["format"] = clap ? "CLAP" : tag == "Vst2Plugin" ? "VST2" : tag == "AuPlugin" ? "AU" : "OTHER";
      f["pluginId"] = ((clap ? QString("clap:") : tag.toLower() + ':') + (id.isEmpty() ? name : id)).toStdString();
      if (!state.isEmpty()) f["extra"]["dawproject"]["stateBase64"] = state.toBase64().toStdString();
      warn.add(QString("\"%1\" (%2) cannot run here; kept as a placeholder").arg(name.isEmpty() ? tag : name, tag));
    }
    if (Xml* ps = d.child("Parameters")) for (auto& x : ps->kids) if (x.has("parameterID") && x.has("value")) {
      f["params"][x.at("parameterID").toStdString()] = x.at("value") == u"true" ? 1.0 : x.num("value");
      param(&x, tid, "fx:" + f["id"].get<std::string>() + ":" + x.at("parameterID").toStdString());
    }
    return f;
  }

  void channel(Xml& c, json& t) {
    const std::string tid = t["id"];
    if (Xml* v = c.child("Volume")) { t["volume"] = value(*v, v->num("value", 1), "volume"); param(v, tid, "volume"); }
    if (Xml* v = c.child("Pan")) { t["pan"] = value(*v, v->num("value", 0.5), "pan"); param(v, tid, "pan"); }
    if (Xml* v = c.child("Mute")) { if (v->at("value") == u"true") t["mute"] = true; param(v, tid, "mute"); }
    if (c.at("solo") == u"true") t["solo"] = true;
    if (Xml* d = c.child("Devices")) for (auto& x : d->kids) t["fx"]["slots"].push_back(device(x, tid));
  }

  void tracks(Xml& parent, const std::string& parentId) {
    for (auto& e : parent.kids) {
      if (e.tag != "Track" && (e.tag != "Channel" || parent.tag == "Track")) continue;  // bare channels exist only at the top
      Xml* c = e.tag == "Channel" ? &e : e.child("Channel");
      const QString content = e.at("contentType"), role = c ? c->at("role") : QString();
      const bool nested = e.child("Track") || content.contains("tracks");
      if (role == "master") {
        channelTrack[c->at("id")] = "master";
        trackIds[e.at("id")] = "master";
        p["master"]["name"] = e.at("name", "Master").toStdString();
        channel(*c, p["master"]);
        continue;
      }
      json t{{"id", next("trk")}, {"name", e.at("name", "Track").toStdString()}, {"clips", json::array()}};
      t["kind"] = nested ? "FOLDER" : role == "effect" ? "AUX" : role == "submix" ? "BUS" : role == "vca" ? "VCA" : content.contains("notes") ? "INSTRUMENT" : "AUDIO";
      if (json col = parseColor(e.at("color")); !col.is_null()) t["color"] = col;
      if (!parentId.empty()) t["parentId"] = parentId;
      const std::string id = t["id"];
      trackIds[e.at("id")] = id;
      if (c) { channelTrack[c->at("id")] = id; channel(*c, t); }
      p["tracks"].push_back(t);
      tracks(e, id);
    }
  }
  void routing(Xml& parent) {
    parent.walk([&](Xml& c) {
      if (c.tag != "Channel") return;
      const std::string id = channelTrack[c.at("id")];
      json* t = track(id);
      if (!t || id == "master") return;
      const auto dest = channelTrack.find(c.at("destination"));
      if (dest != channelTrack.end() && !dest->second.empty()) {
        if (dest->second == jstr(*t, "parentId")) (*t)["output"] = {{"kind", "PARENT"}};
        else if (dest->second == "master") (*t)["output"] = {{"kind", "MASTER"}};
        else if (dest->second != id) (*t)["output"] = {{"kind", "TRACK"}, {"targetTrackId", dest->second}};
      } else if (c.has("destination")) warn.add("Output of a track not found; routed to the master");
      if (Xml* s = c.child("Sends")) for (auto& x : s->kids) {
        const auto to = channelTrack.find(x.at("destination"));
        if (to == channelTrack.end()) { warn.add("Send without a destination ignored"); continue; }
        Xml *v = x.child("Volume"), *pn = x.child("Pan"), *en = x.child("Enable");
        json o{{"id", next("snd")}, {"targetTrackId", to->second}, {"point", x.at("type") == u"pre" ? "PRE_FADER" : "POST_FADER"}, {"level", v ? value(*v, v->num("value", 1), "level") : 1.0}};
        if (pn) o["pan"] = value(*pn, pn->num("value", 0.5), "pan");
        if (en && en->at("value") == u"false") o["mute"] = true;
        if (to->second == id) { if (o["level"] == 0.0) continue; warn.add("A send of a channel to itself was muted"); o["mute"] = true; }  // Bitwig writes a silent one for every effect track
        const std::string sid = o["id"];
        param(v, id, "send:" + sid + ":level");
        param(pn, id, "send:" + sid + ":pan");
        (*t)["sends"].push_back(o);
      }
    });
  }

  std::string source(Xml& a) {
    Xml* f = a.child("File");
    const QString path = f ? f->at("path") : QString();
    if (path.isEmpty()) return "";
    if (const auto it = sources.find(path); it != sources.end()) return it->second;
    QString file;
    bool missing = false;
    if (f->at("external") == u"true") {
      file = QDir::isAbsolutePath(path) ? path : QDir::cleanPath(base + '/' + path);
      missing = !QFileInfo(file).isFile();
    } else if (const QByteArray* d = z.find(path)) {
      if (mediaDir.isEmpty()) throw FormatError("the project contains audio; a folder to unpack it is needed");
      if (!QDir().mkpath(mediaDir)) throw FormatError("cannot create " + mediaDir.toStdString());
      const QString name = safeName(path.section('/', -1), "audio.wav"), stem = name.section('.', 0, -2), ext = name.section('.', -1);
      for (int i = 1;; ++i) {
        file = mediaDir + '/' + (i == 1 ? name : QString("%1 (%2).%3").arg(stem).arg(i).arg(ext));
        if (!QFileInfo::exists(file)) { writeFileAtomic(file, *d); break; }
        if (QFileInfo(file).size() == d->size() && readFile(file) == *d) break;
      }
    } else { file = path; missing = true; }
    if (missing) warn.add("Audio file not found: " + path);
    const double sr = a.num("sampleRate");
    json s{{"id", next("src")}, {"name", path.section('/', -1).toStdString()}, {"path", file.toStdString()}, {"originalPath", path.toStdString()}, {"sampleRate", int(sr)}, {"channels", int(a.num("channels"))},
           {"lengthFrames", qint64(std::round(a.num("duration") * sr))}};
    if (missing) s["extra"]["missing"] = true;
    p["pool"]["sources"].push_back(s);
    return sources[path] = s["id"];
  }

  static void content(Xml& x, std::vector<Xml*>& out) { if (x.tag == "Lanes") for (auto& k : x.kids) content(k, out); else out.push_back(&x); }

  // at/len: place on the timeline in beats. from: where in the clip's content it starts, in units of the content.
  void clip(Xml& c, json& t, const QString& unit, double at, double len, const json& outer, int depth) {
    if (depth > 16 || len <= 0) return;
    const QString cu = c.at("contentTimeUnit", unit);
    std::vector<Xml*> items;
    for (auto& k : c.kids) content(k, items);
    if (c.has("reference")) if (const auto it = ids.find(c.at("reference")); it != ids.end()) {
      if (it->second->tag == "Clip") for (auto& k : it->second->kids) content(k, items); else content(*it->second, items);
    }
    const double from = c.num("playStart");
    json shell = outer;
    shell["name"] = c.at("name", QString::fromStdString(jstr(outer, "name"))).toStdString();
    if (json col = parseColor(c.at("color")); !col.is_null()) shell["color"] = col;
    if (c.at("enable") == u"false") shell["mute"] = true;
    const QString fu = c.at("fadeTimeUnit", unit);
    const double s0 = tempo.sec(at), s1 = tempo.sec(at + len);
    if (const double f = c.num("fadeInTime"); f > 0) shell["fadeIn"] = {{"length", fu == "seconds" ? f : tempo.sec(at + f) - s0}};
    if (const double f = c.num("fadeOutTime"); f > 0) shell["fadeOut"] = {{"length", fu == "seconds" ? f : s1 - tempo.sec(at + len - f)}};
    const double ls = c.num("loopStart"), le = c.num("loopEnd");
    const bool loop = c.has("loopEnd") && le > ls && beat(cu, le - from, at) < len - 1e-6;
    json midi;
    for (Xml* x : items) {
      if (x->tag == "Clips") {
        const QString iu = x->at("timeUnit", cu);
        // a looped container is written out as repeated clips
        const double period = le - ls;
        const int passes = loop ? int(std::min(10000.0, std::ceil((from + len - ls) / period))) : 1;
        for (int k = 0; k < passes; ++k) for (auto& in : x->kids) if (in.tag == "Clip") {
          double a = in.num("time"), z2 = a + in.num("duration", 1e9);
          if (loop) { z2 = std::min(z2, le); if (k) a = std::max(a, ls); }
          const double skip = (k && in.num("time") < ls) ? ls - in.num("time") : 0;
          double b0 = at + beat(iu, a - from + k * period, at), b1 = at + beat(iu, z2 - from + k * period, at);
          const double cut = std::max(0.0, at - b0);
          b0 = std::max(b0, at);
          b1 = std::min(b1, at + len);
          if (b1 - b0 <= 1e-9) continue;
          if (cut > 1e-9 || skip > 0) {  // start inside the inner clip: move its play start, in its own content units
            Xml moved = in;
            const double d = cut + skip;
            moved.set("playStart", in.num("playStart") + (in.at("contentTimeUnit", iu) == u"seconds" ? tempo.sec(b0) - tempo.sec(b0 - d) : d));
            moved.drop("fadeInTime");
            clip(moved, t, iu, b0, b1 - b0, shell, depth + 1);
          } else clip(in, t, iu, b0, b1 - b0, shell, depth + 1);
        }
        continue;
      }
      if (x->tag == "Audio" || x->tag == "Warps") {
        Xml* a = x;
        json take{{"id", next("tke")}};
        const double span = s1 - s0;
        if (x->tag == "Warps") {
          a = nullptr;
          x->walk([&](Xml& k) { if (!a && k.tag == "Audio") a = &k; });
          std::vector<std::pair<double, double>> w;
          for (auto& k : x->kids) if (k.tag == "Warp") w.push_back({k.num("time"), k.num("contentTime")});
          std::sort(w.begin(), w.end());
          const QString wu = x->at("timeUnit", cu);
          if (x->at("contentTimeUnit", "seconds") != u"seconds") warn.add("Audio warped in beats read as seconds");
          auto src = [&](double q) {
            if (w.size() < 2) return q;
            size_t i = 1;
            while (i + 1 < w.size() && w[i].first < q) ++i;
            const auto& [t0, c0] = w[i - 1];
            const auto& [t1, c1] = w[i];
            return t1 > t0 ? c0 + (q - t0) * (c1 - c0) / (t1 - t0) : c0;
          };
          auto inner = [&](double x0) { return tempo.sec(at + beat(wu, x0 - from, at)) - s0; };  // warp time -> seconds from the clip start
          take["startOffset"] = src(from);
          const double endW = wu == "seconds" ? from + span : from + len, rate = span > 0 ? (src(endW) - src(from)) / span : 1;
          if (rate > 0 && std::abs(rate - 1) > 1e-6) take["playRate"] = rate;
          if (rate <= 0) warn.add("Reversed or frozen audio read as plain audio");
          for (const auto& [q, s] : w) if (q > from && q < endW && std::abs(s - src(from) - rate * inner(q)) > 1e-3) { warn.add("Audio with several warp markers is stretched evenly over the clip"); break; }
        } else take["startOffset"] = cu == "seconds" ? from : tempo.sec(at + from) - s0;
        if (!a) { warn.add("Audio clip without a file"); continue; }
        const std::string id = source(*a);
        if (a->at("algorithm") == u"repitch") take["preservePitch"] = false;
        take["source"] = id.empty() ? json{{"kind", "EMPTY"}} : json{{"kind", "AUDIO"}, {"mediaId", id}};
        json o = shell;
        o["id"] = next("clp");
        o["position"] = at; o["length"] = len; o["timeBase"] = "BEATS";
        if (loop) { o["loopSource"] = true; if (ls > 0) warn.add("The loop of an audio clip was read as a loop of the whole file"); }
        o["takes"] = json::array({take});
        t["clips"].push_back(o);
        continue;
      }
      if (x->tag == "Notes" || x->tag == "Points") {
        if (midi.is_null()) midi = {{"id", next("mid")}, {"name", shell["name"]}, {"notes", json::array()}, {"events", json::array()}};
        const QString nu = x->at("timeUnit", cu);
        if (x->tag == "Notes") for (auto& n : x->kids) {
          midi["notes"].push_back({{"id", next("nt")}, {"pitch", int(std::clamp(n.num("key", 60), 0.0, 127.0))}, {"velocity", int(std::clamp(std::round(n.num("vel", 0.8) * 127), 1.0, 127.0))},
            {"startQn", beat(nu, n.num("time"), at)}, {"lengthQn", std::max(1e-3, beat(nu, n.num("duration", 0.25), at))}, {"channel", int(n.num("channel")) & 15}, {"releaseVelocity", int(std::clamp(std::round(n.num("rel", 0.5) * 127), 0.0, 127.0))}});
          if (!n.kids.empty()) warn.add("Per-note expression was not imported");
        } else {
          Xml* tg = x->child("Target");
          const QString ex = tg ? tg->at("expression") : QString();
          const char* kind = ex == "channelController" ? "CC" : ex == "pitchBend" ? "PITCH_BEND" : ex == "channelPressure" ? "CHANNEL_PRESSURE" : ex == "programChange" ? "PROGRAM" : nullptr;
          if (!kind) { warn.add("Clip automation of \"" + ex + "\" was not imported"); continue; }
          const bool norm = x->at("unit") != u"linear" || ex != "pitchBend";
          for (auto& pt : x->kids) if (pt.tag.endsWith("Point")) {
            const double v = pt.num("value");
            const int iv = ex == "pitchBend" ? int(std::clamp(std::round(norm ? (v - 0.5) * 16384 : v * 8192), -8192.0, 8191.0)) : int(std::clamp(pt.tag == "IntegerPoint" ? v : std::round(v * 127), 0.0, 127.0));
            midi["events"].push_back({{"id", next("ev")}, {"kind", kind}, {"positionQn", beat(nu, pt.num("time"), at)}, {"channel", int(tg->num("channel")) & 15}, {"data1", int(tg->num("controller")) & 127}, {"value", iv},
              {"shape", pt.at("interpolation") == u"linear" ? "LINEAR" : "SQUARE"}});
          }
        }
        continue;
      }
      warn.add("Clip content \"" + x->tag + "\" was not imported");
    }
    if (!midi.is_null()) {
      json o = shell;
      o["id"] = next("clp");
      o["position"] = at; o["length"] = len; o["timeBase"] = "BEATS";
      const double off = beat(cu, from, at);
      midi["lengthQn"] = loop ? beat(cu, le, at) : off + len;
      if (loop) { o["loopSource"] = true; if (ls > 0) warn.add("A MIDI loop that does not begin at the clip's origin was read as a loop from the origin"); }
      json take{{"id", next("tke")}, {"source", {{"kind", "MIDI"}, {"midi", midi}}}};
      if (off) take["startOffset"] = off;
      o["takes"] = json::array({take});
      t["clips"].push_back(o);
    }
  }

  void lanes(Xml& l, std::string tid, QString unit) {
    unit = l.at("timeUnit", unit);
    if (const auto it = trackIds.find(l.at("track")); l.has("track") && it != trackIds.end()) tid = it->second;
    if (l.tag == "Lanes") { for (auto& k : l.kids) lanes(k, tid, unit); return; }
    if (l.tag == "Clips") {
      json* t = tid.empty() ? nullptr : track(tid);
      if (!t) { if (!l.kids.empty()) warn.add("Clips without a track ignored"); return; }
      for (auto& c : l.kids) if (c.tag == "Clip") {
        const double at = beat(unit, c.num("time"));
        clip(c, *t, unit, at, c.has("duration") ? beat(unit, c.num("duration"), at) : 4, json::object(), 0);
      }
      return;
    }
    if (l.tag == "Points") {
      Xml* tg = l.child("Target");
      const auto it = tg ? params.find(tg->at("parameter")) : params.end();
      if (it == params.end()) { warn.add("Automation of an unknown parameter ignored"); return; }
      const Param& pr = it->second;
      json* t = track(pr.track);
      if (!t) return;
      json a{{"id", next("aut")}, {"target", pr.target}, {"timeBase", "BEATS"}, {"points", json::array()}};
      if (pr.target == "pan") a["min"] = -1.0;
      if (pr.target == "volume") a["max"] = value(*pr.el, pr.el->num("max", 2), "volume");
      const bool device = pr.target.starts_with("fx:");
      for (auto& pt : l.kids) if (pt.tag.endsWith("Point")) {
        const double v = pt.at("value") == u"true" ? 1 : pt.num("value");
        a["points"].push_back({{"time", beat(unit, pt.num("time"))}, {"value", device ? v : value(*pr.el, v, pr.target, l.at("unit"))}, {"shape", pt.at("interpolation") == u"linear" ? "LINEAR" : "SQUARE"}});
      }
      if (!a["points"].empty()) (*t)["automation"].push_back(a);
      return;
    }
    if (l.tag != "ClipSlot") warn.add("Timeline element \"" + l.tag + "\" was not imported");
  }

  void run(Xml& root) {
    root.walk([&](Xml& x) { if (x.has("id")) ids[x.at("id")] = &x; });
    Xml *tr = root.child("Transport"), *arr = root.child("Arrangement"), *st = root.child("Structure");
    Xml *tp = tr ? tr->child("Tempo") : nullptr, *ts = tr ? tr->child("TimeSignature") : nullptr;
    json tempi = json::array({{{"qn", 0.0}, {"bpm", tp ? std::clamp(tp->num("value", 120), 1.0, 10000.0) : 120.0}, {"shape", "STEP"}}});
    const QString unit = arr && arr->child("Lanes") ? arr->child("Lanes")->at("timeUnit", "beats") : "beats";
    if (Xml* ta = arr ? arr->child("TempoAutomation") : nullptr) {
      double lastT = 0, lastQ = 0, lastB = tempi[0]["bpm"];
      const bool secs = ta->at("timeUnit", unit) == u"seconds";
      bool first = true;
      for (auto& pt : ta->kids) if (pt.tag == "RealPoint") {
        const double bpm = std::clamp(pt.num("value", 120), 1.0, 10000.0), x = pt.num("time");
        const double q = secs ? lastQ + (x - lastT) * (tempi.back()["shape"] == "LINEAR" ? (lastB + bpm) / 2 : lastB) / 60 : x;
        if (first && q <= 0) tempi.clear();
        first = false;
        tempi.push_back({{"qn", q}, {"bpm", bpm}, {"shape", pt.at("interpolation") == u"linear" ? "LINEAR" : "STEP"}});
        lastT = x; lastQ = q; lastB = bpm;
      }
    }
    std::vector<std::tuple<double, int, int>> sigs{{0, ts ? int(ts->num("numerator", 4)) : 4, ts ? int(ts->num("denominator", 4)) : 4}};
    p["tempoMap"] = {{"tempi", tempi}, {"timeSigs", barSigs(sigs, nullptr)}};
    tempo = Tempo(p);
    if (Xml* sa = arr ? arr->child("TimeSignatureAutomation") : nullptr) {
      bool moved = false;
      for (auto& pt : sa->kids) if (pt.tag == "TimeSignaturePoint") sigs.push_back({beat(sa->at("timeUnit", unit), pt.num("time")), int(pt.num("numerator", 4)), int(pt.num("denominator", 4))});
      p["tempoMap"]["timeSigs"] = barSigs(sigs, &moved);
      if (moved) warn.add("A time signature change inside a bar was moved to a bar line");
      tempo = Tempo(p);
    }
    if (st) { tracks(*st, ""); routing(*st); }
    if (arr) {
      if (Xml* l = arr->child("Lanes")) lanes(*l, "", unit);
      if (Xml* m = arr->child("Markers")) for (auto& k : m->kids) {
        json o{{"id", next("mrk")}, {"name", k.at("name").toStdString()}, {"position", beat(m->at("timeUnit", unit), k.num("time"))}, {"timeBase", "BEATS"}};
        if (json col = parseColor(k.at("color")); !col.is_null()) o["color"] = col;
        p["markers"].push_back(o);
      }
    }
    bool slots_ = false;
    if (Xml* s = root.child("Scenes")) s->walk([&](Xml& x) { slots_ |= x.tag == "Clip"; });
    if (slots_) warn.add("Clip launcher scenes were not imported");
  }
};

QString colorText(const json& o) { return o.contains("color") && o["color"].is_number() ? QString("#%1").arg(quint32(o["color"].get<qint64>()) & 0xFFFFFF, 6, 16, QChar('0')) : QString(); }

struct Outp {
  const json& p;
  Zip z;
  Warnings warn;
  Tempo t;
  int serial = 0;
  std::map<std::string, QString> trackId, channelId, params;  // model id -> XML id; params: "<track>:<target>"
  std::map<std::string, QString> files;

  QString next() { return "id" + QString::number(serial++); }
  void real(Xml& parent, const QString& tag, double v, const char* unit, double lo, double hi, const std::string& key) {
    const QString id = next();
    parent.add(tag, {{"max", numText(hi)}, {"min", numText(lo)}, {"unit", unit}, {"value", numText(v)}, {"id", id}, {"name", tag}});
    if (!key.empty()) params[key] = id;
  }

  void channel(Xml& e, const json& tr, const QString& role) {
    const std::string id = jstr(tr, "id");
    if (const std::string in = jstr(jobj(tr, "input"), "kind"); in == "TRACK" || in == "MIDI_DEVICE" || in == "AUDIO_HW" || jobj(tr, "input").contains("midiChannel")) warn.add("Track inputs are not written");
    Xml& c = e.add("Channel", {{"audioChannels", "2"}, {"role", role}, {"solo", jbool(tr, "solo") ? "true" : "false"}, {"id", channelId[id]}});
    const std::string k = jstr(jobj(tr, "output"), "kind", "PARENT"), par = jstr(tr, "parentId");
    if (role != "master") {
      std::string to = k == "TRACK" ? jstr(jobj(tr, "output"), "targetTrackId") : k == "PARENT" && channelId.count(par) ? par : k == "NONE" ? "" : jstr(jobj(p, "master"), "id", "master");
      if (channelId.count(to)) c.set("destination", channelId[to]);
      if (k == "HARDWARE") warn.add("Direct hardware outputs were routed to the master");
    }
    Xml devices;
    devices.tag = "Devices";
    for (const auto& f : jarr(jobj(tr, "fx"), "slots")) {
      const QString pid = jq(f, "pluginId"), name = jq(f, "name", "Plug-in");
      if (!pid.startsWith("vst3:")) { warn.add("Only VST3 plug-ins can be written to a DAWproject; left out: " + name); continue; }
      const bool inst = &f == &jarr(jobj(tr, "fx"), "slots")[0] && jstr(tr, "kind") == "INSTRUMENT";
      if (!inst && jstr(f, "position", "POST_FADER") == "POST_FADER") warn.add("Post-fader effects are written as ordinary inserts");
      Xml& d = devices.add("Vst3Plugin", {{"deviceID", pid.mid(5)}, {"deviceName", name}, {"deviceRole", inst ? "instrument" : "audioFX"}, {"loaded", "true"}, {"id", next()}, {"name", name}});
      d.add("Parameters");
      d.add("Enabled", {{"value", jbool(f, "enabled", true) && !jbool(f, "bypass") ? "true" : "false"}, {"id", next()}, {"name", "On/Off"}});
      if (const std::string s = jstr(f, "stateBase64"); !s.empty()) {
        const QByteArray b = toVstPreset(QByteArray::fromBase64(QByteArray::fromStdString(s)), pid.mid(5).toUpper());
        if (b.isEmpty()) warn.add("Settings of \"" + name + "\" are in an unknown form and were left out");
        else { const QString path = "plugins/" + d.at("id") + ".vstpreset"; z.put(path, b); d.add("State", {{"path", path}}); }
      }
    }
    if (!devices.kids.empty()) c.kids.push_back(devices);
    const QString mute = next();
    c.add("Mute", {{"value", jbool(tr, "mute") ? "true" : "false"}, {"id", mute}, {"name", "Mute"}});
    params[id + ":mute"] = mute;
    real(c, "Pan", (jnum(tr, "pan") + 1) / 2, "normalized", 0, 1, id + ":pan");
    if (!jarr(tr, "sends").empty()) {
      Xml& ss = c.add("Sends");
      for (const auto& s : jarr(tr, "sends")) {
        const std::string to = jstr(s, "targetTrackId");
        if (!channelId.count(to) || jstr(s, "kind", "AUDIO") == "MIDI") { warn.add("A send with no audio destination was left out"); continue; }
        if (jbool(s, "sidechain")) { warn.add("Side-chain sends were left out"); continue; }
        Xml& x = ss.add("Send", {{"destination", channelId[to]}, {"type", jstr(s, "point", "POST_FADER") == "POST_FADER" ? "post" : "pre"}, {"id", next()}});
        x.add("Enable", {{"value", jbool(s, "mute") ? "false" : "true"}, {"id", next()}, {"name", "Enable"}});
        const std::string key = id + ":send:" + jstr(s, "id");
        real(x, "Pan", (jnum(s, "pan") + 1) / 2, "normalized", 0, 1, key + ":pan");
        real(x, "Volume", jnum(s, "level", 1), "linear", 0, 2, key + ":level");
      }
    }
    real(c, "Volume", jnum(tr, "volume", 1), "linear", 0, 2, id + ":volume");
    if (jbool(tr, "phaseInvert") || jnum(tr, "phaseMask") || jnum(tr, "trim", 1) != 1) warn.add("Input gain and polarity cannot be written to a DAWproject");
    if (!jarr(tr, "vcaIds").empty()) warn.add("VCA assignments cannot be written to a DAWproject");
  }

  void track(Xml& parent, const json& tr, std::set<std::string>& done) {
    const std::string id = jstr(tr, "id"), k = jstr(tr, "kind", "AUDIO");
    if (!done.insert(id).second) return;
    std::vector<const json*> kids;
    for (const auto& x : jarr(p, "tracks")) if (jstr(x, "parentId") == id) kids.push_back(&x);
    const bool notes = k == "INSTRUMENT" || k == "MIDI";
    Xml& e = parent.add("Track", {{"contentType", k == "FOLDER" || !kids.empty() ? "tracks" : notes ? "notes" : "audio"}, {"loaded", "true"}, {"id", trackId[id]}, {"name", jq(tr, "name")}});
    if (const QString c = colorText(tr); !c.isEmpty()) e.set("color", c);
    channel(e, tr, k == "AUX" ? "effect" : k == "BUS" || k == "GROUP" ? "submix" : k == "VCA" ? "vca" : "regular");
    for (const json* x : kids) track(e, *x, done);
  }

  // Embeds the file once; "" with a warning if it cannot be read (then it is referenced where it is).
  QString file(const json& src, bool* external) {
    const std::string id = jstr(src, "id");
    const QString path = mediaPath(p, src);
    if (const auto it = files.find(id); it != files.end()) { *external = !it->second.startsWith("audio/"); return it->second; }
    *external = !QFileInfo(path).isFile();
    if (*external) { warn.add("Audio file not found, referenced only: " + path); return files[id] = path; }
    const QString name = safeName(path.section('/', -1), "audio.wav");
    QString entry = "audio/" + name;
    for (int i = 2; z.find(entry); ++i) entry = "audio/" + QString::number(i) + ' ' + name;
    z.put(entry, readFile(path), 0);
    return files[id] = entry;
  }

  void points(Xml& into, const json& pts, std::function<double(double)> f, const char* tag = "RealPoint") {
    for (const auto& pt : pts) {
      Xml& x = into.add(tag, {{"time", numText(jnum(pt, "time"))}});
      if (std::string(tag) == "BoolPoint") x.set("value", QString(jnum(pt, "value") >= 0.5 ? "true" : "false"));
      else { x.set("value", numText(f(jnum(pt, "value")))); x.set("interpolation", QString(jstr(pt, "shape", "LINEAR") == "SQUARE" ? "hold" : "linear")); }
    }
  }

  void clips(Xml& lane, const json& tr) {
    Xml cs;
    cs.tag = "Clips";
    cs.set("id", next());
    const json& laneDefs = jarr(tr, "lanes");
    for (const auto& c : jarr(tr, "clips")) {
      const json* take = activeTake(c);
      if (!take) continue;
      const double at = clipPosQn(c, t), len = clipLenQn(c, t), off = jnum(*take, "startOffset"), lane_ = jnum(c, "lane", -1);
      if (jarr(c, "takes").size() > 1) warn.add("Only the active take of a clip was written");
      Xml e;
      e.tag = "Clip";
      e.attrs = {{"time", numText(at)}, {"duration", numText(len)}};
      const bool muted = jbool(c, "mute") || (lane_ >= 0 && lane_ < double(laneDefs.size()) && jbool(laneDefs[size_t(lane_)], "muted"));
      if (muted) e.set("enable", QString("false"));
      if (!jstr(c, "name").empty()) e.set("name", jq(c, "name"));
      if (const QString col = colorText(c); !col.isEmpty()) e.set("color", col);
      const double fi = jnum(jobj(c, "fadeIn"), "length"), fo = jnum(jobj(c, "fadeOut"), "length");
      if (fi || fo) { e.set("fadeTimeUnit", QString("seconds")); e.set("fadeInTime", fi); e.set("fadeOutTime", fo); }
      e.set("playStart", off);
      if (const json* m = midiOf(p, *take)) {
        e.set("contentTimeUnit", QString("beats"));
        if (jbool(c, "loopSource")) { e.set("loopStart", 0.0); e.set("loopEnd", jnum(*m, "lengthQn", 4)); }
        const int shift = int(std::round(jnum(*take, "pitchSemis")));
        Xml ns;
        ns.tag = "Notes";
        ns.set("id", next());
        for (const auto& n : jarr(*m, "notes")) {
          const int key = int(jnum(n, "pitch", 60)) + shift;
          if (jbool(n, "muted")) { warn.add("Muted notes were left out"); continue; }
          if (key < 0 || key > 127) continue;
          ns.add("Note", {{"time", numText(jnum(n, "startQn"))}, {"duration", numText(jnum(n, "lengthQn", 0.25))}, {"channel", QString::number(int(jnum(n, "channel")))}, {"key", QString::number(key)},
            {"vel", numText(std::clamp(std::round(jnum(n, "velocity", 100) * (1 + jnum(*take, "velocityOffset"))), 1.0, 127.0) / 127)}, {"rel", numText(jnum(n, "releaseVelocity", 64) / 127)}});
        }
        std::map<std::tuple<std::string, int, int>, std::vector<const json*>> cc;
        for (const auto& ev : jarr(*m, "events")) {
          const std::string k = jstr(ev, "kind");
          if (k == "CC" || k == "PITCH_BEND" || k == "CHANNEL_PRESSURE" || k == "PROGRAM") cc[{k, int(jnum(ev, "channel")), k == "CC" ? int(jnum(ev, "data1")) : -1}].push_back(&ev);
          else warn.add("MIDI events of type " + QString::fromStdString(k) + " were left out");
        }
        if (cc.empty()) e.kids.push_back(ns);
        else {
          Xml& l = e.add("Lanes", {{"id", next()}});
          l.kids.push_back(ns);
          for (const auto& [key, evs] : cc) {
            const auto& [k, ch, ctl] = key;
            Xml& ps = l.add("Points", {{"unit", "normalized"}, {"id", next()}});
            Xml& tg = ps.add("Target", {{"expression", k == "CC" ? "channelController" : k == "PITCH_BEND" ? "pitchBend" : k == "PROGRAM" ? "programChange" : "channelPressure"}, {"channel", QString::number(ch)}});
            if (ctl >= 0) tg.set("controller", QString::number(ctl));
            for (const json* ev : evs) ps.add("RealPoint", {{"time", numText(jnum(*ev, "positionQn"))}, {"value", numText(k == "PITCH_BEND" ? jnum(*ev, "value") / 16384 + 0.5 : jnum(*ev, "value") / 127)},
              {"interpolation", jstr(*ev, "shape", "SQUARE") == "SQUARE" ? "hold" : "linear"}});
          }
        }
      } else {
        const std::string mid = jstr(jobj(*take, "source"), "mediaId");
        const json* src = nullptr;
        for (const auto& s : jarr(jobj(p, "pool"), "sources")) if (jstr(s, "id") == mid) src = &s;
        if (!src) { warn.add("A clip without content was left out"); continue; }
        bool ext = false;
        const QString path = file(*src, &ext);
        const double sr = std::max(1.0, jnum(*src, "sampleRate", 48000)), dur = jnum(*src, "lengthFrames") / sr, rate = jnum(*take, "playRate", 1);
        Xml a;
        a.tag = "Audio";
        a.attrs = {{"channels", QString::number(int(jnum(*src, "channels", 2)))}, {"duration", numText(dur)}, {"sampleRate", QString::number(int(sr))}, {"id", next()}};
        if (!jbool(*take, "preservePitch", true)) a.set("algorithm", QString("repitch"));
        Xml& f = a.add("File", {{"path", path}});
        if (ext) f.set("external", QString("true"));
        e.set("contentTimeUnit", QString("seconds"));
        if (rate > 0 && rate != 1) {
          e.set("playStart", off / rate);
          Xml& w = e.add("Warps", {{"contentTimeUnit", "seconds"}, {"timeUnit", "seconds"}, {"id", next()}});
          w.kids.push_back(a);
          w.add("Warp", {{"time", "0"}, {"contentTime", "0"}});
          w.add("Warp", {{"time", numText(std::max(dur, 1e-3) / rate)}, {"contentTime", numText(std::max(dur, 1e-3))}});
        } else e.kids.push_back(a);
        if (jbool(c, "loopSource")) { e.set("loopStart", 0.0); e.set("loopEnd", dur / (rate > 0 ? rate : 1)); }
        if (jnum(*take, "pitchSemis")) warn.add("Pitch shifting of audio clips cannot be written to a DAWproject");
        if (jbool(*take, "reverse")) warn.add("Reversed playback cannot be written to a DAWproject");
        if (jnum(c, "gain", 1) * jnum(*take, "gain", 1) != 1) warn.add("Clip gain cannot be written to a DAWproject");
      }
      cs.kids.push_back(e);
    }
    if (!cs.kids.empty()) lane.kids.push_back(cs);
    for (const auto& a : jarr(tr, "automation")) {
      const std::string target = jstr(a, "target");
      const auto it = params.find(jstr(tr, "id") + ":" + target);
      json pts = jarr(a, "points");
      if (pts.empty()) continue;
      if (it == params.end()) { warn.add("Automation of \"" + QString::fromStdString(target) + "\" cannot be written to a DAWproject"); continue; }
      if (jstr(a, "timeBase", "TIME") != "BEATS") for (auto& x : pts) x["time"] = t.qn(jnum(x, "time"));
      const bool pan = target == "pan" || target.ends_with(":pan"), mute = target == "mute";
      Xml& ps = lane.add("Points", {{"id", next()}});
      if (!mute) ps.set("unit", QString(pan ? "normalized" : "linear"));
      ps.add("Target", {{"parameter", it->second}});
      points(ps, pts, [&](double v) { return pan ? (v + 1) / 2 : v; }, mute ? "BoolPoint" : "RealPoint");
    }
  }

  Exported run() {
    Xml root;
    root.tag = "Project";
    root.set("version", QString("1.0"));
    root.add("Application", {{"name", "OpenStudio"}, {"version", "0.1"}});
    json master = jobj(p, "master").is_object() ? jobj(p, "master") : json{{"id", "master"}, {"name", "Main"}};
    if (jstr(master, "id").empty()) master["id"] = "master";
    std::vector<const json*> all;
    for (const auto& x : jarr(p, "tracks")) all.push_back(&x);
    all.push_back(&master);
    for (const json* x : all) { trackId[jstr(*x, "id")] = next(); channelId[jstr(*x, "id")] = next(); }
    const json &tempi = jarr(jobj(p, "tempoMap"), "tempi"), &sigs = jarr(jobj(p, "tempoMap"), "timeSigs");
    Xml& tr = root.add("Transport");
    const QString tempoId = next(), sigId = next();
    tr.add("Tempo", {{"max", "1000"}, {"min", "1"}, {"unit", "bpm"}, {"value", numText(t.bpm(0))}, {"id", tempoId}, {"name", "Tempo"}});
    const json none = json::object();
    const json& s0 = sigs.empty() ? none : sigs[0];
    tr.add("TimeSignature", {{"denominator", QString::number(int(jnum(s0, "den", 4)))}, {"numerator", QString::number(int(jnum(s0, "num", 4)))}, {"id", sigId}});
    Xml& st = root.add("Structure");
    std::set<std::string> done;
    for (const auto& x : jarr(p, "tracks")) if (const std::string par = jstr(x, "parentId"); par.empty() || !trackId.count(par)) track(st, x, done);
    for (const auto& x : jarr(p, "tracks")) track(st, x, done);  // members of a broken folder loop
    const std::string mid = jstr(master, "id");
    Xml& me = st.add("Track", {{"contentType", "audio notes"}, {"loaded", "true"}, {"id", trackId[mid]}, {"name", jq(master, "name", "Master")}});
    channel(me, master, "master");
    Xml& arr = root.add("Arrangement", {{"id", next()}});
    Xml& lanes = arr.add("Lanes", {{"timeUnit", "beats"}, {"id", next()}});
    for (const json* x : all) {
      Xml& l = lanes.add("Lanes", {{"track", trackId[jstr(*x, "id")]}, {"id", next()}});
      clips(l, *x);
    }
    auto pos = [&](const json& o, const char* k) { const double v = jnum(o, k); return jstr(o, "timeBase", "TIME") == "BEATS" ? v : t.qn(v); };
    if (!jarr(p, "markers").empty()) {
      Xml& m = arr.add("Markers", {{"timeUnit", "beats"}, {"id", next()}});
      for (const auto& x : jarr(p, "markers")) { Xml& k = m.add("Marker", {{"time", numText(pos(x, "position"))}, {"name", jq(x, "name")}}); if (const QString c = colorText(x); !c.isEmpty()) k.set("color", c); }
    }
    if (tempi.size() > 1) {
      Xml& ta = arr.add("TempoAutomation", {{"timeUnit", "beats"}, {"unit", "bpm"}, {"id", next()}});
      ta.add("Target", {{"parameter", tempoId}});
      for (const auto& x : tempi) ta.add("RealPoint", {{"time", numText(jnum(x, "qn"))}, {"value", numText(jnum(x, "bpm", 120))}, {"interpolation", jstr(x, "shape", "STEP") == "STEP" ? "hold" : "linear"}});
    }
    if (sigs.size() > 1) {
      Xml& sa = arr.add("TimeSignatureAutomation", {{"timeUnit", "beats"}, {"id", next()}});
      sa.add("Target", {{"parameter", sigId}});
      for (const auto& x : sigs) sa.add("TimeSignaturePoint", {{"time", numText(t.barToQn(int(jnum(x, "bar"))))}, {"numerator", QString::number(int(jnum(x, "num", 4)))}, {"denominator", QString::number(int(jnum(x, "den", 4)))}});
    }
    for (const auto& [k, what] : {std::pair{"regions", "Sections and ranges"}, std::pair{"chords", "Chords"}, std::pair{"keyEvents", "Key signatures"}, std::pair{"groups", "Groups"}})
      if (!jarr(p, k).empty()) warn.add(QString(what) + " cannot be written to a DAWproject");
    Xml md;
    md.tag = "MetaData";
    const json& m = jobj(p, "metadata");
    md.add("Title").text = jq(m, "title", jstr(p, "name").c_str());
    for (const auto& [tag, k] : {std::pair{"Artist", "artist"}, std::pair{"Album", "album"}, std::pair{"Composer", "composer"}, std::pair{"Year", "year"}, std::pair{"Genre", "genre"}, std::pair{"Copyright", "copyright"}, std::pair{"Comment", "comment"}})
      if (!jstr(m, k).empty()) md.add(tag).text = jq(m, k);
    z.entries.insert(z.entries.begin(), {{"project.xml", root.write(false)}, {"metadata.xml", md.write(false)}});
    return {z.write(), warn.list()};
  }
};
}  // namespace

Imported parseDawproject(const QByteArray& archive, const QString& path, const QString& mediaDir) {
  const Zip z = Zip::read(archive);
  auto entry = [&](const char* n) -> const QByteArray* { for (const auto& e : z.entries) if (e.name.compare(QLatin1String(n), Qt::CaseInsensitive) == 0) return &e.data; return nullptr; };
  const QByteArray* x = entry("project.xml");
  if (!x) throw FormatError("not a DAWproject: project.xml is missing");
  Xml root = Xml::parse(*x);
  if (root.tag != "Project") throw FormatError("not a DAWproject: unexpected document");
  In in{z, QFileInfo(path).absolutePath(), mediaDir, {}, {}};
  in.p = json::parse(R"({"schemaVersion":1,"tracks":[],"master":{"id":"master","name":"Master","kind":"MASTER","output":{"kind":"HARDWARE","hw":{"start":0,"count":2}}},"markers":[],"pool":{"sources":[]},"metadata":{}})");
  in.p["name"] = QFileInfo(path).completeBaseName().toStdString();
  if (const QByteArray* d = entry("metadata.xml")) try {
    Xml m = Xml::parse(*d);
    for (const auto& [tag, k] : {std::pair{"Title", "title"}, std::pair{"Artist", "artist"}, std::pair{"Album", "album"}, std::pair{"Composer", "composer"}, std::pair{"Year", "year"}, std::pair{"Genre", "genre"}, std::pair{"Copyright", "copyright"}, std::pair{"Comment", "comment"}})
      if (Xml* e = m.child(tag); e && !e->text.trimmed().isEmpty()) in.p["metadata"][k] = e->text.trimmed().toStdString();
  } catch (const FormatError& e) { in.warn.add("metadata.xml is damaged: " + QString(e.what())); }
  in.run(root);
  return {std::move(in.p), in.warn.list()};
}
Exported writeDawproject(const json& given) {
  const json project = ops::flattened(given);
  return Outp{project, {}, {}, Tempo(project)}.run();
}
}  // namespace tram
