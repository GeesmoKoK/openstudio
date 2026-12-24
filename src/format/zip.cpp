#include "zip.h"

#include <QFile>
#include <QSaveFile>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <zlib.h>

namespace tram::fmt {
namespace {
quint16 u16(const QByteArray& b, qint64 p) { return qFromLittleEndian<quint16>(b.constData() + p); }
quint32 u32(const QByteArray& b, qint64 p) { return qFromLittleEndian<quint32>(b.constData() + p); }
void p16(QByteArray& o, quint16 v) { v = qToLittleEndian(v); o.append(reinterpret_cast<const char*>(&v), 2); }
void p32(QByteArray& o, quint32 v) { v = qToLittleEndian(v); o.append(reinterpret_cast<const char*>(&v), 4); }
quint32 crcOf(const QByteArray& d) { return quint32(crc32(0, reinterpret_cast<const Bytef*>(d.constData()), uInt(d.size()))); }

QByteArray inflateRaw(const char* src, quint32 n, quint32 size) {
  QByteArray out(size, Qt::Uninitialized);
  z_stream z{};
  if (inflateInit2(&z, -MAX_WBITS) != Z_OK) throw FormatError("zlib: cannot start");
  char spare;  // a zero-length entry still needs an output buffer
  z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(src));
  z.avail_in = n;
  z.next_out = reinterpret_cast<Bytef*>(size ? out.data() : &spare);
  z.avail_out = size ? size : 1;
  const int r = inflate(&z, Z_FINISH);
  const auto total = z.total_out;
  inflateEnd(&z);
  if (r != Z_STREAM_END || total != size) throw FormatError("damaged compressed data in archive");
  return out;
}
QByteArray deflateRaw(const QByteArray& d) {
  z_stream z{};
  if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) throw FormatError("zlib: cannot start");
  QByteArray out(qsizetype(deflateBound(&z, uLong(d.size()))), Qt::Uninitialized);
  z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(d.constData()));
  z.avail_in = uInt(d.size());
  z.next_out = reinterpret_cast<Bytef*>(out.data());
  z.avail_out = uInt(out.size());
  const int r = deflate(&z, Z_FINISH);
  out.truncate(qsizetype(z.total_out));
  deflateEnd(&z);
  if (r != Z_STREAM_END) throw FormatError("zlib: compression failed");
  return out;
}
}  // namespace

bool safeEntryName(const QString& name) {
  if (name.isEmpty() || name.size() > 4096 || name.contains(QChar(0))) return false;
  QString n = name;
  n.replace('\\', '/');
  if (n.startsWith('/') || (n.size() > 1 && n[1] == ':')) return false;
  for (const auto& part : n.split('/')) if (part == u"..") return false;
  return true;
}

Zip Zip::read(const QByteArray& b) {
  qint64 e = b.size() - 22;
  const qint64 stop = std::max<qint64>(0, e - 65535);
  while (e >= stop && u32(b, e) != 0x06054b50) --e;
  if (e < stop) throw FormatError("not a ZIP archive");
  const int count = u16(b, e + 10);
  const quint32 dirSize = u32(b, e + 12), dirOff = u32(b, e + 16);
  if (count == 0xFFFF || dirOff == 0xFFFFFFFFu) throw FormatError("ZIP64 archives are not supported");
  if (u16(b, e + 4) || u16(b, e + 8) != count) throw FormatError("multi-part ZIP archives are not supported");
  if (count > kMaxEntries) throw FormatError("archive has too many entries");
  if (qint64(dirOff) + dirSize > e) throw FormatError("damaged ZIP directory");
  Zip z;
  QSet<QString> seen;
  qint64 p = dirOff, total = 0;
  for (int i = 0; i < count; ++i) {
    if (p + 46 > e || u32(b, p) != 0x02014b50) throw FormatError("damaged ZIP directory");
    const quint16 flags = u16(b, p + 8), nl = u16(b, p + 28);
    const quint32 crc = u32(b, p + 16), cs = u32(b, p + 20), us = u32(b, p + 24), off = u32(b, p + 42);
    if (p + 46 + nl > e) throw FormatError("damaged ZIP directory");
    ZipEntry en;
    en.name = QString::fromUtf8(b.constData() + p + 46, nl);
    en.method = u16(b, p + 10);
    en.dosTime = u32(b, p + 12);
    p += 46 + nl + u16(b, p + 30) + u16(b, p + 32);
    const std::string shown = en.name.left(120).toStdString();
    if (!safeEntryName(en.name)) throw FormatError("unsafe path in archive: " + shown);
    if (seen.contains(en.name)) throw FormatError("duplicate entry in archive: " + shown);
    seen.insert(en.name);
    if (flags & 1) throw FormatError("encrypted entry in archive: " + shown);
    if (en.method != 0 && en.method != 8) throw FormatError("unsupported compression in archive: " + shown);
    if (us > kMaxEntryBytes || (total += us) > kMaxTotalBytes) throw FormatError("archive expands beyond the size limit");
    if (qint64(off) + 30 > b.size() || u32(b, off) != 0x04034b50) throw FormatError("damaged ZIP entry: " + shown);
    const qint64 at = qint64(off) + 30 + u16(b, off + 26) + u16(b, off + 28);
    if (at + cs > b.size()) throw FormatError("truncated ZIP entry: " + shown);
    if (en.method == 0) {
      if (cs != us) throw FormatError("damaged ZIP entry: " + shown);
      en.data = b.mid(at, us);
    } else {
      // deflate cannot expand more than ~1032:1, so a bigger claim is a lie and must not drive an allocation
      if (us > quint64(cs) * 1040 + 64) throw FormatError("damaged ZIP entry: " + shown);
      en.data = inflateRaw(b.constData() + at, cs, us);
    }
    if (crcOf(en.data) != crc) throw FormatError("checksum mismatch in archive: " + shown);
    z.entries.push_back(std::move(en));
  }
  return z;
}

QByteArray Zip::write() const {
  if (entries.size() > size_t(kMaxEntries)) throw FormatError("archive has too many entries");
  QByteArray out, dir;
  for (const auto& en : entries) {
    if (!safeEntryName(en.name)) throw FormatError("unsafe path in archive: " + en.name.toStdString());
    const QByteArray name = en.name.toUtf8(), comp = en.method == 8 ? deflateRaw(en.data) : en.data;
    if (qint64(out.size()) + comp.size() + name.size() + 30 > 0xFFFFFFF0LL) throw FormatError("archive would exceed 4 GB");
    const bool ascii = std::all_of(name.begin(), name.end(), [](char c) { return uchar(c) < 128; });
    QByteArray h;  // the part local and central headers share
    p16(h, 20); p16(h, ascii ? 0 : 0x800); p16(h, en.method); p32(h, en.dosTime);
    p32(h, crcOf(en.data)); p32(h, quint32(comp.size())); p32(h, quint32(en.data.size())); p16(h, quint16(name.size())); p16(h, 0);
    const quint32 at = quint32(out.size());
    p32(out, 0x04034b50); out += h; out += name; out += comp;
    p32(dir, 0x02014b50); p16(dir, 20); dir += h; p16(dir, 0); p16(dir, 0); p16(dir, 0); p32(dir, 0); p32(dir, at); dir += name;
  }
  const quint32 at = quint32(out.size());
  out += dir;
  p32(out, 0x06054b50); p16(out, 0); p16(out, 0); p16(out, quint16(entries.size())); p16(out, quint16(entries.size()));
  p32(out, quint32(dir.size())); p32(out, at); p16(out, 0);
  return out;
}

const QByteArray* Zip::find(const QString& name) const {
  for (const auto& e : entries) if (e.name == name) return &e.data;
  return nullptr;
}
void Zip::put(const QString& name, QByteArray data, quint16 method) {
  for (auto& e : entries) if (e.name == name) { e.data = std::move(data); return; }
  entries.push_back({name, std::move(data), method});
}

QByteArray readFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) throw FormatError("cannot open " + path.toStdString() + ": " + f.errorString().toStdString());
  if (f.size() > kMaxTotalBytes) throw FormatError("file is too large: " + path.toStdString());
  return f.readAll();
}
void writeFileAtomic(const QString& path, const QByteArray& data) {
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
    throw FormatError("cannot write " + path.toStdString() + ": " + f.errorString().toStdString());
}
}  // namespace tram::fmt
