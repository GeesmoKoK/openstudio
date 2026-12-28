#include "prepare.h"
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include "audio_file.h"
#include "dsp_util.h"
#include "sonora/dsp_api.h"

namespace tram::prep {
namespace {
constexpr double kMix = 11025;
Loaded load(const QString& path, const QString& dst, int rate, Audio& mix, QMutex& mx, bool percussion, const std::atomic<bool>& stop) {
  Loaded f;
  const QFileInfo fi(path);
  const Place place = placeOf(fi.fileName());
  f.source = path;
  f.stem = {{}, fi.completeBaseName().simplified(), place.bus, place.role, 0, rate, 2};
  QString from = path;
  QTemporaryDir work;
  const QString type = fi.suffix().toLower();
  if (type == "m4a" || type == "aac") {
    from = work.filePath("a.wav");
    QProcess p;
    p.start(QStandardPaths::findExecutable("ffmpeg"), {"-nostdin", "-v", "error", "-protocol_whitelist", "file", "-i", "file:" + fi.absoluteFilePath(), "-vn", "-c:a", "pcm_f32le", from});
    if (!p.waitForStarted() || !p.waitForFinished(-1) || p.exitCode()) { f.error = QObject::tr("needs the ffmpeg program"); return f; }
  }
  std::vector<std::vector<float>> x;
  int sr = 0;
  std::string e;
  if (!sonora::readWholeFile(from.toStdString(), x, sr, &e) || x.empty() || x[0].empty() || sr < 1) { f.error = e.empty() ? QObject::tr("cannot be read") : QString::fromStdString(e); return f; }
  if (stop) return f;
  x.resize(std::min<size_t>(x.size(), 2));
  if (sr != rate) x = sonora::Resampler::convert(x, sr, rate);
  float peak = 0, apart = 0;
  for (const auto& c : x) for (float v : c) peak = std::max(peak, std::abs(v));
  if (x.size() == 2) for (size_t i = 0; i < x[0].size(); ++i) apart = std::max(apart, std::abs(x[0][i] - x[1][i]));
  if (x.size() == 2 && apart <= std::max(1e-5f, peak * .004f)) x.pop_back();  // the same on both sides
  const size_t n = x[0].size();
  f.stem.seconds = double(n) / rate;
  f.stem.channels = int(x.size());
  f.silent = peak < 3e-4f;
  if (f.silent) return f;
  Audio mono(n);
  for (const auto& c : x) for (size_t i = 0; i < n; ++i) mono[i] += c[i] / float(x.size());
  const size_t hop = size_t(rate / kLevels);
  f.levels.assign(2, std::vector<float>(n / hop + 1));
  float low = 0;
  for (size_t i = 0; i < n; ++i) {
    low += (mono[i] - low) * std::min(1.f, 2500.f / float(rate));  // about 400 Hz
    f.levels[0][i / hop] += low * low;
    f.levels[1][i / hop] += (mono[i] - low) * (mono[i] - low);
  }
  for (auto& l : f.levels) for (float& v : l) v = std::sqrt(v / float(hop));
  if (place.role == Role::Stem && percussion == (place.bus == "DRUMS" || place.bus == "PERC")) {
    const auto small = sonora::Resampler::convert({mono}, rate, kMix);
    QMutexLocker l(&mx);
    if (mix.size() < small[0].size()) mix.resize(small[0].size());
    for (size_t i = 0; i < small[0].size(); ++i) mix[i] += small[0][i];
  }
  if (place.role == Role::Click || place.role == Role::Guide) f.mono = std::move(mono);
  // 16 bits are more than a compressed file has; what came with more keeps it
  sonora::WriterSpec ws;
  ws.format = sonora::FileFormat::Flac;
  ws.channels = int(x.size());
  ws.sampleRate = rate;
  ws.bits = QStringList{"mp3", "ogg", "m4a", "aac"}.contains(type) ? 16 : 24;
  auto w = sonora::createAudioWriter(dst.toStdString(), ws, &e);
  bool ok = bool(w);
  const float gain = peak > .999f ? .999f / peak : 1;  // decoded MP3 goes over full scale
  std::vector<float> buf(8192 * x.size());
  for (size_t i = 0; ok && i < n && !stop; i += 8192) {
    const size_t k = std::min<size_t>(8192, n - i);
    for (size_t j = 0; j < k; ++j) for (size_t c = 0; c < x.size(); ++c) buf[j * x.size() + c] = x[c][i + j] * gain;
    ok = w->write(buf.data(), k);
  }
  if (!ok || !w->close()) f.error = QObject::tr("could not be written: %1").arg(QString::fromStdString(e));
  return f;
}
}  // namespace

static std::vector<std::vector<float>> musicOf(const Prepared& p) {
  std::vector<std::vector<float>> l;
  for (const Loaded& f : p.files) if (f.stem.role == Role::Stem || f.stem.role == Role::Reference) l.insert(l.end(), f.levels.begin(), f.levels.end());
  return l;
}
QStringList audioFiles(const QString& folder) {
  QStringList out;
  for (const QFileInfo& f : QDir(folder).entryInfoList({"*.wav", "*.mp3", "*.flac", "*.ogg", "*.aif", "*.aiff", "*.m4a", "*.aac", "*.w64"}, QDir::Files, QDir::Name)) if (!f.fileName().startsWith("._")) out << f.absoluteFilePath();
  return out;
}

std::shared_ptr<Prepared> prepare(const QStringList& files, const QString& title, const QString& mediaDir, int rate, const Listen& listen, Progress& pg) {
  auto r = std::make_shared<Prepared>();
  r->title = title;
  r->rate = rate;
  r->files.resize(size_t(files.size()));
  bool percussion = false, click = false;
  for (const QString& f : files) { const Place p = placeOf(QFileInfo(f).fileName()); percussion |= p.bus == "DRUMS" || p.bus == "PERC"; click |= p.role == Role::Click; }
  Audio mix;
  QMutex mx;
  std::atomic<int> done = 0;
  QThreadPool pool;
  pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 1, 1, 6));  // each holds a whole file
  QStringList names;
  for (int i = 0; i < files.size(); ++i) {
    QString base = QFileInfo(files[i]).completeBaseName();
    for (QChar& c : base) if (!c.isLetterOrNumber() && c != '-' && c != ' ') c = '_';
    base = base.simplified().left(60);
    QString name = base;
    for (int k = 2; names.contains(name, Qt::CaseInsensitive) || name.isEmpty(); ++k) name = base + '-' + QString::number(k);
    names << name;
    pool.start([&, i, name] {
      if (pg.stop) return;
      Loaded f = load(files[i], mediaDir + '/' + name + ".flac", rate, mix, mx, percussion, pg.stop);
      f.stem.file = "Media/" + name + ".flac";
      r->files[size_t(i)] = std::move(f);
      if (pg.tell) pg.tell(.6 * ++done / double(files.size()), QObject::tr("Reading %1").arg(QFileInfo(files[i]).fileName()));
    });
  }
  pool.waitForDone();
  if (pg.stop) return r;
  const Loaded *beat = nullptr, *guide = nullptr;
  for (const Loaded& f : r->files) {
    r->length = std::max(r->length, f.stem.seconds);
    if (f.mono.empty()) continue;
    if (f.stem.role == Role::Click && !beat) beat = &f;
    if (f.stem.role == Role::Guide && !guide) guide = &f;
  }
  if (pg.tell) pg.tell(.62, QObject::tr("Finding the tempo"));
  if (beat) r->pulses = pulsesOf(beat->mono, rate);
  r->clicked = r->pulses.sec.size() >= 8;
  if (guide) {
    r->said = phrasesOf(guide->mono, rate);
    if (listen) r->speechError = listen(r->said, guide->mono, rate, &r->language, [&](double x) { if (pg.tell) pg.tell(.65 + .33 * x, QObject::tr("Listening to the guide")); }, pg.stop);
  }
  if (!r->clicked && !mix.empty()) {
    const auto t = sonora::dsp::estimateTempo(mix.data(), int(mix.size()), kMix);
    r->pulses = pulsesIn(mix, kMix, r->said, t.bpm);
    if (r->pulses.sec.empty()) r->pulses = pulsesFrom(t.beatsSec);
    if (r->pulses.period <= 0 && t.bpm > 0) r->pulses = pulsesFrom({t.firstBeatSec, t.firstBeatSec + 60 / t.bpm});
  }
  for (Loaded& f : r->files) f.mono = {};
  r->meter = meterOf(r->pulses, r->said);
  if (pg.tell) pg.tell(1, {});
  return r;
}

Song songOf(const Prepared& p, const Meter& m, bool spanish) {
  Song s;
  s.title = p.title;
  s.num = m.num;
  s.den = m.den;
  double end = 0, sounds = -1;  // where the last sound ends, where the music starts
  const auto levels = musicOf(p);
  for (const auto& l : levels) {
    for (size_t i = 0; i + 4 < l.size(); ++i) if (l[i] > 4e-3f && l[i + 4] > 4e-3f) { const double t = double(i) / kLevels; sounds = sounds < 0 ? t : std::min(sounds, t); break; }
    for (size_t i = l.size(); i-- > 0;) if (l[i] > 1e-3f) { end = std::max(end, double(i + 1) / kLevels); break; }
  }
  if (!p.said.empty() && end > 0) end = std::min(p.length, std::max(end, p.said.back().b + 8));  // the band may go on where the tracks are silent
  s.bars = barLines(p.pulses, m, end > 0 ? end : p.length);
  if (s.bars.size() < 2) return s;
  s.start = s.bars[0];
  s.sections = sectionsOf(p.said, s.bars, changes(levels, kLevels, s.bars), sounds, spanish);
  if (s.sections.empty() || s.sections[0].bar > 0) s.sections.insert(s.sections.begin(), {0, s.sections.empty() ? (spanish ? "CANCIÓN" : "SONG") : (spanish ? "CUENTA" : "COUNT-IN"), 1});
  return s;
}
}  // namespace tram::prep
