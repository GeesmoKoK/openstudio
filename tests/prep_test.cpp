// Preparing a song: names of files and sections, click, bars, sections, the session that comes out, the window and the download.
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <cmath>
#include <cstdio>
#include <functional>
#include "audio_file.h"
#include "core/app_context.h"
#include "core/engine_bridge.h"
#include "prep/speech.h"
#include "ui/arrange/timemap.h"
#include "ui/shell/main_window.h"
#include "ui/shell/song_prep.h"
#include "ui/shell/model_download.h"
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)
#define NEAR(a, b, e) do { const double a_ = (a), b_ = (b); if (!(std::fabs(a_ - b_) <= (e))) { std::fprintf(stderr, "FAIL %s:%d %s = %g, want %g\n", __FILE__, __LINE__, #a, a_, b_); std::exit(1); } } while (0)
using namespace tram;
using namespace tram::prep;

namespace {
constexpr int kRate = 48000;
void beep(Audio& x, double at, double len, double hz, double level) {
  for (int i = 0; i < int(len * kRate); ++i) if (const long k = std::lround(at * kRate) + i; k >= 0 && k < long(x.size())) x[size_t(k)] += float(level * std::sin(2 * M_PI * hz * i / kRate));
}
Audio clicks(double from, double beat, int every, double seconds, int skipFrom = -1, int skipTo = -1) {
  Audio x(size_t(seconds * kRate));
  int i = 0;
  for (double t = from; t < seconds; t += beat, ++i) if (i < skipFrom || i >= skipTo) beep(x, t, .02, i % every ? 1000 : 1600, i % every ? .4 : .7);
  return x;
}
void write(const QString& f, const Audio& x) {
  sonora::WriterSpec s;
  s.channels = 1; s.sampleRate = kRate; s.bits = 24;
  auto w = sonora::createAudioWriter(f.toStdString(), s);
  CHECK(w && w->write(x.data(), x.size()) && w->close());
}
void until(const std::function<bool()>& ok) { QElapsedTimer t; t.start(); while (!ok()) { CHECK(t.elapsed() < 60000); QEventLoop l; QTimer::singleShot(10, &l, &QEventLoop::quit); l.exec(); } }

void names() {
  const std::pair<const char*, const char*> files[] = {{"Click track.mp3", "CLICK"}, {"01 Guide.wav", "GUIDE"}, {"Guía.wav", "GUIDE"}, {"Guide Vocals.wav", "VOICE"}, {"Synth bass.mp3", "BASS"}, {"Sintetizador de bajo 2.mp3", "BASS"},
      {"BGVS FX 1.mp3", "CHOIR"}, {"Lead Vocal.wav", "VOICE"}, {"AG 1.mp3", "AG"}, {"EG1.mp3", "EG"}, {"Electric Piano.wav", "KEYS"}, {"Keys 3.mp3", "KEYS"}, {"drums.mp3", "DRUMS"}, {"Loop.mp3", "PERC"}, {"FX.mp3", "OTHERS"},
      {"ORIGINAL.mp3", "ORIGINAL"}, {"MD.wav", "MD"}, {"Saxofon.mp3", "OTHERS"}, {"Batería.wav", "DRUMS"}, {"Acoustic Guitar.wav", "AG"}, {"Electric Guitar 2.wav", "EG"}, {"Song_Name_-_Bass.wav", "BASS"}};
  for (const auto& [f, bus] : files) if (placeOf(QString::fromUtf8(f)).bus != bus) { std::fprintf(stderr, "FAIL %s is %s\n", f, qPrintable(placeOf(QString::fromUtf8(f)).bus)); std::exit(1); }
  CHECK(placeOf("click.wav").role == Role::Click && placeOf("Cues.wav").role == Role::Guide && placeOf("mix.wav").role == Role::Reference);
  CHECK(sectionName("Coro, dos, tres, cuatro.", true) == "CORO" && sectionName(" Coro 2.", true) == "CORO 2" && sectionName("Chorus two, two, three, four", false) == "CHORUS 2");
  CHECK(sectionName("Pre-coro uno", true) == "PRE-CORO 1" && sectionName(QString::fromUtf8("Interlúdio"), false) == "INTERLUDE" && sectionName("Verso 1.", false) == "VERSE 1");
  CHECK(sectionName("Uno, dos, tres.", true).isEmpty() && sectionName("Entra la banda", true).isEmpty() && sectionName("", true).isEmpty());
  CHECK(countIn("Uno, dos, tres, cuatro") == 4 && countIn("Chorus 2, 3, 4, 5, 6") == 6 && countIn("Verso 1") == 0 && countIn("234") == 4);
}

void bars() {
  // 100 per minute, the first beat late, four clicks missing in the middle, high on each fourth
  const Audio x = clicks(.35, .6, 4, 90, 60, 64);
  const Pulses p = pulsesOf(x, kRate);
  NEAR(p.period, .6, .002);
  CHECK(p.index.back() == 149 && p.sec.size() == 146 && p.steady > .99);
  Meter m = meterOf(p, {});
  CHECK(m.num == 4 && m.pulses == 4 && m.first % 4 == 0);
  auto b = barLines(p, m, 90);
  NEAR(b[0], .35, .003);
  NEAR(b[20], .35 + 20 * 2.4, .003);
  auto t = temposOf(b, 4);
  CHECK(t.size() == 1 && t[0].second == 100);
  CHECK(pulsesOf(Audio(kRate * 5), kRate).sec.empty() && barLines({}, {}, 10).empty() && meterOf({}, {}).num == 4);
  // 6/8 with a click on each eighth
  m = meterOf(pulsesOf(clicks(0, .39, 6, 90), kRate), {});
  CHECK(m.num == 6 && m.den == 8 && m.pulses == 6 && m.first == 0);
  // Two tempos: a bar line is never further off than the ear can tell
  std::vector<double> two{0};
  for (int i = 0; i < 40; ++i) two.push_back(two.back() + (i < 20 ? 2. : 1.8));
  t = temposOf(two, 4);
  CHECK(t.size() == 2 && t[0].second == 120 && t[1].first == 20);
  NEAR(t[1].second, 133.333, .01);
}

void sections() {
  std::vector<double> bars;
  for (int i = 0; i <= 40; ++i) bars.push_back(i * 2.4);
  const std::vector<Phrase> said{{2.4, 4.6, "Intro, dos, tres, cuatro"}, {21.55, 22.2, "Verso 1"}, {40.8, 41.2, "Coro"}, {60, 60.4, "Toda la banda"}, {76.8, 77.2, "Final"}};
  std::vector<double> change(41);
  for (int i : {2, 10, 18, 33}) change[size_t(i)] = 1;
  const auto s = sectionsOf(said, bars, change, -1, true);
  CHECK(s.size() == 4 && s[0].bar == 2 && s[1].bar == 10 && s[1].name == "VERSO 1" && s[2].bar == 18 && s[3].bar == 33 && s[3].name == "FINAL");
  CHECK(sectionsOf({}, bars, change, -1, true).empty() && sectionsOf(said, {}, {}, -1, true).empty());
}

void listened(const QString& dir) {  // from files to sections, with a voice that says what it is told to
  const double beat = 60 / 83., bar = 4 * beat, len = 32 * bar;
  Audio guide(size_t(len * kRate)), drums = guide, pad = guide;
  std::vector<QString> words{"Uno.", "Dos.", "Intro, dos, tres, cuatro.", "Verso.", "Coro.", "Puente dos."};
  beep(guide, 0, .4, 300, .5);
  beep(guide, 2 * beat, .4, 300, .5);
  beep(guide, bar, 3 * beat + .35, 300, .5);
  for (int b : {5, 13, 21}) beep(guide, b * bar, .6, 300, .5);
  for (int i = 8; i < 128; ++i) beep(drums, i * beat, .05, i % 2 ? 200 : 90, .6);
  beep(pad, 6 * bar, 8 * bar, 440, .05);
  beep(pad, 14 * bar, 8 * bar, 660, .3);
  beep(pad, 22 * bar, 8 * bar, 330, .05);
  QDir().mkpath(dir + "/said/Media");
  write(dir + "/said/Guide.wav", guide);
  write(dir + "/said/Drums.wav", drums);
  write(dir + "/said/Pad.wav", pad);
  write(dir + "/said/Click.wav", clicks(0, beat, 4, len));
  const Listen voice = [&](std::vector<Phrase>& s, const Audio&, double, QString* lang, const std::function<void(double)>&, const std::atomic<bool>&) { CHECK(s.size() == words.size()); for (size_t i = 0; i < s.size(); ++i) s[i].text = words[i]; *lang = "es"; return QString(); };
  for (const bool click : {true, false}) {
    QStringList files = audioFiles(dir + "/said");
    if (!click) files.removeAt(0);
    Progress pg;
    const auto r = prepare(files, "x", dir + "/said/Media", kRate, voice, pg);
    const Song s = songOf(*r, r->meter, true);
    CHECK(r->clicked == click && s.num == 4 && s.sections.size() == 5);
    NEAR(temposOf(s.bars, 4)[0].second, 83, .05);
    const std::pair<int, const char*> want[] = {{0, "CUENTA"}, {2, "INTRO"}, {6, "VERSO"}, {14, "CORO"}, {22, "PUENTE 2"}};
    for (size_t i = 0; i < 5; ++i) { CHECK(s.sections[i].name == want[i].second); NEAR(s.bars[size_t(s.sections[i].bar)], want[i].first * bar, .03); }
  }
}

void session() {
  Song s;
  s.title = "Prueba";
  s.start = .5;
  for (int i = 0; i <= 10; ++i) s.bars.push_back(.5 + 2 * i);
  s.sections = {{0, "CUENTA", 1}, {2, "INTRO", 1}, {6, "CORO", 1}};
  json p = build(s, {{"Media/a.flac", "Bass", "BASS", Role::Stem, 21, kRate, 1}, {"Media/b.flac", "Click", "CLICK", Role::Click, 21, kRate, 1}, {"Media/c.flac", "Mix", "ORIGINAL", Role::Reference, 21, kRate, 2}}, "/x");
  const TimeMap m(p);
  const json& t = p["tracks"];
  CHECK(t.size() == 6 && t[0]["name"] == "CLICK" && t[0]["kind"] == "FOLDER" && t[1]["parentId"] == t[0]["id"] && t[2]["name"] == "BASS" && t[4]["mute"] == true);
  // The first beat of the files falls on a bar line, and so does each section
  NEAR(m.qn(double(t[1]["clips"][0]["position"]) + .5), 4, 1e-6);
  CHECK(p["regions"].size() == 3 && p["regions"][1]["start"] == 12. && p["regions"][1]["end"] == 28. && p["regions"][2]["end"] == 44.);
  s.start = 0;
  for (double& b : s.bars) b -= .53;  // begins inside the bar: what is before it is not heard
  p = build(s, {{"Media/a.flac", "Bass", "BASS", Role::Stem, 21, kRate, 1}}, "/x");
  CHECK(p["regions"][0]["start"] == 0.);
}

void window(const QString& dir) {
  QSettings().setValue("live/library", dir + "/library");
  QDir().mkpath(dir + "/01 - My_song (stems)");
  const QString in = dir + "/01 - My_song (stems)/";
  Audio bass(size_t(40 * kRate));
  for (int i = 0; i < 20; ++i) beep(bass, i * 2, 1, 80, i < 8 ? .1 : .5);
  write(in + "Click.wav", clicks(0, .5, 4, 40));
  write(in + "Bass.wav", bass);
  write(in + "Keys.wav", Audio(size_t(40 * kRate)));
  QFile broken(in + "Pad.mp3");
  CHECK(broken.open(QIODevice::WriteOnly) && broken.write("not music") > 0);
  broken.close();
  CHECK(audioFiles(in).size() == 4);
  shell::MainWindow w({true});
  w.context()->run("tools.prepareSong");
  auto* d = w.findChild<shell::SongPrep*>();
  CHECK(d);
  d->start(audioFiles(in), "My song");
  until([&] { return bool(d->result); });
  auto* tracks = d->findChild<QTableWidget*>("tracks");
  auto* secs = d->findChild<QTableWidget*>("sections");
  auto* meter = d->findChild<QComboBox*>("meter");
  CHECK(tracks->rowCount() == 4 && meter->currentText() == "4/4" && d->song().bars.size() == 21 && secs->rowCount() == 1);
  auto bus = [&](int r) { return static_cast<QComboBox*>(tracks->cellWidget(r, 1)); };
  CHECK(bus(0)->currentText() == "BASS" && bus(1)->currentText() == "CLICK" && bus(2)->currentData() == "out" && !bus(3)->isEnabled());
  meter->setCurrentText("3/4");
  CHECK(d->song().num == 3 && d->song().bars.size() == 28);
  meter->setCurrentText("4/4");
  d->findChild<QPushButton*>("add")->click();
  CHECK(secs->rowCount() == 2 && d->song().sections[1].bar == 8);
  secs->item(1, 2)->setText("PUENTE");
  d->findChild<QPushButton*>("later")->click();
  CHECK(d->song().sections[1].bar == 9 && d->song().sections[1].name == "PUENTE" && d->song().sections[0].bar == 0);
  CHECK(secs->item(0, 1)->text() == "00:00");
  if (const QByteArray to = qgetenv("TRAM_SHOTS"); !to.isEmpty()) CHECK(d->grab().save(QDir(to).filePath("prepare.png")));
  d->findChild<QPushButton*>("saveOpen")->click();
  const QString file = dir + "/library/My song/My song.tram";
  CHECK(QFile::exists(file) && w.session()->path == file && w.lastProblems.isEmpty());
  CHECK(QDir(dir + "/library").entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot) == QStringList("My song"));
  CHECK((QDir(dir + "/library/My song/Media").entryList(QDir::Files) == QStringList{"Bass.flac", "Click.flac"}));
  const json p = w.context()->doc->p();
  CHECK(p["regions"].size() == 2 && p["regions"][1]["start"] == 36. && p["tempoMap"]["tempi"][0]["bpm"] == 120.);
  // It is heard
  w.context()->engine->flush();
  const json r = json::parse(w.context()->engine->engine().render(json{{"settings", {{"format", "WAV"}, {"bitDepth", 32}, {"channels", 2}, {"source", "MASTER"}}}, {"startSeconds", 20.}, {"endSeconds", 21.}, {"outputPath", (dir + "/out.wav").toStdString()}}.dump()));
  std::vector<std::vector<float>> x;
  int sr = 0;
  CHECK(!r.contains("error") && sonora::readWholeFile((dir + "/out.wav").toStdString(), x, sr));
  float top = 0;
  for (float v : x[0]) top = std::max(top, std::abs(v));
  if (top < .3f) std::fprintf(stderr, "top %g %s\n", top, r.dump().c_str());
  CHECK(top > .3f);
  // The same song again does not replace the first; without a click one can be made
  shell::SongPrep again(nullptr);
  again.start({in + "Bass.wav"}, "My song");
  until([&] { return bool(again.result); });
  if (auto* c = again.findChild<QCheckBox*>("click"); again.song().bars.size() > 2 && !c->isHidden()) CHECK(c->isChecked());
  QString e;
  const QString second = again.save(&e);
  CHECK(second == dir + "/library/My song (2)/My song (2).tram" && QFile::exists(second) && QFile::exists(file));
  // Closed while it works: nothing stays behind
  { shell::SongPrep gone(nullptr); gone.start(audioFiles(in), "x"); }
  until([&] { return QDir(dir + "/library").entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).size() == 2; });
}

void download(const QString& dir) {  // what arrives is checked before it gets its name
  qputenv("OPENSTUDIO_MODELS", (dir + "/speech").toUtf8());
  QFile f(dir + "/fake.bin");
  CHECK(f.open(QIODevice::WriteOnly) && f.write("something else") > 0);
  f.close();
  auto& d = shell::ModelDownload::of(speechModel());
  d.start(QUrl::fromLocalFile(f.fileName()));
  until([&] { return !d.busy(); });
  CHECK(!d.error.isEmpty() && !modelReady(speechModel()) && QDir(dir + "/speech").entryList(QDir::Files | QDir::Hidden).isEmpty());
  std::vector<Phrase> said{{0, 1, {}}};
  QString lang;
  CHECK(!hear(said, Audio(kRate), kRate, &lang, {}, false).isEmpty());
}

void beats() {  // what the network hears is not every beat and not only beats
  auto heard = [](const std::function<double(int)>& at, int n) {
    Beats b;
    for (int i = 0; i < n; ++i) {
      if (i % 23 == 7) continue;                                             // one is lost
      b.sec.push_back(std::round(at(i) * 50) / 50); b.first.push_back(i % 4 == 2 && i % 5);
      if (i % 31 == 9) { b.sec.push_back((at(i) + at(i + 1)) / 2); b.first.push_back(false); }  // one too many
    }
    return b;
  };
  auto check = [](const std::function<double(int)>& at, const Pulses& p, int n, double e) {
    const Meter m = meterOf(p, {});
    CHECK(m.num == 4 && m.pulses == 4);
    const auto bars = barLines(p, m, at(n));
    int right = 0;
    for (int i = 2; i < n; i += 4) for (double b : bars) right += std::abs(b - at(i)) < e;
    if (right < n / 4 - 2) std::fprintf(stderr, "%d of %d bars, first %g %g want %g %g, period %g steady %g\n", right, n / 4, bars[0], bars[1], at(2), at(6), p.period, p.steady);
    CHECK(right >= n / 4 - 2);
    return temposOf(bars, 4);
  };
  auto even = [](int i) { return 1.3 + i * 60 / 137.; };
  const auto one = check(even, pulsesFrom(heard(even, 400)), 400, .01);
  CHECK(one.size() == 1);
  NEAR(one[0].second, 137, .05);
  auto drift = [](int i) { return 1.3 + i * .5 + 3 * std::sin(i / 60.); };     // 109 to 133 bpm
  const auto many = check(drift, pulsesFrom(heard(drift, 400)), 400, .05);
  CHECK(many.size() > 4);
  CHECK(pulsesFrom(Beats{}).sec.empty() && pulsesFrom(Beats{{1, 1.5}, {true, false}}).sec.empty());
}

void networks() {  // only where OPENSTUDIO_MODELS has them
  if (!modelReady(beatModel()) || !modelReady(stemModel())) { std::puts("no networks here"); return; }
  const int sr = kStemRate, n = sr * 12;
  Stereo song(2, std::vector<float>(size_t(n))), low = song;
  unsigned r = 1;
  for (int i = 0; i < n; ++i) {
    const double t = double(i) / sr, in = std::fmod(t, .5);
    low[0][size_t(i)] = low[1][size_t(i)] = float(.25 * std::sin(2 * M_PI * 55 * t) * std::min(1., 40 * in));
    r = r * 1664525 + 1013904223;
    const double hit = std::fmod(t, 1) < .5 ? std::sin(2 * M_PI * 60 * in) * std::exp(-in * 18) : (double(r >> 16) / 32768 - 1) * std::exp(-in * 25);
    song[0][size_t(i)] = song[1][size_t(i)] = low[0][size_t(i)] + float(.6 * hit);
  }
  std::vector<Stereo> parts;
  double told = 0;
  CHECK(separate(parts, song, [&](double x) { told = x; }, false).isEmpty() && parts.size() == 4 && parts[0][1].size() == size_t(n) && told == 1);
  double left = 0, all = 0, bass = 0;
  for (int i = 0; i < n; ++i) { double s = 0; for (const Stereo& p : parts) s += p[0][size_t(i)]; const double x = song[0][size_t(i)]; left += (x - s) * (x - s); all += x * x; const double d = x - low[0][size_t(i)] - parts[0][0][size_t(i)]; bass += d * d; }
  CHECK(left < .02 * all);          // the parts are the song
  CHECK(bass < .3 * all);           // and the drums the drums
  std::atomic<bool> stop = true;
  CHECK(!separate(parts, song, {}, stop).isEmpty());
  Beats b;
  CHECK(beatsIn(b, song[0], sr, {}, false).isEmpty() && b.sec.size() > 15);
  const Pulses p = pulsesFrom(b);
  NEAR(std::remainder(p.period, .5), 0, .01);
  std::puts("networks ok");
}

void alone(const QString& dir) {  // a finished song without the file that separates it: asks for it and waits
  if (!modelsBuilt()) return;
  shell::SongPrep w(nullptr);
  w.take({dir + "/fake.bin"});
  CHECK(!w.result && w.findChild<QLabel*>("problems")->text().contains("fake.bin") && w.findChild<QPushButton*>("stems") && !w.findChild<QPushButton*>("stems")->isHidden());
}
}  // namespace

int main(int argc, char** argv) {
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  QApplication::setApplicationName("prep_test");
  QApplication::setOrganizationName("openstudio-test");
  QTemporaryDir t;
  names();
  bars();
  beats();
  networks();
  sections();
  session();
  listened(t.path());
  download(t.path());
  alone(t.path());
  window(t.path());
  std::puts("song preparation ok");
}
