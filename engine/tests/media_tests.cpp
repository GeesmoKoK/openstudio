// Media decode tests on real files: the REAPER-consolidated MP3 stems in ref/selah-media (48k/44.1k stereo, LAME
// Info tag with encoder delay/padding). Path and SAF-style "/proc/self/fd/N#tag/name" access, sniffing without an
// extension, seek-table accuracy, gapless alignment against ffmpeg (when installed), peaks.
#include <fcntl.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "audio_file.h"

using namespace sonora;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d CHECK failed: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static std::vector<float> readN(AudioDecoder& d, int64_t n) {
  std::vector<float> v((size_t)n * d.channels);
  size_t got = 0;
  while ((int64_t)got < n) { size_t r = d.read(v.data() + got * d.channels, (size_t)(n - got)); if (!r) break; got += r; }
  v.resize(got * d.channels);
  return v;
}

int main() {
  const std::string dir = SONORA_REF_MEDIA;
  struct Exp { const char* name; int sr; double sec; };
  const Exp files[] = {{"_Guide-4f9c3335.mp3", 48000, 86.328}, {"_Guide-76cc7c9c.mp3", 48000, 184.68}, {"_Sintetizador-a429d7d2.mp3", 44100, 223.66}};
  for (auto& f : files) {
    std::string path = dir + "/" + f.name;
    if (access(path.c_str(), R_OK) != 0) { printf("SKIP %s (missing)\n", path.c_str()); continue; }
    std::string err;
    auto d = openAudioFile(path, &err);
    CHECK(d);
    if (!d) { fprintf(stderr, "%s\n", err.c_str()); continue; }
    printf("%s: %d Hz %d ch %lld frames\n", f.name, d->sampleRate, d->channels, (long long)d->frames);
    CHECK(d->sampleRate == f.sr && d->channels == 2);
    // gapless count (frames*1152 - delay - padding) is within one MP3 frame of the container duration
    CHECK(std::fabs(d->frames - f.sec * f.sr) < 2400);

    // whole file: length matches the reported count, not silent
    double ss = 0; int64_t total = 0;
    std::vector<float> buf(8192 * 2);
    size_t n;
    while ((n = d->read(buf.data(), 8192)) > 0) { for (size_t i = 0; i < n * 2; ++i) ss += buf[i] * buf[i]; total += n; }
    CHECK(total == d->frames);
    double rms = std::sqrt(ss / std::max<int64_t>(1, total * 2));
    printf("  rms %.4f\n", rms);
    CHECK(rms > 0.005);

    // SAF-style descriptor path (with and without the name tag) decodes the same samples
    int fd = open(path.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    for (std::string fp : {"/proc/self/fd/" + std::to_string(fd) + "#ab12cd34/" + f.name, "/proc/self/fd/" + std::to_string(fd)}) {
      auto a = openAudioFile(path), b = openAudioFile(fp, &err);
      CHECK(b);
      if (!b) { fprintf(stderr, "%s\n", err.c_str()); continue; }
      CHECK(b->frames == a->frames && b->sampleRate == a->sampleRate);
      auto va = readN(*a, f.sr), vb = readN(*b, f.sr);
      CHECK(va == vb);
    }

    // seek table: random access == sequential decode, and two decoders on one fd do not disturb each other
    {
      int64_t at = std::min<int64_t>(d->frames - 2000, (int64_t)(f.sec * 0.61 * f.sr) + 777);
      auto seq = openAudioFile(path);
      readN(*seq, at);
      auto ref = readN(*seq, 1024);
      auto rnd = openAudioFile("/proc/self/fd/" + std::to_string(fd) + "#x/" + f.name);
      auto other = openAudioFile("/proc/self/fd/" + std::to_string(fd) + "#x/" + f.name);
      CHECK(rnd && other && rnd->seek(at));
      other->seek(at / 3); readN(*other, 4096);  // interleaved reads on the same descriptor
      auto got = readN(*rnd, 1024);
      CHECK(got.size() == ref.size());
      double md = 0;
      for (size_t i = 0; i < std::min(got.size(), ref.size()); ++i) md = std::max(md, (double)std::fabs(got[i] - ref[i]));
      printf("  seek %lld max diff %.2e\n", (long long)at, md);
      CHECK(md < 1e-6);
    }

    // peaks through the descriptor
    {
      std::string pk = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/sonora_media_test.peak";
      CHECK(writePeakFile("/proc/self/fd/" + std::to_string(fd) + "#p/" + f.name, pk, 256, &err));
      PeakData pd;
      CHECK(readPeakFile(pk, pd) && pd.frames == d->frames && pd.channels == 2);
      unlink(pk.c_str());
    }
    close(fd);

    // gapless alignment: same samples as ffmpeg (which honours the LAME delay/padding like REAPER)
    std::string cmd = "ffmpeg -v error -i '" + path + "' -t 2 -f f32le -ac 2 - 2>/dev/null";
    if (FILE* p = system("command -v ffmpeg >/dev/null 2>&1") == 0 ? popen(cmd.c_str(), "r") : nullptr) {
      std::vector<float> ff(f.sr * 2 * 2);
      size_t got = fread(ff.data(), sizeof(float), ff.size(), p);
      pclose(p);
      auto a = openAudioFile(path);
      auto ours = readN(*a, f.sr * 2);
      size_t m = std::min(got, ours.size());
      int bestLag = 0; double best = 1e30;
      for (int lag = -1200; lag <= 1200; ++lag) {  // in frames
        double e = 0;
        for (size_t i = 4800; i < m / 2 - 2400; i += 7) { size_t j = (size_t)((int64_t)i + lag); e += std::fabs(ours[i * 2] - ff[j * 2]); }
        if (e < best) { best = e; bestLag = lag; }
      }
      double md = 0;
      for (size_t i = 0; i < m; ++i) md = std::max(md, (double)std::fabs(ours[i] - ff[i]));
      printf("  vs ffmpeg: lag %d frames, max diff %.2e (%zu samples)\n", bestLag, md, m);
      CHECK(m > (size_t)f.sr);
      CHECK(bestLag == 0);
      CHECK(md < 2e-3);
    } else printf("  (ffmpeg not installed: gapless check skipped)\n");
  }
  // WAV / FLAC / Ogg Vorbis written by ffmpeg (when installed), opened by path and by descriptor without an extension
  if (system("command -v ffmpeg >/dev/null 2>&1") == 0) {
    std::string t = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/sonora_media_fmt";
    std::string gen = "ffmpeg -v error -y -f lavfi -i sine=frequency=440:sample_rate=44100:duration=3 -ac 1 ";
    struct F { const char* ext; const char* codec; };
    for (F f : {F{"wav", "pcm_s16le"}, F{"flac", "flac"}, F{"ogg", "libvorbis"}}) {
      std::string out = t + "." + f.ext;
      if (system((gen + "-c:a " + f.codec + " '" + out + "' 2>/dev/null").c_str()) != 0) { printf("SKIP %s (encoder)\n", f.ext); continue; }
      int fd = open(out.c_str(), O_RDONLY);
      for (std::string p : {out, "/proc/self/fd/" + std::to_string(fd)}) {
        std::string err;
        auto d = openAudioFile(p, &err);
        CHECK(d);
        if (!d) { fprintf(stderr, "%s: %s\n", f.ext, err.c_str()); continue; }
        auto v = readN(*d, 44100 * 4);
        double ss = 0; for (float x : v) ss += x * x;
        printf("%s via %s: %d Hz %d ch %lld frames, read %zu, rms %.3f\n", f.ext, p == out ? "path" : "fd", d->sampleRate, d->channels, (long long)d->frames, v.size(), std::sqrt(ss / std::max<size_t>(1, v.size())));
        CHECK(d->sampleRate == 44100 && d->channels == 1 && std::llabs(d->frames - 3 * 44100) < 2048 && (int64_t)v.size() == d->frames);
        CHECK(std::sqrt(ss / std::max<size_t>(1, v.size())) > 0.05);  // ffmpeg sine = 1/8 full scale
      }
      close(fd); unlink(out.c_str());
    }
  }
  if (failures) fprintf(stderr, "%d failure(s)\n", failures);
  else printf("media tests OK\n");
  return failures ? 1 : 0;
}
