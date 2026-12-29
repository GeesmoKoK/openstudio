#include "song_prep.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QMutex>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QThreadPool>
#include <QVBoxLayout>
#include "audio_file.h"
#include "prep/speech.h"
#include "model_download.h"
#include "ui/arrange/timemap.h"

namespace tram::shell {
using namespace prep;
namespace {
struct MeterChoice { const char* name; int num, den, pulses, quarter; };  // quarter: clicks in a quarter note, -2: one click for two of them, 0: a dotted one
constexpr MeterChoice kMeters[] = {{"4/4", 4, 4, 4, 1}, {"4/4, two clicks per beat", 4, 4, 8, 2}, {"4/4, a click every two beats", 4, 4, 2, 1}, {"6/8", 6, 8, 6, 2}, {"6/8, two clicks per bar", 6, 8, 2, 1},
                                   {"3/4", 3, 4, 3, 1}, {"3/4, two clicks per beat", 3, 4, 6, 2}, {"2/4", 2, 4, 2, 1}, {"5/4", 5, 4, 5, 1}, {"7/8", 7, 8, 7, 2}, {"12/8", 12, 8, 12, 2}, {"12/8, four clicks per bar", 12, 8, 4, 1}};
QString cleanTitle(QString t) {  // "03 - My_song (Multitracks)" -> "My song"
  t.replace('_', ' ');
  t.remove(QRegularExpression("[\\(\\[][^\\)\\]]*(?:stems?|multi ?tracks?|pistas|secuencias?|wav|mp3)[^\\)\\]]*[\\)\\]]", QRegularExpression::CaseInsensitiveOption));
  t.remove(QRegularExpression("^\\s*\\d{1,3}\\s*[-._)]\\s*(?=\\S)"));
  return t.simplified();
}
}  // namespace
QString SongPrep::fileName(QString t) { for (QChar& c : t) if (QStringLiteral("/\\:*?\"<>|").contains(c) || c < QChar(' ')) c = '-'; while (t.endsWith('.') || t.endsWith(' ')) t.chop(1); while (t.startsWith('.')) t.remove(0, 1); return t.simplified().left(100); }

QString SongPrep::library() { return QSettings().value("live/library", QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/OpenStudio songs").toString(); }

SongPrep::SongPrep(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Prepare a song"));
  setAcceptDrops(true);
  resize(820, 620);
  auto* v = new QVBoxLayout(this);
  pages_ = new QStackedWidget;
  v->addWidget(pages_, 1);

  auto* ask = new QWidget;
  auto* av = new QVBoxLayout(ask);
  av->addStretch();
  auto* what = new QLabel(tr("Drop here the folder with the separate tracks of a song, or a finished song"));
  what->setAlignment(Qt::AlignCenter);
  what->setWordWrap(true);
  av->addWidget(what);
  auto* pick = new QPushButton(tr("Choose a folder..."));
  pick->setObjectName("pick");
  auto* pickSong = new QPushButton(tr("Choose a song..."));
  pickSong->setObjectName("pickSong");
  auto* ph = new QHBoxLayout;
  ph->addStretch();
  ph->addWidget(pick);
  ph->addWidget(pickSong);
  ph->addStretch();
  av->addLayout(ph);
  apart_ = new QCheckBox(tr("Separate a finished song into drums, bass, voice and the rest"));
  apart_->setObjectName("apart");
  apart_->setChecked(modelsBuilt());
  apart_->setEnabled(modelsBuilt());
  av->addWidget(apart_, 0, Qt::AlignCenter);
  problems_ = new QLabel;
  problems_->setObjectName("problems");
  problems_->setTextFormat(Qt::PlainText);
  problems_->setWordWrap(true);
  problems_->setAlignment(Qt::AlignCenter);
  av->addWidget(problems_);
  av->addSpacing(24);
  if (modelsBuilt() && !(modelReady(stemModel()) && modelReady(beatModel()) && modelReady(speechModel()))) {
    auto* extra = new QLabel(tr("Optional downloads, once each:"));
    extra->setObjectName("dim");
    av->addWidget(extra);
  }
  av->addWidget(modelRow(stemModel(), tr("Separate a finished song into drums, bass, voice and the rest"), "stems", true));
  av->addWidget(modelRow(beatModel(), tr("Follow the beat of songs without a click track, also when the tempo changes"), "beats", true));
  av->addWidget(modelRow(speechModel(), tr("Name the sections from what the guide track says"), "speech", true));
  connect(&ModelDownload::of(stemModel()), &ModelDownload::changed, this, [this] { if (!waiting_.isEmpty() && modelReady(stemModel())) take(waiting_); });
  av->addStretch();
  pages_->addWidget(ask);

  auto* wait = new QWidget;
  auto* wv = new QVBoxLayout(wait);
  wv->addStretch();
  status_ = new QLabel;
  status_->setAlignment(Qt::AlignCenter);
  bar_ = new QProgressBar;
  bar_->setRange(0, 1000);
  bar_->setTextVisible(false);
  bar_->setAccessibleName(tr("Progress"));
  auto* stop = new QPushButton(tr("Stop"));
  wv->addWidget(status_);
  wv->addWidget(bar_);
  wv->addWidget(stop, 0, Qt::AlignCenter);
  wv->addStretch();
  pages_->addWidget(wait);

  auto* look = new QWidget;
  auto* lv = new QVBoxLayout(look);
  lv->setContentsMargins(0, 0, 0, 0);
  auto* f = new QFormLayout;
  title_ = new QLineEdit;
  title_->setObjectName("title");
  f->addRow(tr("Song"), title_);
  auto* mh = new QHBoxLayout;
  meter_ = new QComboBox;
  meter_->setObjectName("meter");
  meter_->setAccessibleName(tr("Time signature"));
  for (const MeterChoice& m : kMeters) meter_->addItem(tr(m.name));
  first_ = new QSpinBox;
  first_->setObjectName("first");
  first_->setAccessibleName(tr("Bars start on click"));
  tempo_ = new QLabel;
  tempo_->setObjectName("tempo");
  mh->addWidget(meter_);
  mh->addWidget(new QLabel(tr("Bars start on click")));
  mh->addWidget(first_);
  mh->addWidget(tempo_, 1);
  f->addRow(tr("Time signature"), mh);
  names_ = new QComboBox;
  names_->addItem(tr("Spanish"), true);
  names_->addItem(tr("English"), false);
  f->addRow(tr("Section names in"), names_);
  lv->addLayout(f);
  note_ = new QLabel;
  note_->setObjectName("note");
  note_->setWordWrap(true);
  note_->setTextFormat(Qt::PlainText);
  lv->addWidget(note_);

  auto table = [&](const char* name, const QStringList& heads, const QString& title) {
    auto* t = new QTableWidget(0, int(heads.size()));
    t->setObjectName(name);
    t->setAccessibleName(title);
    t->setHorizontalHeaderLabels(heads);
    t->verticalHeader()->hide();
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->horizontalHeader()->setStretchLastSection(true);
    return t;
  };
  auto* tables = new QHBoxLayout;
  auto* left = new QVBoxLayout;
  sections_ = table("sections", {tr("Bar"), tr("Time"), tr("Section"), tr("Check")}, tr("Sections"));
  sections_->setColumnWidth(0, 70);
  sections_->setColumnWidth(1, 60);
  sections_->setColumnWidth(2, 150);
  left->addWidget(new QLabel(tr("Sections")));
  left->addWidget(sections_, 1);
  auto* lh = new QHBoxLayout;
  auto button = [&](const QString& t, const char* name, const QString& tip) { auto* b = new QPushButton(t); b->setObjectName(name); b->setAutoDefault(false); b->setToolTip(tip); lh->addWidget(b); return b; };
  auto* add = button(tr("Add"), "add", tr("A section after the selected one"));
  auto* del = button(tr("Remove"), "remove", {});
  auto* sooner = button(tr("Bar earlier"), "earlier", tr("Moves the selected sections, or all but the first"));
  auto* later = button(tr("Bar later"), "later", tr("Moves the selected sections, or all but the first"));
  lh->addStretch();
  left->addLayout(lh);
  tables->addLayout(left, 1);
  auto* right = new QVBoxLayout;
  tracks_ = table("tracks", {tr("Track"), tr("Bus")}, tr("Tracks"));
  tracks_->setColumnWidth(0, 190);
  right->addWidget(new QLabel(tr("Tracks")));
  right->addWidget(tracks_, 1);
  click_ = new QCheckBox(tr("Add a click track"));
  click_->setObjectName("click");
  right->addWidget(click_);
  tables->addLayout(right, 1);
  lv->addLayout(tables, 1);
  pages_->addWidget(look);

  auto* h = new QHBoxLayout;
  auto* close = new QPushButton(tr("Close"));
  auto* other = new QPushButton(tr("Save and prepare another"));
  other->setObjectName("saveOther");
  save_ = other;
  openIt_ = new QPushButton(tr("Save and open"));
  openIt_->setObjectName("saveOpen");
  h->addWidget(close);
  h->addStretch();
  h->addWidget(other);
  h->addWidget(openIt_);
  v->addLayout(h);
  for (QPushButton* b : {close, other, pick, pickSong, stop}) b->setAutoDefault(false);
  openIt_->setDefault(true);

  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  connect(stop, &QPushButton::clicked, this, [this] { if (work_) work_->progress.stop = true; status_->setText(tr("Stopping...")); });
  connect(pick, &QPushButton::clicked, this, [this] {
    const QString d = QFileDialog::getExistingDirectory(this, tr("Folder with the tracks of a song"), QSettings().value("live/stems").toString());
    if (!d.isEmpty()) take({d});
  });
  connect(pickSong, &QPushButton::clicked, this, [this] {
    const QString f = QFileDialog::getOpenFileName(this, tr("A finished song"), QSettings().value("live/songs").toString(), tr("Audio") + " (*.wav *.mp3 *.flac *.ogg *.aif *.aiff *.m4a *.aac *.w64)");
    if (f.isEmpty()) return;
    QSettings().setValue("live/songs", QFileInfo(f).absolutePath());
    take({f});
  });
  connect(other, &QPushButton::clicked, this, [this] { finish(false); });
  connect(openIt_, &QPushButton::clicked, this, [this] { finish(true); });
  connect(meter_, &QComboBox::currentIndexChanged, this, [this](int i) { if (filling_) return; { const QSignalBlocker b(first_); first_->setRange(1, kMeters[i].pulses); } again(); });
  connect(first_, &QSpinBox::valueChanged, this, [this] { if (!filling_) again(); });
  connect(names_, &QComboBox::currentIndexChanged, this, [this] { if (!filling_) again(); });
  connect(del, &QPushButton::clicked, this, [this] {
    QList<int> rows;
    for (const QModelIndex& i : sections_->selectionModel()->selectedRows()) if (i.row() > 0) rows << i.row();
    std::sort(rows.rbegin(), rows.rend());
    for (int r : rows) sections_->removeRow(r);
  });
  connect(add, &QPushButton::clicked, this, [this] {
    const int r = sections_->currentRow() < 0 ? sections_->rowCount() - 1 : sections_->currentRow();
    const Song s = song();
    const int from = r < int(s.sections.size()) && r >= 0 ? s.sections[size_t(r)].bar : 0;
    addRow(r + 1, {std::min(from + 8, std::max(1, int(song_.bars.size()) - 2)), names_->currentData().toBool() ? "CORO" : "CHORUS", 1});
    sections_->selectRow(r + 1);
  });
  auto move = [this](int by) {
    QList<int> rows;
    for (const QModelIndex& i : sections_->selectionModel()->selectedRows()) if (i.row() > 0) rows << i.row();
    if (rows.isEmpty()) for (int r = 1; r < sections_->rowCount(); ++r) rows << r;
    for (int r : rows) { auto* b = static_cast<QSpinBox*>(sections_->cellWidget(r, 0)); b->setValue(b->value() + by); }
  };
  connect(sooner, &QPushButton::clicked, this, [move] { move(-1); });
  connect(later, &QPushButton::clicked, this, [move] { move(1); });
  timer_.setInterval(100);
  connect(&timer_, &QTimer::timeout, this, &SongPrep::poll);
  show({});
}
SongPrep::~SongPrep() { if (work_) work_->progress.stop = true; }  // the worker keeps what it needs until it ends

void SongPrep::show(const QStringList& problems) {
  result.reset();
  timer_.stop();
  pages_->setCurrentIndex(0);
  for (QPushButton* b : {save_, openIt_}) b->setVisible(false);
  problems_->setText(problems.join('\n'));
  problems_->setVisible(!problems.isEmpty());
}
void SongPrep::take(const QStringList& paths) {
  QStringList files;
  QString title;
  for (const QString& p : paths) if (QFileInfo(p).isDir()) { files << audioFiles(p); if (title.isEmpty()) title = QDir(p).dirName(); } else files << p;
  if (files.isEmpty()) { show({tr("There are no audio files in that folder")}); return; }
  waiting_.clear();
  const bool apart = files.size() == 1 && apart_->isChecked();
  if (apart && !modelReady(stemModel())) {
    waiting_ = paths;
    show({ModelDownload::of(stemModel()).busy() ? tr("%1 is separated as soon as the download ends").arg(QFileInfo(files[0]).fileName()) : tr("To separate %1, download the file below. It starts by itself after that.").arg(QFileInfo(files[0]).fileName())});
    return;
  }
  if (title.isEmpty()) title = files.size() == 1 ? QFileInfo(files[0]).completeBaseName() : QFileInfo(files[0]).dir().dirName();
  if (files.size() > 1) QSettings().setValue("live/stems", QFileInfo(files[0]).absolutePath());
  start(files, cleanTitle(title), apart);
}
void SongPrep::dragEnterEvent(QDragEnterEvent* e) { if (e->mimeData()->hasUrls() && pages_->currentIndex() == 0) e->acceptProposedAction(); }
void SongPrep::dropEvent(QDropEvent* e) {
  QStringList l;
  for (const QUrl& u : e->mimeData()->urls()) if (u.isLocalFile()) l << u.toLocalFile();
  if (!l.isEmpty()) { e->acceptProposedAction(); take(l); }
}

void SongPrep::start(const QStringList& files, const QString& title, bool apart) {
  if (work_) return;
  auto w = std::make_shared<Work>();
  QDir().mkpath(library());
  w->dir = std::make_unique<QTemporaryDir>(library() + "/.preparing-XXXXXX");  // on the disk where the song will be
  if (!w->dir->isValid() || !QDir(w->dir->path()).mkpath("Media")) { show({tr("Cannot write to %1").arg(library())}); return; }
  w->progress.tell = [p = w.get()](double x, const QString& t) { p->at = std::max(double(p->at), x); if (!t.isEmpty()) { QMutexLocker l(&p->mx); p->text = t; } };
  work_ = w;
  pages_->setCurrentIndex(1);
  status_->setText({});
  bar_->setValue(0);
  timer_.start();
  const int rate = std::clamp(QSettings().value("audio/sampleRate", 48000).toInt(), 44100, 96000);
  QThreadPool::globalInstance()->start([w, files, title, rate, apart, listen = modelReady(speechModel()) ? Listen(hear) : Listen()] {
    try { w->out = prepare(files, title, w->dir->filePath("Media"), rate, listen, w->progress, apart); }
    catch (const std::exception& e) { QMutexLocker l(&w->mx); w->text = QString::fromUtf8(e.what()); }  // most likely no memory
    w->over = true;
  });
}
void SongPrep::poll() {
  if (!work_) return;
  QString text;
  { QMutexLocker l(&work_->mx); text = work_->text; }
  if (!work_->progress.stop) status_->setText(text);
  bar_->setValue(int(work_->at * 1000));
  if (!work_->over) return;
  timer_.stop();
  if (work_->progress.stop || !work_->out) { work_.reset(); show({text.isEmpty() || !timer_.isActive() ? tr("Stopped") : text}); return; }
  result = work_->out;
  QStringList bad;
  int good = 0;
  for (const Loaded& f : result->files) { if (!f.error.isEmpty()) bad << tr("%1 is left out: %2").arg(QFileInfo(f.source).fileName(), f.error); else ++good; }
  if (!good) { work_.reset(); show(bad); return; }
  filling_ = true;
  title_->setText(result->title);
  names_->setCurrentIndex(result->language == "en" ? 1 : 0);
  const Meter& m = result->meter;
  for (int i = 0; i < int(std::size(kMeters)); ++i) if (kMeters[i].num == m.num && kMeters[i].den == m.den && kMeters[i].pulses == m.pulses) { meter_->setCurrentIndex(i); break; }
  first_->setRange(1, m.pulses);
  first_->setValue(m.first % m.pulses + 1);
  bool guide = false;
  tracks_->setRowCount(0);
  for (const Loaded& f : result->files) {
    guide |= f.stem.role == Role::Guide;
    const int r = tracks_->rowCount();
    tracks_->insertRow(r);
    auto* it = new QTableWidgetItem(f.stem.name);
    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    it->setToolTip(QFileInfo(f.source).fileName());
    tracks_->setItem(r, 0, it);
    auto* b = new QComboBox;
    b->setAccessibleName(tr("Bus of %1").arg(f.stem.name));
    b->addItems(buses());
    b->addItem(tr("Leave out"), "out");
    b->setCurrentText(f.stem.bus);
    if (!f.error.isEmpty() || f.silent) { b->setCurrentIndex(b->count() - 1); it->setText(f.stem.name + (f.silent ? tr(" (silent)") : tr(" (cannot be read)"))); }
    if (!f.error.isEmpty()) b->setEnabled(false);
    tracks_->setCellWidget(r, 1, b);
  }
  click_->setChecked(!result->clicked && result->pulses.sec.size() > 1);
  click_->setVisible(!result->clicked && result->pulses.sec.size() > 1);
  if (!result->clicked) bad << (result->pulses.sec.size() > 1 ? tr("There is no click track: the tempo comes from the music. Check it.") : tr("No tempo was found. The song is saved with 120 beats per minute."));
  if (!result->clicked && modelsBuilt() && !modelReady(beatModel())) bad << tr("A tempo that changes can be followed with a download: Options > Live.");
  else if (result->pulses.steady < .97) bad << tr("The click is not regular everywhere: check the bars.");
  if (!guide) bad << tr("There is no guide track: add the sections by hand.");
  else if (!modelReady(speechModel())) bad << tr("What the guide says was not read (Options > Live): add the sections by hand.");
  else if (!result->speechError.isEmpty()) bad << tr("What the guide says could not be read: %1").arg(result->speechError);
  note_->setText(bad.join('\n'));
  note_->setVisible(!bad.isEmpty());
  filling_ = false;
  pages_->setCurrentIndex(2);
  for (QPushButton* b : {save_, openIt_}) b->setVisible(true);
  again();
  emit ready();
}
Meter SongPrep::meter() const {
  const MeterChoice& m = kMeters[std::max(0, meter_->currentIndex())];
  Meter out;
  out.num = m.num; out.den = m.den; out.pulses = m.pulses; out.quarter = m.quarter; out.first = first_->value() - 1;
  return out;
}
void SongPrep::again() {
  if (!result) return;
  song_ = songOf(*result, meter(), names_->currentData().toBool());
  if (song_.bars.size() < 2) { song_.bars.clear(); for (double t = 0; ; t += 2) { song_.bars.push_back(t); if (t >= result->length) break; } song_.num = song_.den = 4; song_.sections = {{0, names_->currentData().toBool() ? "CANCIÓN" : "SONG", 1}}; }
  const auto tempi = temposOf(song_.bars, song_.num * 4. / song_.den);
  double lo = 1e9, hi = 0;
  for (const auto& [bar, bpm] : tempi) { lo = std::min(lo, bpm); hi = std::max(hi, bpm); }
  auto n = [](double x) { return QString::number(x, 'f', 2).remove(QRegularExpression("\\.?0+$")); };
  tempo_->setText(hi - lo < .05 ? tr("%1 bpm, %2 bars").arg(n(tempi[0].second)).arg(song_.bars.size() - 1) : tr("%1 to %2 bpm, %3 bars").arg(n(lo), n(hi)).arg(song_.bars.size() - 1));
  fillSections();
}
void SongPrep::fillSections() {
  sections_->setRowCount(0);
  for (const Section& s : song_.sections) addRow(sections_->rowCount(), s);
}
void SongPrep::addRow(int r, const Section& s) {
  sections_->insertRow(r);
  auto* bar = new QSpinBox;
  bar->setRange(1, std::max(1, int(song_.bars.size()) - 1));
  bar->setValue(s.bar + 1);
  bar->setAccessibleName(tr("Bar of %1").arg(s.name));
  bar->setProperty("sure", s.sure);
  if (r == 0) bar->setEnabled(false);
  sections_->setCellWidget(r, 0, bar);
  for (int c : {1, 3}) { auto* i = new QTableWidgetItem; i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable); sections_->setItem(r, c, i); }
  sections_->setItem(r, 2, new QTableWidgetItem(s.name));
  auto now = [this, bar] { for (int i = 0; i < sections_->rowCount(); ++i) if (sections_->cellWidget(i, 0) == bar) place(i); };
  now();
  connect(bar, &QSpinBox::valueChanged, this, [bar, now] { bar->setProperty("sure", 1.); now(); });
}
void SongPrep::place(int r) {
  auto* bar = static_cast<QSpinBox*>(sections_->cellWidget(r, 0));
  sections_->item(r, 1)->setText(TimeMap::clock(std::max(0., song_.bars[size_t(bar->value() - 1)])).mid(3, 5));
  sections_->item(r, 3)->setText(bar->property("sure").toDouble() < 1 ? tr("Perhaps a bar off") : QString());
}
Song SongPrep::song() const {
  Song s = song_;
  s.title = title_->text().simplified();
  s.sections.clear();
  for (int r = 0; r < sections_->rowCount(); ++r)
    if (const QString n = sections_->item(r, 2)->text().simplified(); !n.isEmpty()) s.sections.push_back({static_cast<QSpinBox*>(sections_->cellWidget(r, 0))->value() - 1, n, 1});
  std::stable_sort(s.sections.begin(), s.sections.end(), [](const Section& a, const Section& b) { return a.bar < b.bar; });
  return s;
}
QString SongPrep::save(QString* err) {
  if (!result || !work_) return {};
  const Song s = song();
  const QString name = fileName(s.title);
  if (name.isEmpty()) { *err = tr("Give the song a name"); title_->setFocus(); return {}; }
  QDir media(work_->dir->filePath("Media"));
  std::vector<Stem> stems;
  QStringList drop;
  if (click_->isVisibleTo(this) && click_->isChecked()) {
    const Audio x = clickOf(s, result->rate, result->length);
    sonora::WriterSpec ws;
    ws.format = sonora::FileFormat::Flac; ws.channels = 1; ws.sampleRate = result->rate; ws.bits = 16;
    std::string e;
    auto w = sonora::createAudioWriter(media.filePath("OpenStudio click.flac").toStdString(), ws, &e);
    if (!w || !w->write(x.data(), x.size()) || !w->close()) { *err = tr("Cannot write the click track"); return {}; }
    stems.push_back({"Media/OpenStudio click.flac", "Click", "CLICK", Role::Click, double(x.size()) / result->rate, result->rate, 1});
  }
  for (size_t i = 0; i < result->files.size(); ++i) {
    const Loaded& f = result->files[i];
    auto* b = static_cast<QComboBox*>(tracks_->cellWidget(int(i), 1));
    if (b->currentData() == "out" || f.silent || !f.error.isEmpty()) { drop << QFileInfo(f.stem.file).fileName(); continue; }
    Stem t = f.stem;
    t.bus = b->currentText();
    t.role = t.bus == "CLICK" ? Role::Click : t.bus == "GUIDE" ? Role::Guide : t.bus == "ORIGINAL" ? Role::Reference : Role::Stem;
    stems.push_back(t);
  }
  if (stems.empty()) { *err = tr("Every track is left out"); return {}; }
  json p = build(s, stems, {});
  p.erase("root");
  const std::string text = p.dump(1, ' ', false, json::error_handler_t::replace);
  QString to = library() + '/' + name;
  for (int n = 2; QFileInfo::exists(to); ++n) to = library() + '/' + name + QStringLiteral(" (%1)").arg(n);  // a song that is there is never replaced
  const QString file = QFileInfo(to).fileName() + ".tram";
  QSaveFile o(work_->dir->filePath(file));
  if (!o.open(QIODevice::WriteOnly) || o.write(text.data(), qint64(text.size())) != qint64(text.size()) || !o.commit()) { *err = o.errorString(); return {}; }
  for (const QString& f : drop) media.remove(f);
  if (!QDir().rename(work_->dir->path(), to)) { *err = tr("Cannot write to %1").arg(library()); return {}; }
  work_->dir->setAutoRemove(false);
  QFile::setPermissions(to, QFile::permissions(library()));  // the temporary folder was for this user only
  work_.reset();
  return to + '/' + file;
}
void SongPrep::finish(bool now) {
  QString e;
  const QString f = save(&e);
  if (f.isEmpty()) { if (!e.isEmpty()) QMessageBox::warning(this, windowTitle(), e); return; }
  if (now) { accept(); if (open) open(f); return; }
  show({tr("%1 is in the library").arg(QFileInfo(f).completeBaseName())});
}
}  // namespace tram::shell
