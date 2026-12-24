// Minimal lossless FLAC encoder: fixed blocksize 4096, FIXED predictors (order 0..4, best picked per channel),
// Rice-coded residual with partition-order search, independent or mid/side stereo (whichever is smaller).
// Output decodes bit-exactly with any FLAC decoder (tested against dr_flac).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio_file.h"

namespace sonora {
namespace {

struct BitWriter {
  std::vector<uint8_t> b;
  uint64_t acc = 0;
  int n = 0;
  void put(uint64_t v, int bits) {
    while (bits > 0) {
      int take = std::min(bits, 32);
      bits -= take;
      acc = (acc << take) | ((v >> bits) & ((1ull << take) - 1));
      n += take;
      while (n >= 8) { n -= 8; b.push_back((uint8_t)(acc >> n)); }
    }
  }
  void putSigned(int64_t v, int bits) { put((uint64_t)v & ((bits == 64) ? ~0ull : ((1ull << bits) - 1)), bits); }
  void unary(uint32_t q) {  // q zeros then a one
    while (q >= 32) { put(0, 32); q -= 32; }
    put(1, q + 1);
  }
  void align() { if (n) put(0, 8 - n); }
};

uint8_t crc8(const uint8_t* d, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; ++i) {
    c ^= d[i];
    for (int k = 0; k < 8; ++k) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
  }
  return c;
}
uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t c = 0;
  for (size_t i = 0; i < n; ++i) {
    c ^= (uint16_t)d[i] << 8;
    for (int k = 0; k < 8; ++k) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x8005) : (uint16_t)(c << 1);
  }
  return c;
}

void residualFixed(const int64_t* x, int n, int order, int64_t* r) {
  for (int i = order; i < n; ++i) {
    switch (order) {
      case 0: r[i] = x[i]; break;
      case 1: r[i] = x[i] - x[i - 1]; break;
      case 2: r[i] = x[i] - 2 * x[i - 1] + x[i - 2]; break;
      case 3: r[i] = x[i] - 3 * x[i - 1] + 3 * x[i - 2] - x[i - 3]; break;
      default: r[i] = x[i] - 4 * x[i - 1] + 6 * x[i - 2] - 4 * x[i - 3] + x[i - 4]; break;
    }
  }
}

inline uint64_t zig(int64_t v) { return v >= 0 ? (uint64_t)v << 1 : ((uint64_t)(-v) << 1) - 1; }

// bits for a rice partition with best param; returns bits, sets param
uint64_t riceCost(const int64_t* r, int n, int& param) {
  uint64_t sum = 0;
  for (int i = 0; i < n; ++i) sum += zig(r[i]);
  uint64_t best = ~0ull;
  int bp = 0;
  int guess = n ? std::max(0, (int)std::floor(std::log2((double)sum / n + 1))) : 0;
  for (int k = std::max(0, guess - 1); k <= std::min(30, guess + 1); ++k) {
    uint64_t bits = 0;
    for (int i = 0; i < n; ++i) bits += (zig(r[i]) >> k) + 1 + k;
    if (bits < best) { best = bits; bp = k; }
  }
  param = bp;
  return best;
}

struct SubPlan { int order; int porder; std::vector<int> params; uint64_t bits; };

SubPlan planSubframe(const int64_t* x, int n, int bps, std::vector<int64_t>& r) {
  SubPlan best{-1, 0, {}, ~0ull};
  bool constant = true;
  for (int i = 1; i < n && constant; ++i) constant = x[i] == x[0];
  if (constant) return {-2, 0, {}, (uint64_t)bps + 8};
  best = {-1, 0, {}, (uint64_t)bps * n + 8};  // verbatim
  for (int order = 0; order <= 4 && order < n; ++order) {
    residualFixed(x, n, order, r.data());
    for (int po = 0; po <= 8; ++po) {
      if (n % (1 << po)) break;
      int ps = n >> po;
      if (ps <= order) break;
      uint64_t bits = 8 + (uint64_t)order * bps + 2 + 4;
      std::vector<int> params(1 << po);
      for (int p = 0; p < (1 << po); ++p) {
        int s = p == 0 ? order : p * ps, e = (p + 1) * ps;
        int k;
        bits += 5 + riceCost(r.data() + s, e - s, k);
        if (k > 30) k = 30;
        params[p] = k;
      }
      if (bits < best.bits) best = {order, po, params, bits};
    }
  }
  return best;
}

void writeSubframe(BitWriter& w, const int64_t* x, int n, int bps, const SubPlan& sp, std::vector<int64_t>& r) {
  if (sp.order == -2) { w.put(0, 1); w.put(0, 6); w.put(0, 1); w.putSigned(x[0], bps); return; }
  if (sp.order == -1) { w.put(0, 1); w.put(1, 6); w.put(0, 1); for (int i = 0; i < n; ++i) w.putSigned(x[i], bps); return; }
  w.put(0, 1); w.put(8 | sp.order, 6); w.put(0, 1);
  for (int i = 0; i < sp.order; ++i) w.putSigned(x[i], bps);
  residualFixed(x, n, sp.order, r.data());
  bool rice2 = false;
  for (int k : sp.params) if (k > 14) rice2 = true;
  w.put(rice2 ? 1 : 0, 2);
  w.put(sp.porder, 4);
  int ps = n >> sp.porder;
  for (size_t p = 0; p < sp.params.size(); ++p) {
    int k = sp.params[p];
    w.put(k, rice2 ? 5 : 4);
    int s = p == 0 ? sp.order : (int)p * ps, e = ((int)p + 1) * ps;
    for (int i = s; i < e; ++i) {
      uint64_t u = zig(r[i]);
      w.unary((uint32_t)(u >> k));
      if (k) w.put(u & ((1ull << k) - 1), k);
    }
  }
}

class FlacWriter : public AudioWriter {
 public:
  FILE* f = nullptr;
  WriterSpec spec;
  std::vector<std::vector<int64_t>> pend;
  uint64_t frameNo = 0;
  uint32_t minFrame = ~0u, maxFrame = 0;
  static constexpr int kBlock = 4096;

  bool open(const std::string& path, const WriterSpec& s) {
    spec = s;
    if (spec.bits != 16 && spec.bits != 24) spec.bits = 24;
    f = fopen(path.c_str(), "wb");
    if (!f) return false;
    pend.assign(spec.channels, {});
    fwrite("fLaC", 1, 4, f);
    writeStreamInfo(true);
    return true;
  }
  void writeStreamInfo(bool last) {
    BitWriter w;
    w.put(last ? 1 : 0, 1); w.put(0, 7); w.put(34, 24);
    w.put(kBlock, 16); w.put(kBlock, 16);
    w.put(minFrame == ~0u ? 0 : minFrame, 24); w.put(maxFrame, 24);
    w.put(spec.sampleRate, 20); w.put(spec.channels - 1, 3); w.put(spec.bits - 1, 5);
    w.put((uint64_t)framesWritten, 36);
    for (int i = 0; i < 16; ++i) w.put(0, 8);  // MD5 unknown
    fwrite(w.b.data(), 1, w.b.size(), f);
  }
  bool write(const float* x, size_t n) override {
    double scale = std::ldexp(1.0, spec.bits - 1);
    for (size_t i = 0; i < n; ++i)
      for (int c = 0; c < spec.channels; ++c) {
        double v = std::clamp(std::round(x[i * spec.channels + c] * scale), -scale, scale - 1);
        pend[c].push_back((int64_t)v);
      }
    while ((int)pend[0].size() >= kBlock) encodeBlock(kBlock);
    return true;
  }
  void encodeBlock(int n) {
    BitWriter w;
    w.put(0x3FFE, 14); w.put(0, 1); w.put(0, 1);
    int bsCode = n == kBlock ? 12 : 7;  // 7 = 16-bit (n-1) at header end
    w.put(bsCode, 4); w.put(0, 4);  // sample rate from STREAMINFO
    int nch = spec.channels;
    std::vector<int64_t> r(n);
    // stereo decorrelation choice
    int chanAssign = nch - 1;
    std::vector<std::vector<int64_t>> sub(nch);
    std::vector<int> subBps(nch, spec.bits);
    for (int c = 0; c < nch; ++c) sub[c].assign(pend[c].begin(), pend[c].begin() + n);
    std::vector<SubPlan> plans(nch);
    for (int c = 0; c < nch; ++c) plans[c] = planSubframe(sub[c].data(), n, spec.bits, r);
    if (nch == 2) {
      std::vector<int64_t> mid(n), side(n);
      for (int i = 0; i < n; ++i) { side[i] = sub[0][i] - sub[1][i]; mid[i] = (sub[0][i] + sub[1][i]) >> 1; }
      SubPlan pm = planSubframe(mid.data(), n, spec.bits, r), ps = planSubframe(side.data(), n, spec.bits + 1, r);
      if (pm.bits + ps.bits < plans[0].bits + plans[1].bits) {
        chanAssign = 10;
        sub[0] = mid; sub[1] = side; subBps[1] = spec.bits + 1;
        plans[0] = pm; plans[1] = ps;
      }
    }
    w.put(chanAssign, 4);
    w.put(spec.bits == 16 ? 4 : 6, 3); w.put(0, 1);
    // UTF-8 coded frame number
    uint64_t v = frameNo;
    if (v < 0x80) w.put(v, 8);
    else {
      int bytes = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : 6;
      w.put(((0xFF00 >> bytes) & 0xFF) | (v >> (6 * (bytes - 1))), 8);
      for (int k = bytes - 2; k >= 0; --k) w.put(0x80 | ((v >> (6 * k)) & 0x3F), 8);
    }
    if (bsCode == 7) w.put(n - 1, 16);
    w.put(crc8(w.b.data(), w.b.size()), 8);
    for (int c = 0; c < nch; ++c) writeSubframe(w, sub[c].data(), n, subBps[c], plans[c], r);
    w.align();
    uint16_t crc = crc16(w.b.data(), w.b.size());
    w.put(crc, 16);
    fwrite(w.b.data(), 1, w.b.size(), f);
    minFrame = std::min<uint32_t>(minFrame, (uint32_t)w.b.size());
    maxFrame = std::max<uint32_t>(maxFrame, (uint32_t)w.b.size());
    for (auto& p : pend) p.erase(p.begin(), p.begin() + n);
    framesWritten += n;
    ++frameNo;
  }
  bool close() override {
    if (!f) return true;
    while (!pend[0].empty()) encodeBlock(std::min<int>(kBlock, (int)pend[0].size()));
    fseek(f, 4, SEEK_SET);
    writeStreamInfo(true);
    fclose(f);
    f = nullptr;
    return true;
  }
  ~FlacWriter() override { close(); }
};

}  // namespace

std::unique_ptr<AudioWriter> createFlacWriter(const std::string& path, const WriterSpec& spec, std::string* err) {
  auto w = std::make_unique<FlacWriter>();
  if (!w->open(path, spec)) { if (err) *err = "cannot create " + path; return nullptr; }
  return w;
}

}  // namespace sonora
