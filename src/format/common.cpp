#include "common.h"

#include <QDir>
#include <QLocale>
#include <QXmlStreamReader>
#include <algorithm>
#include <cmath>

namespace tram::fmt {
namespace {
constexpr int kMaxXmlDepth = 200;
constexpr qint64 kMaxXmlNodes = 3'000'000;

// Old session files contain HTML entities that XML does not define.
struct Entities : QXmlStreamEntityResolver {
  QString resolveUndeclaredEntity(const QString& n) override {
    static const QHash<QString, char16_t> m{{"nbsp", 0xA0}, {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122}, {"hellip", 0x2026}, {"ndash", 0x2013},
      {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}};
    const auto it = m.find(n);
    return it == m.end() ? QString() : QString(QChar(*it));
  }
};
QByteArray escaped(const QString& s, bool attr) {
  QString o;
  o.reserve(s.size());
  for (qsizetype i = 0; i < s.size(); ++i) {
    const char16_t u = s[i].unicode();
    if (u == '&') o += "&amp;";
    else if (u == '<') o += "&lt;";
    else if (u == '>') o += "&gt;";
    else if (attr && u == '"') o += "&quot;";
    else if ((attr && (u == '\n' || u == '\t')) || u == '\r') o += QString("&#%1;").arg(int(u));
    else if (u < 0x20 && u != '\n' && u != '\t') continue;  // not allowed in XML 1.0
    else if (s[i].isHighSurrogate() && i + 1 < s.size() && s[i + 1].isLowSurrogate()) { o += s[i]; o += s[++i]; }
    else if (s[i].isSurrogate() || u == 0xFFFE || u == 0xFFFF) continue;
    else o += s[i];
  }
  return o.toUtf8();
}
void put(QByteArray& o, const Xml& x, int depth) {
  const QByteArray pad(depth, '\t');
  o += pad + '<' + x.tag.toUtf8();
  for (const auto& [k, v] : x.attrs) o += ' ' + k.toUtf8() + "=\"" + escaped(v, true) + '"';
  if (x.kids.empty() && x.text.isEmpty()) { o += "/>\n"; return; }
  o += '>' + escaped(x.text, false);
  if (!x.kids.empty()) {
    o += '\n';
    for (const auto& k : x.kids) put(o, k, depth + 1);
    o += pad;
  }
  o += "</" + x.tag.toUtf8() + ">\n";
}
}  // namespace

Xml Xml::parse(const QByteArray& bytes) {
  QXmlStreamReader r(bytes);
  r.setNamespaceProcessing(false);  // accepts the undeclared x: prefix
  Entities ent;
  r.setEntityResolver(&ent);
  Xml root;
  std::vector<Xml*> stack;
  qint64 nodes = 0;
  while (!r.atEnd()) {
    switch (r.readNext()) {
      case QXmlStreamReader::DTD: throw FormatError("XML: document types are not allowed");
      case QXmlStreamReader::StartElement: {
        if (int(stack.size()) >= kMaxXmlDepth || ++nodes > kMaxXmlNodes) throw FormatError("XML: document too complex");
        Xml* x = stack.empty() ? &root : &stack.back()->kids.emplace_back();
        x->tag = r.qualifiedName().toString();
        for (const auto& a : r.attributes()) x->attrs.append({a.qualifiedName().toString(), a.value().toString()});
        stack.push_back(x);
        break;
      }
      case QXmlStreamReader::EndElement: stack.pop_back(); break;
      case QXmlStreamReader::Characters:
        if (!stack.empty() && !r.isWhitespace()) stack.back()->text += r.text();
        break;
      default: break;
    }
  }
  if (r.hasError()) throw FormatError("XML: " + r.errorString().toStdString() + " (line " + std::to_string(r.lineNumber()) + ")");
  if (root.tag.isEmpty()) throw FormatError("XML: empty document");
  return root;
}
QByteArray Xml::write(bool bom) const {
  QByteArray o = bom ? "\xEF\xBB\xBF" : "";
  o += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
  put(o, *this, 0);
  return o;
}
bool Xml::has(const QString& n) const { return std::any_of(attrs.begin(), attrs.end(), [&](const auto& a) { return a.first == n; }); }
QString Xml::at(const QString& n, const QString& def) const { for (const auto& a : attrs) if (a.first == n) return a.second; return def; }
double Xml::num(const QString& n, double def) const {
  bool ok = false;
  const double v = at(n).toDouble(&ok);
  return ok && std::isfinite(v) ? v : def;
}
void Xml::set(const QString& n, const QString& v) { for (auto& a : attrs) if (a.first == n) { a.second = v; return; } attrs.append({n, v}); }
void Xml::set(const QString& n, double v) { set(n, numText(v)); }
void Xml::drop(const QString& n) { attrs.removeIf([&](const auto& a) { return a.first == n; }); }
Xml* Xml::byId(const QString& id) { for (auto& k : kids) if (k.at("x:id") == id) return &k; return nullptr; }
Xml* Xml::child(const QString& t) { for (auto& k : kids) if (k.tag == t) return &k; return nullptr; }
Xml& Xml::add(const QString& t, const QList<std::pair<QString, QString>>& a) { Xml& k = kids.emplace_back(); k.tag = t; k.attrs = a; return k; }
Xml& Xml::ensure(const QString& t, const QString& xid) { if (Xml* k = byId(xid)) return *k; return add(t, {{"x:id", xid}}); }
bool Xml::remove(const Xml* kid) {
  for (auto it = kids.begin(); it != kids.end(); ++it) if (&*it == kid) { kids.erase(it); return true; }
  return false;
}
QString numText(double v) {
  if (!std::isfinite(v)) return "0";
  if (v == std::floor(v) && std::abs(v) < 1e15) return QString::number(qint64(v));
  return QString::number(v, 'g', QLocale::FloatingPointShortest);
}

// ---- time ----
Tempo::Tempo(const json& p) {
  const json& map = jobj(p, "tempoMap");
  const json& t = jarr(map, "tempi");
  auto bpmOf = [](const json& x) { return std::clamp(jnum(x, "bpm", 120), 1.0, 10000.0); };
  for (size_t i = 0; i < t.size(); ++i) {
    const bool last = i + 1 == t.size();
    const double b0 = bpmOf(t[i]), b1 = last ? b0 : bpmOf(t[i + 1]);
    const double q0 = segs_.empty() ? 0 : jnum(t[i], "qn"), q1 = last ? INFINITY : jnum(t[i + 1], "qn");
    if (q1 <= q0) continue;
    segs_.push_back({q0, q1, b0, b1, !last && jstr(t[i], "shape", "STEP") != "STEP" && std::abs(b1 - b0) > 1e-9});
  }
  if (segs_.empty()) segs_.push_back({0, INFINITY, 120, 120, false});
  double q = 0, len = 4;
  int bar = 0;
  for (const auto& s : jarr(map, "timeSigs")) {
    const int b = std::max(bar, int(std::clamp(jnum(s, "bar"), 0.0, 1e8)));
    q += double(b - bar) * len;
    bar = b;
    len = 4 * std::max(1.0, jnum(s, "num", 4)) / std::max(1.0, jnum(s, "den", 4));
    sigs_.push_back({bar, q, len});
  }
  if (sigs_.empty()) sigs_.push_back({0, 0, 4});
}
double Tempo::secs(const Seg& s, double dq) {
  if (!s.ramp) return dq * 60 / s.b0;
  const double k = (s.b1 - s.b0) / (s.q1 - s.q0);
  return 60 / k * std::log((s.b0 + k * dq) / s.b0);
}
double Tempo::sec(double qn) const {
  if (qn <= 0) return qn * 60 / segs_[0].b0;
  double t = 0;
  for (const Seg& s : segs_) { if (qn <= s.q1) return t + secs(s, qn - s.q0); t += secs(s, s.q1 - s.q0); }
  return t;
}
double Tempo::qn(double sec) const {
  if (sec <= 0) return sec * segs_[0].b0 / 60;
  for (const Seg& s : segs_) {
    const double len = std::isfinite(s.q1) ? secs(s, s.q1 - s.q0) : INFINITY;
    if (sec <= len) {
      if (!s.ramp) return s.q0 + sec * s.b0 / 60;
      const double k = (s.b1 - s.b0) / (s.q1 - s.q0);
      return s.q0 + s.b0 / k * (std::exp(sec * k / 60) - 1);
    }
    sec -= len;
  }
  return 0;
}
double Tempo::bpm(double qn) const {
  for (const Seg& s : segs_) if (qn < s.q1) return s.ramp ? s.b0 + (s.b1 - s.b0) * std::max(0.0, qn - s.q0) / (s.q1 - s.q0) : s.b0;
  return segs_.back().b0;
}
double Tempo::barToQn(int bar) const {
  const Sig* s = &sigs_[0];
  for (const Sig& x : sigs_) if (x.bar <= bar) s = &x;
  return s->qn + (bar - s->bar) * s->len;
}
int Tempo::qnToBar(double qn, bool* exact) const {
  const Sig* s = &sigs_[0];
  for (const Sig& x : sigs_) if (x.qn <= qn + 1e-6) s = &x;
  const double b = (qn - s->qn) / s->len;
  if (exact) *exact = std::abs(b - std::round(b)) < 1e-6;
  return s->bar + int(std::clamp(std::ceil(b - 1e-6), 0.0, 1e8));
}
json barSigs(const std::vector<std::tuple<double, int, int>>& sigs, bool* moved) {
  json out = json::array();
  for (const auto& [qn, num, den] : sigs) {
    bool exact = qn < 1e-6;
    const int bar = out.empty() ? 0 : Tempo(json{{"tempoMap", {{"timeSigs", out}}}}).qnToBar(qn, &exact);
    if (moved && !exact) *moved = true;
    if (!out.empty() && out.back()["bar"] == bar) out.erase(out.size() - 1);
    out.push_back({{"bar", bar}, {"num", std::clamp(num, 1, 255)}, {"den", std::clamp(den, 1, 128)}});
  }
  if (out.empty()) out.push_back({{"bar", 0}, {"num", 4}, {"den", 4}});
  return out;
}

// ---- json ----
double jnum(const json& o, const char* k, double def) {
  if (!o.is_object()) return def;
  const auto it = o.find(k);
  if (it == o.end() || !it->is_number()) return def;
  const double v = it->get<double>();
  return std::isfinite(v) ? v : def;
}
std::string jstr(const json& o, const char* k, const char* def) {
  if (!o.is_object()) return def;
  const auto it = o.find(k);
  return it != o.end() && it->is_string() ? it->get<std::string>() : std::string(def);
}
bool jbool(const json& o, const char* k, bool def) {
  if (!o.is_object()) return def;
  const auto it = o.find(k);
  return it != o.end() && it->is_boolean() ? it->get<bool>() : def;
}
const json& jarr(const json& o, const char* k) {
  static const json e = json::array();
  if (!o.is_object()) return e;
  const auto it = o.find(k);
  return it != o.end() && it->is_array() ? *it : e;
}
const json& jobj(const json& o, const char* k) {
  static const json null;
  if (!o.is_object()) return null;
  const auto it = o.find(k);
  return it != o.end() && it->is_object() ? *it : null;
}

double clipPosQn(const json& c, const Tempo& t) { const double p = jnum(c, "position"); return jstr(c, "timeBase", "TIME") == "BEATS" ? p : t.qn(p); }
double clipLenQn(const json& c, const Tempo& t) {
  const double p = jnum(c, "position"), l = jnum(c, "length");
  return jstr(c, "timeBase", "TIME") == "BEATS" ? l : t.qn(p + l) - t.qn(p);
}
const json* activeTake(const json& c) {
  const json& t = jarr(c, "takes");
  const double i = jnum(c, "activeTake");
  return i >= 0 && i < double(t.size()) ? &t[size_t(i)] : nullptr;
}
const json* midiOf(const json& p, const json& take) {
  const json& s = jobj(take, "source");
  if (jstr(s, "kind") != "MIDI") return nullptr;
  if (const json& m = jobj(s, "midi"); m.is_object()) return &m;
  const std::string id = jstr(s, "midiId");
  for (const auto& m : jarr(p, "midiPool")) if (jstr(m, "id") == id) return &m;
  return nullptr;
}
QString mediaPath(const json& p, const json& src) {
  const QString s = jq(src, "path"), root = jq(p, "root");
  return s.isEmpty() || root.isEmpty() || QDir::isAbsolutePath(s) ? s : QDir::cleanPath(root + '/' + s);
}
QStringList Warnings::list() const {
  QStringList l;
  for (const auto& s : order) l << (count[s] > 1 ? s + QString(" (%1 times)").arg(count[s]) : s);
  return l;
}
QString safeName(QString s, const QString& fallback) {
  for (QChar& c : s) if (c.unicode() < 0x20 || QStringLiteral("/\\:*?\"<>|").contains(c)) c = '_';
  s = s.trimmed().left(80);
  while (s.endsWith('.') || s.endsWith(' ')) s.chop(1);
  return s.isEmpty() ? fallback : s;
}
// VST3 .vstpreset container (public layout: header, chunks, chunk list) from the plug-in host's own blob.
QByteArray toVstPreset(const QByteArray& state, const QString& classId) {
  if (state.startsWith("VST3")) return state;
  if (!state.startsWith("PST1") || state.size() < 12 || classId.size() != 32) return {};
  auto le32 = [&](qsizetype p) { quint32 v = 0; for (int i = 3; i >= 0; --i) v = v << 8 | uchar(state[p + i]); return qint64(v); };
  const qint64 cl = le32(4);
  if (12 + cl > state.size()) return {};
  const qint64 kl = le32(8 + cl);
  if (12 + cl + kl > state.size()) return {};
  auto put = [](QByteArray& o, quint64 v, int n) { for (int i = 0; i < n; ++i) o.append(char(v >> (8 * i))); };
  QByteArray o = "VST3";
  put(o, 1, 4);
  o += classId.toLatin1();
  put(o, quint64(48 + cl + kl), 8);
  o += state.mid(8, cl) + state.mid(12 + cl, kl) + "List";
  put(o, kl ? 2 : 1, 4);
  o += "Comp"; put(o, 48, 8); put(o, quint64(cl), 8);
  if (kl) { o += "Cont"; put(o, quint64(48 + cl), 8); put(o, quint64(kl), 8); }
  return o;
}
}  // namespace tram::fmt
