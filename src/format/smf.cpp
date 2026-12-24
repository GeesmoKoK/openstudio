// Standard MIDI files.
#include <QHash>
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include "common.h"
#include "interchange.h"

namespace tram {
using namespace fmt;
namespace {
struct Cursor {
  const QByteArray& b;
  qsizetype p, end;
  bool more() const { return p < end; }
  int u8() { if (p >= end) throw FormatError("MIDI: unexpected end of data"); return uchar(b[p++]); }
  quint32 be(int n) { quint32 v = 0; while (n--) v = v << 8 | quint32(u8()); return v; }
  quint32 var() {
    quint32 v = 0;
    for (int i = 0; i < 4; ++i) { const int c = u8(); v = v << 7 | quint32(c & 0x7F); if (!(c & 0x80)) return v; }
    throw FormatError("MIDI: bad variable-length number");
  }
  QByteArray take(quint32 n) { if (n > quint64(end - p)) throw FormatError("MIDI: unexpected end of data"); p += n; return b.mid(p - n, n); }
};
QString metaText(const QByteArray& d) {
  const QString u = QString::fromUtf8(d);
  return u.contains(QChar::ReplacementCharacter) ? QString::fromLatin1(d) : u;
}

struct Out {  // one track of a file being written
  struct Ev { qint64 tick; int order; QByteArray bytes; };
  std::vector<Ev> evs;
  void add(double qn, int order, QByteArray bytes) {
    const double t = std::round(std::max(0.0, qn) * 960);
    if (t > 0x0FFFFFFF) throw FormatError("the project is too long for a MIDI file");
    evs.push_back({qint64(t), order, std::move(bytes)});
  }
  static QByteArray msg(std::initializer_list<int> l) { QByteArray o; for (int x : l) o.append(char(x)); return o; }
  static QByteArray var(quint32 v) {
    QByteArray o(1, char(v & 0x7F));
    while (v >>= 7) o.prepend(char((v & 0x7F) | 0x80));
    return o;
  }
  void meta(double qn, int type, const QByteArray& d) { add(qn, 0, msg({0xFF, type}) + var(quint32(d.size())) + d); }
  QByteArray chunk() {
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return std::pair(a.tick, a.order) < std::pair(b.tick, b.order); });
    QByteArray d;
    qint64 last = 0;
    for (const Ev& e : evs) { d += var(quint32(e.tick - last)) + e.bytes; last = e.tick; }
    d += QByteArray("\x00\xFF\x2F\x00", 4);
    QByteArray o = "MTrk";
    for (int i = 3; i >= 0; --i) o.append(char(d.size() >> (8 * i)));
    return o + d;
  }
};
}  // namespace

Imported parseMidi(const QByteArray& b, const QString& name) {
  Warnings warn;
  if (!b.startsWith("MThd") || b.size() < 14) throw FormatError("not a MIDI file");
  Cursor h{b, 4, b.size()};
  const quint32 hl = h.be(4);
  if (hl < 6 || hl > quint64(b.size() - 8)) throw FormatError("damaged MIDI header");
  const int format = int(h.be(2)), count = int(h.be(2)), div = int(h.be(2));
  if (div == 0) throw FormatError("damaged MIDI header: no time division");
  if (format > 2) throw FormatError("unknown MIDI file format");
  if (format == 2) warn.add("Independent patterns (format 2) were placed side by side");
  const bool smpte = div & 0x8000;
  double perQn = div;
  if (smpte) {
    const int fps = 256 - (div >> 8), sub = div & 0xFF;
    if (!sub) throw FormatError("damaged MIDI header: no time division");
    perQn = (fps == 29 ? 30000.0 / 1001 : fps) * sub / 2;  // ticks per quarter note at 120 BPM
    warn.add("Time is stored as film frames; imported at a fixed 120 BPM");
  }
  json p = json::parse(R"({"schemaVersion":1,"tracks":[],"markers":[],"keyEvents":[],"metadata":{}})");
  p["name"] = name.toStdString();
  std::map<double, double> tempi;
  std::map<double, std::pair<int, int>> sigs;
  struct Part { QString name; json notes = json::array(), events = json::array(); double end = 0; bool isInstrumentName = false; };
  std::vector<Part> parts;
  qsizetype at = 8 + hl;
  int serial = 0, index = 0;
  for (int i = 0; i < count; ++at) {
    if (at + 8 > b.size()) { warn.add("The file ends before its last track"); break; }
    Cursor c{b, at + 4, b.size()};
    const quint32 len = c.be(4);
    const bool isTrack = b.mid(at, 4) == "MTrk";
    if (c.p + qint64(len) > b.size()) warn.add("The file is cut short");
    c.end = std::min<qsizetype>(b.size(), c.p + len);
    at = c.end - 1;
    if (!isTrack) continue;  // foreign chunks are allowed and do not count
    ++i;
    std::map<int, Part> byCh;  // format 0 holds all channels in one track
    Part one;
    QString trackName;
    std::map<std::pair<int, int>, std::deque<std::pair<double, int>>> open;
    qint64 tick = 0;
    int status = 0;
    double q = 0;
    auto part = [&](int ch) -> Part& { return format == 0 ? byCh[ch] : one; };
    auto event = [&](Part& pt, const char* kind, int ch, int d1, int v) -> json& {
      pt.events.push_back({{"id", "ev_" + std::to_string(serial++)}, {"kind", kind}, {"positionQn", q}, {"channel", ch}, {"data1", d1}, {"value", v}});
      pt.end = std::max(pt.end, q);
      return pt.events.back();
    };
    auto close = [&](int ch, int key) {
      auto& l = open[{ch, key}];
      if (l.empty()) return false;
      Part& pt = part(ch);
      pt.notes.push_back({{"id", "nt_" + std::to_string(serial++)}, {"pitch", key}, {"velocity", l.front().second}, {"startQn", l.front().first}, {"lengthQn", std::max(1e-3, q - l.front().first)}, {"channel", ch}});
      pt.end = std::max(pt.end, q);
      l.pop_front();
      return true;
    };
    try {
      while (c.more()) {
        tick += c.var();
        q = double(tick) / perQn;
        int s = c.u8();
        if (s < 0x80) { if (status < 0x80) throw FormatError("MIDI: data without a status byte"); --c.p; s = status; }
        if (s < 0xF0) {
          status = s;
          const int ch = s & 15, d1 = c.u8() & 0x7F, kind = s >> 4, d2 = kind == 0xC || kind == 0xD ? 0 : c.u8() & 0x7F;
          if (kind == 9 && d2) open[{ch, d1}].push_back({q, d2});
          else if (kind == 8 || kind == 9) close(ch, d1);
          else if (kind == 0xA) event(part(ch), "POLY_PRESSURE", ch, d1, d2);
          else if (kind == 0xB) event(part(ch), "CC", ch, d1, d2);
          else if (kind == 0xC) event(part(ch), "PROGRAM", ch, 0, d1);
          else if (kind == 0xD) event(part(ch), "CHANNEL_PRESSURE", ch, 0, d1);
          else event(part(ch), "PITCH_BEND", ch, 0, (d1 | d2 << 7) - 8192);
        } else if (s == 0xF0 || s == 0xF7) {
          QByteArray d = c.take(c.var());
          if (s == 0xF0 && d.endsWith('\xF7')) d.chop(1);
          if (s == 0xF7) warn.add("A continued system-exclusive message was read as a separate one");
          event(format == 0 ? byCh[0] : one, "SYSEX", 0, 0, 0)["bytesBase64"] = d.toBase64().toStdString();
        } else if (s == 0xFF) {
          const int type = c.u8();
          const QByteArray d = c.take(c.var());
          auto u = [&](int k) { return int(uchar(d[k])); };
          if (type == 0x2F) break;
          if (type == 0x51 && d.size() >= 3) { if (const int us = u(0) << 16 | u(1) << 8 | u(2); us && !smpte) tempi[q] = 6e7 / us; }
          else if (type == 0x58 && d.size() >= 2) sigs[q] = {std::max(1, u(0)), 1 << std::min(u(1), 7)};
          else if (type == 0x59 && d.size() >= 2) {
            const int sf = std::clamp(int(qint8(d[0])), -7, 7);
            p["keyEvents"].push_back({{"position", q}, {"timeBase", "BEATS"}, {"root", fifthsToPc(u(1) ? sf + 3 : sf)}, {"scale", u(1) ? "minor" : "major"}});
          } else if (type == 0x03) trackName = metaText(d);
          else if (type == 0x06 || type == 0x07)
            p["markers"].push_back({{"id", "mrk_" + std::to_string(serial++)}, {"name", metaText(d).toStdString()}, {"position", q}, {"timeBase", "BEATS"}, {"kind", type == 6 ? "MARKER" : "CUE"}});
          else if (type == 0x02) p["metadata"]["copyright"] = metaText(d).toStdString();
          else if (type == 0x01 || type == 0x05) event(format == 0 ? byCh[0] : one, "TEXT", 0, type, 0)["text"] = metaText(d).toStdString();
          else if (type != 0x20 && type != 0x21 && type != 0x54 && type != 0x04) warn.add(QString("Meta event of type %1 ignored").arg(type));
        } else throw FormatError("MIDI: unknown status byte");
      }
    } catch (const FormatError& e) { warn.add(QString("Track %1 is damaged; read as far as possible (%2)").arg(index + 1).arg(e.what())); }
    for (auto& [k, l] : open) while (!l.empty()) { warn.add("A note without an end was closed at the end of its track"); close(k.first, k.second); }
    ++index;
    if (format == 0) for (auto& [ch, pt] : byCh) { pt.name = byCh.size() > 1 ? (trackName.isEmpty() ? name : trackName) + QString(" ch %1").arg(ch + 1) : trackName; parts.push_back(std::move(pt)); }
    else if (one.notes.empty() && one.events.empty()) { if (index == 1 && !trackName.isEmpty()) p["metadata"]["title"] = trackName.toStdString(); }
    else { one.name = trackName; parts.push_back(std::move(one)); }
  }
  json t = json::array();
  if (tempi.empty() || tempi.begin()->first > 0) t.push_back({{"qn", 0.0}, {"bpm", 120.0}});
  for (const auto& [q, bpm] : tempi) t.push_back({{"qn", q}, {"bpm", std::abs(bpm - std::round(bpm * 100) / 100) < 1e-3 ? std::round(bpm * 100) / 100 : bpm}, {"shape", "STEP"}});
  std::vector<std::tuple<double, int, int>> sg;
  if (!sigs.empty() && sigs.begin()->first > 0) sg.push_back({0, 4, 4});
  for (const auto& [q, s] : sigs) sg.push_back({q, s.first, s.second});
  bool moved = false;
  p["tempoMap"] = {{"tempi", t}, {"timeSigs", barSigs(sg, &moved)}};
  if (moved) warn.add("A time signature change inside a bar was moved to a bar line");
  const Tempo tm(p);
  int n = 0;
  for (Part& pt : parts) {
    const std::string k = std::to_string(++n), nm = pt.name.isEmpty() ? "Track " + k : pt.name.toStdString();
    const double len = std::max(tm.barToQn(tm.qnToBar(pt.end)), tm.barToQn(1));
    json midi{{"id", "mid_" + k}, {"name", nm}, {"lengthQn", len}, {"notes", std::move(pt.notes)}, {"events", std::move(pt.events)}};
    json take{{"id", "tke_" + k}, {"source", {{"kind", "MIDI"}, {"midi", std::move(midi)}}}};
    json clip{{"id", "clp_" + k}, {"name", nm}, {"position", 0.0}, {"length", len}, {"timeBase", "BEATS"}, {"takes", json::array({std::move(take)})}};
    p["tracks"].push_back({{"id", "trk_" + k}, {"name", nm}, {"kind", "INSTRUMENT"}, {"clips", json::array({std::move(clip)})}});
  }
  return {std::move(p), warn.list()};
}

Exported writeMidi(const json& p) {
  Warnings warn;
  const Tempo t(p);
  Out head;
  head.meta(0, 3, QByteArray::fromStdString(jstr(p, "name")));
  if (const std::string c = jstr(jobj(p, "metadata"), "copyright"); !c.empty()) head.meta(0, 2, QByteArray::fromStdString(c));
  auto tempo = [&](double q, double bpm) {
    const int us = int(std::clamp(std::round(6e7 / bpm), 1.0, 16777215.0));
    head.meta(q, 0x51, Out::msg({us >> 16, us >> 8 & 255, us & 255}));
  };
  const json& tempi = jarr(jobj(p, "tempoMap"), "tempi");
  if (tempi.empty()) tempo(0, 120);
  for (size_t i = 0; i < tempi.size(); ++i) {
    const double q = i ? jnum(tempi[i], "qn") : 0;
    tempo(q, jnum(tempi[i], "bpm", 120));
    if (i + 1 < tempi.size() && jstr(tempi[i], "shape", "STEP") != "STEP") {
      const double end = jnum(tempi[i + 1], "qn"), step = std::max(0.25, (end - q) / 4096);
      for (double x = q + step; x < end - 1e-9; x += step) tempo(x, t.bpm(x + step / 2));
      warn.add("Tempo ramps were written as steps");
    }
  }
  const json& sigs = jarr(jobj(p, "tempoMap"), "timeSigs");
  auto sig = [&](double q, int n, int d) {
    int lg = 0;
    while ((1 << lg) < d) ++lg;
    if ((1 << lg) != d) warn.add("A time signature whose denominator is not a power of two was rounded");
    head.meta(q, 0x58, Out::msg({std::clamp(n, 1, 255), lg, 24, 8}));
  };
  if (sigs.empty()) sig(0, 4, 4);
  for (const auto& s : sigs) sig(t.barToQn(int(jnum(s, "bar"))), int(jnum(s, "num", 4)), int(jnum(s, "den", 4)));
  auto pos = [&](const json& o, const char* def) { const double x = jnum(o, "position"); return jstr(o, "timeBase", def) == "BEATS" ? x : t.qn(x); };
  for (const auto& k : jarr(p, "keyEvents")) {
    const bool minor = jstr(k, "scale", "major") != "major";
    int f = ((int(jnum(k, "root")) * 7) % 12 + 12) % 12;
    if (minor) f -= 3;
    if (f > 7) f -= 12;
    head.meta(pos(k, "BEATS"), 0x59, Out::msg({f & 255, minor}));
  }
  for (const auto& m : jarr(p, "markers")) head.meta(pos(m, "TIME"), jstr(m, "kind") == "CUE" ? 7 : 6, QByteArray::fromStdString(jstr(m, "name")));

  std::vector<Out> tracks;
  for (const auto& tr : jarr(p, "tracks")) {
    Out o;
    bool any = false;
    o.meta(0, 3, QByteArray::fromStdString(jstr(tr, "name")));
    const json& lanes = jarr(tr, "lanes");
    for (const auto& c : jarr(tr, "clips")) {
      const json* take = activeTake(c);
      const json* m = take ? midiOf(p, *take) : nullptr;
      if (!m) continue;
      if (const double l = jnum(c, "lane", -1); jbool(c, "mute") || (l >= 0 && l < double(lanes.size()) && jbool(lanes[size_t(l)], "muted"))) { warn.add("Muted clips were left out"); continue; }
      any = true;
      const double a = clipPosQn(c, t), z = a + clipLenQn(c, t), off = jnum(*take, "startOffset"), period = std::max(1e-3, jnum(*m, "lengthQn", 4));
      const int shift = int(std::round(jnum(*take, "pitchSemis")));
      if (jnum(*take, "playRate", 1) != 1) warn.add("The play rate of MIDI clips was ignored");
      const int passes = jbool(c, "loopSource") ? int(std::min(100000.0, std::ceil((z - a + off) / period))) : 1;
      for (int k = 0; k < passes; ++k) {
        const double base = a - off + k * period;
        auto inside = [&](double q) { return q >= a - 1e-9 && q < z - 1e-9 && (passes == 1 || q < base + period - 1e-9); };
        for (const auto& n : jarr(*m, "notes")) {
          double s = base + jnum(n, "startQn"), e = std::min(z, s + jnum(n, "lengthQn", 0.25));
          const int key = int(jnum(n, "pitch", 60)) + shift, ch = int(jnum(n, "channel")) & 15;
          if (jbool(n, "muted") || key < 0 || key > 127) continue;
          if (!inside(s)) continue;
          o.add(s, 3, Out::msg({0x90 | ch, key, int(std::clamp(std::round(jnum(n, "velocity", 100) * (1 + jnum(*take, "velocityOffset"))), 1.0, 127.0))}));
          o.add(std::max(e, s + 1.0 / 960), 1, Out::msg({0x80 | ch, key, int(std::clamp(jnum(n, "releaseVelocity", 64), 0.0, 127.0))}));
        }
        std::map<std::tuple<std::string, int, int>, const json*> prev;
        std::vector<const json*> evs;
        for (const auto& e : jarr(*m, "events")) if (!jbool(e, "muted")) evs.push_back(&e);
        std::stable_sort(evs.begin(), evs.end(), [](const json* x, const json* y) { return jnum(*x, "positionQn") < jnum(*y, "positionQn"); });
        for (const json* e : evs) {
          const std::string kind = jstr(*e, "kind");
          const int ch = int(jnum(*e, "channel")) & 15, d1 = int(jnum(*e, "data1")) & 127;
          auto send = [&](double q, int v) {
            if (!inside(q)) return;
            const int v7 = std::clamp(v, 0, 127), pb = std::clamp(v + 8192, 0, 16383);
            if (kind == "CC") o.add(q, 2, Out::msg({0xB0 | ch, d1, v7}));
            else if (kind == "PITCH_BEND") o.add(q, 2, Out::msg({0xE0 | ch, pb & 127, pb >> 7}));
            else if (kind == "CHANNEL_PRESSURE") o.add(q, 2, Out::msg({0xD0 | ch, v7}));
            else if (kind == "POLY_PRESSURE") o.add(q, 2, Out::msg({0xA0 | ch, d1, v7}));
            else if (kind == "PROGRAM") o.add(q, 2, Out::msg({0xC0 | ch, v7}));
            else if (kind == "TEXT") o.meta(q, d1 ? d1 : 1, QByteArray::fromStdString(jstr(*e, "text")));
            else if (kind == "SYSEX") { const QByteArray d = QByteArray::fromBase64(QByteArray::fromStdString(jstr(*e, "bytesBase64"))) + '\xF7'; o.add(q, 2, Out::msg({0xF0}) + Out::var(quint32(d.size())) + d); }
            else warn.add("Events of type " + QString::fromStdString(kind) + " cannot be written to a MIDI file");
          };
          const double q = base + jnum(*e, "positionQn");
          const int v = int(jnum(*e, "value"));
          const json*& before = prev[{kind, ch, d1}];
          if (before && jstr(*before, "shape", "SQUARE") != "SQUARE") {  // a drawn ramp: spell out the values between
            const double q0 = base + jnum(*before, "positionQn");
            const int v0 = int(jnum(*before, "value")), n = int(std::min({double(std::abs(v - v0)), std::ceil((q - q0) * 32), 100000.0}));
            for (int i = 1; i < n; ++i) send(q0 + (q - q0) * i / n, v0 + int(std::round(double(v - v0) * i / n)));
          }
          send(q, v);
          before = e;
        }
      }
    }
    if (any) tracks.push_back(std::move(o));
    for (const auto& c : jarr(tr, "clips")) if (const json* k = activeTake(c); k && jstr(jobj(*k, "source"), "kind") == "AUDIO") warn.add("Audio cannot be written to a MIDI file");
  }
  if (tracks.size() > 65534) throw FormatError("too many tracks for a MIDI file");
  const int n = int(tracks.size()) + 1;
  Exported out;
  out.data = "MThd" + Out::msg({0, 0, 0, 6, 0, 1, n >> 8, n & 255, 960 >> 8, 960 & 255}) + head.chunk();
  for (Out& o : tracks) out.data += o.chunk();
  out.warnings = warn.list();
  return out;
}
}  // namespace tram
