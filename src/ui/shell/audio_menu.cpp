#include "audio_menu.h"
#include <QActionGroup>
#include <QSettings>
#include <algorithm>
#include "ui/arrange/jx.h"
#if __has_include("audio/jack_driver.h")
#include "audio/jack_driver.h"
#define TRAM_HAS_JACK 1
#endif

namespace tram::shell {
namespace {
QString key(const QString& id) { return id.section(':', 0, 0); }
int rank(const QString& id) { static const QStringList order{"pipewire", "asio", "core", "wasapi", "pulse", "alsa", "jack"}; const int i = int(order.indexOf(key(id))); return i < 0 ? 99 : i; }
}  // namespace

QString audioSystem(const QString& id) {
  static const QHash<QString, QString> names{{"pipewire", "PipeWire"}, {"jack", "JACK"}, {"pulse", "PulseAudio"}, {"alsa", QObject::tr("ALSA (straight to the card)")}, {"core", "Core Audio"}, {"wasapi", "Windows (WASAPI)"}, {"asio", QObject::tr("ASIO (the card's own driver)")}};
  return names.value(key(id), key(id));
}
json audioDevices(AppContext* ctx) {
  const json all = json::parse(ctx->engine->engine().listDevices(), nullptr, false);
  std::vector<json> v;
  if (all.is_array()) for (const json& d : all) if (jx::s(d, "id") != "null") v.push_back(d);
  std::stable_sort(v.begin(), v.end(), [](const json& a, const json& b) { return rank(jx::q(a, "id")) < rank(jx::q(b, "id")); });
  json out = json::array();
  for (json& d : v) out.push_back(std::move(d));
  return out;
}
void chooseAudio(const json& d, bool input) {
  QSettings q;
  const QString id = jx::q(d, "id"), mine = input ? "audio/input" : "audio/output", other = input ? "audio/output" : "audio/input";
  q.setValue(mine, id);
  // Both ways go through the same system: the other one goes back to the default when it was of another
  if (const QString o = q.value(other).toString(); !id.isEmpty() && !o.isEmpty() && key(o) != key(id)) q.setValue(other, QString());
  if (key(id) == "asio") q.setValue(other, id);
  const int n = jx::i(d, input ? "inputChannels" : "outputChannels", 2);
  q.setValue(input ? "audio/inputs" : "audio/outputs", std::clamp(n, input ? 0 : 2, 64));
  if (key(id) == "asio") q.setValue(input ? "audio/outputs" : "audio/inputs", 64);
  if (!input) q.remove("audio/links");
}

void restoreAudioLinks() {
#ifdef TRAM_HAS_JACK
  const QVariant kept = QSettings().value("audio/links");
  if (!kept.isValid() || !jack::outputs()) return;
  const QStringList want = kept.toStringList();
  for (const auto& [o, port] : jack::links()) if (!want.contains(QStringLiteral("%1\t%2").arg(o).arg(QString::fromStdString(port)))) jack::link(o, port, false);
  for (const QString& w : want) jack::link(w.section('\t', 0, 0).toInt(), w.section('\t', 1).toStdString(), true);
#endif
}

#ifdef TRAM_HAS_JACK
static void fillLinks(QMenu* m) {
  m->clear();
  const int n = jack::outputs();
  const auto to = jack::targets();
  const auto now = jack::links();
  if (!n || to.empty()) { m->addAction(QObject::tr("Nothing to connect to"))->setEnabled(false); return; }
  auto linked = [now](int o, const std::string& p) { return std::find(now.begin(), now.end(), std::pair{o, p}) != now.end(); };
  for (int o = 0; o < n; o += 2) {
    QMenu* s = n > 2 ? m->addMenu(o + 1 < n ? QObject::tr("Outputs %1 and %2").arg(o + 1).arg(o + 2) : QObject::tr("Output %1").arg(o + 1)) : m;
    for (const auto& t : to) for (size_t i = 0; i < t.ports.size(); i += 2) {
      const std::string l = t.ports[i], r = i + 1 < t.ports.size() ? t.ports[i + 1] : l;
      QString name = QString::fromStdString(t.name).replace('&', "&&");
      if (t.ports.size() > 2) name += i + 1 < t.ports.size() ? QStringLiteral("  %1-%2").arg(i + 1).arg(i + 2) : QStringLiteral("  %1").arg(i + 1);
      QAction* a = s->addAction(name);
      a->setCheckable(true);
      a->setChecked(linked(o, l) && (o + 1 >= n || linked(o + 1, r)));
      QObject::connect(a, &QAction::triggered, m, [=](bool on) {
        jack::link(o, l, on);
        if (o + 1 < n) jack::link(o + 1, r, on);
        QStringList keep;
        for (const auto& [k, port] : jack::links()) keep << QStringLiteral("%1\t%2").arg(k).arg(QString::fromStdString(port));
        QSettings().setValue("audio/links", keep);
      });
    }
  }
}
#endif

QMenu* createAudioMenu(AppContext* ctx, QWidget* parent, std::function<void()> restart) {
  auto* m = new QMenu(QObject::tr("Au&dio"), parent);
  m->setObjectName("audioMenu");
  for (const bool input : {false, true}) {
    QMenu* s = m->addMenu(input ? QObject::tr("Input device") : QObject::tr("Output device"));
    s->setObjectName(input ? "audioInput" : "audioOutput");
    s->setToolTipsVisible(true);
    QObject::connect(s, &QMenu::aboutToShow, s, [=] {
      s->clear();
      delete s->findChild<QActionGroup*>();
      auto* g = new QActionGroup(s);
      const QString now = QSettings().value(input ? "audio/input" : "audio/output").toString();
      bool found = false;
      auto put = [&](const QString& name, const json& d) {
        QAction* a = g->addAction(s->addAction(QString(name).replace('&', "&&")));
        a->setCheckable(true);
        a->setChecked(jx::q(d, "id") == now);
        found |= a->isChecked();
        QObject::connect(a, &QAction::triggered, s, [=] { chooseAudio(d, input); restart(); });
      };
      put(QObject::tr("System default"), json());
      QString under;
      for (const json& d : audioDevices(ctx)) {
        if (jx::i(d, input ? "inputChannels" : "outputChannels") <= 0) continue;
        if (const QString k = audioSystem(jx::q(d, "id")); k != under) { s->addSection(k); under = k; }
        put(jx::q(d, "name"), d);
      }
      if (!found) { s->addSeparator(); QAction* a = s->addAction(QObject::tr("%1 (not connected)").arg(now.section(':', 1))); a->setCheckable(true); a->setChecked(true); a->setEnabled(false); }
#ifdef TRAM_HAS_JACK
      if (jack::missing()) { s->addSeparator(); s->addAction(QObject::tr("For PipeWire, install the package pipewire-jack"))->setEnabled(false); }
#endif
    });
  }
  auto numbers = [=](const QString& title, const char* name, const char* k, const QList<int>& v, int def, std::function<QString(int)> text) {
    QMenu* s = m->addMenu(title);
    s->setObjectName(name);
    QObject::connect(s, &QMenu::aboutToShow, s, [=] {
      s->clear();
      const int now = QSettings().value(k, def).toInt();
      for (int x : v) {
        QAction* a = s->addAction(text(x));
        a->setCheckable(true);
        a->setChecked(x == now);
        QObject::connect(a, &QAction::triggered, s, [=] { QSettings().setValue(k, x); restart(); });
      }
    });
  };
  numbers(QObject::tr("Buffer"), "audioBuffer", "audio/bufferFrames", {64, 128, 256, 512, 1024, 2048}, 256, [](int x) { return QObject::tr("%1 samples (%2 ms)").arg(x).arg(1000. * x / QSettings().value("audio/sampleRate", 48000).toInt(), 0, 'f', 1); });
  numbers(QObject::tr("Sample rate"), "audioRate", "audio/sampleRate", {44100, 48000, 88200, 96000, 192000}, 48000, [](int x) { return QStringLiteral("%1 kHz").arg(x / 1000.); });
#ifdef TRAM_HAS_JACK
  QMenu* p = m->addMenu(QObject::tr("PipeWire connections"));
  p->setObjectName("audioLinks");
  QObject::connect(p, &QMenu::aboutToShow, p, [p] { fillLinks(p); });
  QObject::connect(m, &QMenu::aboutToShow, p, [p] { p->menuAction()->setVisible(jack::outputs() > 0); p->setTitle(jack::pipewire() ? QObject::tr("PipeWire connections") : QObject::tr("JACK connections")); });
#endif
  m->addSeparator();
  for (const char* id : {"tools.audioRestart", "tools.options"}) QObject::connect(m->addAction(ctx->commands.value(id).title), &QAction::triggered, m, [ctx, id] { ctx->run(id); });
  return m;
}
}  // namespace tram::shell
