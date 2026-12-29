// Editor panel: view tabs, tools and note commands around the five event views.
#include "editors.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QStackedWidget>
#include <QVBoxLayout>
#include "pattern.h"
#include "session.h"
#include "ui/arrange/ops.h"
#include "ui/arrange/timemap.h"

namespace tram::ed {
namespace {
using namespace tram::ui;
enum Tab { Notes, Drums, Steps, Staff, Audio };

class Panel : public QWidget {
 public:
  Panel(AppContext* c, QWidget* parent) : QWidget(parent), ctx_(c), s_(c), keys_(c, {"editor.", "note.", "audio."}) {
    setObjectName("editorPanel");
    setStyleSheet(ui::styleSheet());
    QPalette own = palette(); own.setColor(QPalette::Window, theme::panel); setPalette(own);  // shown when it has a window of its own
    commands();
    auto* v = new QVBoxLayout(this); v->setContentsMargins(0, 0, 0, 0); v->setSpacing(0);
    auto* bar = new QHBoxLayout; bar->setContentsMargins(theme::pad, 3, theme::pad, 3); bar->setSpacing(3);
    struct T { const char* id; Ico i; const char* text; };
    for (const T& t : {T{"editor.view.notes", Ico::Notes, "Notes"}, {"editor.view.drums", Ico::Drum, "Drums"}, {"editor.view.pattern", Ico::Steps, "Pattern"}, {"editor.view.score", Ico::Score, "Score"}, {"editor.view.audio", Ico::Wave, "Audio"}})
      tabs_.push_back(cmdButton(c, t.id, int(t.i), t.text, this, true));
    for (auto* w : tabs_) bar->addWidget(w);
    bar->addSpacing(14);
    for (const T& t : {T{"editor.tool.select", Ico::Cursor, ""}, {"editor.tool.draw", Ico::Pencil, ""}, {"editor.tool.erase", Ico::Eraser, ""}, {"editor.tool.split", Ico::Knife, ""}, {"editor.tool.mute", Ico::Speaker, ""}, {"editor.tool.line", Ico::Line, ""}})
      tools_.push_back(cmdButton(c, t.id, int(t.i), t.text, this, true));
    for (auto* w : tools_) bar->addWidget(w);
    bar->addSpacing(14);
    bar->addWidget(new QLabel(QObject::tr("Scale"), this));
    root_ = new QComboBox(this); root_->setObjectName("scaleRoot"); root_->setAccessibleName(QObject::tr("Scale root"));
    for (const char* n : {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}) root_->addItem(n);
    scale_ = new QComboBox(this); scale_->setObjectName("scaleName"); scale_->setAccessibleName(QObject::tr("Scale"));
    scale_->addItem(QObject::tr("off")); for (const auto& x : scales()) scale_->addItem(tl(x.name));
    bar->addWidget(root_); bar->addWidget(scale_);
    for (auto* b : {root_, scale_}) connect(b, &QComboBox::activated, this, [this] { setScale(); });
    stepBtn_ = cmdButton(c, "editor.step", int(Ico::Step), "Step", this, true); bar->addWidget(stepBtn_);
    stepBar_ = new QWidget(this); stepBar_->setObjectName("stepBar");
    auto* sb = new QHBoxLayout(stepBar_); sb->setContentsMargins(0, 0, 0, 0); sb->setSpacing(3);
    stepLen_ = new QComboBox(stepBar_); stepLen_->setObjectName("stepLength"); stepLen_->setAccessibleName(QObject::tr("Step length")); stepLen_->setToolTip(QObject::tr("Length of a step"));
    for (const auto& [n, qn] : {std::pair{"Grid", 0.0}, {"1/1", 4.0}, {"1/2", 2.0}, {"1/4", 1.0}, {"1/8", .5}, {"1/8T", 1 / 3.0}, {"1/16", .25}, {"1/16T", 1 / 6.0}, {"1/32", .125}}) stepLen_->addItem(tl(n), qn);
    connect(stepLen_, &QComboBox::activated, this, [this] { s_.noteLen = stepLen_->currentData().toDouble(); refresh(); });
    sb->addWidget(stepLen_);
    sb->addWidget(cmdButton(c, "editor.step.back", int(Ico::Undo), "Back", this));
    sb->addWidget(cmdButton(c, "editor.step.rest", int(Ico::Line), "Rest", this));
    bar->addWidget(stepBar_);
    bar->addWidget(cmdButton(c, "note.quantize", int(Ico::Magnet), "Quantize", this));
    pdf_ = cmdButton(c, "editor.score.pdf", -1, "PDF...", this); bar->addWidget(pdf_);
    bar->addStretch(1);
    info_ = new QLabel(this); info_->setObjectName("editorInfo"); bar->addWidget(info_);
    v->addLayout(bar);
    v->addWidget(noteBar());
    stack_ = new QStackedWidget(this); v->addWidget(stack_, 1);
    views_ = {createNoteView(&s_, false, stack_), createNoteView(&s_, true, stack_), createPatternView(&s_, stack_), createScoreView(&s_, stack_), createAudioView(&s_, stack_)};
    for (auto* w : views_) stack_->addWidget(w);
    s_.changed = [this] { refresh(); };
    s_.activate = [this](const std::string& id) { s_.clip = id; s_.sel.clear(); s_.held.clear(); steps_.clear(); refresh(); };
    connect(c, &AppContext::openEditor, this, [this](const QString& id) { open(s(id)); });
    connect(c->doc, &Doc::changed, this, [this] { sync(); });
    connect(c->engine, &EngineBridge::polled, this, [this](const json& state) {
      if (s_.step && isVisible()) for (const json& e : ja(state, "events")) if (js(e, "type") == "MidiActivity") stepNote(jv(e, "status", 0), jv(e, "d1", 0), jv(e, "d2", 0));
      const double q = ctx_->secToQn(ctx_->engine->positionSeconds());
      if (q == s_.playQn || !isVisible()) return;
      s_.playQn = q; view()->playhead();
    });
    show(Notes);
  }

 protected:
  bool event(QEvent* e) override {
    if (keys_.handle(e)) return true;
    return QWidget::event(e);
  }

 private:
  struct Step { double at, after; std::vector<std::string> notes; };  // what was entered, for Back and undo
  std::vector<Step> steps_;
  std::set<std::string> noteIds() const { std::set<std::string> l; if (const json* m = s_.source()) for (const json& n : ja(*m, "notes")) l.insert(js(n, "id")); return l; }
  static bool gone(const Step& x, const std::set<std::string>& have) { return !x.notes.empty() && std::none_of(x.notes.begin(), x.notes.end(), [&](const std::string& id) { return have.count(id); }); }
  void trimSteps() { const auto have = noteIds(); steps_.erase(std::find_if(steps_.begin(), steps_.end(), [&](const Step& x) { return gone(x, have); }), steps_.end()); }
  void stepOn() { s_.stepQn += s_.entryLen(); if (!steps_.empty()) steps_.back().after = s_.stepQn; refresh(); }
  void stepRest() { trimSteps(); steps_.push_back({s_.stepQn, s_.stepQn, {}}); stepOn(); }
  void stepBack() {  // takes back the last step with its notes; anywhere else it only moves
    trimSteps();
    s_.held.clear();
    if (!steps_.empty() && std::abs(steps_.back().after - s_.stepQn) < 1e-9) {
      const Step x = steps_.back();
      steps_.pop_back();
      s_.stepQn = x.at;
      if (!x.notes.empty()) s_.edit("Take back step", [&](json& m) { json& n = arr(m, "notes"); n.erase(std::remove_if(n.begin(), n.end(), [&](const json& k) { return std::find(x.notes.begin(), x.notes.end(), js(k, "id")) != x.notes.end(); }), n.end()); });
    } else if (const json* c = s_.clipJson()) s_.stepQn = std::max(clipStartQn(ctx_, *c), s_.stepQn - s_.entryLen());
    refresh();
  }
  void followHistory() {  // undo and redo take the cursor with them, unless it was put somewhere else meanwhile
    if (steps_.empty() || !ctx_->doc->historic() || (ctx_->doc->historicStep() != "Step input" && ctx_->doc->historicStep() != "Take back step")) return;
    if (std::none_of(steps_.begin(), steps_.end(), [&](const Step& x) { return std::abs(x.at - s_.stepQn) < 1e-9 || std::abs(x.after - s_.stepQn) < 1e-9; })) return;
    s_.held.clear();
    const auto have = noteIds();
    const auto it = std::find_if(steps_.begin(), steps_.end(), [&](const Step& x) { return gone(x, have); });
    s_.stepQn = it == steps_.end() ? steps_.back().after : it->at;
  }
  void hideEvent(QHideEvent* e) override { s_.held.clear(); QWidget::hideEvent(e); }  // keys let go while hidden are not heard
  // Notes of a chord share the step; it moves on when the last key goes up.
  void stepNote(int status, int pitch, int vel) {
    const bool on = (status & 0xF0) == 0x90 && vel > 0;
    if (!on) {
      if (((status & 0xF0) != 0x80 && (status & 0xF0) != 0x90) || !s_.held.erase(pitch) || !s_.held.empty()) return;
      stepOn();
      return;
    }
    const json* c = s_.clipJson();
    if (!c || !s_.source()) return;
    const double at = std::max(clipStartQn(ctx_, *c), s_.stepQn) - s_.origin(), len = s_.entryLen(), start = at - s_.turnAt(at);
    const std::string id = newId("nt");
    if (s_.held.empty()) { trimSteps(); steps_.push_back({s_.stepQn, s_.stepQn, {}}); }
    s_.held.insert(pitch);
    steps_.back().notes.push_back(id);
    ctx_->doc->edit("Step input", [&](json& p) {
      json* m = midiOf(p, s_.clip);
      if (!m) return;
      json n = {{"id", id}, {"pitch", pitch}, {"velocity", vel}, {"startQn", start}, {"lengthQn", len}};
      if (const json* k = Doc::clip(p, s_.clip)) if (const json* t = ops::activeTake(*k)) ops::asPlayed(*t, n);
      arr(*m, "notes").push_back(std::move(n));
      s_.growTo(p, s_.origin() + at + len);
    });
  }
  View* view() const { return views_[size_t(stack_->currentIndex())]; }
  void show(int t) { stack_->setCurrentIndex(t); if (!s_.clip.empty()) view()->opened(); refresh(); }
  void open(const std::string& id) {
    const json* c = findClip(s_.p(), id);
    if (!c) return;
    s_.clip = id; s_.sel.clear(); s_.parts = {id};
    for (const auto& x : ctx_->clips) if (s(x) != id && midiOf(s_.p(), s(x))) s_.parts.push_back(s(x));
    const json* m = s_.source();
    int t = Audio;
    if (m) {
      t = Notes;
      if (hasPattern(*m)) t = Steps;
      else { const json* tr = s_.track(); if (!js(*tr, "drumMapId").empty()) t = Drums; for (const auto& f : ja(jo(*tr, "fx"), "slots")) if (js(f, "pluginId") == "sonora.drums") t = Drums; }
      if (t == Notes && stack_->currentIndex() == Staff) t = Staff;
    }
    s_.stepQn = clipStartQn(ctx_, *c); s_.held.clear(); steps_.clear();
    show(t);
  }
  void sync() {
    if (!s_.clip.empty() && !findClip(s_.p(), s_.clip)) { s_.clip.clear(); s_.sel.clear(); }
    std::erase_if(s_.parts, [this](const std::string& id) { return !findClip(s_.p(), id); });
    if (const json* m = s_.source()) {  // undo may have removed selected notes
      Sel have; const json& n = ja(*m, "notes");
      for (size_t i = 0; i < n.size(); ++i) have.insert(noteId(n[i], i));
      std::erase_if(s_.sel, [&](const std::string& id) { return !have.count(id); });
    } else s_.sel.clear();
    followHistory();
    refresh();
  }
  // Values of the selected notes as fields. With nothing selected, length and velocity are those of the notes to be drawn.
  // Start, end and pitch show the first note and move the others along; length, velocity and mute are given to all.
  struct Picked { double start = 1e18, end = 0, len = 0; int pitch = 60, vel = 100; bool mute = false; int n = 0; };
  Picked picked() const {
    Picked r;
    if (const json* m = s_.source()) {
      const json& n = ja(*m, "notes");
      for (size_t i = 0; i < n.size(); ++i) {
        if (!s_.sel.count(noteId(n[i], i))) continue;
        ++r.n;
        const double a = jv(n[i], "startQn", 0.0), l = jv(n[i], "lengthQn", .25);
        if (a >= r.start) continue;
        r.start = a; r.len = l; r.end = a + l; r.pitch = jv(n[i], "pitch", 60); r.vel = jv(n[i], "velocity", 100); r.mute = jv(n[i], "muted", false);
      }
    }
    return r;
  }
  void editPicked(const char* name, const std::function<void(json&)>& fn) {
    const QString key = QString("note.field.") + name;
    s_.edit(name, [&](json& m) { json& n = arr(m, "notes"); for (size_t i = 0; i < n.size(); ++i) if (s_.sel.count(noteId(n[i], i))) fn(n[i]); }, key);
    settle_.start();  // a spin box never says that turning it is over
  }
  QWidget* noteBar() {
    noteBar_ = new QWidget(this); noteBar_->setObjectName("noteBar");
    auto* h = new QHBoxLayout(noteBar_); h->setContentsMargins(theme::pad, 0, theme::pad, 3); h->setSpacing(4);
    settle_.setSingleShot(true); settle_.setInterval(500);
    connect(&settle_, &QTimer::timeout, this, [this] { ctx_->doc->endMerge("note.field."); });
    which_ = new QLabel(noteBar_); which_->setMinimumWidth(78); h->addWidget(which_);
    auto add = [&](QWidget* w, const char* id, const char* text, int width) { w->setObjectName(id); w->setAccessibleName(tl(text)); w->setFixedWidth(width); w->setFocusPolicy(Qt::ClickFocus); h->addWidget(new QLabel(tl(text), noteBar_)); h->addWidget(w); };
    auto place = [&](QLineEdit*& e, const char* id, const char* text, bool end) {
      e = new QLineEdit(noteBar_); add(e, id, text, 88);
      connect(e, &QLineEdit::editingFinished, this, [this, e, end] {
        const Picked k = picked();
        if (!e->isModified() || !k.n) return;
        e->setModified(false);
        bool ok; const double q = TimeMap(s_.p()).parse(e->text(), &ok) - s_.origin(), d = q - k.start;
        if (ok && end && q > k.start + 1e-3) editPicked("Note end", [&](json& n) { n["lengthQn"] = std::max(1e-3, jv(n, "lengthQn", .25) + q - k.end); });
        else if (ok && !end && q >= 0) editPicked("Note start", [&](json& n) { n["startQn"] = jv(n, "startQn", 0.0) + d; });
        ctx_->doc->endMerge();
        refresh();  // also puts back what could not be read
      });
    };
    place(start_, "noteStart", "Start", false);
    place(end_, "noteEnd", "End", true);
    length_ = new QDoubleSpinBox(noteBar_); length_->setRange(0, 1024); length_->setDecimals(3); length_->setSingleStep(.25); length_->setSuffix(QObject::tr(" beats")); length_->setKeyboardTracking(false); add(length_, "noteLength", "Length", 104);
    connect(length_, &QDoubleSpinBox::valueChanged, this, [this](double d) {
      if (!picked().n) { s_.noteLen = d; refresh(); return; }
      if (d > 0) editPicked("Note length", [&](json& n) { n["lengthQn"] = d; }); else refresh();
    });
    struct PitchBox : QSpinBox {  // shows C4, takes C4, c#4, Db4 or 60
      using QSpinBox::QSpinBox;
      QString textFromValue(int v) const override { return noteName(v); }
      int read(const QString& t, bool* ok) const {
        const int plain = t.trimmed().toInt(ok);
        if (*ok) return plain;
        static const QRegularExpression rx("^\\s*([A-Ga-g])([#b]?)(-?\\d+)\\s*$");
        const auto m = rx.match(t);
        *ok = m.hasMatch();
        if (!*ok) return 0;
        const int octave0 = noteName(60).mid(1).toInt(), base = QString("C D EF G A B").indexOf(m.captured(1).toUpper());
        return 60 + (m.captured(3).toInt() - octave0) * 12 + base + (m.captured(2) == "#") - (m.captured(2) == "b");
      }
      int valueFromText(const QString& t) const override { bool ok; const int v = read(t, &ok); return ok ? v : value(); }
      QValidator::State validate(QString& t, int&) const override { bool ok; const int v = read(t, &ok); return ok && v >= 0 && v <= 127 ? QValidator::Acceptable : QValidator::Intermediate; }
    };
    pitch_ = new PitchBox(noteBar_); pitch_->setRange(0, 127); pitch_->setKeyboardTracking(false); add(pitch_, "notePitch", "Pitch", 62);
    connect(pitch_, &QSpinBox::valueChanged, this, [this](int v) { const Picked k = picked(); if (k.n) editPicked("Note pitch", [&](json& n) { n["pitch"] = std::clamp(jv(n, "pitch", 60) + v - k.pitch, 0, 127); }); });
    velocity_ = new QSpinBox(noteBar_); velocity_->setRange(1, 127); velocity_->setKeyboardTracking(false); add(velocity_, "noteVelocity", "Velocity", 58);
    connect(velocity_, &QSpinBox::valueChanged, this, [this](int v) { if (picked().n) editPicked("Note velocity", [&](json& n) { n["velocity"] = v; }); else s_.velocity = v; });
    mute_ = new QCheckBox(QObject::tr("Muted"), noteBar_); mute_->setObjectName("noteMuted"); mute_->setFocusPolicy(Qt::TabFocus); h->addWidget(mute_);
    connect(mute_, &QCheckBox::toggled, this, [this](bool on) { editPicked("Mute notes", [&](json& n) { n["muted"] = on; }); ctx_->doc->endMerge(); });
    h->addStretch(1);
    return noteBar_;
  }
  void showPicked() {
    noteBar_->setVisible(s_.source() && stack_->currentIndex() != Audio);
    const Picked k = picked();
    which_->setText(k.n == 0 ? QObject::tr("New notes") : k.n == 1 ? QObject::tr("1 note") : QObject::tr("%1 notes").arg(k.n));
    for (QWidget* w : std::initializer_list<QWidget*>{start_, end_, pitch_, mute_}) w->setEnabled(k.n > 0);
    const TimeMap t(s_.p());
    if (!start_->hasFocus() || !start_->isModified()) start_->setText(k.n ? t.bars(s_.origin() + k.start) : QString());
    if (!end_->hasFocus() || !end_->isModified()) end_->setText(k.n ? t.bars(s_.origin() + k.end) : QString());
    const QSignalBlocker b1(length_), b2(pitch_), b3(velocity_), b4(mute_);
    length_->setSpecialValueText(k.n ? QString() : QObject::tr("Grid"));
    length_->setValue(k.n ? k.len : s_.noteLen);
    pitch_->setValue(k.pitch);
    velocity_->setValue(k.n ? k.vel : s_.velocity);
    mute_->setChecked(k.n && k.mute);
  }
  void refresh() {
    if (s_.sel != followed_) { followed_ = s_.sel; s_.toNotes(); }
    showPicked();
    stepLen_->setCurrentIndex(stepLen_->findData(s_.noteLen));
    auto check = [](QWidget* w, bool on) { if (auto* b = qobject_cast<QAbstractButton*>(w)) b->setChecked(on); };
    for (size_t i = 0; i < tabs_.size(); ++i) check(tabs_[i], int(i) == stack_->currentIndex());
    for (size_t i = 0; i < tools_.size(); ++i) check(tools_[i], int(i) == int(s_.tool));
    check(stepBtn_, s_.step);
    pdf_->setVisible(stack_->currentIndex() == Staff);
    stepBar_->setVisible(s_.step);
    const json& sc = s_.scale();
    root_->setCurrentIndex(jv(sc, "root", 0) % 12);
    scale_->setCurrentText(jv(sc, "highlight", false) ? jq(sc, "name", "major") : QString("off"));
    QString t;
    if (const json* c = s_.clipJson()) {
      t = jq(*c, "name", "Event");
      if (const json* m = s_.source()) {
        std::vector<int> pitches; const json& n = ja(*m, "notes");
        for (size_t i = 0; i < n.size(); ++i) if (s_.sel.count(noteId(n[i], i))) pitches.push_back(jv(n[i], "pitch", 60));
        t += QString("   %1 of %2 notes").arg(s_.sel.size()).arg(n.size());
        if (const QString ch = pitches.size() > 2 ? chordName(pitches) : QString(); !ch.isEmpty()) t += "   " + ch;
      }
    }
    info_->setText(t);
    view()->sync();
  }
  void setScale() {
    const bool on = scale_->currentIndex() > 0;
    const int r = root_->currentIndex(); const std::string n = s(scale_->currentText());
    s_.edit("Scale", [&](json& m) { json& x = obj(m, "scale"); x["highlight"] = on; x["snapToScale"] = on; x["root"] = r; if (on) x["name"] = n; });
  }
  void commands() {
    auto add = [this](const char* id, const QString& title, const char* key, std::function<void()> fn) { reg(ctx_, this, id, QString(id).startsWith("note.") ? "Note" : "Editor", title, key, !QString(id).startsWith("note.") ? std::move(fn) : [this, id, fn = std::move(fn)] {
      if (isVisible()) { fn(); return; }
      for (const char* k : {"copy", "cut", "paste"}) if (id == QString("note.") + k) { ctx_->run(QString("edit.") + k); return; }
      emit ctx_->message(QObject::tr("Open the note editor first"));  // the notes would change out of sight
    }); };
    auto notes = [this, add](const char* id, const QString& title, const char* key, std::function<void(json&)> fn) { add(id, title, key, [this, title, fn] { s_.edit(title, fn); }); };
    struct V { const char *id, *t; }; int i = 0;
    for (const V& v : {V{"editor.view.notes", "Note editor"}, {"editor.view.drums", "Drum editor"}, {"editor.view.pattern", "Pattern editor"}, {"editor.view.score", "Score editor"}, {"editor.view.audio", "Audio editor"}}) { const int n = i++; add(v.id, v.t, "", [this, n] { show(n); }); }
    i = 0;
    struct K { const char *id, *t, *k; };
    for (const K& v : {K{"editor.tool.select", "Select", "1"}, {"editor.tool.draw", "Draw", "2"}, {"editor.tool.erase", "Erase", "3"}, {"editor.tool.split", "Split", "4"}, {"editor.tool.mute", "Mute", "5"}, {"editor.tool.line", "Line", "6"}}) { const auto n = Session::Tool(i++); add(v.id, v.t, v.k, [this, n] { s_.tool = n; refresh(); }); }
    add("editor.zoom.in", "Zoom in", "Ctrl+=", [this] { view()->zoom(1.25); });
    add("editor.zoom.out", "Zoom out", "Ctrl+-", [this] { view()->zoom(.8); });
    add("editor.score.pdf", "Save the score as PDF...", "", [this] {
      const json* c = s_.clipJson();
      if (!c || !s_.source()) { emit ctx_->message(QObject::tr("Open an event with notes first")); return; }
      auto* d = new QFileDialog(this, QObject::tr("Save the score as PDF"), QDir::homePath(), "PDF (*.pdf)");
      d->setAttribute(Qt::WA_DeleteOnClose); d->setAcceptMode(QFileDialog::AcceptSave); d->setDefaultSuffix("pdf");
      d->selectFile(jq(*c, "name", "Score").replace('/', '-') + ".pdf");
      connect(d, &QFileDialog::fileSelected, this, [this](const QString& f) { const QString e = views_[Staff]->savePdf(f); emit ctx_->message(e.isEmpty() ? QObject::tr("Saved %1").arg(QFileInfo(f).fileName()) : QObject::tr("The score could not be saved: ") + e); });
      d->open();
    });
    add("editor.fold", "Show used rows only", "", [this] { s_.fold = !s_.fold; refresh(); });
    add("editor.step", "Step input", "", [this] { s_.step = !s_.step; s_.held.clear(); refresh(); });
    add("editor.step.rest", "Step input: leave a rest", "", [this] { stepRest(); });
    add("editor.step.back", "Step input: take back the last step", "", [this] { stepBack(); });
    add("editor.audition", "Audition notes", "", [this] { s_.audition = !s_.audition; });
    add("editor.pattern.create", "Turn notes into a pattern", "", [this] {
      const json* c = s_.clipJson(); if (!c || !s_.source()) return;
      const double len = clipLengthQn(ctx_, *c);
      s_.edit("Create pattern", [&](json& m) { if (hasPattern(m)) return; obj(m, "extra")["pattern"] = patternFromNotes(m, s_.grid()); applyPattern(m, len); });
      show(Steps);
    });
    add("note.select.all", "Select all notes", "Ctrl+A", [this] { s_.sel.clear(); if (const json* m = s_.source()) { const json& n = ja(*m, "notes"); for (size_t k = 0; k < n.size(); ++k) s_.sel.insert(noteId(n[k], k)); } refresh(); });
    add("note.delete", "Delete notes", "Del", [this] { if (stack_->currentIndex() == Audio) ctx_->run("audio.range.delete"); else if (!s_.sel.empty()) s_.edit("Delete notes", [this](json& m) { removeNotes(m, s_.sel); }); });
    add("note.duplicate", "Duplicate notes", "D", [this] {
      const json* m = s_.source(); if (!m || s_.sel.empty()) return;
      double a = 1e18, b = 0; const json& n = ja(*m, "notes");
      for (size_t k = 0; k < n.size(); ++k) if (s_.sel.count(noteId(n[k], k))) { a = std::min(a, jv(n[k], "startQn", 0.0)); b = std::max(b, jv(n[k], "startQn", 0.0) + jv(n[k], "lengthQn", 0.0)); }
      const double off = std::max(s_.grid(), std::ceil((b - a) / s_.grid() - 1e-6) * s_.grid());
      Sel now; const std::string id = s_.clip;
      ctx_->doc->edit("Duplicate notes", [&](json& p) { json* x = midiOf(p, id); if (!x) return; ensureIds(*x); now = duplicate(*x, s_.sel, off); s_.growTo(p, s_.origin() + b + off); });
      s_.sel = now; refresh();
    });
    // Notes have a clipboard of their own. Whatever is selected in the arrangement is left alone while notes are edited.
    auto copy = [this] {
      const json* m = s_.source(); if (!m || s_.sel.empty()) return false;
      noteClip_ = json::array(); noteFrom_ = 1e18;
      const json& n = ja(*m, "notes");
      for (size_t k = 0; k < n.size(); ++k) if (s_.sel.count(noteId(n[k], k))) { noteClip_.push_back(n[k]); noteFrom_ = std::min(noteFrom_, jv(n[k], "startQn", 0.0)); }
      return !noteClip_.empty();
    };
    add("note.copy", "Copy notes", "Ctrl+C", [this, copy] { if (s_.source()) copy(); else ctx_->run("edit.copy"); });
    add("note.cut", "Cut notes", "Ctrl+X", [this, copy] { if (!s_.source()) ctx_->run("edit.cut"); else if (copy()) s_.edit("Cut notes", [this](json& m) { removeNotes(m, s_.sel); }); });
    add("note.paste", "Paste notes", "Ctrl+V", [this] {
      const json* c = s_.clipJson();
      if (!s_.source() || !c) { ctx_->run("edit.paste"); return; }
      if (noteClip_.empty()) return;
      const double at = std::max(clipStartQn(ctx_, *c), ctx_->cursorQn) - s_.origin(); double end = at; Sel now;
      const double loop = jv(*c, "loopSource", false) ? jv(*s_.source(), "lengthQn", 4.0) : 0;  // a looped part repeats its content: the cursor may be in any pass
      ctx_->doc->edit("Paste notes", [&](json& p) {
        json* x = midiOf(p, s_.clip); if (!x) return;
        ensureIds(*x);
        for (json n : noteClip_) {
          const std::string id = newId("nt");
          n["id"] = id; n["startQn"] = at + jv(n, "startQn", 0.0) - noteFrom_; n.erase("extra");
          end = std::max(end, jv(n, "startQn", 0.0) + jv(n, "lengthQn", 0.0)); now.insert(id);
          if (loop > 1e-6) { const double x = std::fmod(jv(n, "startQn", 0.0), loop); n["startQn"] = loop - x < 1e-6 ? 0.0 : x; }
          arr(*x, "notes").push_back(std::move(n));
        }
        s_.growTo(p, s_.origin() + end);
      });
      ctx_->cursorQn = s_.origin() + end;  // the next paste follows this one
      if (!ctx_->engine->engine().isPlaying()) ctx_->engine->command({{"op", "seek"}, {"qn", ctx_->cursorQn}});
      s_.sel = now; refresh();
    });
    auto quant = [this](const char* arrange, const QString& title, const std::function<void(json&)>& fn) {
      if (s_.source()) { s_.edit(title, fn); return; }
      if (s_.clip.empty()) return;
      ctx_->select(ctx_->tracks, {QString::fromStdString(s_.clip)});  // audio is quantized as an event
      ctx_->run(arrange);
    };
    for (auto [id, title, key, event, dir, bar] : {std::tuple{"note.nudgeRight", "Nudge notes right", "Alt+Right", "event.nudgeRight", 1, false}, {"note.nudgeLeft", "Nudge notes left", "Alt+Left", "event.nudgeLeft", -1, false},
                                                   {"note.nudgeBarRight", "Nudge notes one bar right", "Ctrl+Alt+Right", "event.nudgeBarRight", 1, true}, {"note.nudgeBarLeft", "Nudge notes one bar left", "Ctrl+Alt+Left", "event.nudgeBarLeft", -1, true}})
      add(id, title, key, [this, event = QString(event), dir = dir, bar = bar] {
        const json *c = s_.clipJson(), *m = s_.source();
        if (!c || !m) { ctx_->run(event); return; }
        const double from = clipStartQn(ctx_, *c) - s_.origin();  // where the part begins in its content
        double a = 1e18, heard = 1e18, last = 0, end = 0; const json& n = ja(*m, "notes");
        for (size_t k = 0; k < n.size(); ++k) if (s_.sel.count(noteId(n[k], k))) { const double x = jv(n[k], "startQn", 0.0); a = std::min(a, x); if (x >= from - 1e-6) heard = std::min(heard, x); last = std::max(last, x); end = std::max(end, x + jv(n[k], "lengthQn", 0.0)); }
        if (a > 1e17) return;  // no note selected: the part stays where it is
        const double by = std::max(std::max(-a, heard < 1e17 && !jv(*c, "loopSource", false) ? from - heard : -a), dir * (bar ? TimeMap(ctx_->doc->p()).sig(s_.origin() + a).barLen() : s_.grid()));  // a note that is heard stays in the part, the others in its content
        const bool loop = jv(*c, "loopSource", false);
        if (std::abs(by) < 1e-9 || (loop && last + by > jv(*m, "lengthQn", 4.0) - 1e-6)) return;  // nor past the end of a loop, where it would be silent
        ctx_->doc->edit("Nudge notes", [&](json& p) {
          json* x = midiOf(p, s_.clip); if (!x) return;
          ensureIds(*x);
          json& l = arr(*x, "notes"); for (size_t k = 0; k < l.size(); ++k) if (s_.sel.count(noteId(l[k], k))) l[k]["startQn"] = jv(l[k], "startQn", 0.0) + by;
          if (!loop) s_.growTo(p, s_.origin() + end + by);
        }, "note.nudge." + QString::fromStdString(s_.clip));
        s_.toNotes();
        refresh();
      });
    add("note.quantize", "Quantize", "Q", [=, this] { quant("event.quantize", "Quantize", [this](json& m) { quantize(m, s_.sel, s_.quantizeSettings(), s_.origin()); }); });
    add("note.quantizeHalf", "Quantize at 50 %", "Alt+Q", [=, this] { quant("event.quantizeHalf", "Quantize", [this](json& m) { Quantize q = s_.quantizeSettings(); q.strength = .5; quantize(m, s_.sel, q, s_.origin()); }); });
    add("note.restoreTiming", "Restore timing", "Shift+Q", [=, this] { quant("event.restoreTiming", "Restore timing", [this](json& m) { restoreTiming(m, s_.sel); }); });
    notes("note.legato", "Legato", "", [this](json& m) { legato(m, s_.sel); });
    notes("note.humanize", "Humanize", "", [this](json& m) { humanize(m, s_.sel, .02, 8, unsigned(ctx_->doc->undoNames().size()) + 1); });
    notes("note.join", "Join notes", "", [this](json& m) { joinNotes(m, s_.sel); });
    notes("note.mute", "Mute notes", "Shift+M", [this](json& m) { toggleMute(m, s_.sel); });
    notes("note.reverse", "Reverse notes", "", [this](json& m) { retrograde(m, s_.sel); });
    notes("note.invert", "Mirror pitches", "", [this](json& m) { invert(m, s_.sel); });
    notes("note.double", "Double length", "", [this](json& m) { scaleTime(m, s_.sel, 2); });
    notes("note.halve", "Halve length", "", [this](json& m) { scaleTime(m, s_.sel, .5); });
    notes("note.overlaps", "Remove overlaps", "", [](json& m) { removeOverlaps(m); });
    notes("note.scale.fit", "Fit to scale", "", [this](json& m) { const json x = s_.scale(); fitToScale(m, s_.sel, jv(x, "root", 0), js(x, "name", "major")); });
    notes("note.up", "Up a semitone", "Up", [this](json& m) { if (!s_.sel.empty()) transpose(m, s_.sel, 1); });
    notes("note.down", "Down a semitone", "Down", [this](json& m) { if (!s_.sel.empty()) transpose(m, s_.sel, -1); });
    notes("note.octave.up", "Up an octave", "Shift+Up", [this](json& m) { if (!s_.sel.empty()) transpose(m, s_.sel, 12); });
    notes("note.octave.down", "Down an octave", "Shift+Down", [this](json& m) { if (!s_.sel.empty()) transpose(m, s_.sel, -12); });
  }

  AppContext* ctx_;
  Session s_;
  KeyRouter keys_;
  json noteClip_ = json::array();  // copied notes; noteFrom_ is where the first began
  double noteFrom_ = 0;
  std::vector<QWidget*> tabs_, tools_;
  Sel followed_;  // the selection the cursor last went to
  std::vector<View*> views_;
  QStackedWidget* stack_ = nullptr;
  QComboBox *root_ = nullptr, *scale_ = nullptr;
  QWidget* noteBar_ = nullptr;
  QLabel* which_ = nullptr;
  QLineEdit *start_ = nullptr, *end_ = nullptr;
  QDoubleSpinBox* length_ = nullptr;
  QSpinBox *pitch_ = nullptr, *velocity_ = nullptr;
  QCheckBox* mute_ = nullptr;
  QTimer settle_;
  QWidget* stepBar_ = nullptr;
  QComboBox* stepLen_ = nullptr;
  QWidget *stepBtn_ = nullptr, *pdf_ = nullptr;
  QLabel* info_ = nullptr;
};
}  // namespace
}  // namespace tram::ed

namespace tram {
QWidget* createEditorPanel(AppContext* c, QWidget* parent) { return new ed::Panel(c, parent); }
}
