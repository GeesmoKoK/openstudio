#include "ubjson.h"

#include <bit>
#include <cmath>

namespace tram::fmt {
namespace {
constexpr int kMaxDepth = 64;
constexpr qint64 kMaxNodes = 2'000'000;

int width(char t) {
  switch (t) { case 'i': case 'U': return 1; case 'I': return 2; case 'l': case 'd': return 4; case 'L': case 'D': return 8; }
  return 0;
}
bool isInt(char t) { return t == 'i' || t == 'U' || t == 'I' || t == 'l' || t == 'L'; }
qint64 asInt(char t, quint64 b) {
  switch (t) { case 'i': return qint8(b); case 'U': return quint8(b); case 'I': return qint16(b); case 'l': return qint32(b); }
  return qint64(b);
}
char fit(qint64 v) {
  return v >= -128 && v <= 127 ? 'i' : v >= 0 && v <= 255 ? 'U' : v >= -32768 && v <= 32767 ? 'I' : v >= INT32_MIN && v <= INT32_MAX ? 'l' : 'L';
}

struct Reader {
  const QByteArray& b;
  qsizetype p = 0;
  qint64 nodes = 0;
  char take() { if (p >= b.size()) throw FormatError("UBJSON: unexpected end"); return b[p++]; }
  quint64 raw(int n) { quint64 v = 0; while (n--) v = v << 8 | uchar(take()); return v; }
  void node() { if (++nodes > kMaxNodes) throw FormatError("UBJSON: too many values"); }
  qint64 len(char& t) {
    t = take();
    if (!isInt(t)) throw FormatError("UBJSON: bad length");
    const qint64 n = asInt(t, raw(width(t)));
    if (n < 0) throw FormatError("UBJSON: negative length");
    return n;
  }
  QByteArray text(char& t) {
    const qint64 n = len(t);
    if (n > b.size() - p) throw FormatError("UBJSON: unexpected end");
    p += n;
    return b.mid(p - n, n);
  }
  Ubj value(char t, int depth) {
    if (depth > kMaxDepth) throw FormatError("UBJSON: nested too deeply");
    node();
    Ubj u;
    u.type = t;
    switch (t) {
      case 'Z': case 'N': case 'T': case 'F': break;
      case 'i': case 'U': case 'I': case 'l': case 'L': case 'd': case 'D': u.bits = raw(width(t)); break;
      case 'C': u.str = QByteArray(1, take()); break;
      case 'S': case 'H': u.str = text(u.lenType); break;
      case '[': case '{': {
        const bool obj = t == '{';
        const char end = obj ? '}' : ']';
        qint64 n = -1;
        if (p < b.size() && b[p] == '$') { ++p; u.elemType = take(); }
        if (p < b.size() && b[p] == '#') { ++p; u.counted = true; n = len(u.lenType); }
        else if (u.elemType) throw FormatError("UBJSON: typed container without a count");
        for (qint64 i = 0; n < 0 || i < n;) {
          if (n < 0 && p < b.size() && b[p] == end) { ++p; break; }
          Ubj::Member m;
          if (p < b.size() && b[p] == 'N' && !u.elemType) {  // no-op: not counted, no key
            ++p;
            node();
            m.value.type = 'N';
            u.items.push_back(std::move(m));
            continue;
          }
          if (obj) m.key = text(m.keyLenType);
          m.value = value(u.elemType ? u.elemType : take(), depth + 1);
          u.items.push_back(std::move(m));
          ++i;
        }
        break;
      }
      default: throw FormatError("UBJSON: unknown marker");
    }
    return u;
  }
};

void putInt(QByteArray& o, char t, quint64 v) { for (int i = width(t) - 1; i >= 0; --i) o.append(char(v >> (8 * i))); }
void putLen(QByteArray& o, char t, qint64 n) {
  if (asInt(t, quint64(n)) != n) t = fit(n);  // edited: the old marker may be too small
  o.append(t);
  putInt(o, t, quint64(n));
}
void body(QByteArray& o, const Ubj& u) {
  switch (u.type) {
    case 'C': o += u.str; break;
    case 'S': case 'H': putLen(o, u.lenType, u.str.size()); o += u.str; break;
    case '[': case '{': {
      auto noop = [&](const Ubj::Member& m) { return m.value.type == 'N' && !u.elemType; };
      if (u.elemType) { o.append('$'); o.append(u.elemType); }
      if (u.counted) {
        qint64 n = 0;
        for (const auto& m : u.items) n += !noop(m);
        o.append('#');
        putLen(o, u.lenType, n);
      }
      for (const auto& m : u.items) {
        if (noop(m)) { o.append('N'); continue; }
        if (u.type == '{') { putLen(o, m.keyLenType, m.key.size()); o += m.key; }
        if (!u.elemType) o.append(m.value.type);
        body(o, m.value);
      }
      if (!u.counted) o.append(u.type == '{' ? '}' : ']');
      break;
    }
    default: putInt(o, u.type, u.bits);
  }
}
}  // namespace

Ubj Ubj::parse(const QByteArray& bytes) {
  Reader r{bytes};
  const char t = r.take();
  Ubj u = r.value(t, 0);
  if (r.p != bytes.size()) throw FormatError("UBJSON: data after the end of the document");
  return u;
}
QByteArray Ubj::encode() const { QByteArray o(1, type); body(o, *this); return o; }

Ubj Ubj::real(double v) { Ubj u; u.type = 'D'; u.bits = std::bit_cast<quint64>(v); return u; }
Ubj Ubj::integer(qint64 v) { Ubj u; u.type = fit(v); u.bits = quint64(v); return u; }
Ubj Ubj::string(const QByteArray& s) { Ubj u; u.type = 'S'; u.lenType = fit(s.size()); u.str = s; return u; }
Ubj Ubj::array() { Ubj u; u.type = '['; return u; }
Ubj Ubj::object() { Ubj u; u.type = '{'; return u; }

bool Ubj::isNumber() const { return width(type) > 0; }
double Ubj::num(double def) const {
  double v = def;
  if (type == 'D') v = std::bit_cast<double>(bits);
  else if (type == 'd') v = std::bit_cast<float>(quint32(bits));
  else if (isInt(type)) v = double(asInt(type, bits));
  else if (type == 'T' || type == 'F') v = type == 'T';
  return std::isfinite(v) ? v : def;
}
const Ubj* Ubj::get(const char* key) const {
  if (type == '{') for (const auto& m : items) if (m.key == key && m.value.type != 'N') return &m.value;
  return nullptr;
}
void Ubj::set(const char* key, Ubj v) {
  if (v.type != elemType) elemType = 0;  // no longer homogeneous
  if (Ubj* cur = get(key)) { *cur = std::move(v); return; }
  Member m;
  m.key = key;
  m.keyLenType = fit(m.key.size());
  m.value = std::move(v);
  items.push_back(std::move(m));
}
void Ubj::erase(const char* key) { std::erase_if(items, [&](const Member& m) { return m.key == key && m.value.type != 'N'; }); }
void Ubj::push(Ubj v) {
  if (v.type != elemType) elemType = 0;
  Member m;
  m.value = std::move(v);
  items.push_back(std::move(m));
}
}  // namespace tram::fmt
