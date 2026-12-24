#include "audio_file.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "dr_flac.h"
#include "dr_mp3.h"
#include "dr_wav.h"
#include "dsp_util.h"
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"

namespace sonora {

std::unique_ptr<AudioWriter> createFlacWriter(const std::string& path, const WriterSpec& spec, std::string* err);  // flac_encoder.cpp

static std::string lowerExt(const std::string& p) {
  auto d = p.find_last_of('.');
  std::string e = d == std::string::npos ? "" : p.substr(d + 1);
  for (auto& c : e) c = (char)tolower(c);
  return e;
}

// ---------------- byte sources ----------------
// A path is either a normal file or "/proc/self/fd/<N>[#<tag>/<name>]": a descriptor the app opened through SAF.
// The fd is dup'ed and read with pread (never reopened by path). pread keeps one offset per decoder although every
// dup shares the same open file description, so any number of decoders/threads can read one source.
int fdFromPath(const std::string& p) {
  static const char kPre[] = "/proc/self/fd/";
  if (p.compare(0, sizeof(kPre) - 1, kPre) != 0) return -1;
  size_t i = sizeof(kPre) - 1;
  int n = 0, digits = 0;
  while (i < p.size() && p[i] >= '0' && p[i] <= '9' && digits < 9) { n = n * 10 + (p[i] - '0'); ++i; ++digits; }
  if (!digits || (i < p.size() && p[i] != '#')) return -1;
  return n;
}

namespace {
struct FileInfo { bool regular = false; int64_t size = 0; long long time = 0; };
#ifdef _WIN32
using ssize_t = long long;
int closeFd(int fd) { return _close(fd); }
int dupFd(int fd) { return _dup(fd); }
int openFd(const std::string& path) {
  std::wstring w((size_t)MultiByteToWideChar(CP_UTF8, 0, path.data(), (int)path.size(), nullptr, 0), 0);
  MultiByteToWideChar(CP_UTF8, 0, path.data(), (int)path.size(), w.data(), (int)w.size());
  return _wopen(w.c_str(), _O_RDONLY | _O_BINARY | _O_NOINHERIT);
}
FileInfo infoOf(int fd) { struct _stat64 st {}; if (_fstat64(fd, &st) != 0) return {}; return {(st.st_mode & _S_IFREG) != 0, st.st_size, (long long)st.st_mtime}; }
ssize_t readAt(int fd, void* out, size_t n, int64_t at) {
  OVERLAPPED o{}; o.Offset = (DWORD)at; o.OffsetHigh = (DWORD)(at >> 32);
  DWORD got = 0;
  return ReadFile((HANDLE)_get_osfhandle(fd), out, (DWORD)std::min<size_t>(n, 1 << 30), &got, &o) ? (ssize_t)got : 0;
}
#else
int closeFd(int fd) { return ::close(fd); }
int dupFd(int fd) { return fcntl(fd, F_DUPFD_CLOEXEC, 0); }
int openFd(const std::string& path) { return ::open(path.c_str(), O_RDONLY | O_CLOEXEC); }
FileInfo infoOf(int fd) { struct stat st {}; if (fstat(fd, &st) != 0) return {}; return {S_ISREG(st.st_mode), (int64_t)st.st_size, (long long)st.st_mtime}; }
ssize_t readAt(int fd, void* out, size_t n, int64_t at) { return pread(fd, out, n, (off_t)at); }
#endif
}  // namespace

int openReadFd(const std::string& path, std::string* err) {
  int n = fdFromPath(path);
  int fd = n >= 0 ? dupFd(n) : openFd(path);
  if (fd >= 0 && !infoOf(fd).regular) { closeFd(fd); fd = -1; errno = EINVAL; }
  if (fd < 0 && err) *err = std::string(n >= 0 ? "bad media descriptor (" : "cannot open (") + strerror(errno) + "): " + path;
  return fd;
}

namespace {
struct Src {
  int fd = -1;
  int64_t pos = 0, size = 0;
  ~Src() { if (fd >= 0) closeFd(fd); }
  size_t read(void* out, size_t n) {
    size_t got = 0;
    while (got < n && pos < size) {
      ssize_t r = readAt(fd, (char*)out + got, (size_t)std::min<int64_t>((int64_t)(n - got), size - pos), pos);
      if (r < 0 && errno == EINTR) continue;
      if (r <= 0) break;
      got += (size_t)r; pos += r;
    }
    return got;
  }
  bool seek(int64_t off, int origin) {  // 0 set, 1 cur, 2 end (same values in dr_wav/dr_flac/dr_mp3)
    int64_t np = origin == 0 ? off : origin == 1 ? pos + off : size + off;
    if (np < 0 || np > size) return false;
    pos = np; return true;
  }
};
std::unique_ptr<Src> openSrc(const std::string& path, std::string* err) {
  int fd = openReadFd(path, err);
  if (fd < 0) return nullptr;
  auto s = std::make_unique<Src>();
  s->fd = fd;
  s->size = infoOf(fd).size;
  return s;
}
size_t srcRead(void* u, void* b, size_t n) { return ((Src*)u)->read(b, n); }
template <class B, class O> B srcSeek(void* u, int off, O o) { return ((Src*)u)->seek(off, (int)o) ? 1 : 0; }
template <class B, class I> B srcTell(void* u, I* c) { *c = ((Src*)u)->pos; return 1; }

enum class Kind { Wav, Flac, Mp3, Ogg, Other };
// Content first (extensions lie, and SAF descriptors have none), the name's extension as fallback.
Kind sniff(Src& s, const std::string& ext) {
  unsigned char h[12] = {};
  size_t n = s.read(h, sizeof h);
  s.seek(0, 0);
  if (n >= 12 && (!memcmp(h, "RIFF", 4) || !memcmp(h, "RF64", 4) || !memcmp(h, "FORM", 4) || !memcmp(h, "riff", 4))) return Kind::Wav;
  if (n >= 4 && !memcmp(h, "fLaC", 4)) return Kind::Flac;
  if (n >= 4 && !memcmp(h, "OggS", 4)) return ext == "opus" ? Kind::Other : Kind::Ogg;
  if (n >= 3 && !memcmp(h, "ID3", 3)) return ext == "aac" || ext == "m4a" ? Kind::Other : Kind::Mp3;  // ID3 before ADTS AAC is rare
  if (n >= 2 && h[0] == 0xFF && (h[1] & 0xE0) == 0xE0 && (h[1] & 0x06) != 0) return Kind::Mp3;  // MPEG audio sync, layer != 0 (ADTS has 0)
  if (n >= 8 && !memcmp(h + 4, "ftyp", 4)) return Kind::Other;
  if (ext == "wav" || ext == "wave" || ext == "aif" || ext == "aiff" || ext == "w64" || ext == "rf64" || ext == "bwf") return Kind::Wav;
  if (ext == "flac") return Kind::Flac;
  if (ext == "mp3") return Kind::Mp3;
  if (ext == "ogg" || ext == "oga") return Kind::Ogg;
  return Kind::Other;
}
}  // namespace

// ---------------- decoders ----------------
namespace {
struct WavDec : AudioDecoder {
  std::unique_ptr<Src> s;
  drwav w{};
  bool ok = false;
  ~WavDec() override { if (ok) drwav_uninit(&w); }
  bool seek(int64_t f) override { return drwav_seek_to_pcm_frame(&w, (drwav_uint64)f); }
  size_t read(float* o, size_t n) override { return (size_t)drwav_read_pcm_frames_f32(&w, n, o); }
};
struct FlacDec : AudioDecoder {
  std::unique_ptr<Src> s;
  drflac* f = nullptr;
  ~FlacDec() override { if (f) drflac_close(f); }
  bool seek(int64_t fr) override { return drflac_seek_to_pcm_frame(f, (drflac_uint64)fr); }
  size_t read(float* o, size_t n) override { return (size_t)drflac_read_pcm_frames_f32(f, n, o); }
};

// MP3 without a seek table seeks by decoding from the start: every clip that starts deep inside a long stem would
// decode minutes of audio on each locate. The table (one point per ~0.25 s, sample accurate through dr_mp3's leading
// frames) and the frame count are computed once per file and shared by all decoders of that file.
struct Mp3Index { std::vector<drmp3_seek_point> pts; int64_t frames = -1; };
std::mutex gMp3Mx;
std::map<std::string, std::shared_ptr<const Mp3Index>> gMp3Idx;

struct Mp3Dec : AudioDecoder {
  std::unique_ptr<Src> s;
  drmp3 m{};
  bool ok = false;
  std::shared_ptr<const Mp3Index> idx;
  ~Mp3Dec() override { if (ok) drmp3_uninit(&m); }
  bool seek(int64_t fr) override { return drmp3_seek_to_pcm_frame(&m, (drmp3_uint64)fr); }
  size_t read(float* o, size_t n) override { return (size_t)drmp3_read_pcm_frames_f32(&m, n, o); }
};
struct VorbisDec : AudioDecoder {
  std::vector<unsigned char> bytes;
  stb_vorbis* v = nullptr;
  ~VorbisDec() override { if (v) stb_vorbis_close(v); }
  bool seek(int64_t fr) override { return stb_vorbis_seek(v, (unsigned)fr) != 0; }
  size_t read(float* o, size_t n) override {
    size_t got = 0;
    while (got < n) {
      int r = stb_vorbis_get_samples_float_interleaved(v, channels, o + got * channels, (int)((n - got) * channels));
      if (r <= 0) break;
      got += r;
    }
    return got;
  }
};

std::string mp3Key(const std::string& path, const Src& s) {
  const FileInfo st = infoOf(s.fd);
  // fd paths carry "#<uri hash>/<name>"; size + mtime catch a file replaced under the same name
  return path + "|" + std::to_string((long long)st.size) + "|" + std::to_string(st.time);
}

std::unique_ptr<AudioDecoder> openDecoder(const std::string& path, std::string* err) {
  auto fail = [&](const std::string& m) -> std::unique_ptr<AudioDecoder> { if (err) *err = m + ": " + path; return nullptr; };
  auto s = openSrc(path, err);
  if (!s) return nullptr;
  // the extension of the display name (fd paths: after the last '/')
  std::string name = path.substr(path.find_last_of('/') + 1);
  switch (sniff(*s, lowerExt(name))) {
    case Kind::Wav: {
      auto d = std::make_unique<WavDec>();
      d->s = std::move(s);
      if (!drwav_init(&d->w, srcRead, srcSeek<drwav_bool32, drwav_seek_origin>, srcTell<drwav_bool32, drwav_int64>, d->s.get(), nullptr)) return fail("cannot decode wav");
      d->ok = true;
      d->channels = d->w.channels; d->sampleRate = d->w.sampleRate; d->frames = (int64_t)d->w.totalPCMFrameCount;
      return d;
    }
    case Kind::Flac: {
      auto d = std::make_unique<FlacDec>();
      d->s = std::move(s);
      d->f = drflac_open(srcRead, srcSeek<drflac_bool32, drflac_seek_origin>, srcTell<drflac_bool32, drflac_int64>, d->s.get(), nullptr);
      if (!d->f) return fail("cannot decode flac");
      d->channels = d->f->channels; d->sampleRate = d->f->sampleRate; d->frames = (int64_t)d->f->totalPCMFrameCount;
      return d;
    }
    case Kind::Mp3: {
      auto d = std::make_unique<Mp3Dec>();
      std::string key = mp3Key(path, *s);
      d->s = std::move(s);
      if (!drmp3_init(&d->m, srcRead, srcSeek<drmp3_bool32, drmp3_seek_origin>, srcTell<drmp3_bool32, drmp3_int64>, nullptr, d->s.get(), nullptr)) return fail("cannot decode mp3");
      d->ok = true;
      d->channels = d->m.channels; d->sampleRate = d->m.sampleRate;
      { std::lock_guard<std::mutex> l(gMp3Mx); auto it = gMp3Idx.find(key); if (it != gMp3Idx.end()) d->idx = it->second; }
      if (!d->idx) {  // first open of this file: one header-only pass (no synthesis)
        auto ix = std::make_shared<Mp3Index>();
        ix->frames = (int64_t)drmp3_get_pcm_frame_count(&d->m);  // gapless: LAME/Info delay + padding removed by dr_mp3
        drmp3_uint32 n = (drmp3_uint32)std::clamp<int64_t>(ix->frames / std::max(1, d->sampleRate / 4), 1, 1 << 20);
        ix->pts.resize(n);
        if (drmp3_calculate_seek_points(&d->m, &n, ix->pts.data())) ix->pts.resize(n); else ix->pts.clear();
        std::lock_guard<std::mutex> l(gMp3Mx);
        if (gMp3Idx.size() > 4096) gMp3Idx.clear();
        d->idx = gMp3Idx.emplace(key, ix).first->second;
      }
      if (!d->idx->pts.empty()) drmp3_bind_seek_table(&d->m, (drmp3_uint32)d->idx->pts.size(), const_cast<drmp3_seek_point*>(d->idx->pts.data()));
      d->frames = d->idx->frames;
      drmp3_seek_to_pcm_frame(&d->m, 0);
      return d;
    }
    case Kind::Ogg: {
      if (s->size > INT32_MAX) return fail("ogg file over 2 GB");
      auto d = std::make_unique<VorbisDec>();
      d->bytes.resize((size_t)s->size);  // stb_vorbis reads a FILE* or memory, and only memory is the same on every system
      d->bytes.resize(s->read(d->bytes.data(), d->bytes.size()));
      int er = 0;
      stb_vorbis* v = stb_vorbis_open_memory(d->bytes.data(), (int)d->bytes.size(), &er, nullptr);
      if (!v) break;  // not vorbis (ogg/opus...)
      d->v = v;
      auto info = stb_vorbis_get_info(v);
      d->channels = info.channels; d->sampleRate = (int)info.sample_rate;
      d->frames = stb_vorbis_stream_length_in_samples(v);
      return d;
    }
    case Kind::Other: break;
  }
  return fail("unsupported format");
}
}  // namespace

std::unique_ptr<AudioDecoder> openAudioFile(const std::string& path, std::string* err) {
  std::string e;
  auto d = openDecoder(path, &e);
  if (d && (d->channels <= 0 || d->sampleRate <= 0)) { e = "no audio channels: " + path; d.reset(); }
  if (!d) {
    if (err) *err = e;
  }
  return d;
}

bool readWholeFile(const std::string& path, std::vector<std::vector<float>>& chans, int& sr, std::string* err) {
  auto d = openAudioFile(path, err);
  if (!d) return false;
  sr = d->sampleRate;
  chans.assign(d->channels, {});
  std::vector<float> buf(4096 * d->channels);
  size_t n;
  while ((n = d->read(buf.data(), 4096)) > 0)
    for (size_t i = 0; i < n; ++i)
      for (int c = 0; c < d->channels; ++c) chans[c].push_back(buf[i * d->channels + c]);
  return true;
}

// ---------------- writers ----------------
FileFormat formatFromString(const std::string& s) {
  if (s == "flac") return FileFormat::Flac;
  if (s == "ogg") return FileFormat::Ogg;
  if (s == "mp3") return FileFormat::Mp3;
  return FileFormat::Wav;
}

namespace {
struct WavWriter : AudioWriter {
  drwav w{};
  WriterSpec spec;
  std::vector<uint8_t> tmp;
  bool open = false;
  ~WavWriter() override { close(); }
  bool write(const float* x, size_t n) override {
    size_t ns = n * spec.channels;
    if (spec.floatPcm) {
      framesWritten += drwav_write_pcm_frames(&w, n, x);
      return true;
    }
    int bytes = spec.bits / 8;
    tmp.resize(ns * bytes);
    double scale = std::ldexp(1.0, spec.bits - 1);
    for (size_t i = 0; i < ns; ++i) {
      double v = std::round(x[i] * scale);
      v = std::clamp(v, -scale, scale - 1);
      int32_t s = (int32_t)v;
      for (int b = 0; b < bytes; ++b) tmp[i * bytes + b] = (uint8_t)((uint32_t)s >> (8 * b));
    }
    framesWritten += drwav_write_pcm_frames(&w, n, tmp.data());
    return true;
  }
  bool close() override {
    if (open) { drwav_uninit(&w); open = false; }
    return true;
  }
};
}  // namespace

std::unique_ptr<AudioWriter> createAudioWriter(const std::string& path, const WriterSpec& spec, std::string* err) {
  if (spec.format == FileFormat::Flac) return createFlacWriter(path, spec, err);
  if (spec.format != FileFormat::Wav) {
    if (err) *err = "encoder not available (ogg/mp3 export not built in this engine)";
    return nullptr;
  }
  auto w = std::make_unique<WavWriter>();
  w->spec = spec;
  if (spec.bits == 32) w->spec.floatPcm = true;
  drwav_data_format f{};
  f.container = drwav_container_riff;
  f.format = w->spec.floatPcm ? DR_WAVE_FORMAT_IEEE_FLOAT : DR_WAVE_FORMAT_PCM;
  f.channels = spec.channels;
  f.sampleRate = spec.sampleRate;
  f.bitsPerSample = w->spec.floatPcm ? 32 : spec.bits;
  if (!drwav_init_file_write(&w->w, path.c_str(), &f, nullptr)) {
    if (err) *err = "cannot create " + path;
    return nullptr;
  }
  w->open = true;
  return w;
}

// ---------------- peaks ----------------
bool writePeakFile(const std::string& audioPath, const std::string& peakPath, int fpp, std::string* err) {
  auto d = openAudioFile(audioPath, err);
  if (!d) return false;
  FILE* f = fopen(peakPath.c_str(), "wb");
  if (!f) { if (err) *err = "cannot write " + peakPath; return false; }
  uint32_t nch = d->channels, ufpp = fpp;
  uint64_t frames = 0;
  fwrite("SPK1", 1, 4, f); fwrite(&nch, 4, 1, f); fwrite(&ufpp, 4, 1, f); fwrite(&frames, 8, 1, f);
  std::vector<float> buf((size_t)fpp * nch);
  std::vector<int16_t> mm(nch * 2);
  size_t n;
  while ((n = d->read(buf.data(), fpp)) > 0) {
    for (uint32_t c = 0; c < nch; ++c) {
      float lo = 0, hi = 0;
      for (size_t i = 0; i < n; ++i) { float v = buf[i * nch + c]; lo = std::min(lo, v); hi = std::max(hi, v); }
      mm[c * 2] = (int16_t)std::clamp(lo * 32767.f, -32768.f, 32767.f);
      mm[c * 2 + 1] = (int16_t)std::clamp(hi * 32767.f, -32768.f, 32767.f);
    }
    fwrite(mm.data(), 2, mm.size(), f);
    frames += n;
  }
  fseek(f, 12, SEEK_SET);
  fwrite(&frames, 8, 1, f);
  fclose(f);
  return true;
}

bool readPeakFile(const std::string& p, PeakData& o) {
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return false;
  char magic[4];
  uint32_t nch = 0, fpp = 0;
  uint64_t frames = 0;
  bool ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "SPK1", 4) && fread(&nch, 4, 1, f) && fread(&fpp, 4, 1, f) && fread(&frames, 8, 1, f);
  if (ok && fpp) {
    o.channels = nch; o.framesPerPeak = fpp; o.frames = (int64_t)frames;
    size_t blocks = (frames + fpp - 1) / fpp;
    o.mm.resize(blocks * nch * 2);
    ok = fread(o.mm.data(), 2, o.mm.size(), f) == o.mm.size();
  }
  fclose(f);
  return ok;
}

// ---------------- import ----------------
bool importAudioFile(const std::string& src, const std::string& dst, int rate, int bits, std::string* err, double* outSec) {
  auto d = openAudioFile(src, err);
  if (!d) return false;
  WriterSpec ws;
  ws.channels = d->channels; ws.sampleRate = rate; ws.bits = bits; ws.floatPcm = bits == 32;
  auto w = createAudioWriter(dst, ws, err);
  if (!w) return false;
  const size_t B = 8192;
  int nch = d->channels;
  std::vector<float> in(B * nch), inter;
  bool conv = d->sampleRate != rate;
  Resampler rs;
  if (conv) rs.init(nch, d->sampleRate, rate);
  std::vector<std::vector<float>> pin(nch, std::vector<float>(B)), pout(nch, std::vector<float>(B * 8 + 1024));
  std::vector<const float*> ip(nch);
  std::vector<float*> op(nch);
  auto emit = [&](size_t n) {
    inter.resize(n * nch);
    for (size_t i = 0; i < n; ++i) for (int c = 0; c < nch; ++c) inter[i * nch + c] = pout[c][i];
    w->write(inter.data(), n);
  };
  size_t n;
  while ((n = d->read(in.data(), B)) > 0) {
    if (!conv) { w->write(in.data(), n); continue; }
    for (int c = 0; c < nch; ++c) { for (size_t i = 0; i < n; ++i) pin[c][i] = in[i * nch + c]; ip[c] = pin[c].data(); op[c] = pout[c].data(); }
    emit(rs.process(ip.data(), n, op.data(), pout[0].size()));
  }
  if (conv) {
    for (int c = 0; c < nch; ++c) op[c] = pout[c].data();
    size_t got;
    while ((got = rs.flush(op.data(), pout[0].size())) > 0) emit(got);
  }
  if (outSec) *outSec = (double)w->framesWritten / rate;
  return w->close();
}

}  // namespace sonora
