#include "live_ui.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDir>
#include <QDirIterator>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <cmath>
#include "session.h"
#include "song_prep.h"
#include "ui/theme.h"

namespace tram::shell {
namespace {
QPushButton* button(QHBoxLayout* h, const QString& text, const char* name, const QString& tip = {}) {
  auto* b = new QPushButton(text);
  b->setObjectName(name);
  b->setAutoDefault(false);
  b->setToolTip(tip);
  h->addWidget(b);
  return b;
}
json readSong(const QString& file, QString* e) { QStringList w; return Session::read(live::found(file, SongPrep::library()), &w, e); }
}  // namespace

Setlist::Setlist(AppContext* c, QWidget* parent) : QDialog(parent), ctx_(c) {
  here_ = !jx::arr(jx::at(jx::at(c->doc->p(), "extra"), "setlist"), "songs").empty();
  setWindowTitle(tr("Songs for a service"));
  resize(860, 560);
  auto* v = new QVBoxLayout(this);
  auto* top = new QHBoxLayout;
  name = new QLineEdit(here_ ? jx::q(c->doc->p(), "name") : tr("Service %1").arg(QDate::currentDate().toString(Qt::ISODate)));
  name->setObjectName("name");
  top->addWidget(new QLabel(tr("Name")));
  top->addWidget(name, 1);
  v->addLayout(top);
  auto* h = new QHBoxLayout;
  auto* left = new QVBoxLayout;
  left->addWidget(new QLabel(tr("Prepared songs")));
  auto* filter = new QLineEdit;
  filter->setObjectName("filter");
  filter->setPlaceholderText(tr("Search"));
  filter->setClearButtonEnabled(true);
  left->addWidget(filter);
  library_ = new QListWidget;
  library_->setObjectName("library");
  library_->setAccessibleName(tr("Prepared songs"));
  library_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  left->addWidget(library_, 1);
  auto* lh = new QHBoxLayout;
  auto* put = button(lh, tr("Add"), "add", tr("Adds the selected songs at the end of the list"));
  lh->addStretch();
  left->addLayout(lh);
  h->addLayout(left, 2);
  auto* right = new QVBoxLayout;
  right->addWidget(new QLabel(tr("In this order")));
  table_ = new QTableWidget(0, 3);
  table_->setObjectName("songs");
  table_->setAccessibleName(tr("Songs in the order they are played"));
  table_->setHorizontalHeaderLabels({tr("Song"), tr("Key"), tr("At the end")});
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  table_->setStyleSheet("QHeaderView, QTableCornerButton::section { background: transparent; border: none; }");
  table_->setColumnWidth(1, 110);
  table_->setColumnWidth(2, 150);
  right->addWidget(table_, 1);
  auto* rh = new QHBoxLayout;
  auto *up = button(rh, tr("Earlier"), "earlier"), *down = button(rh, tr("Later"), "later"), *del = button(rh, tr("Remove"), "remove");
  rh->addStretch();
  right->addLayout(rh);
  h->addLayout(right, 3);
  v->addLayout(h, 1);
  keep_ = new QCheckBox(tr("With the levels, effects and outputs of the last list"));
  keep_->setObjectName("keep");
  keep_->setChecked(true);
  keep_->setVisible(!here_ && QFile::exists(QSettings().value("live/last").toString()));
  v->addWidget(keep_);
  anew_ = new QCheckBox(tr("As a new session, and leave the open one as it is"));
  anew_->setObjectName("anew");
  anew_->setVisible(here_);
  v->addWidget(anew_);
  note_ = new QLabel(tr("Drums, percussion, click and guide keep their pitch when the key changes."));
  note_->setObjectName("dim");
  note_->setWordWrap(true);
  v->addWidget(note_);
  auto* bh = new QHBoxLayout;
  auto* close = button(bh, tr("Close"), "close");
  bh->addStretch();
  make_ = button(bh, here_ ? tr("Update the session") : tr("Make the session"), "make");
  make_->setDefault(true);
  v->addLayout(bh);

  connect(filter, &QLineEdit::textChanged, this, [this](const QString& t) { for (int i = 0; i < library_->count(); ++i) library_->item(i)->setHidden(!library_->item(i)->text().contains(t.trimmed(), Qt::CaseInsensitive)); });
  auto chosen = [this] { for (QListWidgetItem* i : library_->selectedItems()) if (!i->isHidden()) add(i->data(Qt::UserRole).toString()); };
  connect(put, &QPushButton::clicked, this, chosen);
  connect(library_, &QListWidget::itemActivated, this, chosen);
  connect(up, &QPushButton::clicked, this, [this] { move(-1); });
  connect(down, &QPushButton::clicked, this, [this] { move(1); });
  connect(del, &QPushButton::clicked, this, [this] { const int r = table_->currentRow(); if (r < 0) return; take(); songs_.erase(size_t(r)); fill(std::min(r, int(songs_.size()) - 1)); });
  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  connect(anew_, &QCheckBox::toggled, make_, [this](bool on) { make_->setText(on ? tr("Make the session") : tr("Update the session")); });
  connect(make_, &QPushButton::clicked, this, [this] { QString e; if (make(&e)) accept(); else QMessageBox::warning(this, windowTitle(), e); });
  if (here_) songs_ = jx::at(jx::at(c->doc->p(), "extra"), "setlist")["songs"];
  find();
  fill(0);
}
void Setlist::find() {
  QDirIterator i(SongPrep::library(), {"*.tram"}, QDir::Files, QDirIterator::Subdirectories);
  QMap<QString, QString> l;
  while (i.hasNext()) {
    const QString f = i.next(), r = live::shown(f, SongPrep::library());
    const QStringList at = r.split('/');
    if (at.size() == 2 && at[0] != "Setlists") l[QFileInfo(f).completeBaseName() + '\n' + r] = f;  // a folder for each; deeper are its versions
  }
  for (auto it = l.begin(); it != l.end(); ++it) { auto* x = new QListWidgetItem(it.key().section('\n', 0, 0), library_); x->setData(Qt::UserRole, it.value()); }
  if (l.isEmpty()) note_->setText(tr("There are no songs yet in %1. Tools > Prepare a song makes them.").arg(SongPrep::library()));
}
void Setlist::add(const QString& f) { take(); songs_.push_back(live::entry(live::shown(f, SongPrep::library()), QFileInfo(f).completeBaseName())); fill(int(songs_.size()) - 1); }
void Setlist::take() {
  for (int r = 0; r < table_->rowCount(); ++r) {
    json& s = songs_[size_t(r)];
    s["transpose"] = static_cast<QSpinBox*>(table_->cellWidget(r, 1))->value();
    s["atEnd"] = static_cast<QComboBox*>(table_->cellWidget(r, 2))->currentData().toString().toStdString();
    if (const QString t = table_->item(r, 0)->text().simplified(); !t.isEmpty()) s["title"] = t.toStdString();
  }
}
void Setlist::fill(int row) {
  table_->setRowCount(0);
  for (const json& s : songs_) {
    const int r = table_->rowCount();
    table_->insertRow(r);
    auto* t = new QTableWidgetItem(jx::q(s, "title"));
    t->setToolTip(jx::q(s, "file"));
    table_->setItem(r, 0, t);
    auto* key = new QSpinBox;
    key->setRange(-12, 12);
    key->setValue(jx::i(s, "transpose"));
    key->setSuffix(tr(" st"));
    key->setSpecialValueText({});
    key->setAccessibleName(tr("Semitones up or down for %1").arg(jx::q(s, "title")));
    table_->setCellWidget(r, 1, key);
    auto* end = new QComboBox;
    end->setAccessibleName(tr("At the end of %1").arg(jx::q(s, "title")));
    end->addItem(tr("As the list says"), "auto");
    end->addItem(tr("Stop"), "stop");
    end->addItem(tr("Straight on"), "next");
    end->addItem(tr("Wait, then on"), "wait");
    end->setCurrentIndex(std::max(0, end->findData(jx::q(s, "atEnd"))));
    table_->setCellWidget(r, 2, end);
  }
  if (row >= 0 && row < table_->rowCount()) table_->selectRow(row);
  make_->setEnabled(!songs_.empty());
}
void Setlist::move(int by) {
  const int r = table_->currentRow(), to = r + by;
  if (r < 0 || to < 0 || to >= int(songs_.size())) return;
  take();
  std::swap(songs_[size_t(r)], songs_[size_t(to)]);
  fill(to);
}
bool Setlist::make(QString* err) {
  take();
  QStringList bad;
  if (here_ && !anew_->isChecked()) {
    if (ctx_->engine->playing()) { *err = tr("Stop first: the session is made again."); return false; }
    json p = live::build(ctx_->doc->p(), songs_, readSong, &bad);
    ctx_->doc->edit(tr("Songs of the service"), [&](json& now) { now = std::move(p); });
  } else {
    const QString n = SongPrep::fileName(name->text());
    if (n.isEmpty()) { *err = tr("Give it a name"); name->setFocus(); return false; }
    json base = emptyProject();
    const QString last = here_ ? QString() : QSettings().value("live/last").toString();
    if (here_) base = ctx_->doc->p();
    else if (keep_->isChecked() && !last.isEmpty()) { QStringList w; QString e; if (json b = Session::read(last, &w, &e); jx::at(b, "tracks").is_array()) base = std::move(b); }
    const QString root = jx::q(base, "root");  // files of its own tracks stay where they are
    for (json& s : jx::arr(jx::obj(base, "pool"), "sources")) if (const QString f = jx::q(s, "path"); !root.isEmpty() && !f.isEmpty() && !QDir::isAbsolutePath(f)) s["path"] = QDir::cleanPath(root + '/' + f).toStdString();
    base.erase("root");
    base["id"] = newId("prj");
    if (!here_ && base.contains("extra") && base["extra"].is_object()) base["extra"].erase("setlist");
    json p = live::build(std::move(base), songs_, readSong, &bad);
    if (live::songsOf(p).empty()) { *err = tr("None of the songs could be read:\n%1").arg(bad.join('\n')); return false; }
    p["name"] = n.toStdString();
    QString dir = SongPrep::library() + "/Setlists/" + n;
    for (int k = 2; QFileInfo::exists(dir); ++k) dir = SongPrep::library() + "/Setlists/" + n + QStringLiteral(" (%1)").arg(k);  // one that is there is never replaced
    const QString f = dir + '/' + QFileInfo(dir).fileName() + ".tram";
    const std::string t = p.dump(1, ' ', false, json::error_handler_t::replace);
    QSaveFile o(f);
    if (!QDir().mkpath(dir) || !o.open(QIODevice::WriteOnly) || o.write(t.data(), qint64(t.size())) != qint64(t.size()) || !o.commit()) { *err = tr("Cannot write %1").arg(f); return false; }
    QSettings().setValue("live/last", f);
    if (open) open(f);
  }
  if (!bad.isEmpty()) QMessageBox::warning(parentWidget(), windowTitle(), tr("These songs could not be read and are missing:\n%1").arg(bad.join('\n')));
  return true;
}

// ---------------- playing ----------------
void startServer(live::Server* s, QString* error) { s->start(quint16(std::clamp(QSettings().value("live/port", 8090).toInt(), 1024, 65535)), error); }

LiveWindow::LiveWindow(AppContext* c, live::Director* d, live::Server* s, QWidget* parent) : QDialog(parent), ctx_(c), d_(d), s_(s) {
  setWindowTitle(tr("Live"));
  setWindowFlag(Qt::WindowMaximizeButtonHint);
  resize(900, 640);
  auto* v = new QVBoxLayout(this);
  auto label = [&](const char* n, int size, bool bold) { auto* l = new QLabel; l->setObjectName(n); l->setTextFormat(Qt::PlainText); l->setStyleSheet(QStringLiteral("font-size: %1pt; font-weight: %2;").arg(size).arg(bold ? 700 : 400)); return l; };  // the style of the program wins over setFont()
  auto* head = new QHBoxLayout;
  song_ = label("song", 26, true);
  song_->setMinimumWidth(100);
  time_ = label("time", 22, false);
  head->addWidget(song_, 1);
  head->addWidget(time_);
  v->addLayout(head);
  auto* sub = new QHBoxLayout;
  section_ = label("section", 18, false);
  next_ = label("next", 14, false);
  sub->addWidget(section_, 1);
  sub->addWidget(next_);
  v->addLayout(sub);
  bar_ = new QProgressBar;
  bar_->setRange(0, 1000);
  bar_->setTextVisible(false);
  bar_->setFixedHeight(8);
  bar_->setAccessibleName(tr("Position in the song"));
  v->addWidget(bar_);
  tree_ = new QTreeWidget;
  tree_->setObjectName("list");
  tree_->setAccessibleName(tr("Songs and sections"));
  tree_->setHeaderLabels({tr("Song"), tr("Length"), tr("What happens")});
  tree_->header()->setStretchLastSection(false);
  tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree_->setColumnWidth(2, 220);
  tree_->setContextMenuPolicy(Qt::CustomContextMenu);
  tree_->setExpandsOnDoubleClick(false);
  tree_->setStyleSheet("QTreeWidget { font-size: 13pt; }");
  v->addWidget(tree_, 1);
  auto* keys = new QHBoxLayout;
  auto go = [this](const char* op) { return [this, op] { d_->command({{"op", op}}); }; };
  connect(button(keys, tr("Previous song"), "previous"), &QPushButton::clicked, this, go("prev"));
  connect(button(keys, tr("Stop"), "stop", tr("Back to the start of the song")), &QPushButton::clicked, this, go("stop"));
  play_ = button(keys, tr("Play"), "play", tr("Space"));
  connect(play_, &QPushButton::clicked, this, go("toggle"));
  connect(button(keys, tr("Next song"), "next"), &QPushButton::clicked, this, go("next"));
  loop_ = button(keys, tr("Repeat section"), "loop");
  loop_->setCheckable(true);
  connect(loop_, &QPushButton::clicked, this, go("loop"));
  v->addLayout(keys);
  for (QPushButton* b : findChildren<QPushButton*>()) { b->setMinimumHeight(44); b->setFocusPolicy(Qt::NoFocus); }  // Space always plays
  auto* opts = new QHBoxLayout;
  auto option = [&](const QString& t, const char* key, const QString& tip) { auto* b = new QCheckBox(t); b->setObjectName(key); b->setToolTip(tip); opts->addWidget(b); connect(b, &QCheckBox::clicked, this, [this, key](bool on) { d_->command({{"op", "option"}, {"key", key}, {"value", on}}); }); return b; };
  queue_ = option(tr("Wait for the end of the section"), "queue", tr("What is chosen comes when the section that is playing ends, not at once"));
  stop_ = option(tr("Stop after each song"), "autoStop", tr("Songs with a choice of their own do as that says"));
  opts->addStretch();
  auto* edit = button(opts, tr("Songs..."), "edit");
  connect(edit, &QPushButton::clicked, this, [this] { if (this->edit) this->edit(); });
  v->addLayout(opts);
  auto* net = new QHBoxLayout;
  web_ = new QCheckBox(tr("Control from a phone or tablet"));
  web_->setObjectName("web");
  address_ = new QLabel;
  address_->setObjectName("address");
  address_->setTextInteractionFlags(Qt::TextBrowserInteraction);
  address_->setOpenExternalLinks(true);
  net->addWidget(web_);
  net->addWidget(address_, 1);
  connect(button(net, tr("Port and PIN..."), "webOptions"), &QPushButton::clicked, this, [this] { if (options) options(); });
  v->addLayout(net);

  connect(web_, &QCheckBox::clicked, this, [this](bool on) {
    QString e;
    if (on) startServer(s_, &e); else s_->stop();
    QSettings().setValue("live/web", s_->running());
    web();
    if (!e.isEmpty()) address_->setText(tr("It could not start: %1").arg(e));
  });
  auto pick = [this](QTreeWidgetItem* i) { if (i) d_->command({{"op", "go"}, {"id", i->data(0, Qt::UserRole).toString().toStdString()}}); };
  connect(tree_, &QTreeWidget::itemClicked, this, [pick](QTreeWidgetItem* i) { pick(i); });
  connect(tree_, &QTreeWidget::customContextMenuRequested, this, &LiveWindow::menu);
  connect(new QShortcut(Qt::Key_Return, tree_, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this, [this, pick] { pick(tree_->currentItem()); });
  connect(new QShortcut(Qt::Key_Space, this), &QShortcut::activated, this, go("toggle"));
  connect(d_, &live::Director::listChanged, this, &LiveWindow::list);
  connect(d_, &live::Director::moved, this, &LiveWindow::now);
  connect(s_, &live::Server::changed, this, &LiveWindow::web);
  auto* t = new QTimer(this);
  connect(t, &QTimer::timeout, this, &LiveWindow::now);
  t->start(100);
  list();
  web();
  tree_->setFocus();
}
void LiveWindow::list() {
  const QString at = tree_->currentItem() ? tree_->currentItem()->data(0, Qt::UserRole).toString() : QString();
  tree_->clear();
  auto length = [this](const live::Part& p) { return TimeMap::clock(d_->seconds(p.b) - d_->seconds(p.a)).mid(3, 5); };
  for (int s = 0; s < int(d_->songs().size()); ++s) {
    const live::Song& k = d_->songs()[size_t(s)];
    const json& it = d_->item(s);
    const std::string end = jx::s(it, "atEnd");
    const int up = jx::i(it, "transpose");
    QStringList what;
    if (d_->flag(s, -1, "skip")) what << tr("Skipped");
    if (d_->flag(s, -1, "loop")) what << tr("Repeats");
    if (end == "next") what << tr("Straight on");
    if (end == "stop") what << tr("Stops");
    if (end == "wait") what << tr("Waits %1 s").arg(jx::d(it, "wait", 5));
    auto* i = new QTreeWidgetItem(tree_, {QStringLiteral("%1. %2").arg(s + 1).arg(k.name) + (up ? QStringLiteral("  (%1%2)").arg(up > 0 ? "+" : "").arg(up) : QString()), length(k), what.join(", ")});
    i->setData(0, Qt::UserRole, k.id);
    for (int x = 0; x < int(k.sections.size()); ++x) {
      QStringList w;
      if (d_->flag(s, x, "skip")) w << tr("Skipped");
      if (d_->flag(s, x, "loop")) w << tr("Repeats");
      auto* c = new QTreeWidgetItem(i, {k.sections[size_t(x)].name, length(k.sections[size_t(x)]), w.join(", ")});
      c->setData(0, Qt::UserRole, k.sections[size_t(x)].id);
      if (c->data(0, Qt::UserRole).toString() == at) tree_->setCurrentItem(c);
    }
    if (k.id == at) tree_->setCurrentItem(i);
  }
  queue_->setChecked(d_->option("queue"));
  stop_->setChecked(d_->option("autoStop"));
  now();
}
void LiveWindow::now() {
  const int s = d_->song(), x = d_->section();
  const auto& songs = d_->songs();
  auto put = [](QLabel* l, const QString& t) { if (l->text() != t) l->setText(t); };
  const live::Song* k = s >= 0 && s < int(songs.size()) ? &songs[size_t(s)] : nullptr;
  put(song_, k ? k->name : songs.empty() ? tr("The open session is not a list of songs") : QString());
  const bool in = k && x >= 0 && x < int(k->sections.size());
  put(section_, in ? k->sections[size_t(x)].name : QString());
  const double at = d_->seconds(d_->position()), a = k ? d_->seconds(k->a) : 0, b = k ? d_->seconds(k->b) : 0;
  put(time_, k ? "-" + TimeMap::clock(std::max(0., b - at)).mid(3, 5) : QString());
  bar_->setValue(k && b > a ? int(1000 * (at - a) / (b - a)) : 0);
  QString then;
  for (const live::Song& o : songs) { if (o.id == d_->queued()) then = o.name; for (const live::Part& c : o.sections) if (c.id == d_->queued()) then = c.name; }
  put(next_, d_->waiting() >= 0 ? tr("Starts in %1 s").arg(std::ceil(d_->waiting())) : then.isEmpty() ? QString() : tr("Then: %1").arg(then));
  play_->setText(d_->playing() ? tr("Pause") : tr("Play"));
  loop_->setChecked(k && (x < 0 || in) && d_->flag(s, x, "loop"));
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* t = tree_->topLevelItem(i);
    auto paint = [&](QTreeWidgetItem* w, bool on, bool off) {
      const bool q = !d_->queued().isEmpty() && w->data(0, Qt::UserRole).toString() == d_->queued();
      const QBrush c(on ? theme::accent : q ? theme::solo : off ? theme::dim : theme::text);
      if (w->foreground(0) == c) return;
      for (int col = 0; col < 3; ++col) w->setForeground(col, c);
      QFont f;
      f.setPointSize(13);
      f.setBold(on);
      for (int col = 0; col < 3; ++col) w->setFont(col, f);
      if (on && isVisible()) tree_->scrollToItem(w);
    };
    if (i == s && !t->isExpanded() && t->foreground(0) != QBrush(theme::accent)) t->setExpanded(true);
    paint(t, i == s, d_->flag(i, -1, "skip"));
    for (int c = 0; c < t->childCount(); ++c) paint(t->child(c), i == s && c == x, d_->flag(i, c, "skip"));
  }
}
void LiveWindow::web() {
  web_->setChecked(s_->running());
  if (!s_->running()) { address_->clear(); return; }
  QStringList l;
  for (const QString& a : s_->addresses()) l << QStringLiteral("<a href=\"%1\" style=\"color:%2\">%1</a>").arg(a.toHtmlEscaped(), QColor(theme::accent).name());
  address_->setText(l.join(tr(" or ")) + (live::Server::pin().isEmpty() ? tr(" - without PIN: anyone on this network can control it") : QString()) + (s_->watching() ? tr(" - %1 connected").arg(s_->watching()) : QString()));
}
void LiveWindow::menu(const QPoint& at) {
  QTreeWidgetItem* i = tree_->itemAt(at);
  if (!i) return;
  const std::string id = i->data(0, Qt::UserRole).toString().toStdString();
  const int s = i->parent() ? tree_->indexOfTopLevelItem(i->parent()) : tree_->indexOfTopLevelItem(i), x = i->parent() ? i->parent()->indexOfChild(i) : -1;
  QMenu m;
  auto add = [&](const QString& t, bool on, const json& c) { QAction* a = m.addAction(t); a->setCheckable(true); a->setChecked(on); QObject::connect(a, &QAction::triggered, this, [this, c] { d_->command(c); }); };
  auto play = [&](const QString& t, const char* when) { QObject::connect(m.addAction(t), &QAction::triggered, this, [this, id, when] { d_->command({{"op", "go"}, {"id", id}, {"when", when}}); }); };
  play(tr("Play now"), "now");
  play(tr("Play when this section ends"), "end");
  m.addSeparator();
  add(tr("Skip"), d_->flag(s, x, "skip"), {{"op", "set"}, {"id", id}, {"skip", !d_->flag(s, x, "skip")}});
  add(tr("Repeat"), d_->flag(s, x, "loop"), {{"op", "set"}, {"id", id}, {"loop", !d_->flag(s, x, "loop")}});
  if (x < 0) {
    m.addSeparator();
    const std::string end = jx::s(d_->item(s), "atEnd");
    for (const auto& [k, t] : {std::pair{"auto", tr("At the end: as the list says")}, {"stop", tr("At the end: stop")}, {"next", tr("At the end: straight on")}, {"wait", tr("At the end: wait 5 seconds, then on")}})
      add(t, end == k || (end.empty() && std::string(k) == "auto"), {{"op", "set"}, {"id", id}, {"atEnd", k}});
    m.addSeparator();
    json ids = json::array();
    for (const live::Song& o : d_->songs()) ids.push_back(o.id.toStdString());
    for (const int by : {-1, 1}) if (s + by >= 0 && s + by < int(ids.size())) {
      json o = ids;
      std::swap(o[size_t(s)], o[size_t(s + by)]);
      QObject::connect(m.addAction(by < 0 ? tr("Earlier in the list") : tr("Later in the list")), &QAction::triggered, this, [this, o] { d_->command({{"op", "order"}, {"ids", o}}); });
    }
  }
  m.exec(tree_->viewport()->mapToGlobal(at));
}
}  // namespace tram::shell
