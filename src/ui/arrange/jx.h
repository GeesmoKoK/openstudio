// Tolerant JSON readers: imported sessions may carry nulls or odd types where json::value() would throw.
#pragma once
#include <QString>
#include <string>
#include "core/doc.h"

namespace tram::jx {
inline const json& at(const json& j, const char* k) {
  static const json null;
  if (!j.is_object()) return null;
  auto it = j.find(k);
  return it == j.end() ? null : *it;
}
inline double d(const json& j, const char* k, double def = 0) { const json& v = at(j, k); return v.is_number() ? v.get<double>() : def; }
inline int i(const json& j, const char* k, int def = 0) { const json& v = at(j, k); return v.is_number() ? int(v.get<double>()) : def; }
inline bool b(const json& j, const char* k, bool def = false) { const json& v = at(j, k); return v.is_boolean() ? v.get<bool>() : def; }
inline std::string s(const json& j, const char* k, const char* def = "") { const json& v = at(j, k); return v.is_string() ? v.get<std::string>() : def; }
inline QString q(const json& j, const char* k, const char* def = "") { return QString::fromStdString(s(j, k, def)); }
inline const json& arr(const json& j, const char* k) { static const json e = json::array(); const json& v = at(j, k); return v.is_array() ? v : e; }
// Writable array / object member, created when absent or null.
inline json& arr(json& j, const char* k) { json& v = j[k]; if (!v.is_array()) v = json::array(); return v; }
inline json& obj(json& j, const char* k) { json& v = j[k]; if (!v.is_object()) v = json::object(); return v; }
// ARGB int as stored by the model (signed 32 bit); 0 when unset.
inline quint32 argb(const json& j, const char* k = "color") { const json& v = at(j, k); return v.is_number() ? quint32(qint64(v.get<double>())) : 0; }
inline int toArgb(quint32 c) { return int(c); }
}  // namespace tram::jx
