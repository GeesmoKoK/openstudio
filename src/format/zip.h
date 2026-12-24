// Small ZIP container over zlib: stored + deflate, no ZIP64, no encryption. Every limit below throws FormatError.
#pragma once
#include <QByteArray>
#include <QString>
#include <stdexcept>
#include <vector>

namespace tram::fmt {
struct FormatError : std::runtime_error { using std::runtime_error::runtime_error; };

constexpr int kMaxEntries = 20000;
constexpr qint64 kMaxEntryBytes = 768LL << 20, kMaxTotalBytes = 1536LL << 20;

struct ZipEntry {
  QString name;            // '/'-separated, never absolute, never with ".."
  QByteArray data;
  quint16 method = 8;      // 0 stored, 8 deflate; kept on rewrite
  quint32 dosTime = 0x5a210000;
};

// ponytail: the whole archive is held uncompressed in memory; stream entries if DAWprojects near 1.5 GB show up.
class Zip {
 public:
  std::vector<ZipEntry> entries;
  static Zip read(const QByteArray& bytes);
  QByteArray write() const;
  const QByteArray* find(const QString& name) const;
  void put(const QString& name, QByteArray data, quint16 method = 8);   // replaces or appends
};

bool safeEntryName(const QString& name);
QByteArray readFile(const QString& path);                          // throws FormatError; bounded by kMaxTotalBytes
void writeFileAtomic(const QString& path, const QByteArray& data);
}  // namespace tram::fmt
