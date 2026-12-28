#include "state.h"
#include "format/interchange.h"
#include "sonora/dsp_api.h"
#include "sonora/processor_registry.h"
#include "ui/editors/audio_ops.h"
#include "ui/mixer/mixer_ops.h"
#include "ui/arrange/view.h"
#include "ui/mixer/plugin_editor.h"
#include "ui/midi_links.h"
#include "ui/editors/midi_ops.h"
#include <QApplication>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QProcess>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <cmath>
#include <cstring>
#include <map>

namespace tram::arrange {
// ---------------------------------------------------------------- peaks
std::pair<float, float> Peaks::range(int ch, double f0, double f1) const {
  if (levels.empty() || channels <= 0) return {0, 0};
  double fpp = framesPerPeak;
  size_t l = 0;
  while (l + 1 < levels.size() && f1 - f0 >= fpp * 4) { fpp *= 4; ++l; }
  const auto& v = levels[l];
  const qint64 n = qint64(v.size() / (2 * channels));
  const qint64 a = qint64(std::floor(f0 / fpp)), b = std::max(a + 1, qint64(std::ceil(f1 / fpp)));
  int lo = 32767, hi = -32768;
  for (qint64 i = std::max<qint64>(0, a); i < std::min(n, b); ++i) {
    lo = std::min<int>(lo, v[size_t(i * channels + ch) * 2]);
    hi = std::max<int>(hi, v[size_t(i * channels + ch) * 2 + 1]);
  }
  if (lo > hi) return {0, 0};
  return {lo / 32768.f, hi / 32768.f};
}

std::shared_ptr<Peaks> PeakCache::read(const QString& file) {
  QFile f(file);
  if (!f.open(QIODevice::ReadOnly)) return nullptr;
  const QByteArray b = f.readAll();
  if (b.size() < 20 || !b.startsWith("SPK1")) return nullptr;
  quint32 ch, fpp;
  quint64 frames;
  std::memcpy(&ch, b.data() + 4, 4);
  std::memcpy(&fpp, b.data() + 8, 4);
  std::memcpy(&frames, b.data() + 12, 8);
  if (!ch || ch > 64 || !fpp) return nullptr;
  auto p = std::make_shared<Peaks>();
  p->channels = int(ch); p->framesPerPeak = int(fpp); p->frames = qint64(frames);
  std::vector<qint16> v(size_t(b.size() - 20) / 2);
  std::memcpy(v.data(), b.data() + 20, v.size() * 2);
  p->levels.push_back(std::move(v));
  while (p->levels.back().size() > 2 * ch * 256) {
    const auto& s = p->levels.back();
    const size_t n = s.size() / (2 * ch);
    std::vector<qint16> d(((n + 3) / 4) * 2 * ch);
    for (size_t i = 0; i < d.size() / (2 * ch); ++i)
      for (size_t c = 0; c < ch; ++c) {
        qint16 lo = 32767, hi = -32768;
        for (size_t k = i * 4; k < std::min(n, i * 4 + 4); ++k) { lo = std::min(lo, s[(k * ch + c) * 2]); hi = std::max(hi, s[(k * ch + c) * 2 + 1]); }
        d[(i * ch + c) * 2] = lo; d[(i * ch + c) * 2 + 1] = hi;
      }
    p->levels.push_back(std::move(d));
  }
  return p;
}

const Peaks* PeakCache::get(const QString& path) {
  if (path.isEmpty()) return nullptr;
  if (auto it = map_.constFind(path); it != map_.cend()) return it->get();
  map_.insert(path, nullptr);  // computing, or failed: asked only once per session
  const QFileInfo fi(path);
  if (!fi.exists()) return nullptr;
  const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/peaks";
  QDir().mkpath(dir);
  const QByteArray key = (path + '|' + QString::number(fi.size()) + '|' + QString::number(fi.lastModified().toMSecsSinceEpoch())).toUtf8();
  const QString out = dir + '/' + QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex() + ".pk";
  ++pending_;
  pool_.start([this, path, out] {
    auto pk = read(out);
    if (!pk) {
      const QString tmp = out + ".part";
      const json r = json::parse(engine_->engine().command(json{{"op", "peaks"}, {"audio", path.toStdString()}, {"peaks", tmp.toStdString()}, {"framesPerPeak", 64}}.dump()), nullptr, false);
      if (r.is_object() && r.value("ok", false)) { QFile::remove(out); QFile::rename(tmp, out); pk = read(out); }
    }
    QMetaObject::invokeMethod(this, [this, path, pk] { map_[path] = pk; --pending_; emit ready(path); }, Qt::QueuedConnection);
  });
  return nullptr;
}

}  // namespace tram::arrange

namespace tram {
// ---------------------------------------------------------------- state
ArrangeState::ArrangeState(AppContext* c) : QObject(c), ctx(c), peaks(c->engine, this), tm_(c->doc->p()), tempoSeen_(jx::at(c->doc->p(), "tempoMap")) {
  pool_.setMaxThreadCount(2);
  for (const char* k : {"markers", "arranger", "chords", "key", "tempo", "signature", "lyrics"}) globals[k] = false;
  globals["markers"] = globals["arranger"] = true;
  connect(ctx->doc, &Doc::changed, this, [this] {
    const json& t = jx::at(p(), "tempoMap");
    if (t != tempoSeen_) { tempoSeen_ = t; tm_ = TimeMap(p()); }
    if (!points.times.empty() && (ctx->doc->historic() || !pointsShown())) points = {};
    // say so when an edit of tempo or time had to unfreeze a track
    std::set<std::string> frozen;
    QStringList back;
    for (const json& t2 : jx::arr(p(), "tracks")) {
      if (jx::at(jx::at(t2, "extra"), "frozen").is_object()) frozen.insert(jx::s(t2, "id"));
      else if (frozen_.count(jx::s(t2, "id"))) back << jx::q(t2, "name");
    }
    frozen_ = std::move(frozen);
    if (!back.isEmpty() && !asked_ && !ctx->doc->historic()) emit message(tr("Unfrozen, because its rendering no longer fitted: %1").arg(back.join(", ")));
    // drop ids that no longer exist (undo, delete)
    // and what has just been hidden, on its own or with its folder: nothing out of sight is left selected
    QSet<QString> tr, cl;
    const size_t count = jx::arr(p(), "tracks").size();
    if (count > std::exchange(tracks_, count) && !trackFilter_.isEmpty()) setTrackFilter({});  // a new track is not hidden by an old search
    std::set<std::string> hidden = away();
    const auto was = std::exchange(hidden_, hidden);
    for (const json& t2 : jx::arr(p(), "tracks")) {
      const bool away = hidden.count(jx::s(t2, "id"));
      if (const QString id = jx::q(t2, "id"); ctx->tracks.contains(id) && !(away && !was.count(id.toStdString()))) tr.insert(id);  // the console still shows it, and may select it
      if (away) continue;
      if (!ctx->clips.isEmpty()) for (const json& c2 : jx::arr(t2, "clips")) if (const QString id = jx::q(c2, "id"); ctx->clips.contains(id)) cl.insert(id);
    }
    if (ctx->tracks.contains("master")) tr.insert("master");
    if (tr != ctx->tracks || cl != ctx->clips) ctx->select(tr, cl);
  });
  connect(ctx->engine, &EngineBridge::polled, this, &ArrangeState::onPolled);
  connect(ctx, &AppContext::selectionChanged, this, [this] { if (!ctx->clips.isEmpty()) points = {}; });
  connect(this, &ArrangeState::flagsChanged, this, [this] { if (!points.times.empty() && (range.valid() || !globalId.isEmpty() || !pointsShown())) points = {}; });
  connect(ctx, &AppContext::selectionChanged, this, &ArrangeState::armSelected);
  connect(this, &ArrangeState::flagsChanged, this, &ArrangeState::armSelected);
  connect(ctx, &AppContext::selectionChanged, this, &ArrangeState::followSelection);
  connect(this, &ArrangeState::flagsChanged, this, &ArrangeState::followSelection);
  connect(ctx->doc, &Doc::gestureEnded, this, [this] { if (loopDue_ && !playing) loopTo(); });
  connect(ctx->doc, &Doc::changed, this, &ArrangeState::armSelected);
  connect(this, &ArrangeState::viewChanged, this, [this] { if (adaptiveGrid) if (const double g = gridFor(pxQn); g != ctx->gridQn) { ctx->gridQn = g; emit flagsChanged(); } });
}
ArrangeState::~ArrangeState() { pool_.waitForDone(); }

double ArrangeState::gridFor(double px) const {
  for (double g : {1 / 32., 1 / 16., 1 / 8., .25, .5, 1.}) if (g * px >= 14) return g;
  return tm_.sig(x0).barLen();
}
void ArrangeState::zoom(double f, double anchor) {
  const double q = qAt(anchor);
  pxQn = std::clamp(pxQn * f, 0.05, 4000.0);
  x0 = std::max(0.0, q - anchor / pxQn);
  emit viewChanged();
}
void ArrangeState::zoomTracks(double f, double y) {
  ctx->doc->edit(tr("Track height"), [&](json& p) { for (json& t : jx::arr(p, "tracks")) t["height"] = std::clamp(jx::d(t, "height", 76) * f, 28.0, 400.0); }, "height");
  scrollTo(x0, int((y0 + y) * f - y));
}
void ArrangeState::scrollTo(double q, int y) { x0 = std::max(0.0, q); y0 = std::max(0, y); emit viewChanged(); }
void ArrangeState::setRange(double a, double b, QSet<QString> t) {
  range = {std::max(0.0, std::min(a, b)), std::max(0.0, std::max(a, b)), std::move(t)};
  emit flagsChanged();
}

double ArrangeState::snap(double q, const ops::Ids& ignore) const { return snap(q, ignore, nullptr); }
double ArrangeState::snap(double q, const ops::Ids& ignore, bool* caught) const {
  if (!ctx->snap) return std::max(0.0, q);
  double best = q, dist = 1e18;
  auto offer = [&](double t, double weight = 1) { const double d = std::abs(t - q) * weight; if (d < dist) { dist = d; best = t; if (caught) *caught = weight < 1; } };
  if (ctx->gridQn > 0) {
    const double bar = tm_.barQn(tm_.bar(q)), next = tm_.barQn(tm_.bar(q) + 1);
    const double g = ctx->gridQn >= tm_.sig(q).barLen() - 1e-9 ? next - bar : ctx->gridQn;  // bar grids follow the signature
    offer(std::min(next, bar + qRound64((q - bar) / g) * g));
  }
  const double reach = 8 / pxQn;  // magnetic targets win inside 8 px
  auto magnet = [&](double t) { if (std::abs(t - q) < reach) offer(t, 1e-3); };
  if (snapEvents)
    for (const json& t : jx::arr(p(), "tracks")) for (const json& c : jx::arr(t, "clips")) if (!ignore.contains(jx::q(c, "id"))) { magnet(ops::q0(c, tm_)); magnet(ops::q1(c, tm_)); }
  if (snapMarkers) {
    for (const json& m : jx::arr(p(), "markers")) magnet(jx::s(m, "timeBase", "TIME") == "BEATS" ? jx::d(m, "position") : tm_.qn(jx::d(m, "position")));
    if (const json& l = jx::at(p(), "loop"); l.is_object()) for (const char* k : {"start", "end"}) magnet(jx::s(l, "timeBase", "TIME") == "BEATS" ? jx::d(l, k) : tm_.qn(jx::d(l, k)));
    magnet(ctx->cursorQn);
  }
  return std::max(0.0, best);
}
double ArrangeState::snapDelta(double o, double dq, const ops::Ids& ig) const {
  if (!ctx->snap) return std::max(-o, dq);
  if (relativeSnap && ctx->gridQn > 0) return std::max(-o, qRound64(dq / ctx->gridQn) * ctx->gridQn);
  return snap(o + dq, ig) - o;
}
void ArrangeState::setCursor(double q, bool seek) {
  ctx->cursorQn = std::max(0.0, q);
  if (seek) ctx->engine->engine().seekSeconds(tm_.sec(ctx->cursorQn));
  if (seek && !playing) { posQn = ctx->cursorQn; posSec = tm_.sec(posQn); }
  emit ticked();
}

QString ArrangeState::clock(double sec) const {
  if (ruler < Frames) return TimeMap::clock(sec);
  const qint64 n = qint64(std::floor(std::max(0.0, sec) * (ruler == Frames ? fps : jx::d(p(), "sampleRate", 48000)) + 1e-4));
  if (ruler == Samples) return QString::number(n);
  auto two = [](qint64 v) { return QStringLiteral("%1").arg(v, 2, 10, QChar('0')); };
  return two(n / fps / 3600) + ':' + two(n / fps / 60 % 60) + ':' + two(n / fps % 60) + ':' + two(n % fps);
}
double ArrangeState::parseClock(const QString& text, bool* ok) const {
  const QString t = text.trimmed();
  if (ruler == Samples && !t.contains('.') && !t.contains(':')) { const qint64 n = t.toLongLong(ok); return tm_.qn(double(std::max(qint64(0), n)) / jx::d(p(), "sampleRate", 48000)); }
  if (const auto at = t.lastIndexOf(':'); ruler == Frames && t.count(':') == 3) {
    bool a, b;
    const double sec = TimeMap::parseClock(t.left(at), &a) + t.mid(at + 1).toInt(&b) / double(fps);
    *ok = a && b;
    return tm_.qn(sec);
  }
  return tm_.parse(t, ok);
}

static std::vector<float> monoOf(const QString& file, double* sr) {  // empty when unreadable
  sonora::dsp::WavData w;
  if (!sonora::dsp::loadWavFile(file.toStdString(), w) || w.channels <= 0) return {};
  std::vector<float> mono(size_t(w.frames));
  for (size_t i = 0; i < mono.size(); ++i) { for (int ch = 0; ch < w.channels; ++ch) mono[i] += w.data[i * size_t(w.channels) + size_t(ch)]; mono[i] /= float(w.channels); }
  *sr = w.sampleRate;
  return mono;
}
void ArrangeState::detectTempo(const QSet<QString>& clips) {
  auto files = std::make_shared<std::map<std::string, std::pair<QString, double>>>();  // by source id
  for (const QString& id : clips) if (const json* c = ops::findClip(p(), id.toStdString()); c && !ops::isMidi(*c))
    if (const json* t = ops::activeTake(*c)) if (const std::string m = jx::s(jx::at(*t, "source"), "mediaId"); const json* src = source(m)) (*files)[m] = {absPath(jx::s(*src, "path")), 0};
  if (files->empty()) { emit message(tr("Select one or more audio events")); return; }
  job(tr("Detecting tempo"), [files] {
    for (auto& [id, f] : *files) { double sr = 0; if (const auto mono = monoOf(f.first, &sr); !mono.empty()) f.second = std::round(sonora::dsp::estimateTempo(mono.data(), int(mono.size()), sr).bpm * 100) / 100; }
  }, [this, files] {
    QStringList said;
    ctx->doc->edit(tr("Detect tempo"), [&](json& p) {
      for (json& s : jx::arr(jx::obj(p, "pool"), "sources")) if (auto it = files->find(jx::s(s, "id")); it != files->end() && it->second.second > 0) { s["bpm"] = it->second.second; said << QString::number(it->second.second); }
    });
    emit message(said.isEmpty() ? tr("No steady tempo was found") : tr("Tempo of the file: %1 bpm").arg(said.join(", ")));
  });
}
// Beats as they were played. The first clear attack is one; from each, the best attack near where the next is due; with none there, the last pace goes on.
static std::vector<double> playedBeats(const std::vector<float>& x, double sr) {
  const double bpm = sonora::dsp::estimateTempo(x.data(), int(x.size()), sr).bpm;
  const auto hits = sonora::dsp::detectTransients(x.data(), int(x.size()), sr);
  if (bpm <= 0 || hits.timesSec.empty() || hits.strength.size() != hits.timesSec.size()) return {};
  const float loud = *std::max_element(hits.strength.begin(), hits.strength.end());
  size_t i = 0;
  while (hits.strength[i] < loud / 4) ++i;
  double per = 60 / bpm;
  std::vector<double> out{hits.timesSec[i]};
  size_t heard = 1;
  for (const double end = double(x.size()) / sr; out.back() + per < end;) {
    const double due = out.back() + per, reach = per * .2;
    double best = 0, at = due;
    for (; i < hits.timesSec.size() && hits.timesSec[i] < due + reach; ++i)
      if (const double score = hits.strength[i] * (1 - std::abs(hits.timesSec[i] - due) / reach); score > best) { best = score; at = hits.timesSec[i]; }
    while (i > 0 && hits.timesSec[i - 1] > at) --i;
    per = (per + at - out.back()) / 2;
    out.push_back(at);
    if (best > 0) heard = out.size();
  }
  out.resize(heard);  // nothing is played after the last attack
  return out;
}
void ArrangeState::tempoFromAudio(const QSet<QString>& clips, bool beats) {
  const json* c = clips.size() == 1 ? ops::findClip(p(), clips.begin()->toStdString()) : nullptr;
  ed::AudioRef a;
  if (!c || !ed::audioRef(ctx, p(), jx::s(*c, "id"), a)) { emit message(tr("Select one audio event")); return; }
  if (a.reverse || jx::b(*c, "loopSource")) { emit message(tr("The tempo cannot be read from a reversed or looped event")); return; }
  const std::string id = jx::s(*c, "id");
  auto found = std::make_shared<std::vector<double>>();  // seconds of the file
  const double from = std::max(0.0, a.offset), to = ed::sourceAt(*ops::activeTake(*c), a.length);
  job(tr("Following the beat"), [=, file = QString::fromStdString(a.path)] {
    double sr = 0;
    auto mono = monoOf(file, &sr);
    if (mono.empty()) return;
    const size_t f0 = std::min(mono.size(), size_t(from * sr)), f1 = std::clamp(size_t(std::max(0.0, to) * sr), f0, mono.size());
    *found = playedBeats({mono.begin() + long(f0), mono.begin() + long(f1)}, sr);
    for (double& t : *found) t += from;
  }, [=, this] {
    const json* k = ops::findClip(p(), id);
    if (!k || !ops::activeTake(*k)) return;
    std::vector<double> at;
    for (double t : *found) at.push_back(ops::secStart(*k, tm_) + ed::clipTimeOf(*ops::activeTake(*k), t));
    json now = p();
    for (json& t : jx::arr(now, "tracks")) for (const json& x : jx::arr(std::as_const(t), "clips")) if (jx::s(x, "id") == id && jx::s(jx::at(t, "extra"), "tempoMode") == "stretch") { jx::obj(t, "extra")["tempoMode"] = "follow"; break; }  // it leads now
    if (at.size() < 2) { emit message(tr("No steady beat was found: the tempo track was left as it is")); return; }
    if (!ops::followBeats(now, at, beats)) { emit message(tr("The beats cannot be put on bar lines with a tempo from 10 to 999: the tempo track was left as it is")); return; }
    ctx->doc->edit(tr("Tempo track from audio"), [&](json& p) { p = std::move(now); });
    emit message(tr("The tempo track follows %1 beats. The first attack of the event counts as the start of a bar").arg(at.size()));
  });
}
QString ArrangeState::fileOf(const json& c) const {
  const json* t = ops::activeTake(c);
  const json* src = t && !ops::isMidi(c) ? source(jx::s(jx::at(*t, "source"), "mediaId")) : nullptr;
  return src ? absPath(jx::s(*src, "path")) : QString();
}
void ArrangeState::withHits(QStringList files, std::function<void()> then) {
  files.removeDuplicates();
  files.removeIf([this](const QString& f) { return f.isEmpty() || hits_.contains(f); });
  if (files.isEmpty()) { then(); return; }
  auto found = std::make_shared<QHash<QString, std::vector<double>>>();
  // ponytail: WAV only, like the audio editor; imported media is converted to WAV.
  job(tr("Looking for transients"), [=] {
    for (const QString& f : files) {
      double sr = 0;
      const auto mono = monoOf(f, &sr);
      found->insert(f, mono.empty() ? std::vector<double>() : sonora::dsp::detectTransients(mono.data(), int(mono.size()), sr).timesSec);
    }
  }, [=, this] { hits_.insert(*found); then(); });
}
void ArrangeState::setGroove(const std::string& id) {
  ctx->doc->edit(tr("Groove"), [&](json& p) { json& x = jx::obj(p, "extra"); if (id.empty()) x.erase("grooveId"); else x["grooveId"] = id; });
}
void ArrangeState::takeGroove() {
  const ops::Ids ids = ctx->clips;
  QStringList files;
  for (const QString& id : ids) if (const json* c = ops::findClip(p(), id.toStdString()); c && !ops::isMidi(*c)) for (const json& e : ops::isPart(*c) ? ops::partEvents(*c, tm_) : std::vector<json>{*c}) files << fileOf(e);
  withHits(files, [=, this] {
    const TimeMap m(p());
    json heard{{"notes", json::array()}};
    double lo = 1e18, hi = 0;
    QString name;
    auto add = [&](double q) { heard["notes"].push_back({{"startQn", q}, {"velocity", 100}}); };
    for (const QString& id : ids) {
      const json* c = ops::findClip(p(), id.toStdString());
      if (!c) continue;
      const double a = ops::q0(*c, m);
      if (a < lo) { lo = a; name = jx::q(*c, "name"); }
      hi = std::max(hi, ops::q1(*c, m));
      if (ops::isMidi(*c)) { for (const json& n : ops::heardNotes(*c, m)) if (!jx::b(n, "muted")) add(a + jx::d(n, "startQn")); continue; }
      for (const json& e : ops::isPart(*c) ? ops::partEvents(*c, m) : std::vector<json>{*c}) {
        const double s = ops::secStart(e, m), len = ops::secLen(e, m);
        if (ops::activeTake(e)) for (const double h : hits_.value(fileOf(e))) for (const double u : ops::heardTimes(p(), e, h, len)) add(m.qn(s + u));
      }
    }
    if (heard["notes"].empty()) { emit message(tr("Select an event with notes or attacks to take the groove from")); return; }
    const double bar = m.sig(lo + 1e-6).barLen(), grid = ctx->gridQn > 0 && ctx->gridQn <= .5 ? ctx->gridQn : .25;
    // ponytail: up to 8 bars, counted from the start of the song; one meter throughout
    json g = ed::grooveFrom(heard, {}, name.toStdString(), std::clamp(std::round((hi - lo) / bar), 1., 8.) * bar, grid, 0);
    for (json& k : g["steps"]) k["velocityScale"] = 1.0;  // the timing only
    ctx->doc->edit(tr("Take the groove"), [&](json& p) { jx::arr(p, "grooves").push_back(g); jx::obj(p, "extra")["grooveId"] = g["id"]; });
    emit message(tr("Quantize now follows the groove of %1").arg(name));
  });
}
void ArrangeState::quantizeClips(const ops::Ids& ids, double strength) {
  QStringList files;
  for (const QString& id : ids) if (const json* c = ops::findClip(p(), id.toStdString())) files << fileOf(*c);
  withHits(files, [=, this] {
    ctx->doc->edit(tr("Quantize"), [&](json& p) { ops::quantize(p, ids, ctx->gridQn, strength, ctx->swing, TimeMap(p), [this](const json& c) { return hits_.value(fileOf(c)); }, ctx->rangeQn(), ctx->quantEnds); });
  });
}
bool ArrangeState::canTake(const std::string& track, const QString& code) const {
  if (!code.startsWith("ch:")) return true;
  const std::string from = code.mid(3).toStdString();
  return from != track && !mix::feeds(p(), track, from);
}
QList<std::pair<QString, QString>> ArrangeState::inputChoices(const std::string& kind, const std::string& track) const {
  QList<std::pair<QString, QString>> in{{tr("None"), "NONE"}};
  if (kind != "AUDIO") {
    in << std::pair{tr("All MIDI inputs"), QStringLiteral("MIDI_ALL")};
    if (ctx->links) for (const auto& [name, id] : ctx->links->inputs) in << std::pair{name, "midi:" + id};
    const json* t = Doc::track(p(), track);
    if (const QString now = t ? ops::inputCode(*t) : QString(); now.startsWith("midi:") && std::none_of(in.begin(), in.end(), [&](const auto& x) { return x.second == now; })) in << std::pair{tr("%1 (not connected)").arg(ops::midiPortName(now.mid(5))), now};
    return in;
  }
  const int n = std::max(8, jx::i(jx::at(last, "state"), "inputChannels"));
  for (int i = 0; i + 1 < n; i += 2) in << std::pair{tr("Input %1-%2").arg(i + 1).arg(i + 2), QStringLiteral("hw:%1:2").arg(i)};
  for (int i = 0; i < n; ++i) in << std::pair{tr("Input %1").arg(i + 1), QStringLiteral("hw:%1:1").arg(i)};
  if (!track.empty()) for (const json& t : jx::arr(p(), "tracks"))
    if (const QString code = "ch:" + jx::q(t, "id"); mix::isChannel(t) && jx::s(t, "kind") != "VCA" && canTake(track, code)) in << std::pair{tr("From %1").arg(jx::q(t, "name")), code};
  return in;
}
ops::Ids ArrangeState::filtered() const {
  ops::Ids out;
  for (const QString& id : ops::named(p(), trackFilter_)) {
    for (const QString& k : ops::subtree(p(), id)) out.insert(k);
    for (const json* t = Doc::track(p(), id.toStdString()); t && !jx::q(*t, "parentId").isEmpty(); t = Doc::track(p(), jx::s(*t, "parentId"))) out.insert(jx::q(*t, "parentId"));
  }
  return out;
}
QStringList ArrangeState::drawn() const {
  auto out = away();
  for (const json& t : jx::arr(p(), "tracks")) if (jx::s(t, "kind") == "FOLDER" && jx::s(t, "folderCompact") == "COLLAPSED") for (const QString& id : ops::subtree(p(), jx::q(t, "id"))) if (id != jx::q(t, "id")) out.insert(id.toStdString());
  QStringList l;
  for (const json& t : jx::arr(p(), "tracks")) if (!out.count(jx::s(t, "id"))) l << jx::q(t, "id");
  return l;
}
std::set<std::string> ArrangeState::away() const {
  auto out = ops::hiddenTracks(p());
  if (trackFilter_.isEmpty()) return out;
  const ops::Ids show = filtered();
  for (const json& t : jx::arr(p(), "tracks")) if (!show.contains(jx::q(t, "id"))) out.insert(jx::s(t, "id"));
  return out;
}
void ArrangeState::setTrackFilter(const QString& words) {
  if (words.trimmed() == trackFilter_) return;
  trackFilter_ = words.trimmed();
  hidden_ = away();
  ops::Ids tr = ctx->tracks, cl = ctx->clips;  // nothing out of sight is left selected
  for (const json& t : jx::arr(p(), "tracks")) if (hidden_.count(jx::s(t, "id"))) { tr.remove(jx::q(t, "id")); for (const json& c : jx::arr(t, "clips")) cl.remove(jx::q(c, "id")); }
  if (tr != ctx->tracks || cl != ctx->clips) ctx->select(tr, cl);
  emit filterChanged();
}
void ArrangeState::toTransient(int dir, bool span) {
  if (span && dir < 0 && !range.valid()) return;
  QStringList files;
  const auto hidden = away();
  std::set<std::string> wanted;  // a folder stands for what is in it
  for (const QString& id : span && range.valid() ? range.tracks : ctx->tracks) for (const QString& k : ops::subtree(p(), id)) wanted.insert(k.toStdString());
  std::vector<json> events;
  for (const json& t : jx::arr(p(), "tracks")) {
    if (jx::s(t, "kind", "AUDIO") != "AUDIO" || hidden.count(jx::s(t, "id")) || (!wanted.empty() && !wanted.count(jx::s(t, "id")))) continue;
    for (const json& c : jx::arr(t, "clips")) {
      if (ops::isMidi(c) || jx::i(c, "lane", -1) >= 0) continue;
      if (ops::isPart(c)) { for (json& e : ops::partEvents(c, tm_)) events.push_back(std::move(e)); } else events.push_back(c);
    }
  }
  double best = dir > 0 ? 1e18 : -1;
  const double now = tm_.sec(span && range.valid() ? range.b : playing ? posQn : ctx->cursorQn);
  bool any = false;
  for (const json& c : events) {
    const QString file = fileOf(c);
    if (file.isEmpty()) continue;
    any = true;
    const double a = ops::secStart(c, tm_), len = ops::secLen(c, tm_);
    if (dir > 0 ? a + len <= now : a >= now) continue;
    if (!hits_.contains(file)) { files << file; continue; }
    for (const double h : hits_[file]) for (const double u : ops::heardTimes(p(), c, h, len)) {
      const double x = a + u;
      if (dir > 0 ? x > now + .001 && x < best : x < now - .001 && x > best) best = x;
    }
  }
  if (!files.isEmpty()) { withHits(files, [=, this] { toTransient(dir, span); }); return; }
  if (span) {
    const double from = range.valid() ? range.a : playing ? posQn : ctx->cursorQn, to = best >= 0 && best < 1e17 ? tm_.qn(best) : -1;
    if (dir < 0 && to <= from + 1e-6) { clearRange(); return; }  // nothing left of it
    if (to > from) {
      QSet<QString> on = range.valid() ? range.tracks : QSet<QString>{};
      if (on.isEmpty()) for (const json& t : jx::arr(p(), "tracks")) if (const std::string id = jx::s(t, "id"); !hidden.count(id) && (wanted.empty() ? jx::s(t, "kind", "AUDIO") == "AUDIO" : wanted.count(id) > 0)) on.insert(QString::fromStdString(id));
      ctx->select(ctx->tracks, {});
      setRange(from, to, on);
      return;
    }
  }
  if (best >= 0 && best < 1e17) setCursor(tm_.qn(best));
  else emit message(any ? tr("No more transients in that direction") : tr("There is no audio on the selected tracks"));
}

std::optional<std::vector<std::pair<double, double>>> ArrangeState::loudParts(const json& c, double db, double gap, double before, double after) {
  std::vector<std::pair<double, double>> out;
  const json* t = ops::activeTake(c);
  const json* src = t ? source(jx::s(jx::at(*t, "source"), "mediaId")) : nullptr;
  if (!src) return out;
  const arrange::Peaks* pk = peaks.get(absPath(jx::s(*src, "path")));
  if (!pk) return std::nullopt;
  const double total = double(pk->frames), wrap = jx::b(c, "loopSource") ? total : 0;
  const double len = ops::secLen(c, tm_), sr = std::max(1.0, jx::d(*src, "sampleRate", 48000)), lim = std::pow(10, db / 20) / std::max(1e-6, jx::d(c, "gain", 1)), step = .002;
  for (int i = 0; i * step < len; ++i) {
    const double a = i * step, b = std::min(len, a + step);
    double f0 = ops::srcAt(*t, a, len) * sr, f1 = ops::srcAt(*t, b, len) * sr;
    if (f1 < f0) std::swap(f0, f1);
    if (wrap > 0) { const double w = f1 - f0; f0 = std::fmod(std::fmod(f0, wrap) + wrap, wrap); f1 = f0 + w; }  // each repeat like the first
    float top = 0;
    for (int ch = 0; ch < pk->channels; ++ch) { const auto [lo, hi] = pk->range(ch, f0, f1); top = std::max({top, -lo, hi}); }
    if (top < lim) continue;
    if (!out.empty() && a - out.back().second < gap) out.back().second = b; else out.push_back({a, b});
  }
  std::vector<std::pair<double, double>> grown;
  for (auto [a, b] : out) {
    a = std::max(0.0, a - before); b = std::min(len, b + after);
    if (!grown.empty() && a <= grown.back().second) grown.back().second = b; else grown.push_back({a, b});
  }
  return grown;
}

void ArrangeState::job(const QString& title, std::function<void()> work, std::function<void()> done) {
  emit jobsChanged(++jobs_, title);
  pool_.start([this, title, work = std::move(work), done = std::move(done)] {
    work();
    QMetaObject::invokeMethod(this, [this, title, done] { --jobs_; done(); emit jobsChanged(jobs_, title); }, Qt::QueuedConnection);
  });
}

QString ArrangeState::mediaDir() const {
  QString root = jx::q(p(), "root");
  if (root.isEmpty()) root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Unsaved";
  QDir().mkpath(root + "/Media");
  return root + "/Media";
}
QString ArrangeState::absPath(const std::string& path) const {
  const QString s = QString::fromStdString(path), root = jx::q(p(), "root");
  return s.isEmpty() || QDir::isAbsolutePath(s) || root.isEmpty() ? s : root + '/' + s;
}
const json* ArrangeState::source(const std::string& id) const {
  if (!id.empty()) for (const json& s : jx::arr(jx::at(p(), "pool"), "sources")) if (jx::s(s, "id") == id) return &s;
  return nullptr;
}
namespace {
QString freeName(const QString& dir, const QString& base) {
  QString out = dir + '/' + base + ".wav";
  for (int i = 2; QFile::exists(out); ++i) out = dir + '/' + base + '-' + QString::number(i) + ".wav";
  return out;
}
// Media inside the session folder is stored relative, so the folder can be moved.
std::string stored(const json& p, const QString& path) {
  const QString root = jx::q(p, "root");
  return (!root.isEmpty() && path.startsWith(root + '/') ? path.mid(root.size() + 1) : path).toStdString();
}
std::string addSource(json& p, const QString& path, const QString& name, double sr, double frames, int ch) {
  const std::string id = newId("src");
  json s = {{"id", id}, {"name", name.toStdString()}, {"path", stored(p, path)}, {"sampleRate", int(sr)}, {"lengthFrames", qint64(frames)}};
  if (ch > 0) s["channels"] = ch;
  jx::arr(jx::obj(p, "pool"), "sources").push_back(std::move(s));
  return id;
}
QString safeName(QString s) { for (QChar& c : s) if (!c.isLetterOrNumber() && c != '-' && c != '_' && c != ' ') c = '_'; return s.trimmed().isEmpty() ? "audio" : s.trimmed().left(80); }
// What the engine does not decode goes through ffmpeg first, when it is there. Only these types: others may point to other files.
json importFile(sonora::Engine& e, const QString& from, const QString& to) {
  const QString tool = QStringList{"m4a", "aac"}.contains(QFileInfo(from).suffix().toLower()) ? QStandardPaths::findExecutable("ffmpeg") : QString();
  if (tool.isEmpty()) return json::parse(e.importAudio(from.toStdString(), to.toStdString()), nullptr, false);
  QTemporaryDir work;
  const QString wav = work.filePath("a.wav");
  QProcess p;
  p.start(tool, {"-nostdin", "-v", "error", "-protocol_whitelist", "file", "-i", "file:" + QFileInfo(from).absoluteFilePath(), "-vn", "-c:a", "pcm_f32le", wav});
  if (!work.isValid() || !p.waitForStarted() || !p.waitForFinished(-1) || p.exitStatus() != QProcess::NormalExit || p.exitCode()) return {{"error", "ffmpeg: " + QString::fromUtf8(p.readAllStandardError()).trimmed().toStdString()}};
  return json::parse(e.importAudio(wav.toStdString(), to.toStdString()), nullptr, false);
}
json renderIsolated(const json& prj, const QString& out, double t0, double t1, double tail, const char* source = "MASTER") {
  sonora::Engine e;
  e.prepare(jx::d(prj, "sampleRate", 48000), 1024);
  std::string err;
  if (!e.loadProjectJson(ops::flattened(prj).dump(), &err)) return {{"error", err}};
  return json::parse(e.render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}, {"tailSeconds", tail}, {"source", source}}}, {"startSeconds", t0}, {"endSeconds", t1},
                                   {"outputPath", out.toStdString()}}.dump()), nullptr, false);
}
QString jobError(const json& r) { return r.is_object() && r.contains("error") ? jx::q(r, "error") : r.is_object() ? QString() : QStringLiteral("render failed"); }
}  // namespace

void ArrangeState::replaceAudio(const ops::Ids& ids, const QString& file, const std::string& pooled) {
  auto put = [=, this](const std::string& media, double secs, const std::function<void(json&)>& first) {
    int n = 0;
    json next = p();  // tried aside first: without an event to change there is nothing to undo
    if (first) first(next);
    const std::string id = media.empty() ? jx::s(jx::arr(next["pool"], "sources").back(), "id") : media;
    n = ops::replaceAudio(next, ids, id, secs);
    if (n) ctx->doc->edit(tr("Replace audio"), [&](json& p) { p = std::move(next); });
    emit message(n ? tr("Audio replaced in %1 event(s)").arg(n) : tr("Nothing to replace: audio parts and locked events are left as they are"));
  };
  if (file.isEmpty()) {
    if (const json* s = source(pooled)) put(pooled, jx::d(*s, "sampleRate") > 0 ? jx::d(*s, "lengthFrames") / jx::d(*s, "sampleRate") : 1e9, {});
    return;
  }
  const QString dst = freeName(mediaDir(), safeName(QFileInfo(file).completeBaseName()));
  auto r = std::make_shared<json>();
  job(tr("Importing audio"), [=, this] { *r = importFile(ctx->engine->engine(), file, dst); }, [=, this] {
    if (!r->is_object() || r->contains("error")) { emit message(tr("Could not import: %1").arg(QFileInfo(file).fileName())); return; }
    const double secs = jx::d(*r, "seconds"), sr = jx::d(*r, "sampleRate", 48000);
    put({}, secs, [&](json& p) { addSource(p, dst, QFileInfo(file).completeBaseName(), sr, secs * sr, 0); p["pool"]["sources"].back()["originalPath"] = file.toStdString(); });
  });
}
void ArrangeState::poolAudio(const QString& file) {
  const QString dst = freeName(mediaDir(), safeName(QFileInfo(file).completeBaseName()));
  auto r = std::make_shared<json>();
  job(tr("Importing audio"), [=, this] { *r = importFile(ctx->engine->engine(), file, dst); }, [=, this] {
    if (!r->is_object() || r->contains("error")) { emit message(tr("Could not import: %1").arg(QFileInfo(file).fileName())); return; }
    const double sr = jx::d(*r, "sampleRate", 48000);
    ctx->doc->edit(tr("Import to the pool"), [&](json& p) { addSource(p, dst, QFileInfo(file).completeBaseName(), sr, jx::d(*r, "seconds") * sr, 0); p["pool"]["sources"].back()["originalPath"] = file.toStdString(); });
    emit message(tr("%1 is in the pool").arg(QFileInfo(file).fileName()));
  });
}
void ArrangeState::importAudio(const QStringList& files, const QString& trackId, double q, bool print) {
  struct Item { QString src, dst; json r; };
  auto items = std::make_shared<std::vector<Item>>();
  QSet<QString> taken;
  for (const QString& f : files) {
    QString base = safeName(QFileInfo(f).completeBaseName()), d = freeName(mediaDir(), base);
    for (int i = 2; taken.contains(d); ++i) d = freeName(mediaDir(), base + '-' + QString::number(i));
    taken.insert(d);
    items->push_back({f, d, {}});
  }
  if (items->empty()) return;
  job(tr("Importing audio"), [this, items] {
    for (Item& i : *items) i.r = importFile(ctx->engine->engine(), i.src, i.dst);
  }, [this, items, trackId, q, print] {
    QStringList failed;
    for (const Item& i : *items) if (!i.r.is_object() || i.r.contains("error")) failed << QFileInfo(i.src).fileName() + ": " + (i.r.is_object() ? jx::q(i.r, "error") : tr("unreadable"));
    ops::Ids made;
    if (failed.size() < int(items->size()))
      ctx->doc->edit(tr("Import audio"), [&](json& p) {
        const TimeMap m(p);
        std::string at = trackId.toStdString();
        for (const Item& i : *items) {
          if (!i.r.is_object() || i.r.contains("error")) continue;
          const QString name = QFileInfo(i.src).completeBaseName();
          const double secs = jx::d(i.r, "seconds"), sr = jx::d(i.r, "sampleRate", 48000);
          const std::string src = addSource(p, i.dst, name, sr, secs * sr, 0);
          json& kept = jx::arr(p["pool"], "sources").back();
          kept["originalPath"] = i.src.toStdString();
          const double bpm = ops::tempoInName(name);
          if (bpm > 0) kept["bpm"] = bpm;
          json* t = at.empty() ? nullptr : Doc::track(p, at);
          if (!t || jx::s(*t, "kind", "AUDIO") != "AUDIO") {  // each file gets its own track unless dropped on one
            json n = ops::newTrack("AUDIO", name, int(jx::arr(p, "tracks").size()));
            const std::string id = n["id"];
            if (print) n["mute"] = true; else if (fitImports) n["extra"]["tempoMode"] = "stretch";
            ops::insertTrack(p, std::move(n), at);
            t = Doc::track(p, id);
            if (trackId.isEmpty()) at.clear();
          }
          json c = ops::newAudioClip(src, m.sec(q), secs, name.toStdString());
          if (jx::s(jx::at(*t, "extra"), "tempoMode") == "stretch") ops::fitTempo(p, c, m);
          made.insert(jx::q(c, "id"));
          jx::arr(*t, "clips").push_back(std::move(c));
          if (jx::q(*t, "id") == trackId) at = "";  // further files go to new tracks
        }
        ops::resolveOverlaps(p, made, autoCrossfade, m);
      });
    if (!made.isEmpty()) ctx->select(ctx->tracks, made);
    if (!failed.isEmpty()) emit message(tr("Could not import: %1").arg(failed.join("; ")));
  });
}

json ArrangeState::isolate(const json& p, json t, bool withFx) {
  json q = {{"sampleRate", p.value("sampleRate", 48000)}, {"tempoMap", jx::at(p, "tempoMap")}, {"pool", jx::at(p, "pool")}, {"midiPool", jx::arr(p, "midiPool")},
            {"panLaw", "BALANCE_0DB"}, {"master", {{"id", "master"}, {"name", "Main"}, {"kind", "MASTER"}, {"volume", 1.0}, {"output", {{"kind", "HARDWARE"}, {"hw", {{"start", 0}, {"count", 2}}}}}}}};
  if (p.contains("root")) q["root"] = p["root"];
  t["volume"] = 1.0; t["pan"] = 0.0; t["trim"] = 1.0; t["mute"] = false; t["solo"] = false; t["recArm"] = false; t["playbackOffset"] = 0.0;
  t["sends"] = json::array(); t["vcaIds"] = json::array(); t["output"] = {{"kind", "MASTER"}};
  t.erase("parentId");
  if (!withFx) t.erase("fx");
  json autos = json::array();
  // What keys a sidechain on the track comes along, with all that feeds it, but is not heard.
  std::set<std::string> keys;
  const std::string self = jx::s(t, "id");
  if (withFx) {
    std::vector<std::string> todo;
    auto sources = [&](const json& k) { for (const json& f : jx::arr(jx::at(k, "fx"), "slots")) todo.push_back(jx::s(f, "sidechainSource")); };
    auto target = [](const json& k) { const json& o = jx::at(k, "output"); const std::string kind = jx::s(o, "kind", "PARENT"); return kind == "TRACK" ? jx::s(o, "targetTrackId") : kind == "PARENT" ? jx::s(k, "parentId") : std::string(); };
    sources(t);
    for (const json& k : jx::arr(p, "tracks")) for (const json& s : jx::arr(k, "sends")) if (jx::b(s, "sidechain") && jx::s(s, "targetTrackId") == self) todo.push_back(jx::s(k, "id"));
    while (!todo.empty()) {
      const std::string id = todo.back();
      todo.pop_back();
      const json* k = id.empty() || id == self || id == "master" ? nullptr : Doc::track(p, id);
      if (!k || !keys.insert(id).second) continue;
      sources(*k);
      for (const json& v : jx::arr(*k, "vcaIds")) if (v.is_string()) todo.push_back(v.get<std::string>());
      for (const json& u : jx::arr(p, "tracks")) {
        bool feeds = target(u) == id;
        for (const json& s : jx::arr(u, "sends")) feeds |= jx::s(s, "targetTrackId") == id;
        if (feeds) todo.push_back(jx::s(u, "id"));
      }
    }
    for (const json& u : jx::arr(p, "tracks")) if (keys.count(jx::s(u, "id"))) {
      json k = u;
      k["solo"] = k["recArm"] = false;
      if (!keys.count(target(k))) { k["output"] = {{"kind", "NONE"}}; k.erase("parentId"); }
      json sends = json::array();
      for (const json& s : jx::arr(u, "sends")) if (keys.count(jx::s(s, "targetTrackId")) || (jx::b(s, "sidechain") && jx::s(s, "targetTrackId") == self)) sends.push_back(s);
      k["sends"] = std::move(sends);
      jx::arr(q, "tracks").push_back(std::move(k));
    }
  }
  if (withFx) for (const json& l : jx::arr(std::as_const(t), "automation")) if (jx::s(l, "target").rfind("fx:", 0) == 0) autos.push_back(l);
  t["automation"] = std::move(autos);
  jx::arr(q, "tracks").push_back(std::move(t));
  return q;
}

void ArrangeState::bounce(const ops::Ids& ids, bool replace) {
  beforeRender();
  struct Item { std::string track; int lane; json prj; QString out, name; double t0, t1; ops::Ids clips; bool midi; json r; };
  auto items = std::make_shared<std::vector<Item>>();
  for (const json& t : jx::arr(p(), "tracks")) {
    std::map<int, Item> lanes;
    for (const json& c : jx::arr(t, "clips")) {
      if (!ids.contains(jx::q(c, "id"))) continue;
      const int lane = jx::i(c, "lane", -1);
      auto [it, fresh] = lanes.try_emplace(lane);
      Item& i = it->second;
      const double a = ops::secStart(c, tm_), b = a + ops::secLen(c, tm_);
      if (fresh) { i.track = jx::s(t, "id"); i.lane = lane; i.t0 = a; i.t1 = b; i.midi = ops::isMidi(c); i.name = jx::q(c, "name"); if (i.name.isEmpty()) i.name = jx::q(t, "name"); }
      i.t0 = std::min(i.t0, a); i.t1 = std::max(i.t1, b);
      i.clips.insert(jx::q(c, "id"));
    }
    for (auto& [lane, i] : lanes) {
      json k = t;
      json only = json::array();
      for (json c : jx::arr(t, "clips")) if (i.clips.contains(jx::q(c, "id"))) { c["lane"] = -1; only.push_back(std::move(c)); }
      k["clips"] = std::move(only);
      ops::endLayerSolo(k);  // what was asked for is printed, whatever is heard now
      if (k.contains("extra")) k["extra"].erase("disabled");
      i.prj = isolate(p(), std::move(k), i.midi);  // audio events are printed before the channel, instruments through it
      i.out = freeName(mediaDir(), safeName(i.name) + "-bounce-" + QString::fromStdString(newId("b")).right(6));
      items->push_back(std::move(i));
    }
  }
  if (items->empty()) return;
  job(tr("Bouncing"), [items] { for (Item& i : *items) i.r = renderIsolated(i.prj, i.out, i.t0, i.t1, 0); }, [this, items, replace] {
    ops::Ids made;
    QStringList bad;
    for (const Item& i : *items) if (const QString e = jobError(i.r); !e.isEmpty()) bad << i.name + ": " + e;
    if (!bad.isEmpty()) { emit message(tr("Bounce failed: %1").arg(bad.join("; "))); return; }
    ctx->doc->edit(tr("Bounce"), [&](json& p) {
      const TimeMap m(p);
      const double sr = jx::d(p, "sampleRate", 48000);
      for (const Item& i : *items) {
        json* t = Doc::track(p, i.track);
        if (!t) continue;
        const std::string src = addSource(p, i.out, i.name, sr, (i.t1 - i.t0) * sr, 2);
        json c = ops::newAudioClip(src, i.t0, i.t1 - i.t0, i.name.toStdString());
        made.insert(jx::q(c, "id"));
        t = Doc::track(p, i.track);
        if (i.midi) {  // instrument parts land on a new audio track below; the part stays, muted
          json n = ops::newTrack("AUDIO", jx::q(*t, "name") + " audio", int(jx::arr(p, "tracks").size()));
          n["clips"].push_back(std::move(c));
          for (json& k : jx::arr(*t, "clips")) if (i.clips.contains(jx::q(k, "id"))) k["mute"] = true;
          ops::insertTrack(p, std::move(n), i.track);
        } else {
          if (i.lane >= 0) c["lane"] = i.lane;
          if (replace) ops::removeClips(p, i.clips, false, m);
          jx::arr(*Doc::track(p, i.track), "clips").push_back(std::move(c));
        }
      }
    });
    ctx->select(ctx->tracks, made);
  });
}

void ArrangeState::exportEvents(const ops::Ids& ids, const QString& folder) {
  beforeRender();
  struct Item { json prj, r; QString out; double t0, t1; };
  auto items = std::make_shared<std::vector<Item>>();
  QStringList bad;
  QSet<QString> taken;
  int parts = 0;
  for (const json& t : jx::arr(p(), "tracks")) for (json c : jx::arr(t, "clips")) {
    if (!ids.contains(jx::q(c, "id"))) continue;
    const QString own = jx::q(c, "name"), base = safeName(own.isEmpty() ? jx::q(t, "name") : own);
    const QString ext = ops::isMidi(c) ? ".mid" : ".wav";
    QString out = folder + '/' + base + ext;
    for (int i = 2; QFile::exists(out) || taken.contains(out); ++i) out = folder + '/' + base + '-' + QString::number(i) + ext;
    taken.insert(out);
    json k = t;
    ops::endLayerSolo(k);
    if (k.contains("extra")) k["extra"].erase("disabled");
    k["mute"] = false;
    c["lane"] = -1; c["mute"] = false;
    const double q = ops::q0(c, tm_), a = ops::secStart(c, tm_), b = a + ops::secLen(c, tm_);
    if (!ops::isMidi(c)) {
      k["clips"] = json::array({std::move(c)});
      items->push_back({isolate(p(), std::move(k), false), {}, out, a, b});
      continue;
    }
    json song = p();  // a part of its own, from the first beat, at the tempo it has here
    json& sig = song["tempoMap"]["timeSigs"];
    sig = json::array({{{"bar", 0}, {"num", tm_.sig(q).num}, {"den", tm_.sig(q).den}}});
    song["tempoMap"]["tempi"] = json::array({{{"qn", 0.0}, {"bpm", tm_.bpm(q)}}});
    song["markers"] = json::array();
    ops::setStart(c, 0, TimeMap(song));
    k["clips"] = json::array({std::move(c)});
    song["tracks"] = json::array({std::move(k)});
    QSaveFile f(out);
    try {
      const QByteArray data = writeMidi(song).data;
      if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit()) ++parts; else bad << QFileInfo(out).fileName() + ": " + f.errorString();
    } catch (const std::exception& e) { bad << QFileInfo(out).fileName() + ": " + e.what(); }
  }
  auto tell = [this, folder](int n, const QStringList& bad) {
    if (bad.isEmpty()) emit message(tr("Saved %1 file(s) in %2").arg(n).arg(QDir(folder).dirName())); else emit message(tr("Could not save: %1").arg(bad.join("; ")));
  };
  if (items->empty()) { if (parts || !bad.isEmpty()) tell(parts, bad); return; }
  job(tr("Saving events"), [items] { for (Item& i : *items) i.r = renderIsolated(i.prj, i.out, i.t0, i.t1, 0); }, [items, tell, parts, bad]() mutable {
    for (const Item& i : *items) if (const QString e = jobError(i.r); !e.isEmpty()) bad << QFileInfo(i.out).fileName() + ": " + e;
    tell(parts + int(items->size()), bad);
  });
}

void ArrangeState::renderClick() {
  double a = 0, b = arrange::projectEnd(p(), tm_);
  if (const json& l = jx::at(p(), "loop"); l.is_object() && jx::b(l, "enabled", true)) {
    auto at = [&](const char* k) { return jx::s(l, "timeBase", "TIME") == "BEATS" ? jx::d(l, k) : tm_.qn(jx::d(l, k)); };
    a = at("start"); b = at("end");
  } else if (b > 0) b = tm_.barQn(tm_.bar(b - 1e-6) + 1);  // to the end of its last bar
  if (b <= a + 1e-6) { emit message(tr("There is nothing in the song yet: set a loop to say how long the click is to be")); return; }
  const double t0 = tm_.sec(a), t1 = tm_.sec(b);
  const QString out = freeName(mediaDir(), "click");
  auto r = std::make_shared<json>();
  job(tr("Rendering the click"), [=, prj = p()] { *r = renderIsolated(prj, out, t0, t1, 0, "CLICK"); }, [=, this] {
    if (const QString e = jobError(*r); !e.isEmpty()) { emit message(tr("Render failed: %1").arg(e)); return; }
    QString made;
    ctx->doc->edit(tr("Render the click"), [&](json& p) {
      const double sr = jx::d(p, "sampleRate", 48000);
      json n = ops::newTrack("AUDIO", tr("Click"), int(jx::arr(p, "tracks").size()));
      made = jx::q(n, "id");
      n["clips"].push_back(ops::newAudioClip(addSource(p, out, tr("Click"), sr, (t1 - t0) * sr, 2), t0, t1 - t0, "Click"));
      ops::insertTrack(p, std::move(n), "");
    });
    ctx->select({made}, {});
  });
}
void ArrangeState::bounceTracks(const ops::Ids& tracks) {
  beforeRender();
  struct Item { std::string track; json prj, r; QString out, name; double t0, t1; };
  auto items = std::make_shared<std::vector<Item>>();
  for (const json& t : jx::arr(p(), "tracks")) {
    if (!tracks.contains(jx::q(t, "id")) || jx::arr(t, "clips").empty() || ops::isDisabled(t)) continue;
    double a = 1e18, b = 0;
    for (const json& c : jx::arr(t, "clips")) { a = std::min(a, ops::secStart(c, tm_)); b = std::max(b, ops::secStart(c, tm_) + ops::secLen(c, tm_)); }
    items->push_back({jx::s(t, "id"), isolate(p(), t, true), {}, freeName(mediaDir(), safeName(jx::q(t, "name")) + "-" + QString::fromStdString(newId("b")).right(6)), jx::q(t, "name"), a, b});
  }
  if (items->empty()) return;
  job(tr("Rendering tracks"), [items] { for (Item& i : *items) i.r = renderIsolated(i.prj, i.out, i.t0, i.t1, 2); }, [this, items] {
    for (const Item& i : *items) if (const QString e = jobError(i.r); !e.isEmpty()) { emit message(tr("Render failed: %1").arg(e)); return; }
    ctx->doc->edit(tr("Bounce to new track"), [&](json& p) {
      const double sr = jx::d(p, "sampleRate", 48000);
      for (const Item& i : *items) {
        json* t = Doc::track(p, i.track);
        if (!t) continue;
        json n = ops::newTrack("AUDIO", i.name + " print", 0);
        for (const char* k : {"color", "volume", "pan", "output", "parentId"}) if (t->contains(k)) n[k] = (*t)[k];
        const std::string src = addSource(p, i.out, i.name, sr, (i.t1 - i.t0 + 2) * sr, 2);
        n["clips"].push_back(ops::newAudioClip(src, i.t0, i.t1 - i.t0 + 2, i.name.toStdString()));
        (*Doc::track(p, i.track))["mute"] = true;
        ops::insertTrack(p, std::move(n), i.track);
      }
    });
  });
}

void ArrangeState::freeze(const QString& id, bool on, FreezeWhat w) {
  if (on) beforeRender();
  const json* t = Doc::track(p(), id.toStdString());
  if (!t) return;
  if (on && !jx::s(jx::at(jx::at(*t, "extra"), "midiOut"), "port").empty()) { emit message(tr("This track plays an instrument outside the computer, which cannot be frozen: record its sound on an audio track")); return; }
  if (on && ops::isDisabled(*t)) { emit message(tr("Enable the track first")); return; }
  const bool frozen = jx::at(jx::at(*t, "extra"), "frozen").is_object();
  if (!on) {
    if (frozen) { asked_ = true; ctx->doc->edit(tr("Unfreeze track"), [&](json& p) { ops::unfreeze(p, [&](const json& t) { return jx::q(t, "id") == id; }); }); asked_ = false; }
    return;
  }
  if (frozen || jx::arr(*t, "clips").empty()) { emit message(frozen ? tr("The track is already frozen") : tr("Nothing to freeze on this track")); return; }
  double a = 1e18, b = 0;
  for (const json& c : jx::arr(*t, "clips")) { a = std::min(a, ops::secStart(c, tm_)); b = std::max(b, ops::secStart(c, tm_) + ops::secLen(c, tm_)); }
  auto r = std::make_shared<json>();
  auto len = std::make_shared<double>(b - a + w.tail);
  const json prj = isolate(p(), *t, true), seen = *t;
  const QString out = freeName(mediaDir(), safeName(jx::q(*t, "name")) + "-freeze-" + QString::fromStdString(newId("f")).right(6));
  job(tr("Freezing"), [=] {
    *r = renderIsolated(prj, out, a, b, w.tail);
    if (!w.autoTail || !jobError(*r).isEmpty()) return;
    double sr = 0;
    const auto x = monoOf(out, &sr);
    size_t n = x.size();
    while (n > 0 && std::fabs(x[n - 1]) < 1e-4f) --n;  // -80 dB
    if (sr > 0) *len = std::clamp(double(n) / sr + .05, b - a, *len);
  }, [=, this] {
    if (const QString e = jobError(*r); !e.isEmpty()) { emit message(tr("Freeze failed: %1").arg(e)); return; }
    const json* now = Doc::track(p(), id.toStdString());
    if (!now || jx::at(*now, "clips") != jx::at(seen, "clips") || jx::at(*now, "fx") != jx::at(seen, "fx")) { emit message(tr("The track changed while it was being frozen")); return; }
    ctx->doc->edit(tr("Freeze track"), [&](json& p) {
      json& k = *Doc::track(p, id.toStdString());
      json f = json::object();
      for (const char* key : {"kind", "clips", "fx", "lanes"}) if (k.contains(key)) f[key] = k[key];
      const double sr = jx::d(p, "sampleRate", 48000);
      const std::string src = addSource(p, out, jx::q(k, "name") + " (frozen)", sr, (b - a + w.tail) * sr, 2);
      json c = ops::newAudioClip(src, a, *len, jx::s(k, "name") + " (frozen)");
      if (*len > b - a + .02) c["fadeOut"] = {{"length", .02}, {"shape", "LINEAR"}};
      if (w.keep) { c["locked"] = true; f["mediaId"] = src; f["clipId"] = c["id"]; }  // which clip is the rendering
      k["kind"] = "AUDIO"; k["clips"] = json::array({c}); k["fx"] = {{"slots", json::array()}}; k["lanes"] = json::array();
      if (w.keep) jx::obj(k, "extra")["frozen"] = std::move(f);
      else if (jx::s(f, "kind", "AUDIO") != "AUDIO") ops::setInput(k, "NONE");  // for good: an audio track from now on
    });
  });
}

void ArrangeState::loadSound(const QString& trackId, const QString& fxId, int pad, const QString& file) {
  auto put = [=, this](const QString& path, double sr, double frames) {
    const json* t = Doc::track(p(), trackId.toStdString());
    if (!t || !mix::slot(*t, fxId.toStdString())) return;  // gone while the file was being read
    ctx->doc->edit(path.isEmpty() ? tr("Remove sound") : tr("Load sound"), [&](json& p) {
      json& x = *mix::slot(*Doc::track(p, trackId.toStdString()), fxId.toStdString());
      const std::string k = std::to_string(pad);
      if (path.isEmpty()) { if (x.contains("samples")) x["samples"].erase(k); return; }
      const std::string id = addSource(p, path, QFileInfo(file).completeBaseName(), sr, frames, 0);
      p["pool"]["sources"].back()["originalPath"] = file.toStdString();
      jx::obj(x, "samples")[k] = {{"mediaId", id}};
    });
  };
  if (file.isEmpty()) return put({}, 0, 0);
  const json* t = Doc::track(p(), trackId.toStdString());
  const json* x = t ? mix::slot(*t, fxId.toStdString()) : nullptr;
  if (x && jx::s(*x, "pluginId") == "sonora.sampler" && QStringList{"sf2", "sfz"}.contains(QFileInfo(file).suffix().toLower())) {  // stays where it is: an .sfz has its sounds around it
    const std::unique_ptr<sonora::Processor> probe = sonora::ProcessorRegistry::create("sonora.sampler");
    probe->prepare(48000, 512);
    if (!probe->loadSound(0, file.toStdString())) { emit message(tr("Could not import: %1").arg(QFileInfo(file).fileName())); return; }
    return put(QFileInfo(file).absoluteFilePath(), 0, 0);
  }
  const QString dst = freeName(mediaDir(), safeName(QFileInfo(file).completeBaseName()));
  auto r = std::make_shared<json>();
  job(tr("Importing audio"), [=, this] { *r = importFile(ctx->engine->engine(), file, dst); }, [=, this] {
    if (!r->is_object() || r->contains("error")) { emit message(tr("Could not import: %1").arg(QFileInfo(file).fileName())); return; }
    const double sr = jx::d(*r, "sampleRate", 48000);
    put(dst, sr, jx::d(*r, "seconds") * sr);
  });
}

std::vector<std::string> ArrangeState::missingMedia() const {
  std::vector<std::string> out;
  for (const json& x : jx::arr(jx::at(p(), "pool"), "sources")) if (const std::string f = jx::s(x, "path"); !f.empty() && !QFileInfo(absPath(f)).isReadable()) out.push_back(jx::s(x, "id"));
  return out;
}
int ArrangeState::locateMissing(const QString& folder) {
  const auto ids = missingMedia();
  auto parts = [](const std::string& f) { return QString::fromStdString(f).replace('\\', '/').split('/', Qt::SkipEmptyParts); };  // a session from Windows, too
  QMultiHash<QString, std::string> want;
  for (const std::string& id : ids) if (const json* x = source(id)) if (const QStringList l = parts(jx::s(*x, "path")); !l.isEmpty()) want.insert(l.last().toLower(), id);
  std::map<std::string, std::pair<int, QString>> best;  // of several with the name, the one whose folders are the most alike
  if (!want.isEmpty()) for (QDirIterator it(folder, QDir::Files | QDir::Readable, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks); it.hasNext();) {  // ponytail: synchronous walk; in the background if people point it at whole disks
    it.next();
    for (const std::string& id : want.values(it.fileName().toLower())) {
      const QStringList a = parts(jx::s(*source(id), "path")), b = it.filePath().split('/', Qt::SkipEmptyParts);
      int same = 0;
      while (same < std::min(a.size(), b.size()) && !a[a.size() - 1 - same].compare(b[b.size() - 1 - same], Qt::CaseInsensitive)) ++same;
      if (auto& k = best[id]; same > k.first) k = {same, it.filePath()};
    }
  }
  if (!best.empty()) ctx->doc->edit(tr("Locate missing files"), [&](json& p) { for (json& x : jx::arr(p["pool"], "sources")) if (const auto k = best.find(jx::s(x, "id")); k != best.end()) x["path"] = k->second.second.toStdString(); });
  return int(best.size());
}

void ArrangeState::addPlugin(const QString& pid, const QString& name, bool instrument, const QString& format, const QString& trackId) {
  json slot = {{"id", newId("fx")}, {"pluginId", pid.toStdString()}, {"name", name.toStdString()}, {"format", format.isEmpty() ? "BUILTIN" : format.toStdString()},
               {"position", instrument ? "INPUT" : "PRE_FADER"}, {"enabled", true}, {"bypass", false}, {"wet", 1.0}};
  ui::startPreset(slot);
  QString made = trackId;
  const json* target = trackId.isEmpty() ? nullptr : Doc::track(p(), trackId.toStdString());
  if (instrument && (!target || (jx::s(*target, "kind") != "INSTRUMENT" && jx::s(*target, "kind") != "MIDI"))) {
    json t = ops::newTrack("INSTRUMENT", name, int(jx::arr(p(), "tracks").size()));
    made = jx::q(t, "id");
    t["fx"]["slots"].push_back(slot);
    ctx->doc->edit(tr("Add instrument"), [&](json& p) { ops::insertTrack(p, t, target && trackId != "master" ? trackId.toStdString() : ""); });
    ctx->select({made}, {});
    return;
  }
  if (!target) { emit message(tr("Select a track or drop the effect on one")); return; }
  if (jx::s(*target, "kind") == "VCA") { emit message(tr("A VCA carries no sound, so it takes no effects")); return; }
  const bool link = !(QApplication::keyboardModifiers() & Qt::AltModifier);
  ctx->doc->edit(instrument ? tr("Change instrument") : tr("Insert effect"), [&](json& p) {
    if (!instrument && link) for (const auto& o : mix::wide(p, {trackId.toStdString()}, "inserts")) if (o != trackId.toStdString()) { json x = slot; x["id"] = newId("fx"); jx::arr(jx::obj(*Doc::track(p, o), "fx"), "slots").push_back(x); }
    json& chain = jx::arr(jx::obj(*Doc::track(p, trackId.toStdString()), "fx"), "slots");
    if (instrument) {
      for (json& s : chain) if (jx::s(s, "position") == "INPUT" || jx::b(jx::at(s, "extra"), "instrument")) { s = slot; return; }
      chain.insert(chain.begin(), slot);
    } else chain.push_back(slot);
  });
}

// ---------------------------------------------------------------- transport and recording
void ArrangeState::onPolled(const json& s) {
  last = s;
  const json &t = jx::at(s, "transport"), &st = jx::at(s, "state");
  const bool was = recording;
  posSec = jx::d(t, "positionSeconds");
  posQn = tm_.qn(posSec);
  playing = jx::b(t, "playing");
  recording = jx::b(t, "recording") && playing;
  cpu = jx::d(st, "cpuLoad");
  for (const json& e : jx::arr(s, "events")) {
    const std::string k = jx::s(e, "type");
    if (k == "RecordStarted") live[jx::q(e, "trackId")] = {posSec};
    else if (k == "RecordStopped") { live.remove(jx::q(e, "trackId")); takeRecorded(e); }
    else if (k == "MidiRecorded") { live.remove(jx::q(e, "trackId")); midiRecorded(e); }
    else if (k == "AutomationWrite") autoWritten(e);
    else if (k == "EngineError") emit message(jx::q(e, "message"));
  }
  if (!was && recording) ctx->doc->endMerge();  // one undo step per recording, however many takes it yields
  if (!playing && loopDue_ && !ctx->doc->inGesture()) loopTo();  // it waited for the end of playback
  if (!playing) { live.clear(); autoPass_.clear(); autoStep_ = false; }
  stopAtMarker();
  emit ticked();
}
void ArrangeState::armSelected() {
  if (recording || (!instrumentFollows && !audioFollows)) return;
  auto kind = [](const json& t) { const std::string k = jx::s(t, "kind", "AUDIO"); return ops::isFrozen(t) || ops::isDisabled(t) ? 0 : k == "INSTRUMENT" || k == "MIDI" ? 1 : k == "AUDIO" ? 2 : 0; };
  bool any[3] = {};
  for (const json& t : jx::arr(p(), "tracks")) if (ctx->tracks.contains(jx::q(t, "id"))) any[kind(t)] = true;
  any[0] = false; any[1] &= instrumentFollows; any[2] &= audioFollows;
  if (!any[1] && !any[2]) return;
  ctx->doc->quiet([&](json& p) {
    for (json& t : jx::arr(p, "tracks")) {
      if (!any[kind(t)]) continue;
      const bool on = ctx->tracks.contains(jx::q(t, "id"));
      if (jx::b(t, "recArm") != on) t["recArm"] = on;
      if ((jx::s(t, "monitor", "AUTO") == "ON") != on) t["monitor"] = on ? "ON" : "AUTO";
    }
  });
}
void ArrangeState::followSelection() {
  const bool events = ctx->clips != followed_ && !ctx->clips.isEmpty(), span = range.valid() && (range.a != looped_.a || range.b != looped_.b);
  followed_ = ctx->clips;
  if (events) cursorToEvents();
  if (!loopFollows) { looped_ = {}; loopDue_ = false; return; }
  if (!events && !span) return;
  loopDue_ = true;
  loopWas_ = jx::at(p(), "loop");
  QTimer::singleShot(0, this, [this] { if (loopDue_ && !playing && !ctx->doc->inGesture()) loopTo(); });  // not in the middle of a drag
}
bool ArrangeState::pointsShown() const {
  const json* t = Doc::track(p(), points.track);
  if (trackFilter_.isEmpty()) for (const json* up = t; up && !jx::s(*up, "parentId").empty();) if ((up = Doc::track(p(), jx::s(*up, "parentId"))) && jx::s(*up, "folderCompact") == "COLLAPSED") return false;
  return t && points.lane >= 0 && points.lane < int(jx::arr(*t, "automation").size()) && jx::b((*t)["automation"][size_t(points.lane)], "visible") && !away().count(points.track);
}
bool ArrangeState::dropPoints(json& p) const {
  json* t = Doc::track(p, points.track);
  if (!t || points.lane < 0 || points.lane >= int(jx::arr(*t, "automation").size())) return false;
  json& l = jx::arr((*t)["automation"][size_t(points.lane)], "points");
  const size_t n = l.size();
  json out = json::array();
  for (json& k : l) if (!points.has(points.track, points.lane, jx::d(k, "time"))) out.push_back(std::move(k));
  l = std::move(out);
  return l.size() < n;
}
void ArrangeState::cursorToEvents() {
  if (!ctx->cursorFollows || playing || recording) return;
  double a = 1e18;
  for (const json& t : jx::arr(p(), "tracks")) for (const json& c : jx::arr(t, "clips")) if (ctx->clips.contains(jx::q(c, "id"))) a = std::min(a, ops::q0(c, tm_));
  if (a < 1e18) setCursor(a);
}
void ArrangeState::loopTo() {
  loopDue_ = false;
  if (jx::at(p(), "loop") != loopWas_) return;
  double a = 1e18, b = 0;
  if (range.valid()) { a = range.a; b = range.b; looped_ = range; }
  else for (const json& t : jx::arr(p(), "tracks")) for (const json& c : jx::arr(t, "clips")) if (ctx->clips.contains(jx::q(c, "id"))) { a = std::min(a, ops::q0(c, tm_)); b = std::max(b, ops::q1(c, tm_)); }
  if (b <= a) return;
  ctx->doc->quiet([&](json& p) { const json& l = jx::at(p, "loop"); const bool on = !l.is_object() || jx::b(l, "enabled", true); p["loop"] = {{"start", a}, {"end", b}, {"enabled", on}, {"timeBase", "BEATS"}}; });
}
void ArrangeState::stopAtMarker() {
  if (!playing && stopAt_ > 0 && std::abs(posSec - stopAt_) < 1e-3 && std::abs(ctx->cursorQn - posQn) > 1e-3) setCursor(posQn, false);  // it did: go on from there
  double next = -1;
  if (!recording) for (const json& k : jx::arr(p(), "markers")) {
    if (!jx::b(k, "stop")) continue;
    const double x = jx::s(k, "timeBase", "TIME") == "BEATS" ? tm_.sec(jx::d(k, "position")) : jx::d(k, "position");
    if (x > posSec + 1e-4 && (next < 0 || x < next)) next = x;
  }
  if (std::abs(next - stopAt_) < 1e-9) return;
  stopAt_ = next;
  ctx->engine->command({{"op", "setStopAt"}, {"seconds", std::max(0.0, next)}, {"enabled", next > 0}});
}

void ArrangeState::takeRecorded(const json& ev) {
  const double frames = jx::d(ev, "frames");
  if (frames < 1) return;
  const std::string id = jx::s(ev, "trackId");
  const double sr = jx::d(jx::at(last, "state"), "sampleRate", 48000);
  double start = jx::d(ev, "startSeconds"), off = 0;
  if (start < 0) { off = -start; start = 0; }
  const double len = frames / sr - off;
  if (len <= 0) return;
  QString made;
  ctx->doc->edit(tr("Record"), [&](json& p) {
    json* t = Doc::track(p, id);
    if (!t) return;
    const TimeMap m(p);
    const QString name = jx::q(*t, "name") + ' ' + QString::number(jx::i(ev, "take", 1));
    const std::string src = addSource(p, jx::q(ev, "path"), name, sr, frames, jx::i(*t, "channels", 2));
    t = Doc::track(p, id);
    json c = ops::newAudioClip(src, start, len, name.toStdString());
    if (off > 0) c["takes"][0]["startOffset"] = off;
    const double a = ops::q0(c, m), b = ops::q1(c, m);
    json under = json::array();
    for (const json& k : jx::arr(std::as_const(*t), "clips"))
      if (jx::i(k, "lane", -1) == -1 && ops::q0(k, m) < b - 1e-6 && ops::q1(k, m) > a + 1e-6) under.push_back(k);
    if (tracksToLayers && !under.empty()) {  // keep every pass: earlier material moves to its own layer
      if (jx::arr(*t, "lanes").empty()) {
        const int l = ops::addLayer(*t, "Take 1");
        for (json k : under) { k["id"] = newId("clp"); k["lane"] = l; t->at("clips").push_back(std::move(k)); }
      }
      const int l = ops::addLayer(*t, "Take " + std::to_string(jx::arr(*t, "lanes").size() + 1));
      json k = c;
      k["id"] = newId("clp"); k["lane"] = l;
      t->at("clips").push_back(std::move(k));
      jx::obj(*t, "extra")["layersOpen"] = true;
    }
    // Audio that goes on past an edge of the take keeps a few milliseconds under it, for a crossfade like any other.
    const double in = m.qn(m.sec(a) + .01), out = m.qn(m.sec(b) - .01);
    ops::Ids past, rest;
    for (const json& k : jx::arr(std::as_const(*t), "clips")) (in < out && !ops::isMidi(k) && (ops::q0(k, m) < a - 1e-4 || ops::q1(k, m) > b + 1e-4) ? past : rest).insert(jx::q(k, "id"));
    ops::eraseRange(*t, -1, a, b, m, past);
    if (!past.isEmpty()) ops::eraseRange(*t, -1, in, out, m, rest);
    ops::endLayerSolo(*t);  // a new take is to be heard
    made = jx::q(c, "id");
    jx::arr(*t, "clips").push_back(std::move(c));
    if (!past.isEmpty()) ops::resolveOverlaps(p, {made}, true, m);
  }, "record");
  if (!made.isEmpty()) ctx->select(ctx->tracks, {made});
}

void ArrangeState::midiRecorded(const json& ev) {
  json notes = jx::arr(ev, "notes"), evs = jx::arr(ev, "events");
  double at = jx::d(ev, "startQn");
  {  // what was played during the count-in: a key still down counts from the downbeat, unless all of it is to stay
    const json* t = Doc::track(p(), jx::s(ev, "trackId"));
    double from = 0;
    for (const json& n : jx::arr(ev, "countIn")) if (at + jx::d(n, "startQn") >= 0) from = std::min(from, jx::d(n, "startQn"));
    for (const json& n : notes) if (at - jx::d(n, "early") >= 0) from = std::min(from, -jx::d(n, "early"));
    bool keep = keepCountIn && t && from < 0 && jx::s(*t, "recMode") != "MIDI_REPLACE";
    const bool over = t && jx::s(*t, "recMode") == "MIDI_OVERDUB";  // goes into the part that is there, which cannot begin any earlier
    if (keep) for (const json& c : jx::arr(*t, "clips")) if (jx::i(c, "lane", -1) < 0 && ops::q0(c, tm_) < at + (over ? 1e-6 : -1e-6) && ops::q1(c, tm_) > tm_.barQn(tm_.bar(at + from)) + 1e-6) { keep = false; emit message(tr("There is an event where the count-in was: its notes were not kept")); break; }
    if (keep) for (const json& n : jx::arr(ev, "countIn")) if (at + jx::d(n, "startQn") >= 0) notes.push_back(n);
    for (json& n : notes) {
      const double e = jx::d(n, "early");
      n.erase("early");
      if (!keep) continue;
      const double back = at - e >= 0 ? e : 0;
      n["startQn"] = jx::d(n, "startQn") - back - from;
      n["lengthQn"] = jx::d(n, "lengthQn") + back;
    }
    if (keep) { for (json& e : evs) e["positionQn"] = jx::d(e, "positionQn") - from; at += from; }
  }
  if (notes.empty() && evs.empty()) return;
  double end = 0;  // as played: quantizing must not make the part any longer
  for (const json& n : notes) end = std::max(end, jx::d(n, "startQn") + jx::d(n, "lengthQn"));
  for (const json& e : evs) end = std::max(end, jx::d(e, "positionQn"));
  const double a = std::max(0.0, tm_.barQn(tm_.bar(at)));  // whole bars, so the part loops cleanly
  int lastBar = tm_.bar(at + end);
  if (tm_.barQn(lastBar) < at + end - 1e-6) ++lastBar;
  const double b = std::max(tm_.barQn(lastBar), a + tm_.sig(a).barLen());
  if (const json* t = Doc::track(p(), jx::s(ev, "trackId")))
    if (const double g = jx::d(jx::at(*t, "extra"), "recordQuantize"); g > 0) {
      const json& l = jx::at(p(), "loop");
      const bool beats = jx::s(l, "timeBase", "TIME") == "BEATS", loop = l.is_object() && jx::b(l, "enabled", true);
      const double l0 = beats ? jx::d(l, "start") : tm_.qn(jx::d(l, "start")), l1 = beats ? jx::d(l, "end") : tm_.qn(jx::d(l, "end"));
      for (json& n : notes) {
        const double was = jx::d(n, "startQn");
        double q = std::max(0.0, std::round((at + was) / g) * g);
        if (loop && l1 > l0 && at + was < l1 && q >= l1 - 1e-6 && at <= l0 + .01) q = l0;  // early for the next pass: it is the downbeat of this one
        else if (q >= b - 1e-6) continue;  // the grid line is outside the part: stays as played
        n["startQn"] = q - at;
        n["extra"]["played"] = {{"was", was}, {"at", q - at}};
      }
    }
  ctx->doc->edit(tr("Record"), [&](json& p) {
    json* t = Doc::track(p, jx::s(ev, "trackId"));
    if (!t) return;
    const TimeMap m(p);
    ops::endLayerSolo(*t);
    const double q = at;
    const std::string mode = jx::s(*t, "recMode");
    json* into = nullptr;
    if (mode == "MIDI_OVERDUB")
      for (json& c : jx::arr(*t, "clips")) if (jx::i(c, "lane", -1) == -1 && ops::isMidi(c) && ops::q0(c, m) <= q + 1e-6 && ops::q1(c, m) > q && ops::midiOf(p, *ops::activeTake(c))) into = &c;
    if (!into) {
      if (mode == "MIDI_REPLACE") ops::eraseRange(*t, -1, a, b, m);
      jx::arr(*t, "clips").push_back(ops::newMidiClip(a, b - a, jx::s(*t, "name") + " " + std::to_string(jx::i(ev, "take", 1))));
      into = &t->at("clips").back();
    }
    json& take = *ops::activeTake(*into);
    const double shift = q - ops::q0(*into, m) + jx::d(take, "startOffset");
    json& mid = *ops::midiOf(p, take);
    for (json n : notes) {
      ops::asPlayed(take, n);
      n["id"] = newId("nt"); n["startQn"] = jx::d(n, "startQn") + shift;
      if (json& x = jx::obj(n, "extra"); x.contains("played")) for (const char* k : {"was", "at"}) x["played"][k] = jx::d(x["played"], k) + shift; else n.erase("extra");
      jx::arr(mid, "notes").push_back(std::move(n)); }
    for (json e : evs) { e["id"] = newId("ev"); e["positionQn"] = jx::d(e, "positionQn") + shift; jx::arr(mid, "events").push_back(std::move(e)); }
  }, "record");
}

void ArrangeState::autoWritten(const json& ev) {
  const json& pts = jx::arr(ev, "points");
  if (pts.empty()) return;
  const std::string key = jx::s(ev, "trackId") + "|" + jx::s(ev, "target");
  double from = jx::d(pts.front(), "time");
  if (auto it = autoPass_.find(key); it != autoPass_.end() && from >= it->second && from - it->second < .1) from = it->second + 1e-4;  // same pass: old points in between go too
  autoPass_[key] = jx::d(pts.back(), "time");
  auto write = [&](json& p) {
    json* t = Doc::track(p, jx::s(ev, "trackId"));
    if (!t) return;
    const TimeMap m(p);
    json& l = *ops::autoLane(*t, jx::s(ev, "target"));
    auto at = [&](double sec) { return ops::laneT(l, m.qn(sec), m); };
    ops::eraseAuto(l, at(from), at(jx::d(pts.back(), "time")) + 1e-6);
    double prev = NAN;
    for (size_t i = 0; i < pts.size(); ++i) {  // drop runs of equal values
      const double v = jx::d(pts[i], "value");
      if (v == prev && i + 1 < pts.size()) continue;
      ops::addPoint(l, at(jx::d(pts[i], "time")), v);
      prev = v;
    }
  };
  if (!autoStep_) { autoStep_ = true; ++autoCount_; }
  ctx->doc->amend(write, tr("Write automation"), QStringLiteral("auto%1").arg(autoCount_));  // one undo step per pass, not one per poll
}
}  // namespace tram
