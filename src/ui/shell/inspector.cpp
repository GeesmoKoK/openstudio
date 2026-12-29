// Left panel: the selected track on top, the selected event below.
#include "ui/mixer/plugin_editor.h"
#include <QDropEvent>
#include <QTimer>
#include <QApplication>
#include <QHBoxLayout>
#include <QPointer>
#include <QSettings>
#include <algorithm>
#include <QMimeData>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>
#include <cmath>
#include "ui/mixer/controls.h"
#include "ui/mixer/mixer_ops.h"
#include "shell.h"
#include "sonora/processor_registry.h"
#include "ui/theme.h"

namespace tram::shell {
namespace {
using Get = std::function<const json*()>;
double toDb(double g) { return g <= 1e-5 ? -100 : 20 * std::log10(g); }
double fromDb(double d) { return d <= -99.9 ? 0 : std::pow(10, d / 20); }

class Inspector : public QScrollArea {
 public:
  Inspector(ArrangeState* s, QWidget* parent) : QScrollArea(parent), s_(s) {
    setAcceptDrops(true);
    settle_.setSingleShot(true);
    settle_.setInterval(500);  // a spin box never says that turning it is over
    connect(&settle_, &QTimer::timeout, this, [this] { s_->ctx->doc->endMerge(turning_); turnBase_ = nullptr; });
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMinimumWidth(210);
    connect(s->ctx, &AppContext::selectionChanged, this, [this] { build(); });
    connect(s->ctx->doc, &Doc::changed, this, [this] { if (key() != key_) build(); else for (auto& f : refresh_) f(); });
    connect(s->ctx->engine, &EngineBridge::polled, this, [this](const json& e) {
      if (!meter_ || !meter_->isVisible()) return;
      const json& all = jx::at(e, "meters");
      if (const auto it = all.find(trackId_); it != all.end()) meter_->feed(*it);
    });
    build();
  }

 private:
  QPointer<ui::Meter> meter_;
  json faderBase_;  // the session when the fader was taken: grouped channels keep their distance to it
  void buildFader(QFormLayout* f, const std::string& id, const std::string& kind) {
    auto* row = new QHBoxLayout;
    auto *fader = new ui::Fader;
    meter_ = new ui::Meter;
    fader->setObjectName("inspectorFader"); meter_->setObjectName("inspectorMeter");
    fader->setFixedSize(40, 180); meter_->setFixedSize(20, 180);
    meter_->setVisible(kind != "VCA");
    row->addStretch(); row->addWidget(fader); row->addWidget(meter_); row->addStretch();
    f->addRow(row);
    auto touch = [this, id](bool on) {
      const json* t = Doc::track(p(), id);
      const std::string m = t ? jx::s(*t, "automationMode", "READ") : "READ";
      if (m == "TOUCH" || m == "LATCH" || m == "WRITE" || m == "TRIM") s_->ctx->engine->command({{"op", "touch"}, {"trackId", id}, {"target", "volume"}, {"touching", on}});
    };
    fader->pressed = [this, touch] { faderBase_ = p(); touch(true); };
    fader->changed = [this, id](double g) {
      if (faderBase_.is_null()) faderBase_ = p();
      const bool link = !(QApplication::keyboardModifiers() & Qt::AltModifier);  // Alt suspends the group
      s_->ctx->doc->edit(tr("Volume"), [&](json& j) { mix::setValue(j, faderBase_, id, "volume", g, link); }, "mix.volume." + QString::fromStdString(id));
    };
    fader->done = [this, touch] { touch(false); faderBase_ = nullptr; s_->ctx->doc->endMerge(); };
    refresh_.push_back([this, fader, id] { if (const json* t = Doc::track(p(), id)) fader->setGain(jx::d(*t, "volume", 1)); });
  }
  QTimer settle_;
  QString turning_;  // merge key of the value being turned
  json turnBase_;    // and the session when that began: grouped channels keep their distance to it
  void turn(const QString& name, const QString& what, const std::function<void(json&, const json&)>& f) {
    const QString k = what + QString::fromStdString(trackId_);
    if (turning_ != k || turnBase_.is_null()) turnBase_ = p();
    turning_ = k;
    settle_.start();
    const json base = turnBase_;
    s_->ctx->doc->edit(name, [&](json& j) { f(j, base); }, k);
  }

 protected:
  json dropped(const QMimeData* m) const {
    const json j = json::parse(m->data("application/x-openstudio-item").toStdString(), nullptr, false);
    const json* t = Doc::track(p(), trackId_);
    return !t || jx::s(*t, "kind") == "VCA" || (jx::s(j, "type") != "plugin" && jx::s(j, "type") != "insert") ? json() : j;
  }
  void dragEnterEvent(QDragEnterEvent* e) override { if (!dropped(e->mimeData()).is_null()) e->acceptProposedAction(); else e->ignore(); }
  void dragMoveEvent(QDragMoveEvent* e) override { e->acceptProposedAction(); }
  void dropEvent(QDropEvent* e) override {
    const json j = dropped(e->mimeData());
    if (j.is_null()) return;
    e->acceptProposedAction();
    if (jx::s(j, "type") == "insert") {
      const json *a = Doc::track(p(), jx::s(j, "track")), *b = track(), *x = a ? mix::slot(*a, jx::s(j, "fx")) : nullptr;
      if (x && b && (!jx::b(jx::at(*x, "extra"), "instrument") || jx::s(*b, "kind") == "INSTRUMENT")) s_->ctx->doc->edit(tr("Copy insert"), [&](json& q) { mix::copyInsert(q, jx::s(j, "track"), jx::s(j, "fx"), trackId_); });
      return;
    }
    s_->addPlugin(jx::q(j, "id"), jx::q(j, "name"), jx::b(j, "instrument"), jx::q(j, "format"), QString::fromStdString(trackId_));
  }

 private:
  const json& p() const { return s_->p(); }
  const json* track() const {
    for (const json& t : jx::arr(p(), "tracks")) if (s_->ctx->tracks.contains(jx::q(t, "id"))) return &t;
    if (s_->ctx->tracks.contains("master")) return Doc::track(p(), "master");
    if (!s_->ctx->clips.isEmpty()) { const json* t = nullptr; if (clip(&t)) return t; }
    return nullptr;
  }
  const json* clip(const json** owner = nullptr) const { return s_->ctx->clips.isEmpty() ? nullptr : ops::findClip(p(), s_->ctx->clips.begin()->toStdString(), owner); }
  // Anything that changes which rows exist.
  QString key() const {
    QString k;
    if (const json* t = track()) { k = jx::q(*t, "id") + jx::q(*t, "kind") + (jx::at(jx::at(*t, "extra"), "frozen").is_object() ? "*" : ""); for (const json& f : jx::arr(jx::at(*t, "fx"), "slots")) k += jx::q(f, "id"); for (const json& f : jx::arr(*t, "sends")) k += jx::q(f, "id"); }
    if (const json* c = clip()) k += '/' + jx::q(*c, "id") + QString::number(s_->ctx->clips.size());
    k += QString::number(jx::arr(p(), "tracks").size());
    for (const json& g : jx::arr(p(), "groups")) k += jx::q(g, "id") + jx::q(g, "name");
    if (const json* t = track(); t && jx::arr(*t, "groupIds").size() > 1) k += "several";
    return k;
  }
  static bool grouped() { return !(QApplication::keyboardModifiers() & Qt::AltModifier); }  // Alt suspends the group
  void editTrack(const QString& n, const std::function<void(json&)>& f, const QString& merge = {}) {
    const std::string id = trackId_;
    s_->ctx->doc->edit(n, [&](json& p) { if (json* t = Doc::track(p, id)) f(*t); }, merge.isEmpty() ? merge : merge + QString::fromStdString(id));
    if (!merge.isEmpty()) { turning_ = merge; settle_.start(); }
  }
  void editClips(const QString& n, const std::function<void(json&)>& f, const QString& merge = {}) {
    const auto ids = ops::expandGroups(p(), s_->ctx->clips, s_->tm());
    s_->ctx->doc->edit(n, [&](json& p) { ops::forClips(p, ids, [&](json&, json& c) { if (!jx::b(c, "locked")) f(c); }); }, merge.isEmpty() ? merge : merge + (s_->ctx->clips.isEmpty() ? QString() : *std::min_element(s_->ctx->clips.begin(), s_->ctx->clips.end())));
    if (!merge.isEmpty()) { turning_ = merge; settle_.start(); }
  }
  QDoubleSpinBox* number(QFormLayout* f, const QString& name, double lo, double hi, int dec, double step, const QString& suffix, std::function<double()> get, std::function<void(double)> set) {
    auto* b = new QDoubleSpinBox;
    b->setRange(lo, hi); b->setDecimals(dec); b->setSingleStep(step); b->setSuffix(suffix); b->setKeyboardTracking(false); b->setAccessibleName(name); b->setFocusPolicy(Qt::ClickFocus);
    f->addRow(name, b);
    refresh_.push_back([b, get] { const QSignalBlocker k(b); b->setValue(get()); });
    connect(b, &QDoubleSpinBox::valueChanged, this, std::move(set));
    return b;
  }
  QLineEdit* line(QFormLayout* f, const QString& name, std::function<QString()> get, std::function<void(QString)> set) {
    auto* b = new QLineEdit;
    b->setAccessibleName(name);
    f->addRow(name, b);
    refresh_.push_back([b, get] { if (!b->hasFocus()) b->setText(get()); });
    connect(b, &QLineEdit::editingFinished, this, [b, get, set = std::move(set)] { if (b->text() != get()) set(b->text()); b->clearFocus(); });
    return b;
  }
  void check(QFormLayout* f, const QString& name, std::function<bool()> get, std::function<void(bool)> set) {
    auto* b = new QCheckBox(name);
    b->setFocusPolicy(Qt::TabFocus);
    if (b->sizeHint().width() > 90) f->addRow(b); else f->addRow(QString(), b);  // a long text takes the whole row
    b->setMinimumWidth(1); b->setToolTip(name);
    refresh_.push_back([b, get] { const QSignalBlocker k(b); b->setChecked(get()); });
    connect(b, &QCheckBox::toggled, this, std::move(set));
  }
  void combo(QFormLayout* f, const QString& name, const QList<std::pair<QString, QString>>& items, std::function<QString()> get, std::function<void(QString)> set) {
    auto* b = new QComboBox;
    b->setAccessibleName(name);
    b->setFocusPolicy(Qt::ClickFocus);
    b->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    b->setMinimumContentsLength(6);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    for (const auto& [t, d] : items) b->addItem(t, d);
    f->addRow(name, b);
    refresh_.push_back([b, get] { const int i = b->findData(get()); b->setCurrentIndex(i); });
    connect(b, &QComboBox::activated, this, [b, set = std::move(set)](int i) { set(b->itemData(i).toString()); });
  }
  QFormLayout* section(QVBoxLayout* v, const QString& title) {
    auto* l = new QLabel(title);
    l->setTextFormat(Qt::PlainText);
    l->setObjectName("section");
    l->setContentsMargins(0, 8, 0, 0);
    v->addWidget(l);
    auto* f = new QFormLayout;
    f->setContentsMargins(0, 0, 0, 0);
    f->setVerticalSpacing(4);
    f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    f->setRowWrapPolicy(QFormLayout::WrapLongRows);  // long words of other languages go above their field
    v->addLayout(f);
    return f;
  }

  void build() {
    key_ = key();
    refresh_.clear();
    auto* w = new QWidget;
    w->setObjectName("side");
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(10, 4, 10, 10);
    v->setSpacing(4);
    const json* t = track();
    trackId_ = t ? jx::s(*t, "id") : "";
    if (t) buildTrack(v, *t);
    if (const json* c = clip()) buildClip(v, *c);
    if (!t && !clip()) { auto* l = new QLabel(tr("Select a track or an event to see its settings here.")); l->setWordWrap(true); l->setObjectName("dim"); v->addWidget(l); }
    v->addStretch();
    if (QWidget* old = takeWidget()) old->deleteLater();  // may be running one of its own signals
    setWidget(w);
    for (auto& f : refresh_) f();
  }

  void buildTrack(QVBoxLayout* v, const json& t) {
    const std::string kind = jx::s(t, "kind", "AUDIO"), id = trackId_;
    auto cur = [this]() -> const json& { static const json none = json::object(); const json* k = Doc::track(p(), trackId_); return k ? *k : none; };
    auto* f = section(v, tr("Track"));
    line(f, tr("Name"), [=] { return jx::q(cur(), "name"); }, [this](const QString& n) { editTrack(tr("Rename track"), [&](json& k) { k["name"] = n.toStdString(); }); });
    if (id != "master") {
      auto* c = new QPushButton;
      c->setAccessibleName(tr("Colour"));
      connect(c, &QPushButton::clicked, this, [this] { s_->ctx->run("track.color"); });
      refresh_.push_back([=] { c->setStyleSheet(QStringLiteral("background:%1; min-height:12px").arg(QColor::fromRgb(jx::argb(cur())).name())); });
      f->addRow(tr("Colour"), c);
    }
    number(f, tr("Volume"), -100, ui::kTopDb, 1, .5, " dB", [=] { return toDb(jx::d(cur(), "volume", 1)); }, [this](double d) { turn(tr("Volume"), "ivol", [&](json& j, const json& base) { mix::setValue(j, base, trackId_, "volume", fromDb(d), grouped()); }); });
    check(f, tr("Show the fader"), [] { return QSettings().value("inspector/fader", false).toBool(); }, [this](bool on) { QSettings().setValue("inspector/fader", on); build(); });
    if (QSettings().value("inspector/fader", false).toBool()) buildFader(f, id, kind);
    number(f, tr("Pan"), -100, 100, 0, 5, "", [=] { return jx::d(cur(), "pan") * 100; }, [this](double d) { turn(tr("Pan"), "ipan", [&](json& j, const json& base) { mix::setValue(j, base, trackId_, "pan", d / 100, grouped()); }); });
    if (kind == "AUDIO" || kind == "INSTRUMENT" || kind == "MIDI") {
      if (!jx::at(jx::at(t, "extra"), "frozen").is_object()) combo(f, tr("Input"), s_->inputChoices(kind, trackId_), [=] { return ops::inputCode(cur()); }, [this](const QString& d) { editTrack(tr("Input"), [&](json& k) { ops::setInput(k, d); }); });
      if (kind != "AUDIO" && !jx::at(jx::at(t, "extra"), "frozen").is_object()) {
        QList<std::pair<QString, QString>> ch{{tr("All"), "0"}};
        for (int i = 1; i <= 16; ++i) ch << std::pair{QString::number(i), QString::number(i)};
        combo(f, tr("MIDI channel"), ch, [=] { return QString::number(jx::i(jx::at(cur(), "input"), "midiChannel")); }, [this](const QString& d) { editTrack(tr("Input channel"), [&](json& k) { ops::setMidiChannel(k, d.toInt()); }); });
      }
      combo(f, tr("Tempo"), {{tr("Follow"), "follow"}, {tr("Stretch audio"), "stretch"}, {tr("Fixed in time"), "fixed"}}, [=] { return jx::q(jx::at(cur(), "extra"), "tempoMode", "follow"); },
            [this](const QString& d) {
              s_->ctx->doc->edit(tr("Tempo mode"), [&](json& p) {
                json* k = Doc::track(p, trackId_);
                if (!k) return;
                jx::obj(*k, "extra")["tempoMode"] = d.toStdString();
                if (d == "stretch") { const TimeMap m(p); json clips = jx::arr(*k, "clips"); for (json& x : clips) ops::fitTempo(p, x, m); (*k)["clips"] = std::move(clips); }
              });
            });
      if (kind == "AUDIO")
        combo(f, tr("Timestretch"), {{tr("Sound"), "DEFAULT"}, {tr("Drums"), "sonora.granular"}, {tr("Solo"), "sonora.wsola"}, {tr("Tape"), "REPITCH"}}, [=] { return jx::q(jx::at(cur(), "extra"), "stretchAlgo", "DEFAULT"); },
              [this](const QString& d) { editTrack(tr("Timestretch mode"), [&](json& k) { json& x = jx::obj(k, "extra"); if (d == "DEFAULT") x.erase("stretchAlgo"); else x["stretchAlgo"] = d.toStdString(); }); });
      number(f, tr("Delay"), -1000, 1000, 1, 1, " ms", [=] { return jx::d(cur(), "playbackOffset") * 1000; }, [this](double d) { editTrack(tr("Track delay"), [&](json& k) { k["playbackOffset"] = d / 1000; }, "idelay"); });
      check(f, tr("Layers follow events"), [=] { return jx::b(jx::at(cur(), "extra"), "layersFollow"); }, [this](bool on) { editTrack(tr("Layers follow events"), [&](json& k) { json& x = jx::obj(k, "extra"); if (on) x["layersFollow"] = true; else x.erase("layersFollow"); }); });
    }
    if (kind == "INSTRUMENT" || kind == "MIDI") {
      auto* to = new QPushButton;
      to->setObjectName("midiOut"); to->setAccessibleName(tr("MIDI to")); to->setToolTip(tr("Play an instrument outside the computer: port and channel"));
      auto* ports = new QMenu(to);
      connect(ports, &QMenu::aboutToShow, this, [=, this] {
        ports->clear();
        const json now = jx::at(jx::at(cur(), "extra"), "midiOut");
        const json found = s_->ctx->engine->command({{"op", "midiPorts"}});
        auto set = [this](const std::function<void(json&)>& fn) { editTrack(tr("MIDI output"), [&](json& k) { fn(jx::obj(k, "extra")); }); };
        auto item = [&](QMenu* m, const QString& name, bool on, const std::function<void(json&)>& fn) { QAction* a = m->addAction(QString(name).replace("&", "&&")); a->setCheckable(true); a->setChecked(on); connect(a, &QAction::triggered, this, [=] { set(fn); }); };
        item(ports, tr("None"), jx::s(now, "port").empty(), [](json& x) { x.erase("midiOut"); });
        bool there = jx::s(now, "port").empty();
        for (const json& x : jx::arr(found, "ports")) if (!jx::b(x, "input")) {
          there |= jx::s(x, "id") == jx::s(now, "port");
          item(ports, jx::q(x, "name"), jx::s(x, "id") == jx::s(now, "port"), [id = jx::s(x, "id"), name = jx::s(x, "name")](json& e) { json& o = jx::obj(e, "midiOut"); o["port"] = id; o["name"] = name; });
        }
        if (!there) ports->addAction(tr("%1 (not connected)").arg(jx::q(now, "name")).replace("&", "&&"))->setEnabled(false);
        if (jx::s(now, "port").empty()) return;
        ports->addSeparator();
        QMenu* ch = ports->addMenu(tr("Channel"));
        for (int n = 0; n <= 16; ++n) item(ch, n ? QString::number(n) : tr("As played"), jx::i(now, "channel") == n, [n](json& e) { jx::obj(e, "midiOut")["channel"] = n; });
      });
      to->setMenu(ports);
      f->addRow(tr("MIDI to"), to);
      refresh_.push_back([=] { const json& o = jx::at(jx::at(cur(), "extra"), "midiOut"); const QString n = jx::s(o, "port").empty() ? tr("None") : jx::q(o, "name") + (jx::i(o, "channel") ? tr(", channel %1").arg(jx::i(o, "channel")) : QString()); to->setText(to->fontMetrics().elidedText(n, Qt::ElideRight, 110).replace("&", "&&")); });
      number(f, tr("Transpose"), -48, 48, 0, 1, " st", [=] { return jx::d(cur(), "midiTranspose"); }, [this](double d) { editTrack(tr("Input transpose"), [&](json& k) { k["midiTranspose"] = int(d); }); });
      number(f, tr("Velocity"), -100, 100, 0, 1, " %", [=] { return jx::d(cur(), "midiVelocity"); }, [this](double d) { editTrack(tr("Track velocity"), [&](json& k) { if (d) k["midiVelocity"] = int(d); else k.erase("midiVelocity"); }); });
      combo(f, tr("Quantize"), {{tr("Off"), "0"}, {"1/4", "1"}, {"1/8", "0.5"}, {"1/8T", "0.333333333333"}, {"1/16", "0.25"}, {"1/16T", "0.166666666667"}, {"1/32", "0.125"}},
            [=] { const double g = jx::d(jx::at(cur(), "extra"), "recordQuantize"); for (const char* x : {"1", "0.5", "0.333333333333", "0.25", "0.166666666667", "0.125"}) if (std::abs(QString(x).toDouble() - g) < 1e-6) return QString(x); return QString("0"); },
            [this](const QString& d) { editTrack(tr("Quantize while recording"), [&](json& k) { json& x = jx::obj(k, "extra"); if (d == "0") x.erase("recordQuantize"); else x["recordQuantize"] = d == "0.333333333333" ? 1 / 3.0 : d == "0.166666666667" ? 1 / 6.0 : d.toDouble(); }); });
      combo(f, tr("Record"), {{tr("New part"), "INPUT"}, {tr("Overdub"), "MIDI_OVERDUB"}, {tr("Replace"), "MIDI_REPLACE"}}, [=] { return jx::q(cur(), "recMode", "INPUT"); }, [this](const QString& d) { editTrack(tr("Record mode"), [&](json& k) { k["recMode"] = d.toStdString(); }); });
    }
    if (id != "master") {
      QList<std::pair<QString, QString>> groups{{tr("None"), ""}};
      for (const json& g : jx::arr(p(), "groups")) groups << std::pair{jx::q(g, "name"), jx::q(g, "id")};
      if (jx::arr(t, "groupIds").size() > 1) groups << std::pair{tr("Several"), "*"};
      combo(f, tr("Group"), groups, [=] { const json& l = jx::arr(cur(), "groupIds"); return l.size() > 1 ? QString("*") : l.empty() ? QString("") : QString::fromStdString(l[0].get<std::string>()); },
            [this](const QString& d) { if (d != "*") editTrack(tr("Group membership"), [&](json& k) { k["groupIds"] = d.isEmpty() ? json::array() : json::array({d.toStdString()}); }); });
    }
    if (id != "master" && kind != "VCA") {
      QList<std::pair<QString, QString>> out{{tr("Main"), "MASTER"}, {tr("Parent"), "PARENT"}, {tr("None"), "NONE"}};
      for (const json& o : jx::arr(p(), "tracks")) if (const std::string k = jx::s(o, "kind"); (k == "BUS" || k == "AUX" || k == "GROUP") && jx::s(o, "id") != id) out << std::pair{jx::q(o, "name"), "t:" + jx::q(o, "id")};
      combo(f, tr("Output"), out, [=] { const json& o = jx::at(cur(), "output"); return jx::s(o, "kind", "PARENT") == "TRACK" ? "t:" + jx::q(o, "targetTrackId") : jx::q(o, "kind", "PARENT"); },
            [this](const QString& d) { editTrack(tr("Output"), [&](json& k) { if (d.startsWith("t:")) k["output"] = {{"kind", "TRACK"}, {"targetTrackId", d.mid(2).toStdString()}}; else k["output"] = {{"kind", d.toStdString()}}; }); });
    }
    combo(f, tr("Automation"), {{tr("Off"), "OFF"}, {tr("Read"), "READ"}, {tr("Touch"), "TOUCH"}, {tr("Latch"), "LATCH"}, {tr("Write"), "WRITE"}, {tr("Trim"), "TRIM"}}, [=] { return jx::q(cur(), "automationMode", "READ"); },
          [this](const QString& d) { editTrack(tr("Automation mode"), [&](json& k) { k["automationMode"] = d.toStdString(); }); });

    auto* fx = section(v, tr("Inserts"));
    for (const json& x : jx::arr(jx::at(t, "fx"), "slots")) {
      const QString fid = jx::q(x, "id");
      auto* row = new QWidget;
      auto* h = new QHBoxLayout(row);
      h->setContentsMargins(0, 0, 0, 0);
      h->setSpacing(3);
      auto* on = new QCheckBox;
      on->setAccessibleName(tr("Active"));
      auto item = [=]() -> const json& { static const json none = json::object(); for (const json& k : jx::arr(jx::at(cur(), "fx"), "slots")) if (jx::q(k, "id") == fid) return k; return none; };
      refresh_.push_back([=] { const QSignalBlocker b(on); on->setChecked(!jx::b(item(), "bypass")); });
      auto edit = [this, fid](const QString& n, const std::function<void(json&, size_t)>& fn) { editTrack(n, [&](json& k) { json& a = jx::arr(jx::obj(k, "fx"), "slots"); for (size_t i = 0; i < a.size(); ++i) if (jx::q(a[i], "id") == fid) { fn(a, i); return; } }); };
      connect(on, &QCheckBox::toggled, this, [=, this](bool b) { s_->ctx->doc->edit(tr("Bypass"), [&](json& j) { mix::onTwins(j, trackId_, fid.toStdString(), false, grouped(), [&](json& x) { x["bypass"] = !b; }); }); });
      auto* name = new QPushButton(jx::q(x, "name").isEmpty() ? jx::q(x, "pluginId") : jx::q(x, "name"));
      name->setToolTip(tr("Open the editor"));
      connect(name, &QPushButton::clicked, this, [this, fid] { emit s_->ctx->openPlugin(QString::fromStdString(trackId_), fid); });
      auto* more = new QPushButton("...");
      more->setAccessibleName(tr("Insert menu"));
      more->setStyleSheet("padding: 3px 0");
      more->setFixedWidth(26);
      connect(more, &QPushButton::clicked, this, [=, this] {
        QMenu m(more);
        m.addAction(tr("Move up"), this, [&] { edit(tr("Move insert"), [](json& a, size_t i) { if (i) std::swap(a[i], a[i - 1]); }); });
        m.addAction(tr("Move down"), this, [&] { edit(tr("Move insert"), [](json& a, size_t i) { if (i + 1 < a.size()) std::swap(a[i], a[i + 1]); }); });
        m.addAction(tr("Remove"), this, [&] { s_->ctx->doc->edit(tr("Remove insert"), [&](json& j) { mix::removeTwins(j, trackId_, fid.toStdString(), false, grouped()); }); });
        m.exec(QCursor::pos());
      });
      h->addWidget(on); h->addWidget(name, 1); h->addWidget(more);
      fx->addRow(row);
    }
    auto* add = new QPushButton(tr("+ Insert"));
    add->setVisible(jx::s(t, "kind") != "VCA");
    connect(add, &QPushButton::clicked, this, [this, add] {
      QMenu m(add);
      QMap<QString, QMenu*> cats;
      const QStringList hidden = ui::hiddenPlugins();
      for (const auto& d : sonora::ProcessorRegistry::list()) {
        if (d.isInstrument || hidden.contains(QString::fromStdString(d.id))) continue;
        const QString c = QString::fromStdString(d.category), n = QString::fromStdString(d.displayName), id = QString::fromStdString(d.id);
        if (!cats.contains(c)) cats[c] = m.addMenu(c);
        cats[c]->addAction(n, this, [=, this] { s_->addPlugin(id, n, false, id.startsWith("vst3:") ? "VST3" : "BUILTIN", QString::fromStdString(trackId_)); });
      }
      m.exec(add->mapToGlobal(QPoint(0, add->height())));
    });
    fx->addRow(add);
    if (id != "master" && kind != "VCA") {
      auto* sf = section(v, tr("Sends"));
      for (const json& x : jx::arr(t, "sends")) {
        const QString sid = jx::q(x, "id");
        const json* to = Doc::track(p(), jx::s(x, "targetTrackId"));
        auto snd = [=]() -> const json& { static const json none = json::object(); for (const json& k : jx::arr(cur(), "sends")) if (jx::q(k, "id") == sid) return k; return none; };
        auto* b = number(sf, to ? jx::q(*to, "name") : tr("Output"), -100, 6, 1, .5, " dB", [=] { return toDb(jx::d(snd(), "level", 1)); }, [this, sid](double d) { turn(tr("Send level"), "isend" + sid, [&](json& j, const json& base) { mix::sendLevel(j, base, trackId_, sid.toStdString(), fromDb(d), grouped()); }); });
        b->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(b, &QWidget::customContextMenuRequested, this, [this, sid, b](const QPoint& at) {
          QMenu m(b);
          auto each = [&](const QString& n, const std::function<void(json&)>& fn) { s_->ctx->doc->edit(n, [&](json& j) { mix::onTwins(j, trackId_, sid.toStdString(), true, grouped(), fn); }); };
          m.addAction(tr("Pre fader"), this, [&] { each(tr("Send point"), [](json& e) { e["point"] = "PRE_FADER"; }); });
          m.addAction(tr("Post fader"), this, [&] { each(tr("Send point"), [](json& e) { e["point"] = "POST_FADER"; }); });
          m.addAction(tr("Remove send"), this, [&] { s_->ctx->doc->edit(tr("Remove send"), [&](json& j) { mix::removeTwins(j, trackId_, sid.toStdString(), true, grouped()); }); });
          m.exec(b->mapToGlobal(at));
        });
      }
      auto* sa = new QPushButton(tr("+ Send"));
      connect(sa, &QPushButton::clicked, this, [this, sa] {
        QMenu m(sa);
        for (const json& o : jx::arr(p(), "tracks")) if (const std::string k = jx::s(o, "kind"); (k == "AUX" || k == "BUS") && jx::s(o, "id") != trackId_)
          m.addAction(jx::q(o, "name"), this, [this, to = jx::s(o, "id")] { s_->ctx->doc->edit(tr("Add send"), [&](json& j) { mix::addSends(j, trackId_, to, "POST_FADER", grouped()); }); })->setEnabled(!mix::feeds(p(), jx::s(o, "id"), trackId_));  // not one that would close a loop
        if (m.isEmpty()) m.addAction(tr("Add an effects channel first"), this, [this] { s_->ctx->run("track.addFx"); });
        m.exec(sa->mapToGlobal(QPoint(0, sa->height())));
      });
      sf->addRow(sa);
    }
  }

  void buildClip(QVBoxLayout* v, const json& c0) {
    const bool midi = ops::isMidi(c0);
    const std::string id = jx::s(c0, "id");
    auto cur = [this, id]() -> const json& { static const json none = json::object(); const json* k = ops::findClip(p(), id); return k ? *k : none; };
    auto take = [=]() -> const json& { static const json none = json::object(); const json* t = ops::activeTake(cur()); return t ? *t : none; };
    const int n = int(s_->ctx->clips.size());
    auto* f = section(v, n > 1 ? tr("%1 events").arg(n) : tr("Event"));
    line(f, tr("Name"), [=] { return jx::q(cur(), "name"); }, [this](const QString& t) { editClips(tr("Rename event"), [&](json& k) { k["name"] = t.toStdString(); }); });
    auto* paint = new QPushButton;
    paint->setAccessibleName(tr("Event colour"));
    connect(paint, &QPushButton::clicked, this, [this] { s_->ctx->run("event.color"); });
    refresh_.push_back([=, this] { const json* own = nullptr; ops::findClip(p(), id, &own); const quint32 k = jx::argb(cur()) ? jx::argb(cur()) : own ? jx::argb(*own) : 0; paint->setStyleSheet(QStringLiteral("background:%1; min-height:12px").arg(QColor::fromRgb(k).name())); });
    f->addRow(tr("Colour"), paint);
    auto pos = [&](const QString& name, std::function<double()> get, std::function<void(double)> set) {
      line(f, name, [this, get] { return s_->tm().bars(get()); }, [this, set](const QString& t) { bool ok; const double q = s_->tm().parse(t, &ok); if (ok) set(q); else emit s_->message(tr("Not a position: %1").arg(t)); });
    };
    pos(tr("Start"), [=, this] { return ops::q0(cur(), s_->tm()); }, [=, this](double q) { const double d = q - ops::q0(cur(), s_->tm()); s_->ctx->doc->edit(tr("Move events"), [&](json& p) {
      ops::forClips(p, ops::expandGroups(p, s_->ctx->clips, s_->tm()), [&](json&, json& k) { if (!jx::b(k, "locked")) ops::setStart(k, ops::q0(k, s_->tm()) + d, s_->tm()); });
      ops::follow(s_->p(), p, s_->autoFollow);
    }); });
    pos(tr("End"), [=, this] { return ops::q1(cur(), s_->tm()); }, [=, this](double q) { editClips(tr("Resize events"), [&](json& k) { if (q > ops::q0(k, s_->tm()) + 1e-3) ops::setBounds(k, ops::q0(k, s_->tm()), q, s_->tm()); }); });
    const bool part = ops::isPart(c0);
    if (midi) {  // heard, but not written into the notes: each copy of a shared part has its own
      auto set = [this](const QString& n, const char* key, double v) { editClips(n, [&](json& k) { if (json* t = ops::activeTake(k); t && ops::isMidi(k)) { if (v) (*t)[key] = v; else t->erase(key); } }, "ec" + QString(key)); };
      number(f, tr("Transpose"), -24, 24, 0, 1, " st", [=] { return jx::d(take(), "pitchSemis"); }, [=](double d) { set(tr("Transpose part"), "pitchSemis", d); });
      number(f, tr("Velocity"), -100, 100, 0, 5, " %", [=] { return jx::d(take(), "velocityOffset") * 100; }, [=](double d) { set(tr("Velocity of the part"), "velocityOffset", d / 100); })->setToolTip(tr("Louder or softer than the notes were written"));
    }
    if (part) {
      auto* b = new QPushButton(tr("Dissolve"));
      b->setToolTip(s_->ctx->commands["event.dissolve"].title);
      connect(b, &QPushButton::clicked, this, [this] { s_->ctx->run("event.dissolve"); }, Qt::QueuedConnection);
      f->addRow(tr("%1 events inside").arg(jx::arr(jx::at(take(), "source"), "clips").size()), b);
    }
    if (!midi) {
      number(f, tr("Gain"), -60, 24, 1, .5, " dB", [=] { return toDb(jx::d(cur(), "gain", 1)); }, [this](double d) { editClips(tr("Event gain"), [&](json& k) { k["gain"] = fromDb(d); }, "ecgain"); });
      const QList<std::pair<QString, QString>> shapes{{tr("Linear"), "LINEAR"}, {tr("Fast"), "FAST"}, {tr("Slow"), "SLOW"}, {tr("Smooth"), "SMOOTH"}, {tr("Sharp"), "SHARP"}, {tr("Equal power"), "EQUAL_POWER"}};
      for (const char* key : {"fadeIn", "fadeOut"}) {
        const QString nm = std::string(key) == "fadeIn" ? tr("Fade in") : tr("Fade out");
        number(f, nm, 0, 600000, 0, 10, " ms", [=] { return jx::d(jx::at(cur(), key), "length") * 1000; }, [=, this](double d) { editClips(nm, [&](json& k) { json& x = jx::obj(k, key); x["length"] = std::min(d / 1000, ops::secLen(k, s_->tm())); x["auto"] = false; }, "ecfade"); });
        combo(f, tr("Shape"), shapes, [=] { return jx::q(jx::at(cur(), key), "shape", "LINEAR"); }, [=, this](const QString& d) { editClips(tr("Fade shape"), [&](json& k) { jx::obj(k, key)["shape"] = d.toStdString(); }); });
      }
      number(f, tr("Pitch"), -24, 24, 2, 1, " st", [=] { return jx::d(take(), "pitchSemis"); }, [this](double d) {
        const auto ids = ops::expandGroups(p(), s_->ctx->clips, s_->tm());
        s_->ctx->doc->edit(tr("Pitch"), [&](json& p) { ops::forClips(p, ids, [&](json& t, json& k) { if (json* x = ops::activeTake(k); x && !jx::b(k, "locked") && !ops::isTape(t, *x)) (*x)["pitchSemis"] = d; }); });
      });
      auto tape = [=, this] {  // there the pitch is that of the speed
        for (const json& t : jx::arr(p(), "tracks")) for (const json& k : jx::arr(t, "clips")) if (jx::s(k, "id") == jx::s(cur(), "id")) return ops::isTape(t, take());
        return false;
      };
      if (auto* b = qobject_cast<QDoubleSpinBox*>(f->itemAt(f->rowCount() - 1, QFormLayout::FieldRole)->widget()))
        refresh_.push_back([=] { const bool on = !tape(); b->setEnabled(on); b->setToolTip(on ? QString() : tr("On a track that stretches like tape the pitch follows the speed")); });
      number(f, tr("Speed"), 10, 1000, 1, 1, " %", [=] { return jx::d(take(), "playRate", 1) * 100; }, [this](double d) { editClips(tr("Speed"), [&](json& k) { json* t = ops::activeTake(k); if (!t) return; const double was = jx::d(*t, "playRate", 1), l = ops::secLen(k, s_->tm()) * was / (d / 100); ops::stretch(k, s_->tm().qn(ops::secStart(k, s_->tm()) + l), s_->tm()); }); });
      if (!part) number(f, tr("File tempo"), 0, 400, 2, 1, " bpm", [=, this] { const json* x = s_->source(jx::s(jx::at(take(), "source"), "mediaId")); return x ? jx::d(*x, "bpm") : 0.0; }, [=, this](double d) {
        const std::string media = jx::s(jx::at(take(), "source"), "mediaId");
        s_->ctx->doc->edit(tr("File tempo"), [&](json& p) {  // belongs to the file: every event of it on a stretching track follows
          for (json& x : jx::arr(jx::obj(p, "pool"), "sources")) if (jx::s(x, "id") == media) { if (d > 0) x["bpm"] = d; else x.erase("bpm"); }
          const TimeMap m(p);
          const json now = p;
          for (json& t : jx::arr(p, "tracks")) if (jx::s(jx::at(t, "extra"), "tempoMode") == "stretch")
            for (json& k : jx::arr(t, "clips")) if (const json* a = ops::activeTake(k); a && jx::s(jx::at(*a, "source"), "mediaId") == media) ops::fitTempo(now, k, m);
        });
      })->setToolTip(tr("0 when it is not known"));
      check(f, tr("Keep pitch"), [=] { return jx::b(take(), "preservePitch", true); }, [this](bool b) { editClips(tr("Keep pitch"), [&](json& k) { if (json* t = ops::activeTake(k)) (*t)["preservePitch"] = b; }); });
      if (!part) check(f, tr("Reversed"), [=] { return jx::b(take(), "reverse"); }, [this](bool b) { editClips(tr("Reverse"), [&](json& k) { if (json* t = ops::activeTake(k)) (*t)["reverse"] = b; }); });
      check(f, tr("Invert polarity"), [=] { return jx::b(take(), "phaseInvert"); }, [this](bool b) { editClips(tr("Polarity"), [&](json& k) { if (json* t = ops::activeTake(k)) (*t)["phaseInvert"] = b; }); });
    }
    if (!part) check(f, tr("Loop content"), [=] { return jx::b(cur(), "loopSource"); }, [this](bool b) { editClips(tr("Loop content"), [&](json& k) { k["loopSource"] = b; }); });
    check(f, tr("Muted"), [=] { return jx::b(cur(), "mute"); }, [this](bool b) { editClips(tr("Mute events"), [&](json& k) { k["mute"] = b; }); });
    check(f, tr("Locked"), [=] { return jx::b(cur(), "locked"); }, [this](bool) { s_->ctx->run("event.lock"); });
  }

  ArrangeState* s_;
  QString key_;
  std::string trackId_;
  std::vector<std::function<void()>> refresh_;
};
}  // namespace

QWidget* createInspector(ArrangeState* s, QWidget* parent) { return new Inspector(s, parent); }
}  // namespace tram::shell
