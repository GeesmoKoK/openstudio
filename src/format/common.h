// Shared by the importers/exporters of this directory. Not for use outside src/format.
#pragma once
#include <QHash>
#include <QString>
#include <QStringList>
#include <list>
#include <nlohmann/json.hpp>
#include <tuple>
#include "zip.h"

namespace tram::fmt {
using json = nlohmann::json;

// Minimal ordered DOM. Prefixes are plain text: session files use x:id without declaring x.
struct Xml {
  QString tag;
  QList<std::pair<QString, QString>> attrs;
  QString text;
  std::list<Xml> kids;  // list: nodes keep their address while siblings come and go

  static Xml parse(const QByteArray& bytes);  // throws FormatError
  QByteArray write(bool bom = true) const;

  bool has(const QString& name) const;
  QString at(const QString& name, const QString& def = {}) const;
  double num(const QString& name, double def = 0) const;  // def when absent, malformed or not finite
  bool flag(const QString& name) const { return at(name) == u"1"; }
  void set(const QString& name, const QString& value);
  void set(const QString& name, double value);
  void drop(const QString& name);
  Xml* byId(const QString& xid);      // direct child with x:id
  Xml* child(const QString& tag);     // direct child by tag
  Xml& add(const QString& tag, const QList<std::pair<QString, QString>>& attrs = {});
  Xml& ensure(const QString& tag, const QString& xid);
  bool remove(const Xml* kid);
  template <class F> void walk(F f) { f(*this); for (auto& k : kids) k.walk(f); }
};
QString numText(double v);  // shortest text that reads back to v; integers without exponent

// Seconds <-> quarter notes. CURVE segments count as LINEAR, as AppContext does.
class Tempo {
 public:
  explicit Tempo(const json& project);
  double sec(double qn) const;
  double qn(double sec) const;
  double bpm(double qn) const;
  double barToQn(int bar) const;                      // 0-based
  int qnToBar(double qn, bool* exact = nullptr) const;
 private:
  struct Seg { double q0, q1, b0, b1; bool ramp; };
  struct Sig { int bar; double qn, len; };
  static double secs(const Seg&, double dq);
  std::vector<Seg> segs_;
  std::vector<Sig> sigs_;
};
// Turns [{qn,num,den}] into the model's bar-indexed timeSigs. Changes inside a bar move to the next bar line.
json barSigs(const std::vector<std::tuple<double, int, int>>& sigs, bool* moved);

// Tolerant getters: a wrong type counts as absent.
double jnum(const json& o, const char* key, double def = 0);
std::string jstr(const json& o, const char* key, const char* def = "");
bool jbool(const json& o, const char* key, bool def = false);
const json& jarr(const json& o, const char* key);
const json& jobj(const json& o, const char* key);
inline QString jq(const json& o, const char* key, const char* def = "") { return QString::fromStdString(jstr(o, key, def)); }

double clipPosQn(const json& clip, const Tempo& t);
double clipLenQn(const json& clip, const Tempo& t);
const json* activeTake(const json& clip);
const json* midiOf(const json& project, const json& take);  // inline or pooled source, nullptr if none
QString mediaPath(const json& project, const json& source);  // absolute

// Counted messages, so 300 clips with the same problem give one line.
struct Warnings {
  QStringList order;
  QHash<QString, int> count;
  void add(const QString& s) { if (!count[s]++) order << s; }
  QStringList list() const;
};

QString safeName(QString s, const QString& fallback);  // one path component, valid on every OS
QByteArray toVstPreset(const QByteArray& hostState, const QString& classId);  // empty if the blob is unknown
inline int fifthsToPc(int f) { return ((f * 7) % 12 + 12) % 12; }
}  // namespace tram::fmt
