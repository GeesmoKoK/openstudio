// Audio file I/O: decoders (WAV/AIFF/W64/RF64 via dr_wav, FLAC dr_flac, MP3 dr_mp3, OGG Vorbis stb_vorbis,
// AAC/M4A/OPUS/other via Android AMediaCodec), writers (WAV 16/24/32f, FLAC 16/24 own encoder),
// peak files, and import (decode + windowed-sinc SRC to project rate + WAV).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sonora {

class AudioDecoder {
 public:
  virtual ~AudioDecoder() = default;
  int channels = 0;
  int sampleRate = 0;
  int64_t frames = -1;  // -1 unknown
  virtual bool seek(int64_t frame) = 0;
  virtual size_t read(float* interleaved, size_t frames) = 0;  // returns frames read (0 = EOF)
};
// `path` is a file, or "/proc/self/fd/<N>[#<tag>/<name>]" for a descriptor the app keeps open (SAF documents):
// that fd is dup'ed and read with pread, never reopened by path. The format is sniffed from the content
// (extension of the name as fallback). Failures are logged on Android ("Sonora" tag) and returned in `err`.
std::unique_ptr<AudioDecoder> openAudioFile(const std::string& path, std::string* err = nullptr);
int fdFromPath(const std::string& path);                       // N of "/proc/self/fd/N[#...]", else -1
int openReadFd(const std::string& path, std::string* err);     // O_RDONLY fd (dup for fd paths) of a regular file, or -1

enum class FileFormat { Wav, Flac, Ogg, Mp3 };
FileFormat formatFromString(const std::string& s);
struct WriterSpec { FileFormat format = FileFormat::Wav; int channels = 2; int sampleRate = 48000; int bits = 24; bool floatPcm = false; };

class AudioWriter {
 public:
  virtual ~AudioWriter() = default;
  virtual bool write(const float* interleaved, size_t frames) = 0;
  virtual bool close() = 0;
  int64_t framesWritten = 0;
};
std::unique_ptr<AudioWriter> createAudioWriter(const std::string& path, const WriterSpec& spec, std::string* err = nullptr);

// Peaks: "SPK1", u32 nch, u32 framesPerPeak, u64 frames, then per block per channel {int16 min, int16 max}.
bool writePeakFile(const std::string& audioPath, const std::string& peakPath, int framesPerPeak = 256, std::string* err = nullptr);
struct PeakData { int channels = 0, framesPerPeak = 0; int64_t frames = 0; std::vector<int16_t> mm; };
bool readPeakFile(const std::string& peakPath, PeakData& out);

// Decode `src`, resample to `rate`, write WAV (float32 if bits==32 else PCM). Returns false + err on failure.
bool importAudioFile(const std::string& src, const std::string& dst, int rate, int bits, std::string* err, double* outSeconds = nullptr);

// Whole-file helpers (tests, small files).
bool readWholeFile(const std::string& path, std::vector<std::vector<float>>& chans, int& sr, std::string* err = nullptr);

}  // namespace sonora
