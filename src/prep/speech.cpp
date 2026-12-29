#include "speech.h"
#include <QFileInfo>
#include <QStandardPaths>
#include <QThread>
#include <cmath>
#include "dsp_util.h"
#ifdef OPENSTUDIO_SPEECH
#include <whisper.h>
#endif

namespace tram::prep {
const Model& speechModel() {
  static const Model m{"ggml-small-q5_1.bin", "https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-small-q5_1.bin",
                       "ae85e4a935d7a567bd102fe55afc16bb595bdb618e11b2fc7591bc08120411bb", 190085487};
  return m;
}
const Model& beatModel() {
  static const Model m{"beat-this-f16.gguf", "https://huggingface.co/cstr/beat-this-GGUF/resolve/aa82ae3fc3a47fdf0457d3622aec4cae951704fb/beat-this-f16.gguf",
                       "cfff4ce4a0c88e01330a8393547f11114d4391ebf522526c8dc08c2538782e49", 40831360};
  return m;
}
const Model& stemModel() {
  static const Model m{"htdemucs-f16.gguf", "https://huggingface.co/cstr/htdemucs-GGUF/resolve/e24b8c69380f69b5ad96d8fa5d0e01b1aa2867db/htdemucs-f16.gguf",
                       "4e7c4dcb8ac6315115848ff642ff8465f56b96d0a8ac7450be82acfc3534f006", 84329376};
  return m;
}
QString fileOf(const Model& m) {
  QString dir = qEnvironmentVariable("OPENSTUDIO_MODELS");
  if (dir.isEmpty()) dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Speech";
  return dir + '/' + m.file;
}
bool modelsBuilt() {
#if !defined(OPENSTUDIO_SPEECH)
  return false;
#elif defined(__x86_64__) || defined(_M_X64)
  static const bool ok = [] {  // it is compiled for these; a processor without them would stop the program
#ifdef _MSC_VER
    int r[4]; __cpuidex(r, 1, 0); if (!(r[2] >> 27 & 1) || !(r[2] >> 12 & 1) || !(r[2] >> 29 & 1) || (_xgetbv(0) & 6) != 6) return false;
    __cpuidex(r, 7, 0); return bool(r[1] >> 5 & 1) && bool(r[1] >> 8 & 1);
#else
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2") && __builtin_cpu_supports("f16c");
#endif
  }();
  return ok;
#else
  return true;
#endif
}
bool modelReady(const Model& m) { return modelsBuilt() && QFileInfo::exists(fileOf(m)); }

#ifndef OPENSTUDIO_SPEECH
QString hear(std::vector<Phrase>&, const Audio&, double, QString*, const std::function<void(double)>&, const std::atomic<bool>&) { return QStringLiteral("built without speech"); }
#else
QString hear(std::vector<Phrase>& said, const Audio& guide, double sr, QString* language, const std::function<void(double)>& progress, const std::atomic<bool>& stop) {
  if (!modelReady(speechModel())) return QStringLiteral("no speech model");
  whisper_log_set([](ggml_log_level, const char*, void*) {}, nullptr);
  whisper_context_params cp = whisper_context_default_params();
  cp.use_gpu = false;
  whisper_context* c = whisper_init_from_file_with_params(fileOf(speechModel()).toUtf8().constData(), cp);
  if (!c) return QStringLiteral("the speech model cannot be read");
  struct Free { whisper_context* c; ~Free() { whisper_free(c); } } freed{c};
  const int threads = std::clamp(QThread::idealThreadCount() / 2, 1, 8);
  std::vector<Audio> bits;
  for (const Phrase& s : said) {
    const size_t a = size_t(std::max(0., (s.a - .12) * sr)), b = std::min(guide.size(), size_t((std::min(s.b, s.a + 12) + .2) * sr));
    std::vector<std::vector<float>> in{b > a ? Audio(guide.begin() + long(a), guide.begin() + long(b)) : Audio(size_t(sr / 10))};
    Audio x = sr == 16000 ? in[0] : sonora::Resampler::convert(in, sr, 16000)[0];
    float top = 1e-6f;
    for (float v : x) top = std::max(top, std::abs(v));
    for (float& v : x) v *= .5f / top;
    x.insert(x.begin(), 3200, 0.f);
    x.resize(std::max<size_t>(x.size() + 8000, 24000));
    bits.push_back(std::move(x));
  }
  if (language->isEmpty() && !bits.empty()) {  // English or Spanish: the longest phrases together
    Audio x;
    std::vector<size_t> by(bits.size());
    for (size_t i = 0; i < by.size(); ++i) by[i] = i;
    std::stable_sort(by.begin(), by.end(), [&](size_t a, size_t b) { return bits[a].size() > bits[b].size(); });
    for (size_t i : by) { if (x.size() + bits[i].size() > 16000 * 28) break; x.insert(x.end(), bits[i].begin(), bits[i].end()); }
    std::vector<float> p(size_t(whisper_lang_max_id()) + 1);
    if (whisper_pcm_to_mel(c, x.data(), int(x.size()), threads) == 0 && whisper_lang_auto_detect(c, 0, threads, p.data()) >= 0)
      *language = p[size_t(whisper_lang_id("en"))] > p[size_t(whisper_lang_id("es"))] ? "en" : "es";
    else *language = "es";
  }
  const QByteArray lang = language->toLatin1();
  for (size_t i = 0; i < said.size(); ++i) {
    if (stop) return QStringLiteral("stopped");
    whisper_full_params fp = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    fp.n_threads = threads;
    fp.language = lang.constData();
    fp.no_context = fp.single_segment = fp.no_timestamps = fp.suppress_blank = true;
    fp.print_progress = fp.print_realtime = fp.print_special = fp.print_timestamps = false;
    fp.temperature_inc = 0;  // no second tries: a phrase that is not understood stays so
    fp.max_tokens = 32;
    fp.audio_ctx = std::clamp(int(bits[i].size() / 320) + 64, 384, 1500);  // of the 30 seconds it is made for, only what there is
    fp.initial_prompt = lang == "en" ? "Intro. Verse 1. Pre-chorus. Chorus 2. Bridge. Instrumental. Interlude. Refrain. Tag. Vamp. Turnaround. Breakdown. Outro. Ending. One, two, three, four."
                                     : "Intro. Verso 1. Pre-coro. Coro 2. Puente. Instrumental. Interludio. Refrain. Tag. Vamp. Solo. Final. Uno, dos, tres, cuatro. Verse. Chorus. Bridge.";
    if (whisper_full(c, fp, bits[i].data(), int(bits[i].size()))) return QStringLiteral("the speech could not be read");
    QString t;
    for (int k = 0; k < whisper_full_n_segments(c); ++k) t += QString::fromUtf8(whisper_full_get_segment_text(c, k));
    said[i].text = t.simplified();
    if (progress) progress(double(i + 1) / double(said.size()));
  }
  return {};
}
#endif
}  // namespace tram::prep
