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
#include "models.h"
#include "sonora/dsp_api.h"

namespace tram::prep {
namespace {
constexpr double kMix = 11025, kWhole = 22050;
QString read(const QString& path, std::vector<std::vector<float>>& x, int& sr) {  // one or two channels; returns an error
  const QFileInfo fi(path);
  QString from = path;
  QTemporaryDir work;
  if (const QString type = fi.suffix().toLower(); type == "m4a" || type == "aac") {
    from = work.filePath("a.wav");
    QProcess p;
    p.start(QStandardPaths::findExecutable("ffmpeg"), {"-nostdin", "-v", "error", "-protocol_whitelist", "file", "-i", "file:" + fi.absoluteFilePath(), "-vn", "-c:a", "pcm_f32le", from});
    if (!p.waitForStarted() || !p.waitForFinished(-1) || p.exitCode()) return QObject::tr("needs the ffmpeg program");
  }
  std::string e;
  if (!sonora::readWholeFile(from.toStdString(), x, sr, &e) || x.empty() || x[0].empty() || sr < 1) return e.empty() ? QObject::tr("cannot be read") : QString::fromStdString(e);
  x.resize(std::min<size_t>(x.size(), 2));
  return {};
}
bool write(const QString& path, const std::vector<std::vector<float>>& x, int rate, int bits, float gain, const std::atomic<bool>& stop, std::string* e) {
  sonora::WriterSpec ws;
  ws.format = sonora::FileFormat::Flac;
  ws.channels = int(x.size());
  ws.sampleRate = rate;
  ws.bits = bits;
  auto w = sonora::createAudioWriter(path.toStdString(), ws, e);
  bool ok = bool(w);
  std::vector<float> buf(8192 * x.size());
  for (size_t i = 0, n = x[0].size(); ok && i < n && !stop; i += 8192) {
    const size_t k = std::min<size_t>(8192, n - i);
    for (size_t j = 0; j < k; ++j) for (size_t c = 0; c < x.size(); ++c) buf[j * x.size() + c] = x[c][i + j] * gain;
    ok = w->write(buf.data(), k);
  }
  return ok && w->close();
}
struct Mix { QMutex mx; Audio beat, whole; bool percussion = false, all = false; };  // beat: only what beats, when there is such a thing; whole: for the network, when it is there
void addTo(Audio& mix, const Audio& mono, int rate, double to, QMutex& mx) {
  const auto small = sonora::Resampler::convert({mono}, rate, to);
  QMutexLocker l(&mx);
  if (mix.size() < small[0].size()) mix.resize(small[0].size());
  for (size_t i = 0; i < small[0].size(); ++i) mix[i] += small[0][i];
}
Loaded load(const QString& path, const QString& dst, int rate, Mix& mix, const std::atomic<bool>& stop) {
  Loaded f;
  const QFileInfo fi(path);
  const Place place = placeOf(fi.fileName());
  f.source = path;
  f.stem = {{}, fi.completeBaseName().simplified(), place.bus, place.role, 0, rate, 2};
  std::vector<std::vector<float>> x;
  int sr = 0;
  std::string e;
  if (f.error = read(path, x, sr); !f.error.isEmpty()) return f;
  if (stop) return f;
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
  if (place.role == Role::Stem && mix.percussion == (place.bus == "DRUMS" || place.bus == "PERC")) addTo(mix.beat, mono, rate, kMix, mix.mx);
  if (place.role == Role::Stem && mix.all) addTo(mix.whole, mono, rate, kWhole, mix.mx);
  if (place.role == Role::Click || place.role == Role::Guide) f.mono = std::move(mono);
  // 16 bits are more than a compressed file has; what came with more keeps it
  const bool small = QStringList{"mp3", "ogg", "m4a", "aac"}.contains(fi.suffix().toLower());
  if (!write(dst, x, rate, small ? 16 : 24, peak > .999f ? .999f / peak : 1, stop, &e)) f.error = QObject::tr("could not be written: %1").arg(QString::fromStdString(e));  // decoded MP3 goes over full scale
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

// Writes the parts of a finished song as files that are then prepared like any others
static QStringList partsOf(const QString& song, const QString& dir, const std::function<void(double)>& progress, const std::atomic<bool>& stop, QString* error) {
  Stereo x;
  int sr = 0;
  if (*error = read(song, x, sr); !error->isEmpty()) return {};
  if (x[0].size() / size_t(sr) > 20 * 60) { *error = QObject::tr("only songs of up to 20 minutes can be separated"); return {}; }  // everything is held in memory
  if (sr != kStemRate) x = sonora::Resampler::convert(x, sr, kStemRate);
  if (x.size() == 1) x.push_back(x[0]);
  std::vector<Stereo> parts;
  if (*error = separate(parts, x, progress, stop); !error->isEmpty()) return {};
  parts.push_back(std::move(x));
  QStringList out;
  std::string e;
  for (const char* name : {"Drums", "Bass", "Others", "Voice", "Original"}) {  // as placeOf() knows them
    const Stereo& p = parts[size_t(out.size())];
    float peak = 1;
    for (const auto& c : p) for (float v : c) peak = std::max(peak, std::abs(v));
    out << dir + '/' + name + ".flac";
    if (!write(out.back(), p, kStemRate, 24, 1 / peak, stop, &e)) { *error = QObject::tr("could not be written: %1").arg(QString::fromStdString(e)); return {}; }
  }
  return out;
}

std::shared_ptr<Prepared> prepare(const QStringList& given, const QString& title, const QString& mediaDir, int rate, const Listen& listen, Progress& pg, bool apart) {
  auto r = std::make_shared<Prepared>();
  r->title = title;
  r->rate = rate;
  const double from = apart ? .8 : 0;
  auto tell = [&](double x, const QString& t) { if (pg.tell) pg.tell(from + (1 - from) * x, t); };
  QTemporaryDir parts(mediaDir + "/../parts-XXXXXX");  // on the same disk: they are large
  QStringList files = given;
  if (apart) {
    if (pg.tell) pg.tell(0, QObject::tr("Separating the song"));
    QString e;
    files = partsOf(given[0], parts.path(), [&](double x) { if (pg.tell) pg.tell(from * x, {}); }, pg.stop, &e);
    if (pg.stop) return r;
    if (files.isEmpty()) { Loaded f; f.source = given[0]; f.error = e; r->files.push_back(f); return r; }
  }
  r->files.resize(size_t(files.size()));
  bool click = false;
  Mix mix;
  for (const QString& f : files) { const Place p = placeOf(QFileInfo(f).fileName()); mix.percussion |= p.bus == "DRUMS" || p.bus == "PERC"; click |= p.role == Role::Click; }
  mix.all = !click && modelReady(beatModel());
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
      Loaded f = load(files[i], mediaDir + '/' + name + ".flac", rate, mix, pg.stop);
      f.stem.file = "Media/" + name + ".flac";
      r->files[size_t(i)] = std::move(f);
      tell(.6 * ++done / double(files.size()), QObject::tr("Reading %1").arg(QFileInfo(files[i]).fileName()));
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
  tell(.62, QObject::tr("Finding the tempo"));
  if (beat) r->pulses = pulsesOf(beat->mono, rate);
  r->clicked = r->pulses.sec.size() >= 8;
  if (guide) {
    r->said = phrasesOf(guide->mono, rate);
    if (listen) r->speechError = listen(r->said, guide->mono, rate, &r->language, [&](double x) { tell(.65 + .2 * x, QObject::tr("Listening to the guide")); }, pg.stop);
  }
  if (!r->clicked && !mix.whole.empty() && !pg.stop) {
    tell(.85, QObject::tr("Following the beat"));
    if (Beats b; beatsIn(b, mix.whole, kWhole, [&](double x) { tell(.85 + .13 * x, {}); }, pg.stop).isEmpty()) r->pulses = pulsesFrom(b);
  }
  if (!r->clicked && r->pulses.sec.size() < 16 && !mix.beat.empty()) {
    const auto t = sonora::dsp::estimateTempo(mix.beat.data(), int(mix.beat.size()), kMix);
    r->pulses = pulsesIn(mix.beat, kMix, r->said, t.bpm);
    if (r->pulses.sec.empty()) r->pulses = pulsesFrom(t.beatsSec);
    if (r->pulses.period <= 0 && t.bpm > 0) r->pulses = pulsesFrom({t.firstBeatSec, t.firstBeatSec + 60 / t.bpm});
  }
  for (Loaded& f : r->files) f.mono = {};
  r->meter = meterOf(r->pulses, r->said);
  tell(1, {});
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
