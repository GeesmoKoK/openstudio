// Start page, options, key commands, macros, undo history and export.
#include "language.h"
#include "ui/mixer/plugin_editor.h"
#include "ui/midi_links.h"
#include <cmath>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QListWidget>
#include <QMouseEvent>
#include <QStyle>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QTimer>
#include <QKeyEvent>
#include <QLocale>
#include <QFile>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QUuid>
#include "icons.h"
#include "shell.h"
#include "audio_menu.h"
#include "live/server.h"
#include "prep/speech.h"
#include "song_prep.h"
#include "model_download.h"
#include "session.h"
#if __has_include("audio/plugin_scanner.h")
#include "audio/plugin_scanner.h"
#define TRAM_HAS_SCANNER 1
#endif

namespace tram::shell {
// ---------------------------------------------------------------- start page
StartPage::StartPage(QWidget* parent) : QWidget(parent) {
  setObjectName("page");
  auto* h = new QHBoxLayout(this);
  h->setContentsMargins(60, 48, 60, 40);
  h->setSpacing(56);
  auto* left = new QVBoxLayout;
  left->setSpacing(6);  // a nested layout would inherit the wide column gap
  auto* mark = new QLabel;
  mark->setPixmap(icon("app").pixmap(72, 72));
  left->addWidget(mark);
  auto* title = new QLabel("OpenStudio");
  title->setObjectName("title");
  left->addWidget(title);
  auto* open = new QPushButton(tr("Open a session..."));
  open->setMinimumHeight(30);
  connect(open, &QPushButton::clicked, this, [this] { emit openRequested({}); });
  left->addSpacing(18);
  left->addWidget(open);
  back = new QPushButton(tr("Back to the open session"));
  back->setObjectName("back"); back->setMinimumHeight(30);
  left->addWidget(back);
  left->addSpacing(20);
  recovery_ = new QVBoxLayout;
  recovery_->setSpacing(6);
  left->addLayout(recovery_);
  auto* r = new QLabel(tr("Recent sessions"));
  r->setObjectName("section");
  left->addWidget(r);
  recent_ = new QVBoxLayout;
  recent_->setSpacing(4);
  left->addLayout(recent_);
  left->addStretch(1);
  h->addLayout(left, 1);
  auto* right = new QVBoxLayout;
  right->setSpacing(8);
  auto* n = new QLabel(tr("Start something new"));
  n->setObjectName("section");
  right->addWidget(n);
  for (const QString& t : Session::templates()) {
    auto* b = new QPushButton(Session::templateTitle(t) + '\n' + Session::templateInfo(t));
    b->setStyleSheet("text-align: left; padding: 9px 14px;");
    b->setObjectName("template_" + t);
    connect(b, &QPushButton::clicked, this, [this, t] { emit createRequested(t); });
    right->addWidget(b);
  }
  mine_ = new QVBoxLayout;
  mine_->setSpacing(6);
  right->addLayout(mine_);
  right->addStretch(1);
  h->addLayout(right, 1);
  h->setAlignment(left, Qt::AlignTop);
  h->setAlignment(right, Qt::AlignTop);
  refresh();
}
void StartPage::refresh() {
  for (QVBoxLayout* l : {recent_, recovery_, mine_}) while (QLayoutItem* i = l->takeAt(0)) { if (i->widget()) { i->widget()->hide(); i->widget()->deleteLater(); } delete i; }
  if (const QStringList own = Session::userTemplates(); !own.isEmpty()) {
    auto* head = new QLabel(tr("Your templates"));
    head->setObjectName("section");
    mine_->addWidget(head);
    for (const QString& n : own) {
      auto* w = new QWidget;
      auto* h = new QHBoxLayout(w);
      h->setContentsMargins(0, 0, 0, 0);
      auto* b = new QPushButton(n);
      b->setObjectName("userTemplate");
      b->setStyleSheet("text-align: left; padding: 7px 14px;");
      connect(b, &QPushButton::clicked, this, [this, n] { emit createRequested("user:" + n); });
      auto* x = new QPushButton(tr("Delete"));
      connect(x, &QPushButton::clicked, this, [this, n] { if (QMessageBox::question(this, tr("Delete template"), tr("Delete the template \"%1\"? This cannot be undone.").arg(n)) == QMessageBox::Yes) { QFile::remove(Session::userTemplateFile(n)); refresh(); } });
      h->addWidget(b, 1); h->addWidget(x);
      mine_->addWidget(w);
    }
  }
  int shown = 0;
  for (const QString& f : Session::recent()) {
    const bool stays = Session::pinned().contains(f);
    if (++shown > 10 && !stays) break;
    const QFileInfo i(f);
    auto* b = new QPushButton(i.completeBaseName() + "     " + i.lastModified().toString("d MMM yyyy  hh:mm"));
    b->setToolTip(f);
    b->setFlat(true);
    b->setStyleSheet("text-align: left; padding: 5px 4px;");
    connect(b, &QPushButton::clicked, this, [this, f] { emit openRequested(f); });
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    auto* x = new QPushButton(stays ? tr("Unpin") : tr("Pin"));
    x->setObjectName("pin");
    x->setAccessibleName((stays ? tr("Unpin %1") : tr("Pin %1")).arg(i.completeBaseName()));
    x->setToolTip(tr("A pinned session stays at the top of the list"));
    connect(x, &QPushButton::clicked, this, [this, f, stays] { Session::pin(f, !stays); refresh(); });
    h->addWidget(b, 1); h->addWidget(x);
    recent_->addWidget(w);
  }
  if (!shown) { auto* l = new QLabel(tr("Sessions you save will be listed here.")); l->setObjectName("dim"); recent_->addWidget(l); }
  const auto rec = Session::recoveries();
  if (rec.isEmpty()) return;
  auto* t = new QLabel(tr("Unsaved work from a session that did not close properly"));
  t->setObjectName("section");
  recovery_->addWidget(t);
  for (const Recovery& r : rec) {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    auto* b = new QPushButton(tr("Recover \"%1\", autosaved %2").arg(r.name, r.saved.toString("d MMM hh:mm")));
    b->setDefault(true);
    connect(b, &QPushButton::clicked, this, [this, r] { emit recoverRequested(r); });
    auto* x = new QPushButton(tr("Discard"));
    connect(x, &QPushButton::clicked, this, [this, r] { if (QMessageBox::question(this, tr("Discard"), tr("Delete the recovered copy of \"%1\"? This cannot be undone.").arg(r.name)) == QMessageBox::Yes) { Session::discard(r); refresh(); } });
    h->addWidget(b, 1);
    h->addWidget(x);
    recovery_->addWidget(w);
  }
}

// ---------------------------------------------------------------- keys
namespace {
QHash<QString, QKeySequence>& defaults(AppContext* c) {  // what each command registered with, before user overrides
  static QHash<AppContext*, QHash<QString, QKeySequence>> all;
  auto& d = all[c];
  for (const Command& k : c->commands) if (!d.contains(k.id)) d[k.id] = k.key;
  return d;
}
}  // namespace
QKeySequence defaultKey(AppContext* c, const QString& id) { return defaults(c).value(id); }
QString keyScope(const QString& id) {
  const QString g = id.section('.', 0, 0);
  if (g == "mixer" || g == "plugin") return g;
  return g == "editor" || g == "note" || g == "audio" ? QStringLiteral("editor") : QString();
}
void applyKeys(AppContext* c) {
  defaults(c);
  QSettings st;
  st.beginGroup("keys");
  for (const QString& id : st.childKeys()) if (c->commands.contains(id)) c->commands[id].key = QKeySequence::fromString(st.value(id).toString(), QKeySequence::PortableText);
}
void resetKeys(AppContext* c) {
  QSettings().remove("keys");
  for (const QString& id : c->commands.keys()) c->commands[id].key = defaultKey(c, id);
  emit c->commandsChanged();
}
void setKey(AppContext* c, const QString& id, const QKeySequence& k) {
  if (!c->commands.contains(id)) return;
  defaults(c);
  QSettings st;
  auto store = [&](const QString& i, const QKeySequence& s) { c->commands[i].key = s; if (s == defaults(c).value(i)) st.remove("keys/" + i); else st.setValue("keys/" + i, s.toString(QKeySequence::PortableText)); };
  if (!k.isEmpty()) for (const QString& o : c->commands.keys()) if (o != id && c->commands[o].key == k && keyScope(o) == keyScope(id)) store(o, {});
  store(id, k);
  emit c->commandsChanged();
}

QByteArray keysFile(AppContext* c) {  // only what differs from the defaults
  json k = json::object();
  for (const Command& x : std::as_const(c->commands)) if (x.key != defaultKey(c, x.id)) k[x.id.toStdString()] = x.key.toString(QKeySequence::PortableText).toStdString();
  return QByteArray::fromStdString(json{{"openstudioKeys", 1}, {"keys", k}}.dump(1));
}
bool loadKeys(AppContext* c, const QByteArray& file) {
  const json j = json::parse(file.toStdString(), nullptr, false);
  if (!j.is_object() || !j.contains("openstudioKeys") || !jx::at(j, "keys").is_object()) return false;
  resetKeys(c);
  QSettings st;
  for (const auto& [id, k] : jx::at(j, "keys").items()) if (const QString i = QString::fromStdString(id); k.is_string() && c->commands.contains(i)) {
    c->commands[i].key = QKeySequence::fromString(QString::fromStdString(k.get<std::string>()), QKeySequence::PortableText);
    st.setValue("keys/" + i, c->commands[i].key.toString(QKeySequence::PortableText));
  }
  // Not one after the other through setKey, which would take a key from a command that is about to lose it anyway. What is
  // left double (a file of another version) goes to the one the file names.
  for (const auto& [id, k] : jx::at(j, "keys").items()) if (const QString i = QString::fromStdString(id); c->commands.contains(i) && !c->commands[i].key.isEmpty()) setKey(c, i, c->commands[i].key);
  emit c->commandsChanged();
  return true;
}
QString keysText(AppContext* c) {
  QList<Command> l = c->commands.values();
  std::sort(l.begin(), l.end(), [](const Command& a, const Command& b) { return std::tie(a.group, a.title) < std::tie(b.group, b.title); });
  QString out, group;
  for (const Command& k : l) if (!k.key.isEmpty()) {
    if (k.group != group) out += (out.isEmpty() ? "" : "\n") + (group = k.group) + "\n";
    out += "  " + k.key.toString(QKeySequence::NativeText).leftJustified(20) + ' ' + k.title + "\n";
  }
  return out;
}
QDialog* createKeyEditor(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  AppContext* c = s->ctx;
  d->setWindowTitle(QObject::tr("Key commands"));
  d->resize(680, 560);
  auto* v = new QVBoxLayout(d);
  auto* find = new QLineEdit;
  find->setPlaceholderText(QObject::tr("Search by name, id or key"));
  find->setClearButtonEnabled(true);
  v->addWidget(find);
  auto* t = new QTableWidget(0, 4);
  t->setObjectName("keyTable");
  t->setHorizontalHeaderLabels({QObject::tr("Command"), QObject::tr("Group"), QObject::tr("Key"), QObject::tr("MIDI")});
  t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  t->verticalHeader()->hide();
  t->setSelectionBehavior(QAbstractItemView::SelectRows);
  t->setSelectionMode(QAbstractItemView::SingleSelection);
  t->setEditTriggers(QAbstractItemView::NoEditTriggers);
  t->setAlternatingRowColors(true);
  v->addWidget(t, 1);
  auto* h = new QHBoxLayout;
  auto* key = new QKeySequenceEdit;
  key->setObjectName("key");
  key->setMaximumSequenceLength(1);
  auto* set = new QPushButton(QObject::tr("Assign"));
  auto* clear = new QPushButton(QObject::tr("Clear"));
  auto* def = new QPushButton(QObject::tr("Default"));
  auto* all = new QPushButton(QObject::tr("Reset all"));
  auto* clash = new QLabel;
  clash->setObjectName("dim");
  h->addWidget(key); h->addWidget(set); h->addWidget(clear); h->addWidget(def); h->addWidget(clash, 1); h->addWidget(all);
  v->addLayout(h);
  auto fill = [=] {
    const QString q = find->text(), sel = t->currentRow() >= 0 ? t->item(t->currentRow(), 0)->data(Qt::UserRole).toString() : QString();
    t->setRowCount(0);
    QList<Command> l = c->commands.values();
    std::sort(l.begin(), l.end(), [](const Command& a, const Command& b) { return std::tie(a.group, a.title) < std::tie(b.group, b.title); });
    for (const Command& k : l) {
      const QString ks = k.key.toString(QKeySequence::NativeText);
      if (!q.isEmpty() && !k.title.contains(q, Qt::CaseInsensitive) && !k.id.contains(q, Qt::CaseInsensitive) && !ks.contains(q, Qt::CaseInsensitive)) continue;
      const int r = t->rowCount();
      t->insertRow(r);
      auto* i = new QTableWidgetItem(k.title);
      i->setData(Qt::UserRole, k.id);
      i->setToolTip(k.id);
      t->setItem(r, 0, i);
      t->setItem(r, 1, new QTableWidgetItem(k.group));
      auto* ki = new QTableWidgetItem(ks);
      if (k.key != defaultKey(c, k.id)) { QFont f = ki->font(); f.setBold(true); ki->setFont(f); }
      t->setItem(r, 2, ki);
      t->setItem(r, 3, new QTableWidgetItem(c->links ? c->links->controlOf(k.id) : QString()));
      if (k.id == sel) t->selectRow(r);
    }
  };
  auto current = [=] { return t->currentRow() >= 0 ? t->item(t->currentRow(), 0)->data(Qt::UserRole).toString() : QString(); };
  auto check = [=] {
    QString o;
    for (const Command& k : c->commands) if (!key->keySequence().isEmpty() && k.key == key->keySequence() && k.id != current() && keyScope(k.id) == keyScope(current())) o = k.title;
    clash->setText(o.isEmpty() ? QString() : QObject::tr("Used by \"%1\", which will lose it").arg(o));
  };
  QObject::connect(find, &QLineEdit::textChanged, d, fill);
  QObject::connect(t, &QTableWidget::currentCellChanged, d, [=](int r) { if (r >= 0) { key->setKeySequence(c->commands[current()].key); check(); } });
  QObject::connect(key, &QKeySequenceEdit::keySequenceChanged, d, check);
  QObject::connect(set, &QPushButton::clicked, d, [=] { if (!current().isEmpty()) { setKey(c, current(), key->keySequence()); fill(); } });
  QObject::connect(clear, &QPushButton::clicked, d, [=] { if (!current().isEmpty()) { setKey(c, current(), {}); fill(); } });
  QObject::connect(def, &QPushButton::clicked, d, [=] { if (!current().isEmpty()) { setKey(c, current(), defaultKey(c, current())); fill(); } });
  QObject::connect(all, &QPushButton::clicked, d, [=] {
    if (QMessageBox::question(d, QObject::tr("Reset all"), QObject::tr("Return every key command to its default?")) != QMessageBox::Yes) return;
    resetKeys(c);
    fill();
  });
  auto* files = new QHBoxLayout;
  auto button = [&](const QString& name, const char* id) { auto* b = new QPushButton(name); b->setObjectName(id); b->setAutoDefault(false); files->addWidget(b); return b; };
  auto store = [=](const QString& title, const QString& name, const QString& filter, const std::function<QByteArray()>& text) {
    const QString f = QFileDialog::getSaveFileName(d, title, QDir::homePath() + '/' + name, filter);
    if (f.isEmpty()) return;
    QFile o(f);
    if (const QByteArray t = text(); !o.open(QIODevice::WriteOnly) || o.write(t) != t.size() || !o.flush()) QMessageBox::warning(d, title, o.errorString());
  };
  QObject::connect(button(QObject::tr("Export..."), "exportKeys"), &QPushButton::clicked, d, [=] { store(QObject::tr("Export key commands"), "keys.json", QObject::tr("Key commands (*.json)"), [=] { return keysFile(c); }); });
  QObject::connect(button(QObject::tr("Import..."), "importKeys"), &QPushButton::clicked, d, [=] {
    const QString f = QFileDialog::getOpenFileName(d, QObject::tr("Import key commands"), QDir::homePath(), QObject::tr("Key commands (*.json)"));
    if (f.isEmpty()) return;
    if (QFile in(f); !in.open(QIODevice::ReadOnly) || !loadKeys(c, in.readAll())) QMessageBox::warning(d, QObject::tr("Import key commands"), QObject::tr("This is not a file with key commands. Nothing was changed."));
    fill();
  });
  QObject::connect(button(QObject::tr("Export as text..."), "textKeys"), &QPushButton::clicked, d, [=] { store(QObject::tr("Export as text"), "keys.txt", QObject::tr("Text (*.txt)"), [=] { return keysText(c).toUtf8(); }); });
  files->addStretch();
  if (MidiLinks* k = c->links) {
    QObject::connect(button(QObject::tr("Learn MIDI"), "learnMidi"), &QPushButton::clicked, d, [=] { if (!current().isEmpty()) { k->learnCommand(current()); clash->setText(QObject::tr("Press a button or key on your controller")); } });
    QObject::connect(button(QObject::tr("Clear MIDI"), "clearMidi"), &QPushButton::clicked, d, [=] { if (!current().isEmpty()) k->forget(current()); });
    QObject::connect(k, &MidiLinks::controlsChanged, d, [=] { fill(); check(); });
    QObject::connect(d, &QDialog::finished, d, [=] { k->learnCommand({}); });
  }
  v->addLayout(files);
  fill();
  return d;
}

// ---------------------------------------------------------------- find a command
namespace {
struct Finder : QDialog {
  QLineEdit* words = new QLineEdit(this);
  QListWidget* list = new QListWidget(this);
  Finder(AppContext* c, QWidget* parent) : QDialog(parent) {
    setWindowTitle(QObject::tr("Find a command"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(520, 420);
    auto* v = new QVBoxLayout(this);
    words->setObjectName("words"); words->setPlaceholderText(QObject::tr("Name, group or key")); words->setAccessibleName(windowTitle());
    list->setObjectName("found"); list->setFocusPolicy(Qt::NoFocus);
    v->addWidget(words); v->addWidget(list, 1);
    words->installEventFilter(this);
    connect(words, &QLineEdit::textChanged, this, [this, c] { fill(c); });
    auto run = [this, c] {
      const QListWidgetItem* i = list->currentItem();
      if (!i) return;
      close();
      QTimer::singleShot(0, c, [c, id = i->data(Qt::UserRole).toString()] { c->run(id); });  // once the focus is back where it was
    };
    connect(words, &QLineEdit::returnPressed, this, run);
    connect(list, &QListWidget::itemClicked, this, run);
    fill(c);
  }
  void fill(AppContext* c) {
    const auto* editor = parentWidget() ? parentWidget()->window()->findChild<QWidget*>("editorPanel") : nullptr;
    const bool notes = editor && editor->isVisible();
    const QStringList w = words->text().split(' ', Qt::SkipEmptyParts);
    std::vector<std::pair<int, const Command*>> l;
    for (const Command& k : std::as_const(c->commands)) {
      const QString all = k.title + ' ' + k.group + ' ' + k.id + ' ' + k.key.toString(QKeySequence::NativeText);
      if (k.id == "tools.find" || (!notes && k.id.startsWith("note.")) || !std::all_of(w.begin(), w.end(), [&](const QString& x) { return all.contains(x, Qt::CaseInsensitive); })) continue;
      l.push_back({w.isEmpty() || k.title.startsWith(w[0], Qt::CaseInsensitive) ? 0 : k.title.contains(w[0], Qt::CaseInsensitive) ? 1 : 2, &k});
    }
    std::sort(l.begin(), l.end(), [](const auto& a, const auto& b) { return std::tie(a.first, a.second->title) < std::tie(b.first, b.second->title); });
    list->clear();
    for (const auto& [n, k] : l) {
      auto* i = new QListWidgetItem(k->group + ": " + k->title + (k->key.isEmpty() ? QString() : "    " + k->key.toString(QKeySequence::NativeText)), list);
      i->setData(Qt::UserRole, k->id);
    }
    list->setCurrentRow(0);
  }
  bool eventFilter(QObject*, QEvent* e) override {
    if (e->type() != QEvent::KeyPress) return false;
    const int k = static_cast<QKeyEvent*>(e)->key(), by = k == Qt::Key_Down ? 1 : k == Qt::Key_Up ? -1 : k == Qt::Key_PageDown ? 10 : k == Qt::Key_PageUp ? -10 : 0;
    if (by && list->count()) list->setCurrentRow(std::clamp(list->currentRow() + by, 0, list->count() - 1));
    return by;
  }
};
}  // namespace
QDialog* createFinder(ArrangeState* s, QWidget* parent) { return new Finder(s->ctx, parent); }

// ---------------------------------------------------------------- macros
QList<Macro> loadMacros() {
  QList<Macro> l;
  const json j = json::parse(QSettings().value("macros").toString().toStdString(), nullptr, false);
  if (j.is_array()) for (const json& m : j) { Macro k{jx::q(m, "id"), jx::q(m, "name"), {}}; for (const json& s : jx::arr(m, "steps")) if (s.is_string()) k.steps << QString::fromStdString(s); if (!k.id.isEmpty()) l << k; }
  return l;
}
void saveMacros(AppContext* c, const QList<Macro>& ms) {
  json j = json::array();
  for (const Macro& m : ms) { json s = json::array(); for (const QString& k : m.steps) s.push_back(k.toStdString()); j.push_back({{"id", m.id.toStdString()}, {"name", m.name.toStdString()}, {"steps", s}}); }
  QSettings().setValue("macros", QString::fromStdString(j.dump()));
  for (const QString& id : c->commands.keys()) if (id.startsWith("macro.")) c->commands.remove(id);
  for (const Macro& m : ms) {
    const QString id = "macro." + m.id;
    c->add({id, "Macros", m.name, {}, [c, id, steps = m.steps] {
      static int depth = 0;  // a macro may call macros, but not itself for ever
      if (depth > 8) return;
      ++depth;
      for (const QString& s : steps) if (s != id) c->run(s);
      --depth;
    }});
  }
  applyKeys(c);
  emit c->commandsChanged();
}

QDialog* createMacroEditor(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  AppContext* c = s->ctx;
  d->setWindowTitle(QObject::tr("Macros"));
  d->resize(760, 520);
  auto ms = std::make_shared<QList<Macro>>(loadMacros());
  auto* h = new QHBoxLayout(d);
  auto col = [&](const QString& title, QWidget* body) { auto* v = new QVBoxLayout; auto* l = new QLabel(title); l->setObjectName("section"); v->addWidget(l); v->addWidget(body, 1); h->addLayout(v, 1); return v; };
  auto* list = new QListWidget;
  auto* steps = new QListWidget;
  auto* avail = new QListWidget;
  list->setObjectName("macros"); steps->setObjectName("steps"); avail->setObjectName("available");
  auto* v1 = col(QObject::tr("Macros"), list);
  auto* v2 = col(QObject::tr("Steps, run from top to bottom"), steps);
  auto* v3 = col(QObject::tr("Commands"), avail);
  steps->setDragDropMode(QAbstractItemView::InternalMove);
  auto* name = new QLineEdit;
  name->setObjectName("name");
  name->setPlaceholderText(QObject::tr("Name"));
  v2->insertWidget(1, name);
  auto* find = new QLineEdit;
  find->setPlaceholderText(QObject::tr("Search"));
  v3->insertWidget(1, find);
  auto button = [&](QVBoxLayout* v, const QString& t, const char* obj, std::function<void()> fn) { auto* b = new QPushButton(t); b->setObjectName(obj); b->setAutoDefault(false); QObject::connect(b, &QPushButton::clicked, d, std::move(fn)); v->addWidget(b); };
  auto commit = [=] {  // steps list -> macro -> settings
    const int i = list->currentRow();
    if (i < 0) return;
    (*ms)[i].steps.clear();
    for (int k = 0; k < steps->count(); ++k) (*ms)[i].steps << steps->item(k)->data(Qt::UserRole).toString();
    (*ms)[i].name = name->text().trimmed().isEmpty() ? QObject::tr("Macro") : name->text().trimmed();
    list->item(i)->setText((*ms)[i].name);
    saveMacros(c, *ms);
  };
  auto addStep = [=](const QString& id) { auto* i = new QListWidgetItem(c->commands.contains(id) ? c->commands[id].title : id); i->setData(Qt::UserRole, id); steps->addItem(i); };
  auto show = [=] { const int i = list->currentRow(); steps->clear(); const QSignalBlocker b(name); name->setText(i >= 0 ? (*ms)[i].name : QString()); if (i >= 0) for (const QString& k : (*ms)[i].steps) addStep(k); };
  auto fill = [=] { avail->clear(); for (const Command& k : c->commands) if (k.title.contains(find->text(), Qt::CaseInsensitive)) { auto* i = new QListWidgetItem(k.group + ":  " + k.title, avail); i->setData(Qt::UserRole, k.id); } avail->sortItems(); };
  button(v1, QObject::tr("New"), "new", [=] { ms->append({QUuid::createUuid().toString(QUuid::Id128).left(8), QObject::tr("Macro %1").arg(ms->size() + 1), {}}); list->addItem(ms->last().name); list->setCurrentRow(list->count() - 1); saveMacros(c, *ms); });
  button(v1, QObject::tr("Delete"), "delete", [=] { const int i = list->currentRow(); if (i < 0) return; ms->removeAt(i); delete list->takeItem(i); saveMacros(c, *ms); show(); });
  button(v1, QObject::tr("Run"), "run", [=] { if (list->currentRow() >= 0) c->run("macro." + (*ms)[list->currentRow()].id); });
  button(v2, QObject::tr("Remove step"), "removeStep", [=] { delete steps->takeItem(steps->currentRow()); commit(); });
  button(v3, QObject::tr("Add to macro"), "addStep", [=] { if (avail->currentItem() && list->currentRow() >= 0) { addStep(avail->currentItem()->data(Qt::UserRole).toString()); commit(); } });
  QObject::connect(avail, &QListWidget::itemDoubleClicked, d, [=](QListWidgetItem* i) { if (list->currentRow() >= 0) { addStep(i->data(Qt::UserRole).toString()); commit(); } });
  QObject::connect(list, &QListWidget::currentRowChanged, d, show);
  QObject::connect(name, &QLineEdit::editingFinished, d, commit);
  QObject::connect(steps->model(), &QAbstractItemModel::rowsMoved, d, commit);
  QObject::connect(find, &QLineEdit::textChanged, d, fill);
  for (const Macro& m : *ms) list->addItem(m.name);
  fill();
  if (list->count()) list->setCurrentRow(0);
  return d;
}

// ---------------------------------------------------------------- history
QDialog* createHistory(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  Doc* doc = s->ctx->doc;
  d->setWindowTitle(QObject::tr("Undo history"));
  d->resize(300, 460);
  auto* v = new QVBoxLayout(d);
  auto* l = new QListWidget;
  l->setObjectName("history");
  v->addWidget(l);
  auto known = std::make_shared<QStringList>();
  auto busy = std::make_shared<bool>(false);
  auto fill = [=] {
    if (*busy) return;
    const QStringList u = doc->undoNames();
    // Doc lists only what can be undone; names beyond that are remembered here while they can still be redone.
    if (!(doc->canRedo() && known->size() > u.size() && known->mid(0, u.size()) == u)) *known = u;
    const QSignalBlocker b(l);
    l->clear();
    l->addItem(QObject::tr("Session opened"));
    for (const QString& n : *known) l->addItem(tl(n));
    for (int i = int(u.size()) + 1; i < l->count(); ++i) l->item(i)->setForeground(QColor(0x7a, 0x78, 0x6c));
    l->setCurrentRow(int(u.size()));
    l->scrollToItem(l->currentItem());
  };
  QObject::connect(doc, &Doc::changed, d, fill);
  QObject::connect(l, &QListWidget::itemClicked, d, [=](QListWidgetItem* i) {
    const int to = l->row(i);
    *busy = true;
    while (doc->undoNames().size() > to && doc->canUndo()) doc->undo();
    while (doc->undoNames().size() < to && doc->canRedo()) doc->redo();
    *busy = false;
    fill();
  });
  fill();
  return d;
}

// ---------------------------------------------------------------- options
json audioConfig() {
  QSettings st;
  json c = {{"sampleRate", st.value("audio/sampleRate", 48000).toInt()}, {"bufferFrames", st.value("audio/bufferFrames", 256).toInt()},
            {"inputChannels", st.value("audio/inputs", 2).toInt()}, {"outputChannels", st.value("audio/outputs", 2).toInt()}};
  if (const QString o = st.value("audio/output").toString(); !o.isEmpty()) c["outputDeviceId"] = o.toStdString();
  if (const QString i = st.value("audio/input").toString(); !i.isEmpty()) c["inputDeviceId"] = i.toStdString();
  if (const QString d = st.value("audio/driver").toString(); !d.isEmpty()) c["driver"] = d.toStdString();
  return c;
}

QDialog* createOptions(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Options"));
  d->resize(560, 440);
  auto* v = new QVBoxLayout(d);
  auto* tabs = new QTabWidget;
  tabs->setDocumentMode(true);
  v->addWidget(tabs, 1);
  auto save = std::make_shared<std::vector<std::function<void(QSettings&)>>>();
  QSettings st;
  auto page = [&](const QString& t) { auto* w = new QWidget; auto* f = new QFormLayout(w); f->setContentsMargins(16, 16, 16, 16); f->setVerticalSpacing(8); tabs->addTab(w, t); return f; };
  auto combo = [&](QFormLayout* f, const QString& name, const char* key, const QList<std::pair<QString, QVariant>>& items, const QVariant& def) {
    auto* b = new QComboBox;
    b->setAccessibleName(name);
    for (const auto& [t, x] : items) b->addItem(t, x);
    const int i = b->findData(st.value(key, def));
    b->setCurrentIndex(std::max(0, i));
    f->addRow(name, b);
    save->push_back([b, key](QSettings& q) { q.setValue(key, b->currentData()); });
    return b;
  };
  auto check = [&](QFormLayout* f, const QString& name, const char* key, bool def) { auto* b = new QCheckBox(name); b->setChecked(st.value(key, def).toBool()); f->addRow(QString(), b); save->push_back([b, key](QSettings& q) { q.setValue(key, b->isChecked()); }); };
  auto spin = [&](QFormLayout* f, const QString& name, const char* key, int lo, int hi, int def, const QString& suf) { auto* b = new QSpinBox; b->setRange(lo, hi); b->setValue(st.value(key, def).toInt()); b->setSuffix(suf); b->setAccessibleName(name); f->addRow(name, b); save->push_back([b, key](QSettings& q) { q.setValue(key, b->value()); }); return b; };

  auto* a = page(QObject::tr("Audio"));
  QList<std::pair<QString, QVariant>> outs{{QObject::tr("System default"), QString()}}, ins = outs;
  const json dev = audioDevices(s->ctx);
  for (const json& x : dev) {
    const QString name = QStringLiteral("%1: %2").arg(audioSystem(jx::q(x, "id")), jx::q(x, "name"));
    if (jx::i(x, "outputChannels") > 0) outs << std::pair{name, QVariant(jx::q(x, "id"))};
    if (jx::i(x, "inputChannels") > 0) ins << std::pair{name, QVariant(jx::q(x, "id"))};
  }
  combo(a, QObject::tr("Output device"), "audio/output", outs, QString());
  combo(a, QObject::tr("Input device"), "audio/input", ins, QString());
  combo(a, QObject::tr("Sample rate"), "audio/sampleRate", {{"44.1 kHz", 44100}, {"48 kHz", 48000}, {"88.2 kHz", 88200}, {"96 kHz", 96000}, {"192 kHz", 192000}}, 48000);
  combo(a, QObject::tr("Buffer"), "audio/bufferFrames", {{"64", 64}, {"128", 128}, {"256", 256}, {"512", 512}, {"1024", 1024}, {"2048", 2048}}, 256);
  spin(a, QObject::tr("Input channels"), "audio/inputs", 0, 64, 2, {});
  spin(a, QObject::tr("Output channels"), "audio/outputs", 2, 64, 2, {});
  auto* test = new QPushButton(QObject::tr("Play test tone"));
  test->setCheckable(true);
  test->setAutoDefault(false);
  QObject::connect(test, &QPushButton::toggled, d, [s](bool on) { s->ctx->engine->command({{"op", "testTone"}, {"enabled", on}}); });
  QObject::connect(d, &QDialog::finished, d, [test] { test->setChecked(false); });
  a->addRow(QString(), test);
  const QString err = jx::q(jx::at(s->last, "state"), "error");
  if (!err.isEmpty()) { auto* l = new QLabel(err); l->setWordWrap(true); l->setObjectName("dim"); a->addRow(QString(), l); }

  spin(a, QObject::tr("Move recorded audio by"), "audio/recordOffset", -20000, 20000, 0, QObject::tr(" samples"))->setToolTip(QObject::tr("For a device that reports its delay wrongly. Below zero: earlier"));

  check(a, QObject::tr("Audio tracks are silent while their input is monitored (tape style)"), "audio/tapeMonitor", false);

  auto* mi = page(QObject::tr("MIDI"));
  QList<std::pair<QString, QVariant>> ports{{QObject::tr("None"), QString()}};
  const json found = s->ctx->engine->command({{"op", "midiPorts"}});
  for (const json& x : jx::arr(found, "ports")) if (!jx::b(x, "input")) ports << std::pair{jx::q(x, "name"), QVariant(jx::q(x, "id"))};
  if (const QString was = st.value("midi/clockPort").toString(); !was.isEmpty() && std::none_of(ports.begin(), ports.end(), [&](const auto& x) { return x.second == was; })) ports << std::pair{QObject::tr("%1 (not connected)").arg(was.mid(4)), QVariant(was)};
  combo(mi, QObject::tr("Synchronize devices on"), "midi/clockPort", ports, QString())->setObjectName("clockPort");
  check(mi, QObject::tr("Send MIDI clock, start and stop"), "midi/clock", true);
  check(mi, QObject::tr("Send MIDI time code"), "midi/mtc", false);
  combo(mi, QObject::tr("Time code frame rate"), "midi/fps", {{"24", 24}, {"25", 25}, {"30", 30}}, 25);
  check(mi, QObject::tr("Play notes that began before the playback position"), "midi/chase", true);
  check(mi, QObject::tr("Keep notes played during the count-in"), "midi/keepCountIn", false);
  spin(mi, QObject::tr("Move recorded notes by"), "midi/recordOffset", -500, 500, 0, " ms")->setToolTip(QObject::tr("Below zero: earlier"));

  auto* g = page(QObject::tr("General"));
  combo(g, QObject::tr("When the program opens"), "start", {{QObject::tr("Show the start page"), "page"}, {QObject::tr("Open the last session"), "last"}, {QObject::tr("Start with an empty session"), "none"}}, st.value("startPage", true).toBool() ? "page" : "none")->setObjectName("start");
  QList<std::pair<QString, QVariant>> spoken{{QObject::tr("As the system"), ""}};
  for (const QString& c : languages()) { QString n = c == "en" ? QStringLiteral("English") : QLocale(c).nativeLanguageName(); if (!n.isEmpty()) n[0] = n[0].toUpper(); spoken.push_back({n, c}); }
  combo(g, QObject::tr("Language (after a restart)"), "view/language", spoken, "");
  spin(g, QObject::tr("Autosave every"), "autosave", 0, 3600, 60, QObject::tr(" s   (0 = never)"));
  auto* n = new QLabel(QObject::tr("Autosave keeps a separate recovery copy. It never writes to your session file."));
  n->setObjectName("dim");
  n->setWordWrap(true);
  g->addRow(QString(), n);
  check(g, QObject::tr("Liquid glass panels"), "view/glass", true);
  auto* glass = new QLabel(QObject::tr("The colours of the song show through the panels. Without it the panels are plain, which is easier on a slow computer."));
  glass->setObjectName("dim");
  glass->setWordWrap(true);
  g->addRow(QString(), glass);

  auto* e = page(QObject::tr("Editing"));
  check(e, QObject::tr("Follow the playhead"), "edit/follow", true);
  combo(e, QObject::tr("While following"), "edit/followMode", {{QObject::tr("Turn the page"), 0}, {QObject::tr("Playhead in the middle"), 1}, {QObject::tr("Playhead at the left"), 2}}, 0);
  check(e, QObject::tr("Crossfade overlapping audio events"), "edit/autoCrossfade", true);
  check(e, QObject::tr("Automation follows events"), "edit/automationFollows", true);
  check(e, QObject::tr("Loop follows the selection"), "edit/loopFollows", false);
  check(e, QObject::tr("Cursor goes to what is selected"), "edit/cursorFollows", false);
  check(e, QObject::tr("Instrument input follows the selection"), "edit/instrumentFollows", false);
  check(e, QObject::tr("Audio input follows the selection"), "edit/audioFollows", false);
  check(e, QObject::tr("Keep every recorded take on layers"), "edit/takesToLayers", true);
  spin(e, QObject::tr("Crossfade length"), "edit/fadeMs", 1, 1000, 20, " ms");

  auto* li = page(QObject::tr("Live"));
  auto* songs = new QLineEdit(SongPrep::library());
  songs->setObjectName("library");
  auto* browse = new QPushButton(QObject::tr("Choose..."));
  browse->setAutoDefault(false);
  auto* sh = new QHBoxLayout;
  sh->addWidget(songs, 1);
  sh->addWidget(browse);
  li->addRow(QObject::tr("Prepared songs are in"), sh);
  QObject::connect(browse, &QPushButton::clicked, d, [d, songs] { if (const QString f = QFileDialog::getExistingDirectory(d, QObject::tr("Folder of the prepared songs"), songs->text()); !f.isEmpty()) songs->setText(f); });
  save->push_back([songs](QSettings& q) { if (QDir::isAbsolutePath(songs->text().trimmed())) q.setValue("live/library", songs->text().trimmed()); });
  spin(li, QObject::tr("Web page: port"), "live/port", 1024, 65535, 8090, "");
  auto* pin = new QLineEdit(live::Server::pin());
  pin->setObjectName("pin");
  pin->setMaxLength(32);
  pin->setPlaceholderText(QObject::tr("None: anyone on the network can control it"));
  li->addRow(QObject::tr("Web page: PIN to control"), pin);
  save->push_back([pin](QSettings&) { live::Server::setPin(pin->text().trimmed()); });
  auto* about = new QLabel(QObject::tr("To prepare songs, this computer can do some things by itself with files that are downloaded once. Nothing of your songs is sent anywhere."));
  about->setObjectName("dim");
  about->setWordWrap(true);
  li->addRow(about);
  li->addRow(QObject::tr("Finished songs"), modelRow(prep::stemModel(), QObject::tr("Separate a finished song into drums, bass, voice and the rest"), "stems", false));
  li->addRow(QObject::tr("Tempo"), modelRow(prep::beatModel(), QObject::tr("Follow the beat of songs without a click track, also when the tempo changes"), "beats", false));
  li->addRow(QObject::tr("Guide tracks"), modelRow(prep::speechModel(), QObject::tr("Name the sections from what the guide track says"), "speech", false));

  auto* lw = new QWidget;
  auto* lv = new QVBoxLayout(lw);
  lv->setContentsMargins(16, 16, 16, 16);
  lv->addWidget(new QLabel(QObject::tr("Sound folders offered by the browser")));
  auto* list = new QListWidget;
  list->addItems(st.value("locations").toStringList());
  lv->addWidget(list, 1);
  auto* lh = new QHBoxLayout;
  auto* add = new QPushButton(QObject::tr("Add..."));
  auto* del = new QPushButton(QObject::tr("Remove"));
  for (QPushButton* b : {add, del}) { b->setAutoDefault(false); lh->addWidget(b); }
  lh->addStretch();
#ifdef TRAM_HAS_SCANNER
  auto* scan = new QPushButton(QObject::tr("Scan plug-ins"));
  scan->setAutoDefault(false);
  auto* st1 = new QLabel;
  st1->setObjectName("dim");
  lh->addWidget(st1);
  lh->addWidget(scan);
  QObject::connect(scan, &QPushButton::clicked, d, [] { PluginScanner::instance().scan(); });
  QObject::connect(&PluginScanner::instance(), &PluginScanner::progress, d, [st1](const QString&, int i, int c) { st1->setText(QObject::tr("%1 of %2").arg(i + 1).arg(c)); });
  QObject::connect(&PluginScanner::instance(), &PluginScanner::finished, d, [st1] { st1->setText(QObject::tr("%1 plug-ins").arg(PluginScanner::instance().plugins().size())); });
#endif
  lv->addLayout(lh);
#ifdef TRAM_HAS_SCANNER
  auto* skipped = new QListWidget;
  auto* again = new QPushButton(QObject::tr("Try the selected plug-in again"));
  again->setAutoDefault(false);
  auto fillSkipped = [skipped] { skipped->clear(); const auto m = PluginScanner::instance().blocked(); for (auto it = m.begin(); it != m.end(); ++it) { auto* i = new QListWidgetItem(QFileInfo(it.key()).fileName() + ":  " + it.value(), skipped); i->setToolTip(it.key()); } };
  fillSkipped();
  lv->addWidget(new QLabel(QObject::tr("Plug-ins left out because they failed the scan")));
  lv->addWidget(skipped, 1);
  lv->addWidget(again, 0, Qt::AlignLeft);
  QObject::connect(again, &QPushButton::clicked, d, [skipped] { if (skipped->currentItem()) { PluginScanner::instance().unblock(skipped->currentItem()->toolTip()); PluginScanner::instance().scan(); } });
  QObject::connect(&PluginScanner::instance(), &PluginScanner::finished, d, fillSkipped);
#endif
  QObject::connect(add, &QPushButton::clicked, d, [d, list] { const QString f = QFileDialog::getExistingDirectory(d, QObject::tr("Sound folder"), QDir::homePath()); if (!f.isEmpty()) list->addItem(f); });
  QObject::connect(del, &QPushButton::clicked, d, [list] { delete list->takeItem(list->currentRow()); });
  save->push_back([list](QSettings& q) { QStringList l; for (int i = 0; i < list->count(); ++i) l << list->item(i)->text(); q.setValue("locations", l); });
  tabs->addTab(lw, QObject::tr("Folders and plug-ins"));

  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  v->addWidget(bb);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [d, save] { { QSettings q; for (auto& f : *save) f(q); } d->accept(); });
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  return d;
}

// ---------------------------------------------------------------- export
static QString exportSuffix(const QString& format) { return format == "AIFF" ? QStringLiteral("aif") : format.toLower(); }
// "mix v1.2" has no extension to drop; "mix.wav" has.
static QString exportStem(const QFileInfo& f) { return QStringList{"wav", "flac", "aif", "aiff", "mp3", "ogg", "m4a"}.contains(f.suffix().toLower()) ? f.completeBaseName() : f.fileName(); }
QString encoderPath() { return QStandardPaths::findExecutable("ffmpeg"); }

json exportAudio(sonora::Engine& engine, json req, const QString& format, int kbps) {
  auto render = [&] { json r = json::parse(engine.render(req.dump()), nullptr, false); return r.is_object() ? r : json{{"error", "no reply"}}; };
  if (format == "WAV" || format == "FLAC") return render();
  const QFileInfo out(jx::q(req, "outputPath"));
  QTemporaryDir work(out.absolutePath() + "/.openstudio-XXXXXX");  // next to the result: same disk, and never over the user's files
  if (!work.isValid()) return {{"error", "cannot write to " + out.absolutePath().toStdString()}};
  req["settings"]["format"] = "WAV";
  req["outputPath"] = work.filePath(out.completeBaseName() + ".wav").toStdString();
  json r = render();
  if (r.contains("error")) return r;
  const int bits = jx::i(jx::at(req, "settings"), "bitDepth", 24);
  const QString rate = QString::number(kbps) + "k";
  const QStringList codec = format == "MP3" ? QStringList{"-c:a", "libmp3lame", "-b:a", rate} : format == "OGG" ? QStringList{"-c:a", "libvorbis", "-b:a", rate}
                          : format == "M4A" ? QStringList{"-c:a", "aac", "-b:a", rate} : QStringList{"-c:a", bits == 16 ? "pcm_s16be" : bits == 32 ? "pcm_f32be" : "pcm_s24be"};
  json made = json::array();
  for (const QString& f : QDir(work.path()).entryList({"*.wav"}, QDir::Files)) {
    const QString to = out.absolutePath() + '/' + QFileInfo(f).completeBaseName() + '.' + exportSuffix(format);
    QProcess p;
    p.start(encoderPath(), QStringList{"-nostdin", "-y", "-v", "error", "-i", work.filePath(f), "-vn"} + codec + QStringList{to});
    if (!p.waitForStarted() || !p.waitForFinished(-1) || p.exitStatus() != QProcess::NormalExit || p.exitCode()) return {{"error", (format + ": " + QString::fromUtf8(p.readAllStandardError()).trimmed()).toStdString()}};
    made.push_back(to.toStdString());
  }
  r["files"] = made;
  return r;
}

QDialog* createExport(ArrangeState* s, QWidget* parent, const QString& suggested, bool stems) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(stems ? QObject::tr("Export stems") : QObject::tr("Export mix"));
  d->setMinimumWidth(480);
  auto* f = new QFormLayout(d);
  auto* file = new QLineEdit(suggested);
  file->setObjectName("file");
  auto* pick = new QPushButton("...");
  pick->setAutoDefault(false);
  auto* fh = new QHBoxLayout;
  fh->addWidget(file, 1);
  fh->addWidget(pick);
  f->addRow(QObject::tr("File"), fh);
  auto combo = [&](const QString& n, const char* obj, const QList<std::pair<QString, QVariant>>& items) { auto* b = new QComboBox; b->setObjectName(obj); for (const auto& [t, x] : items) b->addItem(t, x); f->addRow(n, b); return b; };
  auto* fmt = combo(QObject::tr("Format"), "format", {{"WAV", "WAV"}, {"FLAC", "FLAC"}, {"AIFF", "AIFF"}, {"MP3", "MP3"}, {"Ogg Vorbis", "OGG"}, {"M4A (AAC)", "M4A"}});
  if (encoderPath().isEmpty()) for (int i = 2; i < fmt->count(); ++i) { fmt->setItemText(i, QObject::tr("%1 (install ffmpeg to use it)").arg(fmt->itemText(i))); static_cast<QStandardItemModel*>(fmt->model())->item(i)->setEnabled(false); }
  auto* kbps = combo(QObject::tr("Bit rate"), "kbps", {{"128 kbps", 128}, {"192 kbps", 192}, {"256 kbps", 256}, {"320 kbps", 320}});
  kbps->setCurrentIndex(3);
  kbps->setEnabled(false);
  auto* bits = combo(QObject::tr("Resolution"), "bits", {{"16 bit", 16}, {"24 bit", 24}, {"32 bit float (WAV)", 32}});
  bits->setCurrentIndex(1);
  QObject::connect(fmt, &QComboBox::currentIndexChanged, d, [=] { const bool lossy = fmt->currentIndex() > 2; kbps->setEnabled(lossy); bits->setEnabled(!lossy); });
  auto* rate = combo(QObject::tr("Sample rate"), "rate", {{QObject::tr("As the session"), 0}, {"44.1 kHz", 44100}, {"48 kHz", 48000}, {"88.2 kHz", 88200}, {"96 kHz", 96000}});
  auto* range = combo(QObject::tr("Range"), "range", {{QObject::tr("Whole session"), "all"}, {QObject::tr("Loop"), "loop"}, {QObject::tr("Selected range"), "sel"}, {QObject::tr("Between each marker"), "markers"}});
  auto* tail = new QDoubleSpinBox; tail->setRange(0, 60); tail->setValue(2); tail->setSuffix(" s"); f->addRow(QObject::tr("Tail"), tail);
  auto* mono = new QCheckBox(QObject::tr("Mono")); f->addRow(QString(), mono);
  auto* dith = new QCheckBox(QObject::tr("Dither")); f->addRow(QString(), dith);
  auto* bare = new QCheckBox(QObject::tr("Without the effects on Main")); bare->setObjectName("bypassMain"); bare->setToolTip(QObject::tr("For a limiter or compressor that is only there to listen with")); f->addRow(QString(), bare);
  auto* norm = new QCheckBox(QObject::tr("Match loudness")); f->addRow(QString(), norm);
  auto* lufs = new QDoubleSpinBox; lufs->setRange(-40, -5); lufs->setValue(-14); lufs->setSuffix(" LUFS"); f->addRow(QObject::tr("Target"), lufs);
  auto* peak = new QDoubleSpinBox; peak->setRange(-12, 0); peak->setValue(-1); peak->setSuffix(QObject::tr(" dB")); f->addRow(QObject::tr("Peak ceiling"), peak);
  for (QWidget* w : {static_cast<QWidget*>(lufs), static_cast<QWidget*>(peak)}) { w->setEnabled(false); QObject::connect(norm, &QCheckBox::toggled, w, &QWidget::setEnabled); }
  auto* back = new QCheckBox(QObject::tr("Bring the mix into the session, on a muted track"));
  back->setObjectName("importMix");
  if (stems) back->hide(); else f->addRow(QString(), back);
  QObject::connect(range, &QComboBox::currentIndexChanged, back, [=] { back->setEnabled(range->currentData() != "markers"); });
  QListWidget* pick2 = nullptr;
  QCheckBox* solo = nullptr;
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto* go = bb->addButton(QObject::tr("Export"), QDialogButtonBox::AcceptRole);
  if (stems) {
    pick2 = new QListWidget;
    pick2->setObjectName("stems");
    pick2->setMinimumHeight(140);
    for (const json& t : jx::arr(s->p(), "tracks")) {
      if (jx::s(t, "kind") == "VCA") continue;
      const bool off = ops::isDisabled(t), mute = off || jx::b(t, "mute");
      auto* i = new QListWidgetItem(off ? QObject::tr("%1 (disabled)").arg(jx::q(t, "name")) : mute ? QObject::tr("%1 (muted)").arg(jx::q(t, "name")) : jx::q(t, "name"), pick2);
      i->setData(Qt::UserRole, jx::q(t, "id"));
      i->setData(Qt::UserRole + 1, mute);
      i->setCheckState(mute ? Qt::Unchecked : Qt::Checked);
    }
    auto* side = new QVBoxLayout;
    side->addWidget(pick2);
    auto* row = new QHBoxLayout;
    auto set = [&](const QString& n, const char* obj, std::function<bool(QListWidgetItem*)> on) {
      auto* b = new QPushButton(n);
      b->setObjectName(obj);
      b->setAutoDefault(false);
      QObject::connect(b, &QPushButton::clicked, d, [pick2, on] { for (int i = 0; i < pick2->count(); ++i) pick2->item(i)->setCheckState(on(pick2->item(i)) ? Qt::Checked : Qt::Unchecked); });
      row->addWidget(b);
    };
    set(QObject::tr("All"), "stemsAll", [](auto*) { return true; });
    set(QObject::tr("Not muted"), "stemsActive", [](QListWidgetItem* i) { return !i->data(Qt::UserRole + 1).toBool(); });
    set(QObject::tr("None"), "stemsNone", [](auto*) { return false; });
    side->addLayout(row);
    solo = new QCheckBox(QObject::tr("As when soloed: with sends, buses and master"));
    solo->setObjectName("stemsSolo");
    solo->setChecked(QSettings().value("stemsSolo", true).toBool());
    solo->setToolTip(QObject::tr("Off: only what leaves the channel itself. Those files add up to the mix again, with the returns as files of their own."));
    side->addWidget(solo);
    bare->setEnabled(solo->isChecked());  // otherwise nothing goes through Main
    QObject::connect(solo, &QCheckBox::toggled, bare, &QWidget::setEnabled);
    f->insertRow(1, QObject::tr("Tracks and channels"), side);
    auto count = [pick2, go] { bool any = false; for (int i = 0; i < pick2->count(); ++i) any |= pick2->item(i)->checkState() == Qt::Checked; go->setEnabled(any); };
    QObject::connect(pick2, &QListWidget::itemChanged, d, count);
    count();
  }
  f->addRow(bb);
  QObject::connect(pick, &QPushButton::clicked, d, [=] { const QString n = QFileDialog::getSaveFileName(d, QObject::tr("Export"), file->text()); if (!n.isEmpty()) file->setText(n); });
  QObject::connect(fmt, &QComboBox::activated, d, [=] { const QFileInfo i(file->text()); file->setText(i.path() + '/' + exportStem(i) + '.' + exportSuffix(fmt->currentData().toString())); });
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [=] {
    const TimeMap& m = s->tm();
    double a = 0, b = 0;
    json ids = json::array();
    if (pick2)
      for (int i = 0; i < pick2->count(); ++i)
        if (const std::string id = pick2->item(i)->data(Qt::UserRole).toString().toStdString(); pick2->item(i)->checkState() == Qt::Checked && Doc::track(s->p(), id)) ids.push_back(id);
    if (stems && ids.empty()) { QMessageBox::information(d, d->windowTitle(), QObject::tr("None of the ticked tracks exists any more.")); return; }
    if (range->currentData() == "sel") { a = m.sec(s->range.a); b = m.sec(s->range.b); }
    else if (range->currentData() == "loop") { const json& l = jx::at(s->p(), "loop"); const bool q = jx::s(l, "timeBase", "TIME") == "BEATS"; a = q ? m.sec(jx::d(l, "start")) : jx::d(l, "start"); b = q ? m.sec(jx::d(l, "end")) : jx::d(l, "end"); }
    else for (const json& t : jx::arr(s->p(), "tracks")) for (const json& c : jx::arr(t, "clips")) b = std::max(b, ops::secStart(c, m) + ops::secLen(c, m));
    struct Piece { double a, b; QString folder; };
    std::vector<Piece> pieces;
    if (range->currentData() == "markers") {  // from each marker to the next; the last one to the end of the session
      std::vector<std::pair<double, QString>> marks;
      for (const json& k : jx::arr(s->p(), "markers")) marks.push_back({jx::s(k, "timeBase", "TIME") == "BEATS" ? m.sec(jx::d(k, "position")) : jx::d(k, "position"), jx::q(k, "name")});
      std::sort(marks.begin(), marks.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
      QStringList used;
      for (size_t i = 0; i < marks.size(); ++i) {
        const double to = i + 1 < marks.size() ? marks[i + 1].first : b;
        if (to - marks[i].first < 1e-3) continue;
        QString n = marks[i].second.trimmed();
        for (QChar& c : n) if (c.unicode() < 32 || QStringLiteral("/\\:*?\"<>|").contains(c)) c = '-';
        if (n.isEmpty() || n.startsWith('.')) n = QObject::tr("Marker") + n;
        const QString base = n;
        for (int k = 2; used.contains(n, Qt::CaseInsensitive); ++k) n = base + " (" + QString::number(k) + ')';
        used << n;
        pieces.push_back({marks[i].first, to, n});
      }
    } else if (b - a >= 1e-3) pieces.push_back({a, b, {}});
    if (pieces.empty()) { QMessageBox::information(d, d->windowTitle(), QObject::tr("There is nothing in that range.")); return; }
    if (file->text().trimmed().isEmpty()) return;
    const QFileInfo typed(file->text().trimmed());
    const QString ext = exportSuffix(fmt->currentData().toString());  // what is asked about is what gets written, whatever was typed
    const QString stem = exportStem(typed);
    QStringList old;
    for (const Piece& x : pieces) {
      const QString in = x.folder.isEmpty() ? QString() : x.folder + '/';
      const QDir dir(typed.absolutePath() + '/' + in);
      if (stems) for (const QString& n : dir.entryList({QString(stem).replace('[', "[[]") + "_*." + ext, stem + '.' + ext}, QDir::Files)) old << in + n;
      else if (dir.exists(stem + '.' + ext)) old << in + stem + '.' + ext;
    }
    if (!old.isEmpty() && QMessageBox::question(d, d->windowTitle(), stems || pieces.size() > 1 ? QObject::tr("The folder already has files with these names: %1. Replace them?").arg(old.mid(0, 5).join(", ")) : QObject::tr("%1 already exists. Replace it?").arg(old[0])) != QMessageBox::Yes) return;
    std::vector<json> reqs;
    for (const Piece& x : pieces) {
      const QString dir = typed.absolutePath() + (x.folder.isEmpty() ? QString() : '/' + x.folder);
      if (!x.folder.isEmpty() && !QDir().mkpath(dir)) { QMessageBox::warning(d, d->windowTitle(), QObject::tr("Cannot create %1").arg(dir)); return; }
      json req = {{"settings", {{"format", fmt->currentData().toString().toStdString()}, {"bitDepth", bits->currentData().toInt() == 32 && fmt->currentData() == "FLAC" ? 24 : bits->currentData().toInt()},
                       {"sampleRate", rate->currentData().toInt()}, {"channels", mono->isChecked() ? 1 : 2}, {"tailSeconds", x.folder.isEmpty() ? tail->value() : 0.0}, {"dither", dith->isChecked()}, {"bypassMasterFx", bare->isChecked()}, {"normalize", norm->isChecked()},
                       {"normalizeTargetLufs", lufs->value()}, {"normalizePeakDb", peak->value()}, {"source", stems ? "STEMS" : "MASTER"}}},
                      {"startSeconds", x.a}, {"endSeconds", x.b}, {"outputPath", (dir + '/' + stem + '.' + ext).toStdString()}};
      if (!stems || !solo->isChecked()) {
        if (stems) req["trackIds"] = ids;
        reqs.push_back(std::move(req));
        continue;
      }
      QStringList used;
      for (const json& id : ids) {  // one render each, named as the engine names them
        const json& t = *Doc::track(s->p(), id.get<std::string>());
        QString n = jx::q(t, "name").isEmpty() ? jx::q(t, "id") : jx::q(t, "name");
        for (QChar& c : n) if (c.unicode() < 32 || QStringLiteral("/\\:*?\"<>|").contains(c)) c = '-';
        const QString base = n;
        for (int k = 2; used.contains(n, Qt::CaseInsensitive); ++k) n = base + " (" + QString::number(k) + ')';
        used << n;
        json one = req;
        one["outputPath"] = (dir + '/' + stem + '_' + n + '.' + ext).toStdString();
        if (const std::string kind = jx::s(t, "kind", "AUDIO"); kind == "AUDIO" || kind == "INSTRUMENT" || kind == "MIDI") { one["solo"] = id; one["settings"]["source"] = "MASTER"; }
        else one["trackIds"] = json::array({id});  // a bus or return is what comes out of it, not the dry tracks that feed it
        reqs.push_back(std::move(one));
      }
    }
    if (solo) QSettings().setValue("stemsSolo", solo->isChecked());
    s->beforeRender();
    s->ctx->engine->flush();
    auto r = std::make_shared<json>();
    s->job(QObject::tr("Exporting"), [s, r, reqs, format = fmt->currentData().toString(), k = kbps->currentData().toInt()] {
      json files = json::array();
      for (const json& q : reqs) {
        *r = exportAudio(s->ctx->engine->engine(), q, format, k);
        if (!r->is_object() || r->contains("error")) return;
        for (const json& x : jx::arr(*r, "files")) files.push_back(x);
      }
      (*r)["files"] = std::move(files);
    }, [s, r, many = reqs.size() > 1, at = back->isChecked() && back->isEnabled() && !stems ? m.qn(a) : -1.0] {
      if (!r->is_object() || r->contains("error")) emit s->message(QObject::tr("Export failed: %1").arg(r->is_object() ? jx::q(*r, "error") : QString()));
      else if (many) emit s->message(QObject::tr("Exported %1 file(s)").arg(jx::arr(*r, "files").size()));
      else emit s->message(QObject::tr("Exported %1 file(s)   %2 LUFS   peak %3 dB").arg(jx::arr(*r, "files").size()).arg(jx::d(*r, "lufsIntegrated"), 0, 'f', 1).arg(jx::d(*r, "peakDb"), 0, 'f', 1));
      if (at >= 0 && r->is_object() && !r->contains("error")) if (const json& f = jx::arr(*r, "files"); !f.empty()) s->importAudio({QString::fromStdString(f[0].is_string() ? f[0].get<std::string>() : jx::s(f[0], "path"))}, {}, at, true);
    });
    d->accept();
  });
  return d;
}
}  // namespace tram::shell

namespace tram::shell {
QDialog* createFreeze(ArrangeState* s, QWidget* parent, const QStringList& tracks) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Freeze"));
  auto* f = new QFormLayout(d);
  QSettings q;
  auto* keep = new QCheckBox(QObject::tr("Keep the original, to unfreeze later"));
  keep->setObjectName("keep");
  keep->setChecked(q.value("freezeKeep", true).toBool());
  f->addRow(keep);
  auto* autoTail = new QCheckBox(QObject::tr("End when the sound has died away"));
  autoTail->setObjectName("autoTail");
  autoTail->setChecked(q.value("freezeAuto", true).toBool());
  f->addRow(autoTail);
  auto* tail = new QDoubleSpinBox;
  tail->setObjectName("tail");
  tail->setRange(0, 60);
  tail->setDecimals(1);
  tail->setSuffix(" s");
  tail->setValue(q.value("freezeTail", 10).toDouble());
  auto* name = new QLabel;
  name->setTextFormat(Qt::PlainText);
  f->addRow(name, tail);
  auto label = [=] { name->setText(autoTail->isChecked() ? QObject::tr("Longest tail") : QObject::tr("Tail")); };
  QObject::connect(autoTail, &QCheckBox::toggled, d, label);
  label();
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  bb->button(QDialogButtonBox::Ok)->setText(QObject::tr("Freeze"));
  f->addRow(bb);
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [=] {
    QSettings o;
    o.setValue("freezeKeep", keep->isChecked()); o.setValue("freezeAuto", autoTail->isChecked()); o.setValue("freezeTail", tail->value());
    for (const QString& t : tracks) s->freeze(t, true, {keep->isChecked(), autoTail->isChecked(), tail->value()});
    d->accept();
  });
  return d;
}

QDialog* createImportSession(ArrangeState* s, QWidget* parent, json from, const QString& name) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Import from %1").arg(name));
  d->setMinimumWidth(420);
  auto* f = new QFormLayout(d);
  auto* list = new QListWidget;
  list->setObjectName("tracks");
  for (const json& t : jx::arr(from, "tracks")) {
    auto* i = new QListWidgetItem(jx::q(t, "name"), list);
    i->setData(Qt::UserRole, jx::q(t, "id"));
    i->setCheckState(Qt::Unchecked);
  }
  f->addRow(QObject::tr("Tracks"), list);
  auto box = [&](const QString& row, const QString& n, const char* obj, bool on) { auto* b = new QCheckBox(n); b->setObjectName(obj); b->setChecked(on); f->addRow(row, b); return b; };
  auto* events = box(QObject::tr("With their"), QObject::tr("Events"), "events", true);
  auto* layers = box({}, QObject::tr("Layers"), "layers", true);
  auto* autos = box({}, QObject::tr("Automation"), "automation", true);
  auto* levels = box({}, QObject::tr("Volume and pan"), "levels", true);
  auto* inserts = box({}, QObject::tr("Inserts"), "inserts", true);
  auto* sends = box({}, QObject::tr("Sends"), "sends", true);
  auto* insts = box({}, QObject::tr("Instruments"), "instruments", true);
  auto* tempo = box(QObject::tr("From the session"), QObject::tr("Tempo and time signatures"), "tempo", false);
  auto* marks = box({}, QObject::tr("Markers"), "markers", false);
  auto* chords = box({}, QObject::tr("Chords"), "chords", false);
  auto* copy = box(QObject::tr("Media"), QObject::tr("Copy the files into this session"), "copy", true);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  f->addRow(bb);
  auto chosen = [list] { ops::Ids k; for (int i = 0; i < list->count(); ++i) if (list->item(i)->checkState() == Qt::Checked) k.insert(list->item(i)->data(Qt::UserRole).toString()); return k; };
  auto ready = [=] { bb->button(QDialogButtonBox::Ok)->setEnabled(!chosen().isEmpty() || tempo->isChecked() || marks->isChecked() || chords->isChecked()); };
  QObject::connect(list, &QListWidget::itemChanged, d, ready);
  for (QCheckBox* b : {tempo, marks, chords}) QObject::connect(b, &QCheckBox::toggled, d, ready);
  ready();
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [=] {
    const ops::ImportWhat w{chosen(), events->isChecked(), layers->isChecked(), autos->isChecked(), levels->isChecked(), inserts->isChecked(), sends->isChecked(), insts->isChecked(), tempo->isChecked(), marks->isChecked(), chords->isChecked()};
    std::set<std::string> media;  // the file work is done aside, then everything enters as one undo step
    if (w.events || w.layers) for (const json& t : jx::arr(from, "tracks")) if (w.tracks.contains(jx::q(t, "id"))) media.merge(ops::mediaOf(t));
    const QString root = jx::q(from, "root"), into = s->mediaDir(), was = jx::q(s->p(), "id");
    auto got = std::make_shared<json>(from);
    auto lost = std::make_shared<QStringList>();
    s->job(QObject::tr("Importing"), [=, cp = copy->isChecked()] {
      for (json& x : jx::arr(jx::obj(*got, "pool"), "sources")) {
        const QString path = jx::q(x, "path");
        if (path.isEmpty() || !media.count(jx::s(x, "id"))) continue;
        QString abs = QDir::isAbsolutePath(path) ? path : root + '/' + path;
        if (!QFile::exists(abs)) *lost << QFileInfo(abs).fileName();
        else if (cp && QFileInfo(abs).canonicalPath() != QFileInfo(into).canonicalFilePath()) {
          const QFileInfo i(abs);
          QString to = into + '/' + i.fileName();
          for (int n = 2; QFile::exists(to); ++n) to = into + '/' + i.completeBaseName() + '-' + QString::number(n) + '.' + i.suffix();
          if (QFile::copy(abs, to)) abs = to; else *lost << i.fileName();
        }
        x["path"] = abs.toStdString();
      }
    }, [=] {
      if (jx::q(s->p(), "id") != was) { emit s->message(QObject::tr("Another session was opened meanwhile: nothing was imported")); return; }
      const QString here = jx::q(s->p(), "root") + '/';  // inside the session folder, paths are relative
      if (here.size() > 1) for (json& x : jx::arr(jx::obj(*got, "pool"), "sources")) if (const QString path = jx::q(x, "path"); path.startsWith(here)) x["path"] = path.mid(here.size()).toStdString();
      ops::Ids made;
      s->ctx->doc->edit(QObject::tr("Import from another session"), [&](json& p) { made = ops::importTracks(p, *got, w); });
      if (!made.isEmpty()) s->ctx->select(made, {});
      emit s->message(lost->isEmpty() ? QObject::tr("Imported %1 track(s)").arg(made.size()) : QObject::tr("Imported %1 track(s). Not found or not copied: %2").arg(made.size()).arg(lost->mid(0, 5).join(", ")));
    });
    d->accept();
  });
  return d;
}

QDialog* createAddTracks(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Add tracks"));
  auto* f = new QFormLayout(d);
  auto combo = [&](const QString& n, const char* obj, const QList<std::pair<QString, QVariant>>& items) { auto* b = new QComboBox; b->setObjectName(obj); for (const auto& [t, x] : items) b->addItem(t, x); f->addRow(n, b); return b; };
  auto* kind = combo(QObject::tr("Type"), "kind", {{QObject::tr("Audio"), "AUDIO"}, {QObject::tr("Instrument"), "INSTRUMENT"}, {QObject::tr("Folder"), "FOLDER"}, {QObject::tr("Bus"), "BUS"}, {QObject::tr("Effects channel"), "AUX"}, {QObject::tr("VCA"), "VCA"}});
  auto* name = new QLineEdit; name->setObjectName("name"); name->setPlaceholderText(kind->currentText()); f->addRow(QObject::tr("Name"), name);
  auto* count = new QSpinBox; count->setObjectName("count"); count->setRange(1, 128); f->addRow(QObject::tr("How many"), count);
  auto* format = combo(QObject::tr("Channels"), "channels", {{QObject::tr("Mono"), 1}, {QObject::tr("Stereo"), 2}});
  auto* input = new QSpinBox; input->setObjectName("input"); input->setRange(0, 128); input->setValue(1); input->setSpecialValueText(QObject::tr("None")); f->addRow(QObject::tr("First input"), input);
  auto* climb = new QCheckBox(QObject::tr("Next track, next input")); climb->setObjectName("climb"); climb->setChecked(true); f->addRow(QString(), climb);
  QList<std::pair<QString, QVariant>> outs{{QObject::tr("Main"), ""}};
  for (const json& t : jx::arr(s->p(), "tracks")) if (const std::string k = jx::s(t, "kind"); k == "BUS" || k == "AUX") outs << std::pair{jx::q(t, "name"), QVariant(jx::q(t, "id"))};
  auto* out = combo(QObject::tr("Output"), "output", outs);
  auto* arm = new QCheckBox(QObject::tr("Ready to record")); arm->setObjectName("arm"); f->addRow(QString(), arm);
  auto fit = [=] {
    const QString k = kind->currentData().toString();
    for (QWidget* w : {static_cast<QWidget*>(format), static_cast<QWidget*>(input), static_cast<QWidget*>(climb), static_cast<QWidget*>(arm)}) w->setEnabled(k == "AUDIO");
    out->setEnabled(k != "FOLDER" && k != "VCA");
    name->setPlaceholderText(kind->currentText());
  };
  QObject::connect(kind, &QComboBox::currentIndexChanged, d, fit);
  fit();
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  bb->button(QDialogButtonBox::Ok)->setText(QObject::tr("Add"));
  f->addRow(bb);
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [=] {
    const std::string k = kind->currentData().toString().toStdString(), to = out->currentData().toString().toStdString();
    const QString base = name->text().trimmed().isEmpty() ? kind->currentText() : name->text().trimmed();
    const int n = count->value(), width = format->currentData().toInt();
    QSet<QString> made;
    s->ctx->doc->edit(n == 1 ? QObject::tr("Add track") : QObject::tr("Add %1 tracks").arg(n), [&](json& p) {
      for (int i = 0; i < n; ++i) {
        json t = ops::newTrack(k.c_str(), n == 1 ? base : base + ' ' + QString::number(i + 1), int(jx::arr(p, "tracks").size()));
        if (k == "AUDIO") {
          t["channels"] = width;
          if (input->value()) t["input"] = {{"kind", "AUDIO_HW"}, {"hw", {{"start", input->value() - 1 + (climb->isChecked() ? i * width : 0)}, {"count", width}}}};
          else t["input"] = {{"kind", "NONE"}};
          if (arm->isChecked()) t["recArm"] = true;
        }
        if (k == "INSTRUMENT") { t["fx"]["slots"].push_back({{"id", newId("fx")}, {"pluginId", "sonora.piano"}, {"name", "Piano"}, {"position", "INPUT"}, {"enabled", true}}); ui::startPreset(t["fx"]["slots"][0]); }
        if (!to.empty() && out->isEnabled()) t["output"] = {{"kind", "TRACK"}, {"targetTrackId", to}};
        made.insert(jx::q(t, "id"));
        ops::insertTrack(p, std::move(t), "");
      }
    });
    s->ctx->select(made, {});
    d->accept();
  });
  name->setFocus();
  return d;
}
}  // namespace tram::shell

namespace tram::shell {
QDialog* createVersions(Session* session, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Restore version"));
  d->resize(460, 320);
  auto* v = new QVBoxLayout(d);
  auto* list = new QListWidget;
  list->setObjectName("versions");
  list->setAccessibleName(QObject::tr("Versions"));
  for (const auto& x : session->versions()) { auto* i = new QListWidgetItem(x.name + "     " + QLocale().toString(x.saved, "d MMM yyyy  HH:mm:ss"), list); i->setData(Qt::UserRole, x.file); }
  auto* note = new QLabel(list->count() ? QObject::tr("The version replaces what is on screen. You can undo it, and the session file does not change until you save.") : QObject::tr("This session has no versions yet. Save one with File > Save new version."));
  note->setWordWrap(true);
  v->addWidget(note);
  v->addWidget(list, 1);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto* go = bb->addButton(QObject::tr("Restore"), QDialogButtonBox::AcceptRole);
  go->setEnabled(false);
  v->addWidget(bb);
  QObject::connect(list, &QListWidget::itemSelectionChanged, d, [=] { go->setEnabled(list->currentItem()); });
  QObject::connect(list, &QListWidget::itemDoubleClicked, bb, &QDialogButtonBox::accepted);
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [=] {
    if (!list->currentItem()) return;
    QString e;
    if (session->restoreVersion(list->currentItem()->data(Qt::UserRole).toString(), &e)) d->accept();
    else QMessageBox::warning(d, d->windowTitle(), e);
  });
  return d;
}

QDialog* createMetronome(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Metronome"));
  auto* f = new QFormLayout(d);
  auto* settle = new QTimer(d);  // a spin box never says that turning it is over
  settle->setSingleShot(true);
  settle->setInterval(500);
  QObject::connect(settle, &QTimer::timeout, d, [s] { s->ctx->doc->endMerge("click."); });
  auto put = [=](const char* key, const json& v) { s->ctx->doc->edit(QObject::tr("Metronome settings"), [&](json& p) { json& t = jx::obj(p, "transport"); if (v.is_null()) t.erase(key); else t[key] = v; }, QStringLiteral("click.") + key); settle->start(); };
  const json now = jx::at(s->p(), "transport");
  auto follow = [=](QObject* o, std::function<void(const json&)> f) { QObject::connect(s->ctx->doc, &Doc::changed, o, [=] { const QSignalBlocker b(o); f(jx::at(s->p(), "transport")); }); };
  auto level = [&](const QString& n, const char* key, double def) {
    auto* b = new QDoubleSpinBox;
    b->setObjectName(key); b->setRange(-60, 6); b->setDecimals(1); b->setSuffix(QObject::tr(" dB")); b->setKeyboardTracking(false);
    auto show = [=](const json& t) { const double x = 20 * std::log10(std::max(1e-3, jx::d(t, key, def))); if (std::abs(x - b->value()) > .05) b->setValue(x); };
    show(now);
    follow(b, show);
    QObject::connect(b, &QDoubleSpinBox::valueChanged, d, [=](double x) { put(key, x <= -60 ? 0.0 : std::pow(10, x / 20)); });
    f->addRow(n, b);
  };
  auto sound = [&](const QString& n, const char* key) {
    auto* w = new QWidget; auto* h = new QHBoxLayout(w); h->setContentsMargins(0, 0, 0, 0);
    auto* pick = new QPushButton; auto* std_ = new QPushButton(QObject::tr("Default"));
    auto show = [=](const QString& file) { pick->setText(file.isEmpty() ? QObject::tr("Built-in sound") : QFileInfo(file).fileName()); pick->setToolTip(file); std_->setEnabled(!file.isEmpty()); };
    show(jx::q(now, key));
    follow(w, [=](const json& t) { show(jx::q(t, key)); });
    pick->setAccessibleName(n);
    for (auto* b : {pick, std_}) b->setAutoDefault(false);
    QObject::connect(pick, &QPushButton::clicked, d, [=] { const QString file = QFileDialog::getOpenFileName(d, n, {}, QObject::tr("Audio (*.wav *.flac *.aif *.aiff *.mp3 *.ogg)")); if (!file.isEmpty()) { put(key, file.toStdString()); show(file); } });
    QObject::connect(std_, &QPushButton::clicked, d, [=] { put(key, nullptr); show({}); });
    h->addWidget(pick, 1); h->addWidget(std_);
    f->addRow(n, w);
  };
  level(QObject::tr("Beat level"), "clickGain", .5);
  sound(QObject::tr("Beat sound"), "clickSample");
  level(QObject::tr("Accent level"), "clickAccentGain", 1);
  sound(QObject::tr("Accent sound"), "clickAccentSample");
  auto* play = new QCheckBox(QObject::tr("Click while playing, not only while recording"));
  play->setObjectName("clickInPlayback");
  play->setChecked(!jx::b(now, "clickDuringRecordOnly"));
  QObject::connect(play, &QCheckBox::toggled, d, [=](bool on) { put("clickDuringRecordOnly", !on); });
  follow(play, [=](const json& t) { play->setChecked(!jx::b(t, "clickDuringRecordOnly")); });
  f->addRow(QString(), play);
  auto* bars = new QSpinBox;
  bars->setObjectName("countInBars"); bars->setRange(0, 8); bars->setSpecialValueText(QObject::tr("Off")); bars->setValue(jx::i(now, "countInBars"));
  QObject::connect(bars, &QSpinBox::valueChanged, d, [=](int n) { put("countInBars", n); });
  follow(bars, [=](const json& t) { bars->setValue(jx::i(t, "countInBars")); });
  f->addRow(QObject::tr("Count-in bars"), bars);
  auto* only = new QCheckBox(QObject::tr("Click only during the count-in"));
  only->setObjectName("clickCountInOnly");
  only->setChecked(jx::b(now, "clickCountInOnly"));
  play->setEnabled(!only->isChecked());
  QObject::connect(only, &QCheckBox::toggled, d, [=](bool on) { put("clickCountInOnly", on); });
  follow(only, [=](const json& t) { only->setChecked(jx::b(t, "clickCountInOnly")); play->setEnabled(!only->isChecked()); });
  f->addRow(QString(), only);
  auto* print = new QPushButton(QObject::tr("Render to a track"));
  print->setObjectName("renderClick"); print->setAutoDefault(false);
  print->setToolTip(QObject::tr("The click as audio: over the loop when it is on, else over the whole song"));
  QObject::connect(print, &QPushButton::clicked, d, [s] { s->renderClick(); });
  f->addRow(QString(), print);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Close);
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  f->addRow(bb);
  return d;
}
}  // namespace tram::shell

namespace tram::shell {
QDialog* createStripSilence(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Strip silence"));
  auto* f = new QFormLayout(d);
  auto num = [&](const QString& n, const char* obj, double lo, double hi, double v, const QString& unit) { auto* b = new QDoubleSpinBox; b->setObjectName(obj); b->setRange(lo, hi); b->setDecimals(unit == " dB" ? 1 : 0); b->setValue(v); b->setSuffix(unit); f->addRow(n, b); return b; };
  auto* level = num(QObject::tr("Silence is below"), "level", -90, 0, -40, " dB");
  auto* gap = num(QObject::tr("Shortest silence"), "gap", 5, 10000, 200, " ms");
  auto* before = num(QObject::tr("Keep before"), "before", 0, 2000, 10, " ms");
  auto* after = num(QObject::tr("Keep after"), "after", 0, 5000, 60, " ms");
  auto* fade = num(QObject::tr("Fades"), "fade", 0, 1000, 5, " ms");
  auto* info = new QLabel;
  info->setObjectName("info");
  f->addRow(info);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto* go = bb->addButton(QObject::tr("Strip"), QDialogButtonBox::AcceptRole);
  f->addRow(bb);
  auto parts = [=](bool* waiting) {
    std::vector<std::pair<std::string, std::vector<std::pair<double, double>>>> l;
    for (const QString& id : s->ctx->clips) {
      const json* c = ops::findClip(s->p(), id.toStdString());
      if (!c || ops::isMidi(*c) || ops::isPart(*c) || jx::b(*c, "locked")) continue;
      const auto x = s->loudParts(*c, level->value(), gap->value() / 1000, before->value() / 1000, after->value() / 1000);
      if (!x) *waiting = true; else l.push_back({id.toStdString(), *x});
    }
    return l;
  };
  auto preview = [=] {
    bool waiting = false;
    const auto l = parts(&waiting);
    size_t n = 0, mute = 0;
    for (const auto& [id, x] : l) { n += x.size(); mute += x.empty(); }
    go->setEnabled(!waiting && !l.empty());
    info->setText(waiting ? QObject::tr("The waveform is still being analysed") : l.empty() ? QObject::tr("Select one or more audio events") : mute ? QObject::tr("Events: %1 now, %2 after. All silence, to be removed: %3.").arg(l.size()).arg(n).arg(mute) : QObject::tr("Events: %1 now, %2 after.").arg(l.size()).arg(n));
  };
  for (auto* b : {level, gap, before, after}) QObject::connect(b, &QDoubleSpinBox::valueChanged, d, preview);
  QObject::connect(s->ctx, &AppContext::selectionChanged, d, preview);
  QObject::connect(&s->peaks, &arrange::PeakCache::ready, d, preview);
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  QObject::connect(bb, &QDialogButtonBox::accepted, d, [=] {
    bool waiting = false;
    const auto l = parts(&waiting);
    if (waiting || l.empty()) return;
    QSet<QString> made;
    s->ctx->doc->edit(QObject::tr("Strip silence"), [&](json& p) { const TimeMap m(p); for (const auto& [id, x] : l) made += ops::keepParts(p, id, x, fade->value() / 1000, m); });
    s->ctx->select(s->ctx->tracks, made);
    d->accept();
  });
  preview();
  return d;
}
}  // namespace tram::shell

namespace tram::shell {
QDialog* createMarkers(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Markers"));
  d->resize(420, 320);
  auto* v = new QVBoxLayout(d);
  auto* t = new QTableWidget(0, 4);
  t->setObjectName("markers");
  t->setAccessibleName(d->windowTitle());
  t->setHorizontalHeaderLabels({QObject::tr("No."), QObject::tr("Name"), QObject::tr("Position"), QObject::tr("Stop here")});
  t->verticalHeader()->hide();
  t->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  t->setSelectionBehavior(QAbstractItemView::SelectRows);
  v->addWidget(t);
  auto* note = new QLabel(QObject::tr("Double-click a number or a position to go there."));
  note->setObjectName("dim");
  v->addWidget(note);
  auto fill = [=] {
    const QSignalBlocker b(t);
    std::vector<std::pair<double, const json*>> l;
    for (const json& k : jx::arr(s->p(), "markers")) l.push_back({jx::s(k, "timeBase", "TIME") == "BEATS" ? jx::d(k, "position") : s->tm().qn(jx::d(k, "position")), &k});
    std::stable_sort(l.begin(), l.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    t->setRowCount(int(l.size()));
    for (int i = 0; i < int(l.size()); ++i) {
      const json& k = *l[size_t(i)].second;
      const QString text[4] = {QString::number(i + 1), jx::q(k, "name"), s->tm().bars(l[size_t(i)].first), {}};
      for (int c = 0; c < 4; ++c) {
        auto* x = t->item(i, c);
        if (!x) t->setItem(i, c, x = new QTableWidgetItem);
        x->setText(text[c]);
        x->setData(Qt::UserRole, jx::q(k, "id"));
        x->setData(Qt::UserRole + 1, l[size_t(i)].first);
        x->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (c == 1 ? Qt::ItemIsEditable : c == 3 ? Qt::ItemIsUserCheckable : Qt::NoItemFlags));
        if (c == 3) x->setCheckState(jx::b(k, "stop") ? Qt::Checked : Qt::Unchecked);
      }
    }
  };
  QObject::connect(s->ctx->doc, &Doc::changed, d, fill);
  QObject::connect(t, &QTableWidget::cellDoubleClicked, d, [=](int r, int c) { if (c == 0 || c == 2) s->setCursor(t->item(r, 0)->data(Qt::UserRole + 1).toDouble()); });
  QObject::connect(t, &QTableWidget::itemChanged, d, [=](QTableWidgetItem* x) {
    const std::string id = x->data(Qt::UserRole).toString().toStdString(), name = x->text().trimmed().toStdString();
    const int c = x->column();
    const bool on = x->checkState() == Qt::Checked;
    if (c == 1 && name.empty()) { fill(); return; }
    s->ctx->doc->edit(c == 1 ? QObject::tr("Rename marker") : QObject::tr("Stop at marker"), [&](json& p) {
      for (json& k : jx::arr(p, "markers")) if (jx::s(k, "id") == id) { if (c == 1) k["name"] = name; else if (on) k["stop"] = true; else k.erase("stop"); }
    });
  });
  fill();
  return d;
}

// What every insert and instrument costs, with a box to turn it off.
QDialog* createPerformance(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Performance"));
  d->resize(460, 380);
  auto* v = new QVBoxLayout(d);
  auto* sum = new QLabel;
  v->addWidget(sum);
  auto* t = new QTableWidget(0, 3);
  t->setObjectName("loads");
  t->setAccessibleName(d->windowTitle());
  t->setHorizontalHeaderLabels({QObject::tr("Insert or instrument"), QObject::tr("Track"), QObject::tr("Load")});
  t->verticalHeader()->hide();
  t->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  t->setSelectionBehavior(QAbstractItemView::SelectRows);
  t->setEditTriggers(QAbstractItemView::NoEditTriggers);
  v->addWidget(t);
  auto* note = new QLabel(QObject::tr("Untick one to turn it off; double-click its name to open it. The load is the share of the time there is for each block of sound."));
  note->setObjectName("dim");
  note->setWordWrap(true);
  v->addWidget(note);
  auto read = [=] {
    const QSignalBlocker b(t);
    const json r = s->ctx->engine->command({{"op", "fxLoad"}, {"enabled", true}});
    const json& loads = jx::at(r, "loads");
    struct Line { double load; QString track, id, name; bool on; };
    std::vector<Line> l;
    auto add = [&](const json& k, const QString& tid) {
      for (const json& x : jx::arr(jx::at(k, "fx"), "slots")) {
        const bool on = !jx::b(x, "bypass");
        const std::string id = jx::s(x, "id");
        l.push_back({on ? jx::d(loads, id.c_str()) : 0, tid, QString::fromStdString(id), jx::q(x, "name").isEmpty() ? jx::q(x, "pluginId") : jx::q(x, "name"), on});
      }
    };
    for (const json& k : jx::arr(s->p(), "tracks")) add(k, jx::q(k, "id"));
    add(jx::at(s->p(), "master"), "master");
    const json& st = jx::at(s->last, "state");
    sum->setText(QObject::tr("All sound: %1 %    Disk: %2 %    Dropouts: %3").arg(jx::d(st, "cpuLoad") * 100, 0, 'f', 1).arg(jx::d(st, "diskLoad") * 100, 0, 'f', 1).arg(jx::i(st, "xruns")));
    t->setRowCount(int(l.size()));  // in the order of the tracks: rows that swap places cannot be clicked
    for (int i = 0; i < int(l.size()); ++i) {
      const Line& k = l[size_t(i)];
      const json* own = k.track == "master" ? &jx::at(s->p(), "master") : Doc::track(s->p(), k.track.toStdString());
      const QString text[3] = {k.name, own ? jx::q(*own, "name") : QString(), QString::number(k.load * 100, 'f', 1) + " %"};
      for (int c = 0; c < 3; ++c) {
        auto* x = t->item(i, c);
        if (!x) t->setItem(i, c, x = new QTableWidgetItem);
        x->setText(text[c]);
        x->setData(Qt::UserRole, k.id);
        x->setData(Qt::UserRole + 1, k.track);
        x->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (c ? Qt::NoItemFlags : Qt::ItemIsUserCheckable));
      }
      t->item(i, 0)->setCheckState(k.on ? Qt::Checked : Qt::Unchecked);
    }
  };
  QObject::connect(t, &QTableWidget::itemChanged, d, [=](QTableWidgetItem* x) {
    if (x->column()) return;
    const std::string id = x->data(Qt::UserRole).toString().toStdString(), track = x->data(Qt::UserRole + 1).toString().toStdString();
    const bool on = x->checkState() == Qt::Checked;
    s->ctx->doc->edit(on ? QObject::tr("Turn insert on") : QObject::tr("Turn insert off"), [&](json& p) {
      json* k = track == "master" ? &p["master"] : Doc::track(p, track);
      if (k) for (json& f : jx::arr(jx::obj(*k, "fx"), "slots")) if (jx::s(f, "id") == id) f["bypass"] = !on;
    });
  });
  QObject::connect(t, &QTableWidget::cellDoubleClicked, d, [=](int r, int) { emit s->ctx->openPlugin(t->item(r, 0)->data(Qt::UserRole + 1).toString(), t->item(r, 0)->data(Qt::UserRole).toString()); });
  auto* tick = new QTimer(d);
  QObject::connect(tick, &QTimer::timeout, d, read);
  QObject::connect(s->ctx->doc, &Doc::changed, d, read);
  QObject::connect(d, &QDialog::finished, s, [s] { s->ctx->engine->command({{"op", "fxLoad"}, {"enabled", false}}); });
  tick->start(500);
  read();
  return d;
}

namespace {
struct Sweep : QObject {  // the boxes that the mouse is dragged over take the state of the first
  QListWidget* list; Doc* doc; bool on = false; int last = 0; Qt::CheckState to = Qt::Checked;
  Sweep(QListWidget* l, Doc* d) : QObject(l), list(l), doc(d) { l->viewport()->installEventFilter(this); }
  bool eventFilter(QObject*, QEvent* e) override {
    if (e->type() != QEvent::MouseButtonPress && e->type() != QEvent::MouseButtonDblClick && e->type() != QEvent::MouseMove && e->type() != QEvent::MouseButtonRelease) return false;
    auto* m = static_cast<QMouseEvent*>(e);
    QListWidgetItem* it = list->itemAt(QPoint(4, int(m->position().y())));
    if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) {
      if (m->button() != Qt::LeftButton || !it || m->position().x() > list->visualItemRect(it).left() + list->style()->pixelMetric(QStyle::PM_IndicatorWidth) + 6) return false;
      to = it->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked;
      last = list->row(it);
      doc->endMerge();
      on = true;
      list->setFocus();
      list->setCurrentItem(it);
      it->setCheckState(to);
      return true;
    }
    if (!on) return false;
    if (e->type() == QEvent::MouseButtonRelease) { on = false; doc->endMerge(); return true; }
    if (!it) return true;
    const int now = list->row(it), from = std::min(last, now), end = std::max(last, now);  // a quick hand skips some
    last = now;
    for (int i = from; i <= end; ++i) if (QListWidgetItem* x = list->item(i); x && !x->isHidden() && x->checkState() != to) x->setCheckState(to);
    return true;
  }
};
}  // namespace
QDialog* createTrackList(ArrangeState* s, QWidget* parent) {
  auto* d = new QDialog(parent);
  d->setWindowTitle(QObject::tr("Track list"));
  d->resize(300, 420);
  auto* v = new QVBoxLayout(d);
  auto* note = new QLabel(QObject::tr("Unticked tracks are hidden in the arrangement. They still play, and keep their channel in the console."));
  note->setWordWrap(true);
  v->addWidget(note);
  auto* find = new QLineEdit;
  find->setObjectName("filter");
  find->setPlaceholderText(QObject::tr("Filter by name: drums, bass"));
  find->setAccessibleName(QObject::tr("Filter by name"));
  find->setToolTip(QObject::tr("While this window is open, the arrangement shows only the tracks with one of these words in their name"));
  find->setClearButtonEnabled(true);
  v->addWidget(find);
  auto* list = new QListWidget;
  list->setObjectName("tracks");
  list->setAccessibleName(d->windowTitle());
  v->addWidget(list, 1);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Close);
  auto* all = bb->addButton(QObject::tr("Show all"), QDialogButtonBox::ActionRole);
  auto* only = bb->addButton(QObject::tr("Show"), QDialogButtonBox::ActionRole);
  only->setObjectName("show");
  auto* sm = new QMenu(only);
  for (const char* id : {"track.showSelected", "track.showAtCursor", "track.showInLoop", "track.showSoloed", "track.hideEmpty", "track.hideDisabled"})
    QObject::connect(sm->addAction(s->ctx->commands.value(id).title), &QAction::triggered, d, [s, id] { s->ctx->run(id); });
  only->setMenu(sm);
  v->addWidget(bb);
  auto fill = [=] {
    const QSignalBlocker b(list);
    const json& tracks = jx::arr(s->p(), "tracks");
    while (list->count() > int(tracks.size())) delete list->takeItem(list->count() - 1);
    while (list->count() < int(tracks.size())) new QListWidgetItem(list);
    QHash<QString, int> depth;
    bool any = false;
    const ops::Ids show = s->filtered();
    for (int i = 0; i < list->count(); ++i) {  // items are kept, so the list neither scrolls nor loses its place
      const json& t = tracks[size_t(i)];
      const QString id = jx::q(t, "id"), up = jx::q(t, "parentId");
      depth[id] = up.isEmpty() ? 0 : depth.value(up) + 1;
      auto* it = list->item(i);
      it->setText(QString(depth[id] * 4, ' ') + jx::q(t, "name"));
      it->setData(Qt::UserRole, id);
      it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
      it->setCheckState(jx::b(t, "hidden") ? Qt::Unchecked : Qt::Checked);
      it->setHidden(!s->trackFilter().isEmpty() && !show.contains(id));
      any |= jx::b(t, "hidden");
    }
    all->setEnabled(any);
  };
  QObject::connect(s->ctx->doc, &Doc::changed, d, fill);
  auto* sweep = new Sweep(list, s->ctx->doc);
  QObject::connect(list, &QListWidget::itemChanged, d, [=](QListWidgetItem* i) {
    const std::string id = i->data(Qt::UserRole).toString().toStdString();
    const bool hide = i->checkState() == Qt::Unchecked;
    s->ctx->doc->edit(hide ? QObject::tr("Hide track") : QObject::tr("Show track"), [&](json& p) { if (json* t = Doc::track(p, id)) (*t)["hidden"] = hide; }, sweep->on ? "sweep" : "");
  });
  QObject::connect(s, &ArrangeState::filterChanged, d, fill);
  QObject::connect(s, &ArrangeState::filterChanged, find, [s, find] { if (s->trackFilter().isEmpty() && !find->text().trimmed().isEmpty()) find->clear(); });
  QObject::connect(find, &QLineEdit::textChanged, d, [s](const QString& t) { s->setTrackFilter(t); });
  QObject::connect(d, &QDialog::finished, s, [s] { s->setTrackFilter({}); });
  QObject::connect(all, &QPushButton::clicked, d, [s] { s->ctx->run("track.showAll"); });
  QObject::connect(bb, &QDialogButtonBox::rejected, d, &QDialog::reject);
  fill();
  return d;
}
}  // namespace tram::shell
