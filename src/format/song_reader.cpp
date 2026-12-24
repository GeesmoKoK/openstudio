// .song -> project JSON.
//
// The format is not published. Sources: docs named in tests/data/SOURCES.md and THIRD-PARTY.md, plus tests/data/ccprobe.song.
// Two points where the sources disagree, and the choice made:
//  - pan: stored 1 = hard left, 0 = hard right (studio-one-file: values written and read back in the program, plus channel
//    names over 2300 sessions; songlib agrees). Other readers assume the opposite.
//  - colour: stored as the hex of a little-endian RGBA integer, i.e. AABBGGRR (songlib).
#include "song.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <functional>
#include "song_model.h"

namespace tram::fmt {
namespace {
json color(const Xml& x) {
  bool ok = false;
  const quint32 v = x.at("color").toUInt(&ok, 16);
  if (!ok || x.at("color").size() != 8 || !(v >> 24)) return nullptr;  // also skips the "unassigned" marker
  return qint32((v & 0xFF00FF00u) | (v & 0xFF) << 16 | (v >> 16 & 0xFF));
}
void putColor(json& o, const Xml& x) { if (json c = color(x); !c.is_null()) o["color"] = c; }

QString fromFileUrl(const QString& url) {  // the program writes paths unescaped after file://
  if (!url.startsWith("file://")) return url;
  QString p = url.mid(7);
  if (p.size() > 2 && p[0] == '/' && p[2] == ':') p = p.mid(1);  // /C:/...
  return p;
}
bool isFile(const QString& p) { return !p.isEmpty() && QFileInfo(p).isFile(); }

// Where the audio is now: as stored, else at the same place relative to the session, else in its Media folder.
QString findMedia(const QString& url, const QString& oldDir, const QString& dir, bool* found) {
  QStringList tries;
  for (const QString& u : {url, QUrl::fromPercentEncoding(url.toUtf8())}) {
    const QString p = fromFileUrl(u);
    if (dir.isEmpty()) { tries << p; continue; }
    if (u.startsWith("media:///")) { tries << dir + '/' + u.mid(9) << dir + "/Media/" + u.mid(9); continue; }
    if (QDir::isAbsolutePath(p) || p.contains(':')) tries << p; else tries << dir + '/' + p;
    if (!oldDir.isEmpty() && p.startsWith(oldDir + '/')) tries << dir + '/' + p.mid(oldDir.size() + 1);
    const QString base = p.section('/', -1);
    tries << dir + "/Media/" + base << dir + '/' + base;
  }
  for (const QString& t : tries) if (isFile(t)) { *found = true; return QDir::cleanPath(t); }
  *found = false;
  return tries.value(0);
}

const char* kChordNames[][2] = {{"0,4,7", ""}, {"0,3,7", "m"}, {"0,7", "5"}, {"0,3,6", "dim"}, {"0,4,8", "aug"}, {"0,5,7", "sus4"}, {"0,2,7", "sus2"},
  {"0,4,7,10", "7"}, {"0,4,7,11", "maj7"}, {"0,3,7,10", "m7"}, {"0,3,7,11", "mMaj7"}, {"0,3,6,9", "dim7"}, {"0,3,6,10", "m7b5"}, {"0,4,7,9", "6"},
  {"0,3,7,9", "m6"}, {"0,2,4,7", "add9"}, {"0,2,4,7,10", "9"}, {"0,2,3,7,10", "m9"}};
QString fifthsName(int f) {
  static const char* n[] = {"Cb", "Gb", "Db", "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "C#", "G#", "D#", "A#", "E#", "B#"};
  static const char* pc[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return f >= -7 && f <= 12 ? n[f + 7] : pc[fifthsToPc(f)];
}

struct Builder {
  SongModel& m;
  json& p;
  Tempo tempo{json()};
  std::map<QString, Xml*> pool;          // mediaID -> clip node
  std::map<QString, int> poolUse;
  std::map<QString, std::string> srcIds; // audio mediaID -> source id
  std::map<QString, std::string> midiIds;
  std::map<QString, std::string> chanTrack;  // channel uid -> track id
  std::map<QString, std::string> fxTrack;    // insert device uid -> track id
  QSet<QString> used;                    // archive entries that were interpreted
  QString oldDir;
  json scratch = json::object();

  void warn(const QString& s) { m.warn.add(s); }

  void meta() {
    json md = json::object();
    if (Xml* x = m.doc(kMeta)) {
      QHash<QString, QString> a;
      for (const auto& k : x->kids) a[k.at("id")] = k.at("value");
      if (!a["Document:Title"].isEmpty()) p["name"] = a["Document:Title"].toStdString();
      const std::pair<const char*, const char*> f[] = {{"Media:Title", "title"}, {"Media:Artist", "artist"}, {"Media:Album", "album"}, {"Media:Genre", "genre"},
        {"Media:Year", "year"}, {"Media:Songwriter", "composer"}, {"Media:Copyright", "copyright"}};
      for (const auto& [k, n] : f) if (!a[k].isEmpty()) md[n] = a[k].toStdString();
      if (const int sr = a["Media:SampleRate"].toInt(); sr >= 8000 && sr <= 768000) p["sampleRate"] = sr;
      if (const int bd = a["Media:BitDepth"].toInt(); bd >= 8 && bd <= 64) p["bitDepth"] = bd;
      p["extra"]["song"]["generator"] = a["Document:Generator"].toStdString();
      p["extra"]["song"]["formatVersion"] = a["Document:FormatVersion"].toStdString();
    }
    p["metadata"] = md;
    if (const QByteArray* n = m.zip.find(kNotes)) p["notes"] = QString::fromUtf8(*n).toStdString();
  }

  void time(Xml& root) {
    Xml* ctx = root.byId("timeContext");
    std::vector<std::pair<double, json>> tempi;
    std::vector<std::tuple<double, int, int>> sigs;
    json keys = json::array();
    if (ctx) {
      if (Xml* tm = ctx->byId("tempoMap")) for (auto& s : tm->kids) {
        if (s.tag != "TempoMapSegment") continue;
        const double q = s.num("start"), spb = s.num("tempo", 0.5);
        double bpm = spb > 0 ? 60 / spb : 120;
        if (const double r = std::round(bpm * 1e4) / 1e4; std::abs(r - bpm) < 1e-6) bpm = r;
        json t{{"qn", q}, {"bpm", std::clamp(bpm, 1.0, 10000.0)}};
        if (s.num("curveType") != 0) { t["shape"] = "LINEAR"; warn("Tempo ramp read as linear in BPM; its exact curve is not known"); }
        if (q >= kScratchQn) scratch["tempi"].push_back(t); else tempi.push_back({q, t});
      }
      if (Xml* ts = ctx->byId("timeSignatureMap")) for (auto& s : ts->kids) {
        const double q = s.num("start");
        const int n = int(s.num("numerator", 4)), d = int(s.num("denominator", 4));
        if (q >= kScratchQn) scratch["timeSigs"].push_back({{"qn", q}, {"num", n}, {"den", d}}); else sigs.push_back({q, n, d});
      }
      if (Xml* ks = ctx->byId("keySignatureMap")) for (auto& s : ks->kids) {
        if (s.at("scale").isEmpty() || s.num("start") >= kScratchQn) continue;  // no scale = no key set
        const bool minor = s.at("scale").contains("minor", Qt::CaseInsensitive);
        const int f = int(s.num("root"));
        keys.push_back({{"position", s.num("start")}, {"timeBase", "BEATS"}, {"root", fifthsToPc(minor ? f + 3 : f)}, {"scale", s.at("scale").toLower().toStdString()}});
      }
    } else warn("No time context in the session: 120 BPM, 4/4 assumed");
    std::stable_sort(tempi.begin(), tempi.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::stable_sort(sigs.begin(), sigs.end());
    json t = json::array();
    for (auto& x : tempi) t.push_back(x.second);
    if (t.empty()) t.push_back({{"qn", 0.0}, {"bpm", 120.0}});
    bool moved = false;
    p["tempoMap"] = {{"tempi", t}, {"timeSigs", barSigs(sigs, &moved)}};
    if (moved) warn("A time signature change inside a bar was moved to a bar line");
    p["keyEvents"] = keys;
    tempo = Tempo(p);
  }

  void media() {
    Xml* x = m.doc(kPool);
    if (!x) return;
    if (Xml* d = x->byId("documentPath")) oldDir = fromFileUrl(d->at("url")).section('/', 0, -2);
    x->walk([&](Xml& n) { if (n.has("mediaID") && !pool.count(n.at("mediaID"))) pool[n.at("mediaID")] = &n; });
    if (Xml* s = m.doc(kSong)) s->walk([&](Xml& n) { if (n.has("clipID")) ++poolUse[n.at("clipID")]; });
  }

  // Audio source for a pool clip, created on first use.
  std::string audioSource(const QString& mediaId) {
    if (const auto it = srcIds.find(mediaId); it != srcIds.end()) return it->second;
    const auto it = pool.find(mediaId);
    if (it == pool.end()) return srcIds[mediaId] = "";
    Xml& c = *it->second;
    Xml* url = c.byId("path");
    if (!url) url = c.child("Url");
    const QString u = url ? url->at("url") : QString();
    if (u.isEmpty()) return srcIds[mediaId] = "";
    bool found = false;
    const QString path = findMedia(u, oldDir, m.dir, &found);
    json s{{"id", m.id(c, "src_" + hexId(mediaId))}, {"name", path.section('/', -1).toStdString()}, {"path", path.toStdString()}, {"originalPath", fromFileUrl(u).toStdString()}};
    if (Xml* f = c.byId("format")) {
      s["sampleRate"] = int(f->num("sampleRate"));
      s["channels"] = int(f->num("numChannels"));
      s["lengthFrames"] = qint64(f->num("frameCount"));
      s["bitDepth"] = int(f->num("bitDepth"));
    }
    if (!found) { s["extra"]["missing"] = true; warn("Audio file not found: " + path); }
    p["pool"]["sources"].push_back(s);
    return srcIds[mediaId] = s["id"];
  }

  json midiSource(const QString& mediaId, Xml& clip) {
    json out{{"id", m.id(clip, "mid_" + hexId(mediaId))}, {"name", clip.at("name").toStdString()}, {"notes", json::array()}, {"events", json::array()}};
    double end = 0;
    Xml* url = clip.byId("dataPath");
    const QString entry = url ? mediaEntry(m.zip, url->at("url")) : QString();
    const QByteArray* data = entry.isEmpty() ? nullptr : m.zip.find(entry);
    if (!data) { warn("Performance data missing for \"" + clip.at("name") + "\""); out["lengthQn"] = 4.0; return out; }
    used << entry;
    try {
      const Ubj u = Ubj::parse(*data);
      if (u.num("timeFormat", 2) != 2) warn("Performance with an unknown time format read as beats");
      if (const Ubj* ev = u.get("events")) {
        QSet<qint64> seen;
        int i = -1;
        for (const auto& it : ev->items) {
          ++i;
          const Ubj& n = it.value;
          if (!n.get("pitch")) { if (n.type != 'N') warn("Unknown event in performance data"); continue; }
          qint64 nid = qint64(n.num("noteId", 0));
          if (nid <= 0 || seen.contains(nid)) nid = -1 - i;  // position based when the file gives no unique number
          seen << nid;
          json note{{"id", out["id"].get<std::string>() + ":" + std::to_string(nid)}, {"pitch", int(std::clamp(n.num("pitch", 60), 0.0, 127.0))},
                    {"velocity", int(std::clamp(std::round(n.num("velocity", 0.8) * 127), 1.0, 127.0))}, {"startQn", n.num("start", 0)}, {"lengthQn", std::max(0.0, n.num("length", 0.25))}};
          if (n.num("mute", 0) != 0) note["muted"] = true;
          for (const auto& f : n.items)
            if (f.key != "pitch" && f.key != "noteId" && f.key != "velocity" && f.key != "start" && f.key != "length" && f.key != "mute")
              warn("Note property \"" + QString::fromUtf8(f.key) + "\" is not shown");
          end = std::max(end, note["startQn"].get<double>() + note["lengthQn"].get<double>());
          out["notes"].push_back(note);
        }
      }
      if (const Ubj* env = u.get("envelopes")) for (const auto& it : env->items) {
        const Ubj& e = it.value;
        const QByteArray ident = e.get("identity") ? e.get("identity")->str : QByteArray();
        bool ok = false;
        const int cc = ident.startsWith("Control/") ? ident.mid(8).toInt(&ok) : -1;
        const Ubj* ev = e.get("events");
        if (!ok || cc < 0 || cc > 129) { if (ev && !ev->items.empty()) warn("Controller lane \"" + QString::fromUtf8(ident) + "\" is not shown"); continue; }
        if (cc == 129) warn("Lane Control/129 read as channel pressure (assumed)");
        out["lanes"].push_back({{"controller", cc}});
        int k = 0;
        if (ev) for (const auto& pt : ev->items) {
          const double v = std::clamp(pt.value.num("value", 0), 0.0, 1.0);
          json o{{"id", out["id"].get<std::string>() + ":c" + std::to_string(cc) + "_" + std::to_string(k++)}, {"positionQn", pt.value.num("start", 0)}, {"shape", "LINEAR"}};
          if (cc == 128) { o["kind"] = "PITCH_BEND"; o["value"] = int(std::clamp(std::round((v - 0.5) * 16384), -8192.0, 8191.0)); }
          else if (cc == 129) { o["kind"] = "CHANNEL_PRESSURE"; o["value"] = int(std::round(v * 127)); }
          else { o["kind"] = "CC"; o["data1"] = cc; o["value"] = int(std::round(v * 127)); }
          out["events"].push_back(o);
        }
      }
    } catch (const FormatError& e) { warn("Performance data of \"" + clip.at("name") + "\" is damaged: " + e.what()); }
    out["lengthQn"] = end > 0 ? end : 4.0;
    return out;
  }

  void unknownKids(Xml& x, const QStringList& known, const QString& what) {
    for (auto& k : x.kids) {
      const QString n = k.has("x:id") ? k.at("x:id") : k.tag;
      if (!known.contains(n) && !known.contains(k.tag)) warn(what + " property \"" + n + "\" is kept in the file but not shown");
    }
  }

  json clip(Xml& e, const std::string& derived, int lane) {
    json c{{"id", m.id(e, derived)}, {"name", e.at("name").toStdString()}, {"position", e.num("start")}, {"timeBase", "BEATS"}};
    if (e.flag("mute")) c["mute"] = true;
    if (lane >= 0) c["lane"] = lane;
    putColor(c, e);
    const double q = e.num("start"), len = std::max(0.0, e.num("length")), off = e.num("offset");
    json take{{"id", "tke_" + c["id"].get<std::string>()}, {"name", c["name"]}};
    const QString mediaId = e.at("clipID");
    if (e.tag == "MusicPart") {
      c["length"] = len;
      if (off) take["startOffset"] = off;
      if (const double tr = e.num("transpose")) {
        take["pitchSemis"] = tr;
      }
      if (const double v = e.num("velocity")) take["velocityOffset"] = v;
      const auto it = pool.find(mediaId);
      if (it == pool.end()) {
        warn("Part \"" + e.at("name") + "\" refers to data that is not in the media pool");
        take["source"] = {{"kind", "MIDI"}, {"midi", {{"id", "mid_" + derived}, {"lengthQn", std::max(len, 1.0)}, {"notes", json::array()}, {"events", json::array()}}}};
      } else if (poolUse[mediaId] > 1) {  // ghost copies share one source
        if (!midiIds.count(mediaId)) { json s = midiSource(mediaId, *it->second); midiIds[mediaId] = s["id"]; p["midiPool"].push_back(s); }
        take["source"] = {{"kind", "MIDI"}, {"midiId", midiIds[mediaId]}};
      } else {
        json s = midiSource(mediaId, *it->second);
        s["lengthQn"] = std::max(s["lengthQn"].get<double>(), off + len);
        take["source"] = {{"kind", "MIDI"}, {"midi", s}};
      }
      unknownKids(e, {}, "Part");
    } else {
      // start is always in beats; timeFormat says what length, offset and fades use (0 seconds, 2 beats)
      const bool secs = e.at("timeFormat") == u"0";
      const double t0 = tempo.sec(q);
      auto toSec = [&](double v) { return secs ? v : tempo.sec(q + v) - t0; };
      c["length"] = secs ? tempo.qn(t0 + len) - q : len;
      if (off) take["startOffset"] = toSec(off);
      if (const double sp = e.num("speed", 1); sp > 0 && sp != 1) take["playRate"] = sp;
      if (const double st = e.num("transpose") + e.num("tune") / 100) take["pitchSemis"] = st;
      if (e.num("normalize")) warn("Event normalisation is kept in the file but not applied");
      if (e.num("modification")) warn("Pitch-editor (ARA) data on an event is kept in the file but not applied");
      Xml* v = e.byId("volumeCurve");
      if (const double g = v ? v->num("level", 1) : e.num("gain", 1); g != 1) c["gain"] = g;
      for (const auto& [key, old, out] : {std::tuple{"fadeIn", "fadeIn", "fadeIn"}, std::tuple{"fadeOut", "fadeOut", "fadeOut"}}) {
        const QString k = key;
        double l = v ? v->num(k + ".length") : 0;
        if (!l) l = e.num(old);
        if (l > 0) c[out] = {{"length", QString(out) == "fadeIn" ? toSec(l) : secs ? l : tempo.sec(q + len) - tempo.sec(q + len - l)}};
        if (v && (v->num(k + ".type") || v->num(k + ".bend"))) warn("Fade curves are read as linear");
      }
      const std::string src = audioSource(mediaId);
      if (src.empty()) { warn("Audio event \"" + e.at("name") + "\" refers to a file that is not in the media pool"); take["source"] = {{"kind", "EMPTY"}}; }
      else take["source"] = {{"kind", "AUDIO"}, {"mediaId", src}};
      unknownKids(e, {"volumeCurve"}, "Audio event");
    }
    c["takes"] = json::array({take});
    return c;
  }

  void events(Xml& list, json& t, int lane, const std::string& prefix) {
    int i = 0;
    for (auto& e : list.kids) {
      if (e.tag != "MusicPart" && e.tag != "AudioEvent") { warn("Event type \"" + e.tag + "\" is kept in the file but not shown"); continue; }
      json c = clip(e, prefix + std::to_string(i++), lane);
      if (e.num("start") >= kScratchQn) scratch["clips"].push_back({{"trackId", t["id"]}, {"clip", c}});
      else t["clips"].push_back(c);
    }
  }

  void globalTrack(Xml& tr) {
    const std::string tid = std::to_string(p["markers"].size() + p["regions"].size() + p["chords"].size());
    int i = 0;
    std::vector<Xml*> evs;
    for (auto& e : tr.kids) { if (e.tag == "List") for (auto& k : e.kids) evs.push_back(&k); else evs.push_back(&e); }
    for (Xml* e : evs) {
      const double q = e->num("start");
      const std::string derived = tid + "_" + std::to_string(i);
      json o{{"timeBase", "BEATS"}};
      const char* kind = nullptr;
      if (e->tag == "MarkerEvent") {
        const int type = int(e->num("markerType"));
        if (type == 2) { p["extra"]["song"]["startQn"] = q; continue; }
        if (type == 3) { p["extra"]["song"]["endQn"] = q; continue; }
        kind = "markers";
        o["name"] = e->at("name").toStdString();
        o["position"] = q;
      } else if (e->tag == "ArrangerEvent") {
        kind = "regions";
        o["name"] = e->at("name").toStdString();
        o["start"] = q;
        o["end"] = q + e->num("length");
        o["kind"] = "SECTION";
      } else if (e->tag == "ChordEvent") {
        Xml* c = e->byId("chord");
        if (!c) { warn("Chord without data"); continue; }
        kind = "chords";
        const int f = int(c->num("root"));
        const QStringList iv = c->at("intervals").split(' ', Qt::SkipEmptyParts);
        const bool degrees = !iv.contains("FF");  // newer files write scale degrees instead of FF
        QStringList tones;
        for (int k = 0; k < iv.size(); ++k) if (iv[k] == "FF" || iv[k] == "6" || (degrees && iv[k] != "0")) tones << QString::number(k);
        const QString key = tones.join(',');
        QString suffix = '(' + key + ')';
        bool known = false;
        for (const auto& n : kChordNames) if (key == n[0]) { suffix = n[1]; known = true; }
        if (!known) warn("Chord with an unknown interval set");
        o["position"] = q;
        o["root"] = fifthsToPc(f);
        o["quality"] = (suffix.isEmpty() ? QString("maj") : suffix).toStdString();
        o["text"] = (fifthsName(f) + suffix).toStdString();
      } else {
        if (e->tag != "Attributes" && e->tag != "UID" && e->tag != "AutomationRegion") warn("Event type \"" + e->tag + "\" is kept in the file but not shown");
        continue;
      }
      ++i;
      o["id"] = m.id(*e, std::string(kind).substr(0, 3) + "_" + derived);
      putColor(o, *e);
      if (q >= kScratchQn) scratch[kind].push_back(o); else p[kind].push_back(o);
    }
    for (const char* k : {"markers", "regions", "chords"})
      std::stable_sort(p[k].begin(), p[k].end(), [&](const json& a, const json& b) { const char* f = a.contains("start") ? "start" : "position"; return jnum(a, f) < jnum(b, f); });
  }

  void tracks(Xml& list, const std::string& parent) {
    int i = 0;
    for (auto& tr : list.kids) {
      ++i;
      const bool folder = tr.tag == "FolderTrack";
      if (tr.tag == "MarkerTrack" || tr.tag == "ArrangerTrack" || tr.tag == "ChordTrack") { globalTrack(tr); continue; }
      if (tr.tag == "AutomationTrack") continue;  // its regions are read in automation()
      if (tr.tag != "MediaTrack" && !folder) { warn("Track type \"" + tr.tag + "\" is kept in the file but not shown"); continue; }
      const QString uid = tr.at("trackID"), type = tr.at("mediaType");
      const std::string derived = uid.isEmpty() ? "trk_" + parent + "n" + std::to_string(i) : "trk_" + hexId(uid);
      json t{{"id", m.id(tr, derived)}, {"name", tr.at("name").toStdString()}, {"kind", folder ? "FOLDER" : type == "Music" ? "INSTRUMENT" : "AUDIO"}, {"clips", json::array()}};
      if (!folder && type != "Music" && type != "Audio") warn("Track media type \"" + type + "\" read as audio");
      putColor(t, tr);
      if (!parent.empty()) t["parentId"] = parent;
      else if (tr.has("parentFolder")) t["parentId"] = "?" + tr.at("parentFolder").toStdString();  // resolved in folders()
      if (tr.flag("mute")) t["mute"] = true;
      if (Xml* a = tr.byId("attributes"); tr.flag("global") || (a && a->flag("hidden"))) t["hidden"] = true;
      if (tr.flag("global")) t["extra"]["mixerHidden"] = true;
      const QString ch = uidOf(tr.byId("channelID"));
      t["extra"]["song"] = {{"trackUid", uid.toStdString()}, {"channelUid", ch.toStdString()}};
      if (!ch.isEmpty() && !folder) chanTrack[ch] = t["id"];
      const std::string cp = "clp_" + derived.substr(4) + "_";
      Xml *ev = tr.byId("Events"), *layers = tr.byId("Layers");
      if (layers) {  // take layers become lanes; only the active one sounds
        const int active = int(tr.num("activeLayer", layers->num("activeLayer", 0)));
        t["lanes"] = json::array();
        int k = 0;
        for (auto& l : layers->kids) {
          const int lid = int(l.num("id", k));
          t["lanes"].push_back({{"id", m.id(l, "lan_" + derived.substr(4) + "_" + std::to_string(lid))}, {"name", l.at("layerName").toStdString()}, {"muted", ev || lid != active}});
          if (Xml* le = l.byId("Events")) events(*le, t, k, cp + "L" + std::to_string(lid) + "_");
          ++k;
        }
      }
      if (ev) events(*ev, t, -1, cp);
      if (!folder) unknownKids(tr, {"Events", "Layers", "channelID", "attributes", "trackFormat", "AutomationRegionList", "AutomationRegion", "UID"}, "Track");
      const std::string id = t["id"];
      p["tracks"].push_back(t);
      if (Xml* sub = tr.byId("Tracks"); folder && sub) tracks(*sub, id);
    }
  }
  void folders() {
    std::map<std::string, std::string> byUid;
    for (const auto& t : p["tracks"]) if (t["kind"] == "FOLDER") byUid[t["extra"]["song"]["trackUid"]] = t["id"];
    for (auto& t : p["tracks"]) if (const std::string f = jstr(t, "parentId"); !f.empty() && f[0] == '?') {
      if (const auto it = byUid.find(f.substr(1)); it != byUid.end() && it->second != t["id"].get<std::string>()) t["parentId"] = it->second;
      else { t.erase("parentId"); warn("Track in a folder that does not exist"); }
    }
    // a parent loop would hang every tree walk in the program
    std::map<std::string, std::string> par;
    for (const auto& t : p["tracks"]) par[t["id"]] = jstr(t, "parentId");
    for (auto& t : p["tracks"]) {
      std::string x = t["id"];
      size_t n = 0;
      while (!x.empty() && n++ <= par.size()) x = par[x];
      if (!x.empty()) { t.erase("parentId"); par[t["id"]] = ""; warn("Folder loop removed"); }
    }
  }

  json insert(Xml& slot, const std::string& derived, const char* position) {
    Xml *dev = slot.byId("deviceData"), *ghost = slot.byId("ghostData"), *path = slot.byId("presetPath");
    Xml* cls = ghost ? ghost->byId("classInfo") : slot.byId("classInfo");
    QString name = dev ? dev->at("name") : QString();
    if (name.isEmpty() && cls) name = cls->at("name");
    if (name.isEmpty()) name = slot.at("name");
    QString cid = cls ? cls->at("classID") : QString();
    if (cid.isEmpty()) cid = uidOf(slot.byId("deviceClassID"));
    const QString sub = cls ? cls->at("subCategory") : QString();
    const QString uid = dev ? uidOf(dev->byId("uniqueID")) : QString();
    json f{{"id", m.id(slot, uid.isEmpty() ? derived : "fx_" + hexId(uid))}, {"name", name.toStdString()}, {"position", position}};
    if (slot.flag("bypass")) f["bypass"] = true;
    if (slot.flag("disabled")) f["enabled"] = false;
    f["extra"]["song"] = {{"classId", cid.toStdString()}, {"category", sub.toStdString()}};
    QString entry = path ? path->at("text") : QString();
    entry.replace('\\', '/');
    const QByteArray* state = m.zip.find(entry);
    if (!state) if (const QString e = "Presets/" + entry; (state = m.zip.find(e))) entry = e;
    if (state) { used << entry; f["extra"]["song"]["preset"] = entry.toStdString(); }
    else if (!entry.isEmpty()) warn("Saved settings of \"" + name + "\" are missing from the archive");
    const bool vst3 = state ? state->startsWith("VST3") && state->size() >= 48 : entry.endsWith(".vstpreset") || sub.startsWith("VST3");
    if (vst3) {
      const QString id = state ? QString::fromLatin1(state->mid(8, 32)) : QString::fromStdString(hexId(cid)).toUpper();
      f["format"] = "VST3";
      f["pluginId"] = "vst3:" + id.toStdString();
      if (state) f["stateBase64"] = state->toBase64().toStdString();
    } else {
      f["format"] = "OTHER";
      f["pluginId"] = "song:" + hexId(cid);
      warn(QString("\"%1\" is a device this program cannot run (%2); it is kept in the file as a placeholder").arg(name, sub.isEmpty() ? QString("unknown format") : sub));
    }
    if (!uid.isEmpty()) f["extra"]["song"]["deviceUid"] = uid.toStdString();
    return f;
  }

  void channelInto(Xml& c, json& t, const std::string& key) {
    const std::string tid = t["id"];
    m.node["ch:" + tid] = &c;
    t["volume"] = std::clamp(c.num("gain", 1), 0.0, 64.0);
    if (c.has("pan")) t["pan"] = std::clamp(1 - 2 * c.num("pan", 0.5), -1.0, 1.0);
    for (const char* k : {"mute", "solo", "soloSafe"}) if (c.flag(k)) t[k] = true;
    if (!t.contains("color")) putColor(t, c);
    if (Xml* a = c.byId("Automation")) {
      static const char* modes[] = {"OFF", "READ", "TOUCH", "LATCH", "WRITE"};
      if (const int k = int(a->num("mode")); k >= 0 && k < 5) t["automationMode"] = modes[k];
    }
    if (Xml* i = c.byId("InputFX")) {
      if (const double db = i->num("gain")) t["trim"] = std::pow(10, std::clamp(db, -150.0, 60.0) / 20);
      if (const int mask = i->flag("invertPhaseL") | i->flag("invertPhaseR") << 1) t["phaseMask"] = mask;
    }
    if (Xml* r = c.byId("RecordUnit")) if (Xml* rp = r->byId("recordPort")) if (Xml* d = rp->byId("data"); d && d->flag("recordArmed")) t["recArm"] = true;
    if (Xml* pn = c.byId("Panner"); pn && pn->num("stereoMode") == 1) {
      t["panMode"] = "DUAL";
      t["pan"] = std::clamp(1 - 2 * pn->num("panX1", 1), -1.0, 1.0);
      t["panR"] = std::clamp(1 - 2 * pn->num("panX2", 0), -1.0, 1.0);
    }
    for (const auto& [box, pos] : {std::pair{"Inserts", "PRE_FADER"}, std::pair{"PostFaderInserts", "POST_FADER"}})
      if (Xml* b = c.byId(box)) {
        int i = 0;
        for (auto& s : b->kids) {
          if (s.tag != "Attributes" || s.has("x:id")) continue;  // Presets, Combinator: rack state
          json f = insert(s, "fx_" + key + "_" + box + std::to_string(i++), pos);
          if (const std::string u = jstr(f["extra"]["song"], "deviceUid"); !u.empty()) fxTrack[QString::fromStdString(u)] = tid;
          t["fx"]["slots"].push_back(f);
        }
      }
    if (Xml* fx = c.byId("AudioBusMixFX")) for (auto& s : fx->kids) if (!s.has("x:id")) warn("Mix engine effects are kept in the file but not shown");
    unknownKids(c, {"speakerType", "uniqueID", "Automation", "Inserts", "PostFaderInserts", "AudioClick", "InputFX", "Panner", "destination", "RecordUnit", "Sends",
      "VCATarget", "AudioBusMixFX", "Attribute", "sideChainInput", "instrumentOut"}, "Channel");
  }

  json* track(const std::string& id) { if (p["master"]["id"] == id) return &p["master"]; for (auto& t : p["tracks"]) if (t["id"] == id) return &t; return nullptr; }

  void mixer() {
    struct Ch { Xml* x; QString uid, group; };
    std::vector<Ch> all;
    std::map<QString, Xml*> byUid;
    if (Xml* d = m.doc(kMixer)) d->walk([&](Xml& g) {
      for (auto& c : g.kids) if (c.tag.endsWith("Channel")) {
        QString uid = uidOf(c.byId("uniqueID"));
        if (uid.isEmpty()) uid = c.at("uid");
        all.push_back({&c, uid, g.tag == "ChannelGroup" ? g.at("name") : QString()});
        byUid[uid] = &c;
      }
    });
    // instruments: music track channel -> device (destination) and audio channel (instrumentOut)
    std::map<QString, Xml*> synths;
    if (Xml* d = m.doc(kSynths)) for (auto& s : d->kids) if (Xml* dev = s.byId("deviceData")) synths[uidOf(dev->byId("uniqueID"))] = &s;
    std::map<QString, std::string> synthOwner;
    if (Xml* d = m.doc(kMusicDev)) d->walk([&](Xml& c) {
      if (c.tag != "MusicTrackChannel") return;
      const auto it = chanTrack.find(uidOf(c.byId("uniqueID")));
      if (it == chanTrack.end()) return;
      json& t = *track(it->second);
      const std::string tid = t["id"];
      m.node["mc:" + tid] = &c;
      for (const char* k : {"mute", "solo", "soloSafe"}) if (c.flag(k)) t[k] = true;
      if (Xml* r = c.byId("RecordUnit")) if (Xml* rp = r->byId("recordPort")) if (Xml* dt = rp->byId("data"); dt && dt->flag("recordArmed")) t["recArm"] = true;
      if (Xml* in = c.byId("Inserts")) for (auto& s : in->kids) if (!s.has("x:id")) warn("Note effects are kept in the file but not shown");
      if (c.num("transpose")) t["midiTranspose"] = int(c.num("transpose"));
      const QString dev = objectUid(c.byId("destination"));
      if (const auto s = synths.find(dev); s != synths.end()) {
        if (const auto o = synthOwner.find(dev); o != synthOwner.end()) {  // several tracks play one instrument
          t["kind"] = "MIDI";
          t["output"] = {{"kind", "NONE"}};
          t["sends"].push_back({{"id", "snd_" + tid + "_midi"}, {"targetTrackId", o->second}, {"kind", "MIDI"}});
          return;
        }
        synthOwner[dev] = tid;
        json f = insert(*s->second, "fx_" + tid + "_inst", "PRE_FADER");
        f["extra"]["song"]["instrument"] = true;
        m.node["syn:" + tid] = s->second;
        t["fx"]["slots"].push_back(f);
      }
      const QString out = objectUid(c.byId("instrumentOut"));
      if (byUid.count(out) && !chanTrack.count(out)) chanTrack[out] = tid;
    });
    // hardware outputs: "Main" (or the first) is the master
    std::vector<Ch*> outs;
    for (auto& c : all) if (c.x->tag == "AudioOutputChannel") outs.push_back(&c);
    Ch* main = outs.empty() ? nullptr : outs[0];
    for (Ch* c : outs) if (c->x->at("label") == u"Main" || c->x->at("name") == u"Main") { main = c; break; }
    if (main) {
      p["master"]["name"] = main->x->at("label", main->x->at("name")).toStdString();
      chanTrack[main->uid] = "master";
      channelInto(*main->x, p["master"], "master");
      p["master"].erase("color");
    }
    for (auto& c : all) {
      const QString& tag = c.x->tag;
      if (tag == "AudioInputChannel" || tag == "AudioListenBusChannel" || c.group == "AudioListenBus" || c.x == (main ? main->x : nullptr)) continue;
      const QString label = c.x->at("label", c.x->at("name"));
      if (tag == "AudioOutputChannel") { warn("Hardware output \"" + label + "\" is kept in the file but not shown"); continue; }
      const std::string key = c.uid.isEmpty() ? "n" + std::to_string(&c - all.data()) : hexId(c.uid);
      if (const auto it = chanTrack.find(c.uid); it != chanTrack.end() && !c.uid.isEmpty()) { channelInto(*c.x, *track(it->second), key); continue; }
      const char* kind = tag == "AudioGroupChannel" || tag == "BusChannel" ? "BUS" : tag == "AudioEffectChannel" || tag == "FXChannel" ? "AUX"
                       : tag == "AudioVCAChannel" || tag == "VCAChannel" ? "VCA" : tag.startsWith("AudioSynth") ? "BUS" : nullptr;
      if (!kind) { warn("Mixer channel \"" + label + "\" (" + tag + ") is kept in the file but not shown"); continue; }
      if (tag.startsWith("AudioSynth")) warn("Extra instrument output \"" + label + "\" is shown as a bus; its instrument does not feed it here");
      json t{{"id", "trk_" + key}, {"name", label.toStdString()}, {"kind", kind}};
      if (const auto it = m.ids.find(t["id"]); it != m.ids.end()) t["id"] = it->second;
      if (const auto it = m.assigned.find(c.x); it != m.assigned.end() && it->second != t["id"].get<std::string>()) { m.renamed[t["id"]] = it->second; t["id"] = it->second; }
      t["extra"]["song"] = {{"channelUid", c.uid.toStdString()}};
      chanTrack[c.uid] = t["id"];
      p["tracks"].push_back(t);
      channelInto(*c.x, p["tracks"].back(), key);
    }
    // routing, once every channel is known
    for (auto& c : all) {
      const auto own = chanTrack.find(c.uid);
      if (own == chanTrack.end() || own->second == "master") continue;
      json& t = *track(own->second);
      if (m.at("ch:" + own->second) != c.x) continue;
      if (Xml* d = c.x->byId("destination")) {
        const QString u = objectUid(d);
        if (const auto it = chanTrack.find(u); it != chanTrack.end() && it->second != own->second)
          t["output"] = it->second == "master" ? json{{"kind", "MASTER"}} : json{{"kind", "TRACK"}, {"targetTrackId", it->second}};
        else {
          int hw = -1;
          for (size_t i = 0; i < outs.size(); ++i) if (outs[i]->uid == u) hw = int(i);
          if (hw >= 0) t["output"] = {{"kind", "HARDWARE"}, {"hw", {{"start", 2 * hw}, {"count", 2}}}};
          else { t["output"] = {{"kind", "MASTER"}}; warn("Output \"" + d->at("friendlyName") + "\" of a channel not found; routed to the master"); }
        }
      } else if (t["kind"] != "VCA") t["output"] = {{"kind", "MASTER"}};
      if (Xml* v = c.x->byId("VCATarget")) if (Xml* vt = v->byId("vcaTarget")) {
        const auto it = chanTrack.find(objectUid(vt));
        if (it != chanTrack.end()) t["vcaIds"].push_back(it->second); else warn("VCA of a channel not found");
      }
      if (Xml* s = c.x->byId("Sends")) {
        int i = 0;
        for (auto& k : s->kids) {
          if (k.tag != "Attributes" || k.has("x:id")) continue;
          Xml* d = k.byId("destination");
          const QString u = objectUid(d);
          json o{{"id", m.id(k, "snd_" + hexId(c.uid) + "_" + std::to_string(i++))}, {"level", std::max(0.0, k.num("level", 1))}, {"point", k.flag("prefader") ? "PRE_FADER" : "POST_FADER"}};
          if (k.has("pan")) o["pan"] = std::clamp(1 - 2 * k.num("pan", 0.5), -1.0, 1.0);
          if (k.flag("bypass")) o["mute"] = true;
          if (const auto it = chanTrack.find(u); it != chanTrack.end()) o["targetTrackId"] = it->second;
          else if (const auto f = fxTrack.find(u); f != fxTrack.end()) { o["targetTrackId"] = f->second; o["sidechain"] = true; }
          else { warn("Send to \"" + (d ? d->at("friendlyName") : QString()) + "\": destination not found, kept in the file but not shown"); m.node.erase(o["id"].get<std::string>()); continue; }
          t["sends"].push_back(o);
        }
      }
    }
  }

  void automation() {
    Xml* s = m.doc(kSong);
    s->walk([&](Xml& r) {
      if (r.tag != "AutomationRegion") return;
      const QString ident = r.at("identity");
      Xml* url = r.byId("points");
      const QString entry = url ? mediaEntry(m.zip, url->at("url")) : QString();
      const QByteArray* data = entry.isEmpty() ? nullptr : m.zip.find(entry);
      if (!data) return;
      used << entry;
      try {
        const Ubj u = Ubj::parse(*data);
        const Ubj* ev = u.get("events");
        if (!ev) return;
        const QString prefix = "param:///AudioMixer/", suffix = ident.section('/', -1).toLower();
        const char* target = suffix == "volume" ? "volume" : suffix.contains("pan") ? "pan" : suffix == "mute" ? "mute" : nullptr;
        const QString uid = ident.startsWith(prefix) ? ident.mid(prefix.size()).section('/', 0, 0) : QString();
        const auto it = chanTrack.find(uid);
        const bool direct = ident.count('/') == prefix.count('/') + 1;  // deeper paths are plug-in parameters
        if (!target || !direct || it == chanTrack.end()) {
          if (ev->items.size() > 1) warn("Automation of \"" + r.at("title", ident) + "\" is kept in the file but not shown");
          return;
        }
        const std::string t = target;
        m.node["env:" + it->second + ":" + t] = &r;
        if (ev->items.size() < 2) return;  // every channel carries a one-point envelope that repeats its fader
        json lane{{"id", "aut_" + it->second + "_" + t}, {"target", t}, {"timeBase", "BEATS"}, {"points", json::array()}, {"min", t == "pan" ? -1.0 : 0.0}, {"max", t == "volume" ? 1 / kEnvPerGain : 1.0}};
        for (const auto& pt : ev->items) {
          const double v = pt.value.num("value", 0), q = pt.value.num("start", 0);
          if (q >= kScratchQn) continue;
          lane["points"].push_back({{"time", q}, {"value", t == "volume" ? std::max(0.0, v / kEnvPerGain) : t == "pan" ? std::clamp(1 - 2 * v, -1.0, 1.0) : v >= 0.5 ? 1.0 : 0.0}});
        }
        (*track(it->second))["automation"].push_back(lane);
      } catch (const FormatError& e) { warn("Automation data is damaged: " + QString(e.what())); }
    });
  }

  void transport() {
    Xml* x = m.doc(kTransport);
    if (!x) return;
    const double a = x->num("loopStart"), b = x->num("loopEnd");  // seconds, unlike events
    if (b > a) p["loop"] = {{"start", a}, {"end", b}, {"enabled", x->flag("loopActive")}, {"timeBase", "TIME"}};
    p["transport"]["cursor"] = std::max(0.0, x->num("position"));
  }

  void leftovers() {
    // View state and hardware set-up: nothing to tell the user about.
    static const QStringList quiet{"Workspace/", "Song/editor.xml", "Devices/", "settings.xml", "notepad.xml", "artwork", "OpenStudio/", "Settings/"};
    QStringList kept;
    for (const auto& e : m.zip.entries) {
      if (used.contains(e.name) || m.docs.count(e.name) || e.name == kNotes || e.name.endsWith('/') || e.data.isEmpty()) continue;
      if (std::any_of(quiet.begin(), quiet.end(), [&](const QString& q) { return e.name.startsWith(q); })) continue;
      const QString top = e.name.section('/', 0, 0);
      if (!kept.contains(top)) kept << top;
    }
    if (!kept.isEmpty()) warn("Kept in the file but not read: " + kept.join(", "));
    if (const QByteArray* n = m.zip.find("notepad.xml")) if (QRegularExpression(" text=\"[^\"]").match(QString::fromUtf8(*n)).hasMatch()) warn("Channel notes are kept in the file but not shown");
    if (!scratch.empty()) { p["extra"]["song"]["scratch"] = scratch; warn("Scratch pads are kept apart from the timeline (project.extra.song.scratch)"); }
  }
};
}  // namespace

QString uidOf(const Xml* n) { return n ? n->at("uid") : QString(); }
QString objectUid(const Xml* c) { return c ? c->at("objectID").section('/', 0, 0) : QString(); }
std::string hexId(const QString& uid) {
  std::string o;
  for (const QChar c : uid) if (c.unicode() < 128 && (c.isLetterOrNumber() || c == '_')) o += char(c.toLower().unicode());
  return o;
}
QString mediaEntry(const Zip& z, const QString& url) {
  const QString pre = "media:///";
  if (!url.startsWith(pre)) return {};
  const QString raw = url.mid(pre.size()), dec = QUrl::fromPercentEncoding(raw.toUtf8());
  return z.find(raw) ? raw : z.find(dec) ? dec : QString();
}

std::string SongModel::id(Xml& n, const std::string& derived) {
  std::string out = derived;
  if (const auto a = assigned.find(&n); a != assigned.end()) { out = a->second; if (out != derived) renamed[derived] = out; }
  else if (const auto it = ids.find(derived); it != ids.end()) out = it->second;
  for (int i = 2; node.count(out) && node[out] != &n; ++i) out = derived + "~" + std::to_string(i);  // same UID twice in the file
  node[out] = &n;
  return out;
}
Xml* SongModel::tracksList() {
  Xml* s = doc(kSong);
  Xml* root = s ? s->byId("Root") : nullptr;
  if (!root && s) root = s->child("Attributes");
  Xml* t = root ? root->byId("Tracks") : nullptr;
  return t;
}

void SongModel::open(const QByteArray& archive) {
  zip = Zip::read(archive);
  if (!zip.find(kSong)) throw FormatError("not a session: Song/song.xml is missing");
  for (const QString& n : {kSong, kPool, kMixer, kMusicDev, kSynths, kTransport, kMeta}) {
    const QByteArray* d = zip.find(n);
    if (!d) { if (n != kTransport && n != kSynths) warn.add("Missing from the archive: " + n); continue; }
    try { docs[n] = Xml::parse(*d); }
    catch (const FormatError& e) {
      if (n == kSong) throw FormatError(std::string("Song/song.xml: ") + e.what());
      warn.add(n + " is damaged and was not read: " + e.what());
    }
  }
  if (const QByteArray* d = zip.find(kIds)) {
    const json j = json::parse(d->begin(), d->end(), nullptr, false);
    if (j.is_object()) for (const auto& [k, v] : j.items()) if (v.is_string()) ids[k] = v;
  }
}

void SongModel::build(const QString& fallbackName) {
  node.clear();
  renamed.clear();
  project = json::parse(R"({"schemaVersion":1,"name":"","sampleRate":48000,"bitDepth":24,"tracks":[],"master":{"id":"master","name":"Main","kind":"MASTER",
    "volume":1.0,"output":{"kind":"HARDWARE","hw":{"start":0,"count":2}}},"markers":[],"regions":[],"chords":[],"keyEvents":[],"pool":{"sources":[]},"midiPool":[],"extra":{"song":{}}})");
  project["name"] = fallbackName.toStdString();
  Xml* song = doc(kSong);
  Xml* root = song->byId("Root");
  if (!root) root = song->child("Attributes");
  if (!root) throw FormatError("Song/song.xml has no session data");
  Builder b{*this, project};
  b.meta();
  b.time(*root);
  b.media();
  if (Xml* t = tracksList()) b.tracks(*t, ""); else warn.add("The session has no track list");
  b.folders();
  b.mixer();
  b.automation();
  b.transport();
  b.leftovers();
  if (const QByteArray* d = zip.find(kOwn)) {
    const json own = json::parse(d->begin(), d->end(), nullptr, false);
    for (json& s : project["pool"]["sources"]) if (const double bpm = jnum(jobj(own, "bpm"), jstr(s, "id").c_str()); bpm > 0) s["bpm"] = bpm;
    for (json& t : project["tracks"]) if (const json& x = jobj(jobj(own, "tracks"), jstr(t, "id").c_str()); x.is_object()) for (const auto& [k, v] : x.items()) if (k == "tempoMode" ? v.is_string() : v.is_number()) t["extra"][k] = v;
  }
}
}  // namespace tram::fmt

namespace tram {
using namespace fmt;

SongImport parseSong(const QByteArray& archive, const QString& path) {
  SongModel m;
  const QFileInfo fi(path);
  if (!path.isEmpty()) m.dir = fi.absolutePath();
  m.open(archive);
  m.build(path.isEmpty() ? QString("Untitled") : fi.completeBaseName());
  const QByteArray sha = QCryptographicHash::hash(archive, QCryptographicHash::Sha256).toHex();
  m.project["id"] = "prj_" + sha.left(16).toStdString();
  m.project["extra"]["song"]["path"] = path.isEmpty() ? "" : fi.absoluteFilePath().toStdString();
  m.project["extra"]["song"]["sha256"] = sha.toStdString();
  if (!m.dir.isEmpty()) m.project["root"] = m.dir.toStdString();
  return {std::move(m.project), m.warn.list()};
}
SongImport readSong(const QString& path) { return parseSong(readFile(path), path); }
}  // namespace tram
