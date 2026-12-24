// UBJSON tree that remembers how every value was encoded, so an unmodified tree re-encodes byte for byte.
#pragma once
#include <utility>
#include <vector>
#include "zip.h"

namespace tram::fmt {
struct Ubj {
  char type = 'Z';               // UBJSON marker: Z N T F i U I l L d D H C S [ {
  char lenType = 'i';            // integer marker used for a string length or a container count
  char elemType = 0;             // '$' type of an optimized container
  bool counted = false;          // '#' form
  quint64 bits = 0;              // number, big-endian bits right-aligned
  QByteArray str;                // S H, or C (one byte)
  struct Member;
  std::vector<Member> items;     // [ uses value only, { uses both. An 'N' item is a no-op marker that was in the file

  static Ubj parse(const QByteArray& bytes);
  QByteArray encode() const;

  static Ubj real(double v);           // 'D', what the session files use
  static Ubj integer(qint64 v);        // smallest marker that fits
  static Ubj string(const QByteArray& s);
  static Ubj array();
  static Ubj object();

  bool isNumber() const;
  double num(double def = 0) const;    // def for non-numbers and non-finite values
  const Ubj* get(const char* key) const;
  Ubj* get(const char* key) { return const_cast<Ubj*>(std::as_const(*this).get(key)); }
  double num(const char* key, double def) const { const Ubj* v = get(key); return v ? v->num(def) : def; }
  void set(const char* key, Ubj v);    // replaces in place or appends
  void erase(const char* key);
  void push(Ubj v);
};
struct Ubj::Member { char keyLenType = 'i'; QByteArray key; Ubj value; };
}  // namespace tram::fmt
