// WAV loading helpers
#include "sonora/dsp_api.h"
#include <cstdio>
#include <cstring>
namespace sonora { namespace dsp {
bool loadWavMemory(const uint8_t* b, size_t n, WavData& o) {
  if (n < 44 || std::memcmp(b, "RIFF", 4) || std::memcmp(b + 8, "WAVE", 4)) return false;
  size_t pos = 12; int fmt = 0, ch = 0, bits = 0, sr = 0; const uint8_t* data = nullptr; size_t dlen = 0;
  while (pos + 8 <= n) {
    uint32_t len; std::memcpy(&len, b + pos + 4, 4); const uint8_t* c = b + pos + 8;
    if (!std::memcmp(b + pos, "fmt ", 4) && pos + 8 + 16 <= n) { uint16_t f, c2, bt; uint32_t s; std::memcpy(&f, c, 2); std::memcpy(&c2, c + 2, 2); std::memcpy(&s, c + 4, 4); std::memcpy(&bt, c + 14, 2); fmt = f; ch = c2; sr = (int)s; bits = bt;
      if (fmt == 0xFFFE && len >= 26) { uint16_t sub; std::memcpy(&sub, c + 24, 2); fmt = sub; } }
    else if (!std::memcmp(b + pos, "data", 4)) { data = c; dlen = std::min<size_t>(len, n - pos - 8); break; }
    pos += 8 + len + (len & 1);
  }
  if (!data || ch <= 0 || (fmt != 1 && fmt != 3)) return false;
  int bps = bits / 8; if (bps < 1 || bps > 4) return false; size_t frames = dlen / ((size_t)bps * ch);
  o.channels = ch; o.sampleRate = sr; o.frames = (int)frames; o.data.resize(frames * ch);
  for (size_t i = 0; i < frames * ch; ++i) {
    const uint8_t* s = data + i * bps; float v;
    if (fmt == 3 && bits == 32) { std::memcpy(&v, s, 4); }
    else if (bits == 8) v = ((int)s[0] - 128) / 128.f;
    else if (bits == 16) v = (int16_t)(s[0] | (s[1] << 8)) / 32768.f;
    else if (bits == 24) v = (int32_t)((s[0] << 8) | (s[1] << 16) | ((uint32_t)s[2] << 24)) / 2147483648.f;
    else { int32_t x; std::memcpy(&x, s, 4); v = x / 2147483648.f; }
    o.data[i] = v;
  }
  return true;
}
bool loadWavFile(const std::string& path, WavData& o) {
  FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
  std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET); if (n <= 0) { std::fclose(f); return false; }
  std::vector<uint8_t> buf((size_t)n); size_t r = std::fread(buf.data(), 1, buf.size(), f); std::fclose(f);
  return r == buf.size() && loadWavMemory(buf.data(), buf.size(), o);
}
}}
