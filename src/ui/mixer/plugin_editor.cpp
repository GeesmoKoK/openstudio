#include "plugin_editor.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollArea>
#include <QFileDialog>
#include <QMimeData>
#include <QDropEvent>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <complex>
#include <map>
#include "controls.h"
#include "mixer_ops.h"
#include "ui/midi_links.h"
#include "sonora/processor_registry.h"

namespace tram {
using namespace ui;
namespace ui {
// ---------------------------------------------------------------- parameters
// Same ParamInfo that listProcessors{params:true} returns, read for one processor: asking for all of them would
// instantiate every scanned VST3.
const std::vector<Param>& pluginParams(const std::string& pid) {
  static std::map<std::string, std::vector<Param>> cache;
  auto it = cache.find(pid);
  if (it != cache.end()) return it->second;
  std::vector<Param> v;
  if (auto pr = sonora::ProcessorRegistry::create(pid))
    for (int i = 0; i < pr->paramCount(); ++i) {
      const auto x = pr->paramInfo(i);
      v.push_back({x.id, QString::fromUtf8(x.name ? x.name : ""), QString::fromUtf8(x.unit ? x.unit : ""), x.min, x.max, x.def, x.stepped, x.steps});
    }
  if (v.empty()) { static const std::vector<Param> none; return none; }  // may be registered later (plug-in scan)
  return cache[pid] = std::move(v);
}
double fxParam(const json& slot, const Param& p) {
  const json& m = jo(slot, "params");
  for (const std::string& k : {std::to_string(p.id), s(p.name)}) if (auto it = m.find(k); it != m.end() && it->is_number()) return it->get<double>();
  return p.def;
}
void setFxParam(json& slot, const Param& p, double v) {
  json& m = obj(slot, "params");
  m.erase(s(p.name));
  m[std::to_string(p.id)] = std::clamp(v, p.min, p.max);
}
std::vector<PluginInfo> pluginList(AppContext* ctx) {
  std::vector<PluginInfo> v;
  const json r = ctx->engine->command({{"op", "listProcessors"}});
  const QStringList hidden = hiddenPlugins();
  for (const auto& x : ja(r, "processors")) if (!hidden.contains(jq(x, "id"))) v.push_back({js(x, "id"), jq(x, "name").section(" (", 0, 0), jq(x, "category"), jv(x, "instrument", false)});
  return v;
}
QStringList paramChoices(const std::string& pid, const Param& p) {
  static const QStringList sync = {"Free", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/2 dot", "1/4 dot", "1/8 dot", "1/16 dot", "1/2 trip", "1/4 trip", "1/8 trip", "1/16 trip"};
  static const QStringList lfo = {"Sine", "Triangle", "Square", "Saw"}, keys = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  static const std::map<std::string, QStringList> t = {
      {"sonora.eq8/Type", {"Bell", "Low shelf", "High shelf", "Low cut", "High cut", "Notch", "Band pass", "All pass"}},
      {"sonora.eq8/Slope", {"6 dB", "12 dB", "18 dB", "24 dB", "36 dB", "48 dB", "72 dB", "96 dB"}},
      {"sonora.eq8/Mode", {"Stereo", "Mid", "Side", "Left", "Right"}},
      {"sonora.eq8/Dyn Mode", {"Static", "Above", "Below"}},
      {"sonora.comp/Style", {"Clean", "Opto", "FET"}}, {"sonora.comp/Detector", {"Peak", "RMS"}},
      {"sonora.gate/Mode", {"Gate", "Expander"}}, {"sonora.deesser/Mode", {"Full band", "Split"}},
      {"sonora.delay/Mode", {"Stereo", "Ping-pong", "Tape"}},
      {"sonora.saturator/Type", {"Soft", "Hard", "Tube", "Fold", "Sine", "Rectify"}},
      {"sonora.rotary/Speed", {"Stop", "Slow", "Fast"}},
      {"sonora.pitch/Quality", {"Low latency", "High"}},
      {"sonora.vocoder/Carrier", {"Internal", "Sidechain", "Noise"}},
      {"sonora.filter/Mode", {"Low 12", "Low 24", "High 12", "High 24", "Band", "Notch", "Peak", "All pass", "Ladder"}},
      {"sonora.testtone/Waveform", {"Sine", "Square", "Saw", "Triangle", "Sweep", "White", "Pink", "Brown", "Impulse", "Silence"}},
      {"sonora.noisegen/Color", {"White", "Pink", "Brown", "Blue"}},
      {"sonora.metronome/Sound", {"Click", "Wood", "Hat", "Beep"}},
      {"sonora.synth/Filter Mode", {"Low", "Band", "High"}},
      {"sonora.synth/Arp Mode", {"Up", "Down", "Up-down", "Random", "Played"}},
      {"sonora.autotune/Scale", {"Chromatic", "Major", "Minor", "Harmonic minor", "Major pent.", "Minor pent.", "Dorian", "Mixolydian", "Blues", "Custom"}},
      {"sonora.spectrum/FFT Size", {"1024", "2048", "4096", "8192"}}, {"sonora.spectrum/Channel", {"Mid", "Left", "Right", "Side"}}};
  static const QRegularExpression band("^B\\d ");
  QString n = p.name;
  if (pid == "sonora.eq8") n.remove(band);
  if (auto it = t.find(pid + "/" + s(n)); it != t.end()) return it->second;
  if ((n.contains("Sync") && p.steps == 15)) return sync;
  static const QRegularExpression mod("^Mod\\d (Source|Dest)$");
  if (const auto m = mod.match(n); m.hasMatch() && pid == "sonora.synth")
    return m.captured(1) == "Source" ? QStringList{"Off", "LFO 1", "LFO 2", "Filter env", "Velocity", "Mod wheel", "Key", "Amp env"} : QStringList{"Off", "Pitch", "Cutoff", "Resonance", "Level", "Wave 1", "Wave 2", "Pan", "Detune"};
  if (n == "Key" && p.steps == 12) return keys;
  if (n.endsWith("Shape") && p.steps == 4) return lfo;
  return {};
}
QString paramText(const std::string& pid, const Param& p, double v) {
  if (p.stepped) {
    const QStringList c = paramChoices(pid, p);
    const int i = qRound(v - p.min);
    if (i >= 0 && i < c.size()) return c[i];
    if (p.steps == 2) return v > .5 ? "On" : "Off";
    return QString::number(qRound(v)) + (p.unit.isEmpty() ? "" : " " + p.unit);
  }
  if (p.unit == "Hz") return v >= 1000 ? QString::number(v / 1000, 'f', v >= 10000 ? 1 : 2) + " kHz" : QString::number(v, 'f', v < 10 ? 2 : 0) + " Hz";
  if (p.unit == ":1") return QString::number(v, 'f', 1) + ":1";
  const double span = p.max - p.min;
  return QString::number(v, 'f', span >= 200 ? 0 : span > 10 ? 1 : 2) + (p.unit.isEmpty() ? "" : " " + p.unit);
}

// ---------------------------------------------------------------- curves
namespace {
double named(const json& slot, const char* pid, const char* name) {
  for (const Param& p : pluginParams(pid)) if (p.name == name) return fxParam(slot, p);
  return 0;
}
const Param* paramBy(const std::string& pid, const QString& name) { for (const Param& p : pluginParams(pid)) if (p.name == name) return &p; return nullptr; }
constexpr int kEqBase = 3, kEqStride = 11;  // docs/dsp.md: stable parameter order
double eqP(const json& slot, int band, int k) { const auto& v = pluginParams("sonora.eq8"); const size_t i = kEqBase + band * kEqStride + k; return i < v.size() ? fxParam(slot, v[i]) : 0; }
// second-order section with the bilinear transform, magnitude at w
double rbj(int type, double sr, double f, double q, double gainDb, double w) {
  f = std::clamp(f, 5.0, sr * .49); q = std::max(q, .05);
  const double w0 = 2 * M_PI * f / sr, c = std::cos(w0), al = std::sin(w0) / (2 * q), A = std::pow(10, gainDb / 40), r = 2 * std::sqrt(A) * al;
  double b[3], a[3];
  auto set = [&](double b0, double b1, double b2, double a0, double a1, double a2) { b[0] = b0; b[1] = b1; b[2] = b2; a[0] = a0; a[1] = a1; a[2] = a2; };
  switch (type) {
    case 0: set(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A); break;
    case 1: set(A * (A + 1 - (A - 1) * c + r), 2 * A * (A - 1 - (A + 1) * c), A * (A + 1 - (A - 1) * c - r), A + 1 + (A - 1) * c + r, -2 * (A - 1 + (A + 1) * c), A + 1 + (A - 1) * c - r); break;
    case 2: set(A * (A + 1 + (A - 1) * c + r), -2 * A * (A - 1 + (A + 1) * c), A * (A + 1 + (A - 1) * c - r), A + 1 - (A - 1) * c + r, 2 * (A - 1 - (A + 1) * c), A + 1 - (A - 1) * c - r); break;
    case 5: set(1, -2 * c, 1, 1 + al, -2 * c, 1 - al); break;
    case 6: set(al, 0, -al, 1 + al, -2 * c, 1 - al); break;
    default: return 1;
  }
  const std::complex<double> z = std::polar(1.0, -w);
  return std::abs((b[0] + b[1] * z + b[2] * z * z) / (a[0] + a[1] * z + a[2] * z * z));
}
}  // namespace
double eqResponseDb(const json& slot, double freq, double sr) {
  static const int order[8] = {1, 2, 3, 4, 6, 8, 12, 16};
  double m = 1;
  const double w = 2 * M_PI * std::min(freq, sr * .4999) / sr;
  for (int b = 0; b < 8; ++b) {
    if (eqP(slot, b, 0) < .5) continue;
    const int type = int(eqP(slot, b, 1) + .5);
    const double f = std::clamp(eqP(slot, b, 2), 5.0, sr * .49);
    if (type == 3 || type == 4) {  // Butterworth through the bilinear transform
      const double x = std::tan(w / 2) / std::tan(M_PI * f / sr), n = 2 * order[std::clamp(int(eqP(slot, b, 5) + .5), 0, 7)];
      m *= 1 / std::sqrt(1 + std::pow(type == 4 ? x : 1 / std::max(x, 1e-9), n));
    } else m *= rbj(type, sr, f, eqP(slot, b, 4), eqP(slot, b, 3), w);
  }
  return toDb(m) + named(slot, "sonora.eq8", "Output Gain");
}
double dynamicsOutDb(const json& slot, double in) {
  const std::string pid = js(slot, "pluginId");
  auto P = [&](const char* n) { return named(slot, pid.c_str(), n); };
  if (pid == "sonora.comp") {
    const double thr = P("Threshold"), sl = 1 - 1 / std::max(P("Ratio"), 1.0), over = in - thr, knee = std::max(P("Knee"), int(P("Style") + .5) == 1 ? 6.0 : 0.0);
    double gr = over > 0 ? sl * over : 0;
    if (knee > .01 && 2 * std::fabs(over) < knee) gr = sl * (over + knee / 2) * (over + knee / 2) / (2 * knee);
    const double mk = P("Auto Makeup") > .5 ? -thr * sl * .5 : P("Makeup"), post = mk + P("Output"), mix = P("Mix") / 100;
    return toDb(toGain(std::max(in, kFloorDb + .001)) * ((1 - mix) + mix * std::pow(10, -gr / 20))) + post;
  }
  if (pid == "sonora.gate") {
    const double under = P("Threshold") - in, range = P("Range");
    if (under <= 0) return in;
    return in - (P("Mode") > .5 ? std::min(under * (P("Ratio") - 1), range) : range);
  }
  if (pid == "sonora.limiter") return std::min(in + P("Input Gain"), P("Ceiling")) + P("Output");
  return in;
}
double reverbLevelDb(const json& slot, double t, bool low) {
  auto P = [&](const char* n) { return named(slot, "sonora.reverb", n); };
  const double pre = P("Predelay") / 1000 + .0297 * P("Size");
  if (t < pre) return -200;
  return P("Freeze") > .5 ? 0 : -60 * (t - pre) / (P("Decay") * (low ? P("Bass Decay x") : 1));
}
bool hasGraph(const std::string& p) { return p == "sonora.eq8" || p == "sonora.comp" || p == "sonora.gate" || p == "sonora.limiter" || p == "sonora.reverb"; }

// ---------------------------------------------------------------- graph widget
namespace {
class Graph : public QWidget {
 public:
  Graph(AppContext* c, std::string t, std::string f, QWidget* p) : QWidget(p), ctx_(c), track_(std::move(t)), fx_(std::move(f)) {
    setMinimumSize(120, 90);
    setObjectName("graph");
    setMouseTracking(true);
    connect(c->doc, &Doc::changed, this, [this] { update(); });
    if (const json* x = slot()) pid_ = js(*x, "pluginId");
    setAccessibleName(pid_ == "sonora.eq8" ? QObject::tr("Equalizer curve") : pid_ == "sonora.reverb" ? QObject::tr("Reverb decay") : QObject::tr("Level curve"));
  }
  std::function<void(int)> bandPicked;

 private:
  AppContext* ctx_;
  std::string track_, fx_, pid_;
  int band_ = -1;
  const json* slot() const { const json* t = Doc::track(ctx_->doc->p(), track_); return t ? mix::slot(*t, fx_) : nullptr; }
  bool small() const { return width() < 240; }
  // EQ axes
  double xf(double f) const { return std::log(f / 20) / std::log(1000) * width(); }
  double fx(double x) const { return 20 * std::pow(1000, std::clamp(x / width(), 0.0, 1.0)); }
  double yg(double db) const { return height() / 2.0 - db / 27 * height() / 2; }
  double gy(double y) const { return std::clamp((height() / 2.0 - y) / (height() / 2.0) * 27, -24.0, 24.0); }
  // dynamics axes: -60..0 dB
  double xd(double db) const { return (db + 60) / 60 * width(); }
  double yd(double db) const { return -db / 60 * height(); }
  double seconds() const { const json* x = slot(); return x ? std::max(.5, named(*x, "sonora.reverb", "Decay") * std::max(1.0, named(*x, "sonora.reverb", "Bass Decay x")) + .3) : 1; }

  void set(std::initializer_list<std::pair<const Param*, double>> v) {
    ctx_->doc->edit("Change " + (v.begin()->first ? v.begin()->first->name : QString()), [&](json& j) { json* t = Doc::track(j, track_); if (json* x = t ? mix::slot(*t, fx_) : nullptr) for (auto& [p, val] : v) if (p) setFxParam(*x, *p, val); }, "graph." + q(fx_) + QString::number(band_));
  }
  const Param* bandParam(int b, int k) const { return &pluginParams("sonora.eq8")[kEqBase + b * kEqStride + k]; }
  QPointF node(const json& x, int b) const { const int type = int(eqP(x, b, 1) + .5); return {xf(std::max(20.0, eqP(x, b, 2))), yg(type <= 2 ? eqP(x, b, 3) : 0)}; }

  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.fillRect(rect(), theme::bg);
    const json* x = slot();
    if (!x) return;
    QFont f = font(); f.setPixelSize(9); g.setFont(f);
    const double alpha = jv(*x, "bypass", false) ? .35 : 1;
    if (pid_ == "sonora.eq8") {
      for (double h : {50., 100., 200., 500., 1000., 2000., 5000., 10000.}) {
        g.setPen(QPen(theme::grid, 1)); g.drawLine(QPointF(xf(h), 0), QPointF(xf(h), height()));
        if (!small()) { g.setPen(theme::dim); g.drawText(QPointF(xf(h) + 2, height() - 3), h >= 1000 ? QString::number(h / 1000) + "k" : QString::number(h)); }
      }
      for (int d = -18; d <= 18; d += 6) { g.setPen(QPen(d ? theme::grid : theme::dim.darker(160), 1)); g.drawLine(QPointF(0, yg(d)), QPointF(width(), yg(d))); if (!small() && d) { g.setPen(theme::dim); g.drawText(QPointF(2, yg(d) - 2), QString::number(d)); } }
      QPainterPath c;
      for (int px = 0; px <= width(); px += 2) { const double y = std::clamp(yg(eqResponseDb(*x, fx(px))), -5.0, height() + 5.0); px ? c.lineTo(px, y) : c.moveTo(px, y); }
      QPainterPath fill = c; fill.lineTo(width(), yg(0)); fill.lineTo(0, yg(0)); fill.closeSubpath();
      g.setOpacity(alpha);
      QColor a = theme::accent; a.setAlpha(50); g.fillPath(fill, a);
      g.setPen(QPen(theme::accent, 2)); g.setBrush(Qt::NoBrush); g.drawPath(c);
      if (small()) return;
      for (int b = 0; b < 8; ++b) {
        const bool on = eqP(*x, b, 0) > .5;
        const QPointF n = node(*x, b);
        g.setPen(QPen(b == band_ ? theme::text : theme::line, 1.5));
        g.setBrush(on ? theme::solo : theme::raised);
        g.drawPolygon(QPolygonF({n + QPointF(0, -9), n + QPointF(9, 0), n + QPointF(0, 9), n + QPointF(-9, 0)}));
        g.setPen(on ? theme::line : theme::dim);
        g.drawText(QRectF(n.x() - 8, n.y() - 8, 16, 16), Qt::AlignCenter, QString::number(b + 1));
      }
    } else if (pid_ == "sonora.reverb") {
      const double T = seconds();
      auto X = [&](double t) { return t / T * width(); };
      auto Y = [&](double db) { return 6 + -db / 66 * (height() - 6); };
      const double st = T > 12 ? 5 : T > 4 ? 1 : T > 1.5 ? .5 : .1;
      for (double t = st; t < T; t += st) { g.setPen(theme::grid); g.drawLine(QPointF(X(t), 0), QPointF(X(t), height())); if (!small()) { g.setPen(theme::dim); g.drawText(QPointF(X(t) + 2, height() - 3), QString::number(t, 'g', 3) + " s"); } }
      g.setPen(QPen(theme::dim, 1, Qt::DotLine)); g.drawLine(QPointF(0, Y(-60)), QPointF(width(), Y(-60)));
      g.setOpacity(alpha);
      for (bool low : {true, false}) {
        QPolygonF s0; double first = -1;
        for (double t = 0; t <= T; t += T / 200) { const double db = reverbLevelDb(*x, t, low); if (db < -190) continue; if (first < 0) { first = t; s0 << QPointF(X(t), height()); } s0 << QPointF(X(t), Y(std::max(db, -66.0))); }
        s0 << QPointF(s0.isEmpty() ? 0 : s0.last().x(), height());
        QColor c = low ? theme::meter : theme::accent; g.setPen(QPen(c, 1.6)); c.setAlpha(55); g.setBrush(c); g.drawPolygon(s0);
      }
      const double pre = named(*x, "sonora.reverb", "Predelay") / 1000, sz = named(*x, "sonora.reverb", "Size"), er = named(*x, "sonora.reverb", "Early Refl");
      g.setPen(QPen(theme::solo, 2));  // the engine's six early taps
      const double tap[6] = {.0113, .0173, .0237, .0307, .0391, .0457}, lv[6] = {.8, .7, .6, .5, .45, .4};
      for (int i = 0; i < 6; ++i) { const double y = Y(std::clamp(er + toDb(lv[i]), -66.0, 0.0)); g.drawLine(QPointF(X(pre + tap[i] * sz), height()), QPointF(X(pre + tap[i] * sz), y)); }
      g.setPen(QPen(theme::text, 1)); g.drawLine(QPointF(X(pre), 0), QPointF(X(pre), height()));
      if (!small()) { g.setPen(theme::text); g.drawText(QRectF(0, 4, width() - 6, 14), Qt::AlignRight, tr("RT60 %1 s   low %2 s   predelay %3 ms").arg(named(*x, "sonora.reverb", "Decay"), 0, 'f', 2).arg(named(*x, "sonora.reverb", "Decay") * named(*x, "sonora.reverb", "Bass Decay x"), 0, 'f', 2).arg(pre * 1000, 0, 'f', 0)); }
    } else {
      for (int d = -50; d < 0; d += 10) { g.setPen(theme::grid); g.drawLine(QPointF(xd(d), 0), QPointF(xd(d), height())); g.drawLine(QPointF(0, yd(d)), QPointF(width(), yd(d))); if (!small()) { g.setPen(theme::dim); g.drawText(QPointF(xd(d) + 2, height() - 3), QString::number(d)); } }
      g.setPen(QPen(theme::dim, 1, Qt::DashLine)); g.drawLine(QPointF(0, height()), QPointF(width(), 0));
      QPolygonF c;
      for (double d = -60; d <= 0; d += .5) c << QPointF(xd(d), std::clamp(yd(dynamicsOutDb(*x, d)), -5.0, height() + 5.0));
      g.setOpacity(alpha);
      QPolygonF area = c; area << QPointF(width(), height()) << QPointF(0, height());
      QColor a = theme::accent; a.setAlpha(45); g.setPen(Qt::NoPen); g.setBrush(a); g.drawPolygon(area);
      g.setPen(QPen(theme::accent, 2)); g.drawPolyline(c);
      const double thr = pid_ == "sonora.limiter" ? named(*x, "sonora.limiter", "Ceiling") : named(*x, pid_.c_str(), "Threshold");
      g.setPen(QPen(theme::solo, 1, Qt::DotLine)); g.drawLine(QPointF(xd(thr), 0), QPointF(xd(thr), height()));
    }
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (small() || e->button() != Qt::LeftButton) { e->ignore(); return; }
    const json* x = slot();
    if (!x) return;
    band_ = 99;
    if (pid_ == "sonora.eq8") {
      double best = 18;
      band_ = -1;
      for (int b = 0; b < 8; ++b) { const double d = QLineF(node(*x, b), e->position()).length(); if (d < best) { best = d; band_ = b; } }
      if (band_ >= 0 && bandPicked) bandPicked(band_);
    }
    update();
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!(e->buttons() & Qt::LeftButton) || band_ < 0) return;
    const json* x = slot();
    if (!x) return;
    const QPointF p = e->position();
    if (pid_ == "sonora.eq8") {
      const int type = int(eqP(*x, band_, 1) + .5);
      if (type <= 2) set({{bandParam(band_, 2), fx(p.x())}, {bandParam(band_, 3), gy(p.y())}, {bandParam(band_, 0), 1}});
      else set({{bandParam(band_, 2), fx(p.x())}, {bandParam(band_, 0), 1}});
    } else if (pid_ == "sonora.reverb") {
      if (span_ <= 0) span_ = seconds();  // keep the time axis steady during the drag
      set({{paramBy(pid_, "Decay"), std::max(.1, p.x() / width() * span_)}});
    } else if (pid_ == "sonora.limiter") set({{paramBy(pid_, "Ceiling"), p.x() / width() * 60 - 60}});
    else if (pid_ == "sonora.comp") { const double in = p.x() / width() * 60 - 60; set({{paramBy(pid_, "Threshold"), in}, {paramBy(pid_, "Ratio"), std::clamp(1 + std::pow(std::clamp(p.y() / height(), 0.0, 1.0) * 4.4, 2), 1.0, 20.0)}}); }
    else set({{paramBy(pid_, "Threshold"), p.x() / width() * 60 - 60}});
  }
  void mouseReleaseEvent(QMouseEvent*) override { span_ = 0; ctx_->doc->endMerge(); }
  void mouseDoubleClickEvent(QMouseEvent*) override { const json* x = slot(); if (x && pid_ == "sonora.eq8" && band_ >= 0 && band_ < 8) { set({{bandParam(band_, 0), eqP(*x, band_, 0) > .5 ? 0 : 1}}); ctx_->doc->endMerge(); } }
  void wheelEvent(QWheelEvent* e) override {
    const json* x = slot();
    if (small() || !x || pid_ != "sonora.eq8" || band_ < 0) { e->ignore(); return; }
    set({{bandParam(band_, 4), eqP(*x, band_, 4) * (e->angleDelta().y() > 0 ? 1.12 : 1 / 1.12)}});
    ctx_->doc->endMerge();
  }
  double span_ = 0;
};

struct Factory { const char* pid; const char* name; std::vector<std::pair<const char*, double>> v; };
const std::vector<Factory>& factory() {  // our own starting points
  static const std::vector<Factory> f = {
      {"sonora.eq8", "Voice, open", {{"B1 Enable", 1}, {"B1 Freq", 85}, {"B3 Freq", 320}, {"B3 Gain", -2.5}, {"B3 Q", 1.1}, {"B5 Freq", 3200}, {"B5 Gain", 2}, {"B7 Freq", 11000}, {"B7 Gain", 3}}},
      {"sonora.eq8", "Low end tidy", {{"B1 Enable", 1}, {"B1 Freq", 32}, {"B2 Freq", 95}, {"B2 Gain", 2}, {"B3 Freq", 260}, {"B3 Gain", -3}}},
      {"sonora.eq8", "Telephone", {{"B1 Enable", 1}, {"B1 Freq", 420}, {"B1 Slope", 5}, {"B8 Enable", 1}, {"B8 Freq", 3300}, {"B8 Slope", 5}, {"B4 Freq", 1400}, {"B4 Gain", 5}}},
      {"sonora.comp", "Gentle bus", {{"Threshold", -16}, {"Ratio", 2}, {"Attack", 30}, {"Release", 180}, {"Knee", 10}, {"Makeup", 2}}},
      {"sonora.comp", "Steady voice", {{"Threshold", -24}, {"Ratio", 3.5}, {"Attack", 6}, {"Release", 110}, {"Style", 1}, {"Makeup", 5}}},
      {"sonora.comp", "Parallel squash", {{"Threshold", -38}, {"Ratio", 12}, {"Attack", 1}, {"Release", 60}, {"Style", 2}, {"Mix", 40}, {"Makeup", 10}}},
      {"sonora.reverb", "Small tiled room", {{"Size", .6}, {"Decay", .7}, {"Predelay", 4}, {"Damping", 9500}, {"Early Refl", -3}, {"Mix", 20}}},
      {"sonora.reverb", "Stone hall", {{"Size", 2}, {"Decay", 4.2}, {"Predelay", 32}, {"Damping", 5200}, {"Bass Decay x", 1.3}, {"Mix", 28}}},
      {"sonora.reverb", "Send, bright plate", {{"Size", 1}, {"Decay", 1.9}, {"Predelay", 12}, {"Damping", 14000}, {"Low Cut", 220}, {"Mix", 100}}},
      {"sonora.delay", "Quarter and dotted", {{"Sync L", 3}, {"Sync R", 9}, {"Feedback", 35}, {"Mix", 25}, {"High Cut", 6000}}},
      {"sonora.gate", "Drum tighten", {{"Threshold", -32}, {"Attack", .3}, {"Hold", 60}, {"Release", 120}, {"Range", 40}}}};
  return f;
}
}  // namespace
QWidget* createPluginGraph(AppContext* c, const std::string& t, const std::string& f, QWidget* p) { return new Graph(c, t, f, p); }
}  // namespace ui

// ================================================================ editor
namespace {
class PluginEditor;
QPointer<QWidget>& activeEditor() { static QPointer<QWidget> a; return a; }

class ChainButton : public QToolButton {  // gives way when there are many; the name is cut short, not the window made wide
 public:
  using QToolButton::QToolButton;
  int place = 0;
  QSize minimumSizeHint() const override { return {24, QToolButton::minimumSizeHint().height()}; }
 protected:
  void paintEvent(QPaintEvent*) override {
    QStylePainter g(this);
    QStyleOptionToolButton o;
    initStyleOption(&o);
    o.text = fontMetrics().elidedText(text(), Qt::ElideRight, width() - 14);
    if (o.text.size() < 5 && o.text != text()) o.text = QString::number(place);  // too little left of the name to tell them apart
    g.drawComplexControl(QStyle::CC_ToolButton, o);
  }
};
class PluginEditor : public QWidget {
 public:
  PluginEditor(AppContext* c, const QString& track, const QString& fx, QWidget* parent, std::function<void(const QString&)> show) : QWidget(parent), show_(std::move(show)), ctx_(c), track_(s(track)), fx_(s(fx)), keys_(c, {"plugin."}) {
    setObjectName("pluginEditor");
    setStyleSheet(ui::styleSheet());
    setFocusPolicy(Qt::ClickFocus);
    setAutoFillBackground(true);
    QPalette pal = palette(); pal.setColor(QPalette::Window, theme::panel); setPalette(pal);
    activeEditor() = this;
    commands(c);
    build();
    connect(c->doc, &Doc::changed, this, [this] { sync(); });
  }
  const json* slot() const { const json* t = Doc::track(ctx_->doc->p(), track_); return t ? mix::slot(*t, fx_) : nullptr; }
  void edit(const QString& n, const std::function<void(json&)>& fn, const QString& key = {}) {
    ctx_->doc->edit(n, [&](json& j) { json* t = Doc::track(j, track_); if (json* x = t ? mix::slot(*t, fx_) : nullptr) fn(*x); }, key);
  }
  json fullParams(const json& x) const { json m = json::object(); for (const Param& p : pluginParams(pid_)) m[std::to_string(p.id)] = fxParam(x, p); return m; }
  void flipAB() {
    edit("Compare A/B", [&](json& x) {
      const json cur = fullParams(x);
      json& e = obj(x, "extra");
      const json other = e.contains("abOther") ? e["abOther"] : cur;
      e["abOther"] = cur;
      e["abSide"] = js(e, "abSide", "A") == "A" ? "B" : "A";
      x["params"] = other;
    });
  }
  void copyAB() { edit("Copy to the other side", [&](json& x) { obj(x, "extra")["abOther"] = fullParams(x); }); }
  void bypass() { edit("Bypass insert", [](json& x) { x["bypass"] = !jv(x, "bypass", false); }); }
  void resetAll() { edit("Reset parameters", [&](json& x) { json m = json::object(); for (const Param& p : pluginParams(pid_)) m[std::to_string(p.id)] = p.def; x["params"] = m; x.erase("presetName"); }); }
  void copy() { if (slot()) copySettings(*slot()); }
  void paste() { if (canPasteSettings(pid_)) edit("Paste settings", [](json& x) { pasteSettings(x); }); else emit ctx_->message(QObject::tr("Copy the settings of another insert of this plug-in first")); }
  void setDefault(bool on) { if (QString e; slot() && !setDefaultPreset(pid_, on ? *slot() : json(), &e)) QMessageBox::warning(this, QObject::tr("Presets"), "The settings could not be stored: " + e); }
  void stepPreset(int d) { if (preset_->count() < 2) return; const int i = std::clamp(preset_->currentIndex() + d, 1, preset_->count() - 1); preset_->setCurrentIndex(i); loadPreset(i); }
  void savePreset() {
    auto* d = new QInputDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose); d->setWindowTitle(QObject::tr("Save preset")); d->setLabelText(QObject::tr("Preset name")); d->setTextValue(slot() ? jq(*slot(), "presetName") : "");
    connect(d, &QInputDialog::textValueSelected, this, [this](const QString& n) { if (!n.trimmed().isEmpty()) savePresetAs(n.trimmed()); });
    d->open();
  }
  // Presets belong to the user, not to the session: one file per plug-in. Those of older sessions are still offered.
  json library() const { return presetLibrary(pid_); }
  bool storeLibrary(const json& l) {
    QString e;
    if (storePresetLibrary(pid_, l, &e)) return true;
    QMessageBox::warning(this, QObject::tr("Presets"), "The preset could not be stored: " + e);
    return false;
  }
  json allPresets() const {  // library first; a session preset only when its name is free
    json l = library();
    for (const auto& o : ja(jo(jo(ctx_->doc->p(), "extra"), "pluginPresets"), pid_.c_str())) if (std::none_of(l.begin(), l.end(), [&](const json& x) { return js(x, "name") == js(o, "name"); })) l.push_back(o);
    return l;
  }
  void deletePreset() {
    const QString name = preset_->currentText();
    json l = library();
    const auto at = std::find_if(l.begin(), l.end(), [&](const json& o) { return jq(o, "name") == name; });
    if (at == l.end() || QMessageBox::question(this, QObject::tr("Delete preset"), "Delete the preset \"" + name + "\"? This cannot be undone.") != QMessageBox::Yes) return;
    l.erase(at);
    if (storeLibrary(l)) fillPresets();
  }
  void savePresetAs(const QString& name) {
    const json* x = slot();
    if (!x) return;
    const json m = fullParams(*x);
    json l = library();
    if (std::any_of(l.begin(), l.end(), [&](const json& o) { return jq(o, "name") == name; }) &&
        QMessageBox::question(this, QObject::tr("Save preset"), "There is already a preset called \"" + name + "\". Replace it in every session?") != QMessageBox::Yes) return;
    l.erase(std::remove_if(l.begin(), l.end(), [&](const json& o) { return jq(o, "name") == name; }), l.end());
    l.push_back({{"name", s(name)}, {"params", m}});
    if (!storeLibrary(l)) return;
    ctx_->doc->edit("Save preset", [&](json& j) {
      if (json* t = Doc::track(j, track_)) if (json* y = mix::slot(*t, fx_)) (*y)["presetName"] = s(name);
    });
  }

 protected:
  bool event(QEvent* e) override { if (e->type() == QEvent::WindowActivate || e->type() == QEvent::FocusIn || e->type() == QEvent::MouseButtonPress) activeEditor() = this; return keys_.handle(e) || QWidget::event(e); }

 private:
  static void commands(AppContext* c) {
    if (c->commands.contains("plugin.bypass")) return;
    auto add = [c](const char* id, const QString& t, const char* key, void (*fn)(PluginEditor*)) { c->add({id, "Plug-in", t, QKeySequence(key), [fn] { if (activeEditor()) fn(static_cast<PluginEditor*>(activeEditor().data())); }}); };
    add("plugin.bypass", "Bypass this plug-in", "B", [](PluginEditor* e) { e->bypass(); });
    add("plugin.ab.flip", "Switch between A and B", "A", [](PluginEditor* e) { e->flipAB(); });
    add("plugin.ab.copy", "Copy settings to the other side", "Shift+A", [](PluginEditor* e) { e->copyAB(); });
    add("plugin.reset", "Reset all parameters", "Ctrl+0", [](PluginEditor* e) { e->resetAll(); });
    add("plugin.preset.next", "Next preset", "]", [](PluginEditor* e) { e->stepPreset(1); });
    add("plugin.preset.previous", "Previous preset", "[", [](PluginEditor* e) { e->stepPreset(-1); });
    add("plugin.preset.delete", "Delete preset", "", [](PluginEditor* e) { e->deletePreset(); });
    add("plugin.settings.copy", "Copy settings", "Ctrl+C", [](PluginEditor* e) { e->copy(); });
    add("plugin.settings.paste", "Paste settings", "Ctrl+V", [](PluginEditor* e) { e->paste(); });
    add("plugin.preset.default", "Set as default", "", [](PluginEditor* e) { e->setDefault(true); });
    add("plugin.preset.clearDefault", "Clear default", "", [](PluginEditor* e) { e->setDefault(false); });
    add("plugin.preset.save", "Save preset...", "Ctrl+Shift+S", [](PluginEditor* e) { e->savePreset(); });
  }
  void loadPreset(int i) {
    if (i <= 0) return;
    const QString name = preset_->itemText(i);
    const QVariant v = preset_->itemData(i);
    edit("Load preset " + name, [&](json& x) {
      json m = json::object();
      for (const Param& p : pluginParams(pid_)) m[std::to_string(p.id)] = p.def;
      if (v.toInt() >= 0) { for (auto& [n, val] : factory()[v.toInt()].v) if (const Param* p = paramBy(pid_, n)) m[std::to_string(p->id)] = val; }
      else for (const json all = allPresets(); const auto& o : all) if (jq(o, "name") == name) m.update(jo(o, "params"));
      x["params"] = m;
      x["presetName"] = s(name);
    });
  }
  void fillPresets() {
    QStringList want{QObject::tr("No preset")};
    std::vector<int> data{-2};
    for (int i = 0; i < int(factory().size()); ++i) if (factory()[i].pid == pid_) { want << factory()[i].name; data.push_back(i); }
    for (const json all = allPresets(); const auto& o : all) { want << jq(o, "name"); data.push_back(-1); }
    QStringList have; for (int i = 0; i < preset_->count(); ++i) have << preset_->itemText(i);
    if (have != want) { preset_->clear(); for (int i = 0; i < want.size(); ++i) preset_->addItem(want[i], data[i]); }
    const json* x = slot();
    preset_->setCurrentIndex(x ? std::max(0, preset_->findText(jq(*x, "presetName"))) : 0);
  }
  static QString groupOf(const QString& n) {
    static const QRegularExpression re("^((?:Band|Osc|LFO|Mod|Op|B|P|V)\\d+)\\b");
    const auto m = re.match(n);
    return m.hasMatch() ? m.captured(1) : QString();
  }
  void build() {
    const json* x = slot();
    auto* v = new QVBoxLayout(this); v->setContentsMargins(8, 8, 8, 8); v->setSpacing(8);
    if (!x) { v->addWidget(new QLabel(QObject::tr("This insert no longer exists."))); return; }
    pid_ = js(*x, "pluginId");
    auto* chain = new QHBoxLayout; chain->setSpacing(2);  // the inserts of the channel, when there are more
    v->addLayout(chain);
    sync_.push_back([this, chain, was = json()](const json&) mutable {
      json now = json::array();
      for (const auto& o : ja(jo(*Doc::track(ctx_->doc->p(), track_), "fx"), "slots")) now.push_back({js(o, "id"), js(o, "name").empty() ? js(o, "pluginId") : js(o, "name")});
      if (now == was) return;
      was = now;
      while (QLayoutItem* i = chain->takeAt(0)) { if (i->widget()) i->widget()->deleteLater(); delete i; }
      if (now.size() < 2) return;
      for (const auto& o : now) {
        const QString id = q(o[0].get<std::string>());
        auto* b = new ChainButton(this); b->place = chain->count() + 1; b->setStyleSheet("padding:3px 4px"); b->setMinimumWidth(28); b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); b->setToolTip(plain(q(o[1].get<std::string>()))); b->setObjectName("chain." + id); b->setText(q(o[1].get<std::string>()).replace("&", "&&")); b->setCheckable(true); b->setChecked(s(id) == fx_);
        connect(b, &QToolButton::clicked, this, [this, b, id] { b->setChecked(s(id) == fx_); if (s(id) == fx_) return; if (show_) show_(id); else emit ctx_->openPlugin(q(track_), id); });
        chain->addWidget(b);
      }
      chain->addStretch();
    });
    auto* bar = new QHBoxLayout; bar->setSpacing(4);
    power_ = new Toggle("", theme::play, this); power_->setIconKind(Ico::Power); power_->setObjectName("power"); power_->setAccessibleName(QObject::tr("Active")); power_->setFixedSize(26, 22);
    connect(power_, &QAbstractButton::clicked, this, [this] { bypass(); });
    title_ = new QLabel; title_->setTextFormat(Qt::PlainText); title_->setStyleSheet("font-weight:bold;font-size:13px");
    preset_ = new QComboBox; preset_->setObjectName("preset"); preset_->setMinimumWidth(140); preset_->setAccessibleName(QObject::tr("Preset"));
    connect(preset_, &QComboBox::activated, this, [this](int i) { loadPreset(i); });
    bar->addWidget(power_); bar->addWidget(title_); bar->addSpacing(8); bar->addWidget(preset_);
    auto btn = [&](const char* id, int ico, const QString& t) { auto* b = cmdButton(ctx_, id, ico, t, this); bar->addWidget(b); connect(static_cast<QToolButton*>(b), &QToolButton::pressed, this, [this] { activeEditor() = this; }); return static_cast<QToolButton*>(b); };
    btn("plugin.preset.save", int(Ico::Plus), "");
    btn("plugin.preset.delete", int(Ico::Trash), "");
    auto* more = new QToolButton(this); more->setText("..."); more->setObjectName("more"); more->setAccessibleName(QObject::tr("Settings menu")); more->setToolTip(QObject::tr("Copy, paste, default")); more->setPopupMode(QToolButton::InstantPopup);
    auto* mm = new QMenu(more); more->setMenu(mm); bar->addWidget(more);
    connect(mm, &QMenu::aboutToShow, this, [this, mm] {
      mm->clear();
      for (const char* id : {"plugin.settings.copy", "plugin.settings.paste", "plugin.preset.default", "plugin.preset.clearDefault"}) {
        const Command c = ctx_->commands.value(id); auto* a = mm->addAction(c.title); a->setObjectName(id);
        connect(a, &QAction::triggered, this, [this, n = c.id] { activeEditor() = this; ctx_->run(n); });
        if (c.id == "plugin.settings.paste") a->setEnabled(canPasteSettings(pid_));
        if (c.id == "plugin.preset.clearDefault") a->setEnabled(hasDefaultPreset(pid_));
      }
    });
    bar->addSpacing(8);
    ab_ = btn("plugin.ab.flip", -1, "A"); btn("plugin.ab.copy", -1, "Copy across"); btn("plugin.reset", -1, "Reset");
    bar->addStretch();
    side_ = new QComboBox; side_->setObjectName("sidechain"); side_->setAccessibleName(QObject::tr("Sidechain source")); side_->setMinimumWidth(110);
    connect(side_, &QComboBox::activated, this, [this](int i) {
      const std::string src = s(side_->itemData(i).toString());
      ctx_->doc->edit("Sidechain source", [&](json& j) { if (!mix::setSidechain(j, track_, fx_, src)) return; json* y = mix::slot(*Doc::track(j, track_), fx_); if (const Param* p = paramBy(pid_, "External SC")) setFxParam(*y, *p, !src.empty()); });
      sync();
    });
    bar->addWidget(side_);
    auto* wet = new Knob(0, 1, 1, this); wet->setObjectName("wet"); wet->setToolTip(QObject::tr("Dry / wet")); wet->setAccessibleName(QObject::tr("Dry / wet")); wet->setFixedSize(26, 26);
    wet->changed = [this](double w) { edit("Dry / wet", [&](json& y) { y["wet"] = w; }, "fx.wet." + q(fx_)); };
    wet->done = [this] { ctx_->doc->endMerge(); };
    sync_.push_back([wet](const json& y) { wet->setValue(jv(y, "wet", 1.0)); });
    bar->addWidget(new QLabel(QObject::tr("Mix"))); bar->addWidget(wet);
    v->addLayout(bar);

    if (pid_ == "sonora.sampler" || pid_ == "sonora.drums") {
      setAcceptDrops(true);
      auto* h = new QHBoxLayout; h->setSpacing(6);
      sound_ = new QLabel; sound_->setTextFormat(Qt::PlainText); sound_->setObjectName("sound"); h->addWidget(sound_, 1);
      auto* load = new QToolButton(this); load->setText(QObject::tr("Load sound...")); load->setObjectName("loadSound"); h->addWidget(load);
      connect(load, &QToolButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, QObject::tr("Load sound"), QSettings().value("browserDir").toString(), QObject::tr("Sounds (%1)").arg(sounds().join(' ')));
        if (!f.isEmpty()) loadSound(pad(), f);
      });
      unload_ = new QToolButton(this); unload_->setText(QObject::tr("Remove sound")); unload_->setObjectName("unloadSound"); h->addWidget(unload_);
      connect(unload_, &QToolButton::clicked, this, [this] { loadSound(pad(), {}); });
      v->addLayout(h);
      sync_.push_back([this](const json&) { showSound(); });
    }
    if (hasGraph(pid_)) { graph_ = static_cast<Graph*>(createPluginGraph(ctx_, track_, fx_, this)); graph_->setMinimumHeight(170); v->addWidget(graph_, 1); graph_->bandPicked = [this](int b) { showGroup("B" + QString::number(b + 1)); }; }

    const auto& ps = pluginParams(pid_);
    if (ps.empty()) { v->addWidget(new QLabel(QObject::tr("The engine does not know this processor, so its parameters cannot be shown. The settings stored in the project are kept."))); v->addStretch(); sync(); return; }
    std::vector<std::pair<QString, std::vector<Param>>> groups;
    for (const Param& p : ps) { const QString g = groupOf(p.name); auto it = std::find_if(groups.begin(), groups.end(), [&](auto& o) { return o.first == g; }); if (it == groups.end()) { groups.push_back({g, {}}); it = groups.end() - 1; } it->second.push_back(p); }
    std::vector<std::pair<QString, std::vector<Param>>> pages;
    std::vector<Param> loose;
    for (auto& [g, l] : groups) if (g.isEmpty()) loose = l;
    if (!loose.empty()) {
      if (loose.size() <= 32) v->addWidget(page(loose, ""));
      else for (size_t i = 0; i < loose.size(); i += 32) pages.push_back({QObject::tr("Page %1").arg(i / 32 + 1), std::vector<Param>(loose.begin() + i, loose.begin() + std::min(loose.size(), i + 32))});
    }
    for (auto& g : groups) if (!g.first.isEmpty()) pages.push_back(g);
    if (!pages.empty()) {
      tabs_ = new QHBoxLayout; tabs_->setSpacing(2);
      for (auto& [name, l] : pages) {
        auto* b = new QToolButton(this); b->setCheckable(true); b->setObjectName("tab." + name);
        // "P1 Kick Level" -> tab "P1 Kick"
        QString cap = name; if (l.size() > 1 && name.startsWith('P') && l[0].name.count(' ') == 2) cap = l[0].name.section(' ', 1, 1);
        b->setText(cap);
        connect(b, &QToolButton::clicked, this, [this, n = name] { showGroup(n); });
        tabs_->addWidget(b);
        auto* w = page(l, name); w->hide(); v->addWidget(w);
        pages_.push_back({name, w, b});
      }
      tabs_->addStretch();
      v->insertLayout(v->count() - int(pages.size()), tabs_);
      showGroup(pages[0].first);
    }
    if (!graph_) v->addStretch();
    sync();
  }
  QWidget* page(const std::vector<Param>& l, const QString& prefix) {
    auto* w = new QWidget(this);
    auto* g = new QGridLayout(w); g->setContentsMargins(0, 0, 0, 0); g->setSpacing(6);
    int n = 0;
    const int cols = l.size() > 24 ? 12 : 9;
    for (const Param& p : l) {
      const QString cap = prefix.isEmpty() ? p.name : p.name.mid(prefix.size() + 1);
      const QStringList ch = p.stepped ? paramChoices(pid_, p) : QStringList();
      const QString key = "fx." + q(fx_) + "." + QString::number(p.id), obj = "param." + QString::number(p.id);
      auto put = [this, p, key](double x, bool merge) { edit("Change " + p.name, [&](json& y) { setFxParam(y, p, x); }, merge ? key : QString()); };
      auto link = [this, p](QPoint at) { if (!ctx_->links) return; QMenu m; MidiLinks::addTo(&m, ctx_, track_, "fx:" + fx_ + ":" + std::to_string(p.id), p.name); m.exec(at); };
      auto right = [this, link](QWidget* x) { x->setContextMenuPolicy(Qt::CustomContextMenu); connect(x, &QWidget::customContextMenuRequested, this, [x, link](const QPoint& at) { link(x->mapToGlobal(at)); }); };
      QWidget* cell;
      if (!ch.isEmpty() || (p.stepped && p.steps == 2)) {
        cell = new QWidget(w); cell->setMinimumWidth(64);
        auto* b = new QVBoxLayout(cell); b->setContentsMargins(0, 0, 0, 0); b->setSpacing(6);
        auto* lab = new QLabel(cap); lab->setAlignment(Qt::AlignCenter); lab->setStyleSheet("color:" + theme::dim.name()); b->addWidget(lab);
        if (!ch.isEmpty()) {
          auto* c = new QComboBox; c->setObjectName(obj); c->setAccessibleName(p.name); c->addItems(ch); b->addWidget(c); right(c);
          connect(c, &QComboBox::activated, this, [put, p](int i) { put(p.min + i, false); });
          sync_.push_back([c, p](const json& y) { c->setCurrentIndex(qRound(fxParam(y, p) - p.min)); });
        } else {
          auto* t = new Toggle("", theme::accent, cell); t->setIconKind(Ico::Power); t->setObjectName(obj); t->setAccessibleName(p.name); t->setFixedHeight(22); b->addWidget(t); right(t);
          connect(t, &QAbstractButton::clicked, this, [put, t, p] { put(t->isChecked() ? p.max : p.min, false); });
          sync_.push_back([t, p](const json& y) { t->setState(fxParam(y, p) > (p.min + p.max) / 2); });
        }
        b->addStretch();
      } else {
        auto* k = new Knob(p.min, p.max, p.def, w); k->setObjectName(obj); k->setLabel(cap); k->setLog((p.unit == "Hz" || p.unit == "ms") && p.min > 0 && p.max / p.min > 50);
        if (p.stepped) k->setSteps(p.steps);
        k->setBipolar(p.min < 0 && p.max > 0 && p.def == 0); k->setMinimumWidth(60); k->setFixedHeight(62); k->setToolTip(p.name);
        k->format = [pid = pid_, p](double x) { return paramText(pid, p, x); };
        k->changed = [put](double x) { put(x, true); };
        k->done = [this] { ctx_->doc->endMerge(); };
        k->menu = [link](QPoint at) { link(at); };
        sync_.push_back([k, p](const json& y) { k->setValue(fxParam(y, p)); });
        cell = k;
      }
      g->addWidget(cell, n / cols, n % cols, Qt::AlignTop);
      ++n;
    }
    g->setColumnStretch(cols, 1);
    return w;
  }
  void showGroup(const QString& n) { for (auto& [name, w, b] : pages_) { w->setVisible(name == n); b->setChecked(name == n); } showSound(); }
  QStringList sounds() const { QStringList l{"*.wav", "*.aif", "*.aiff", "*.flac", "*.mp3", "*.ogg", "*.m4a", "*.aac"}; if (pid_ == "sonora.sampler") l << "*.sf2" << "*.sfz"; return l; }
  int pad() const { for (auto& [name, w, b] : pages_) if (b->isChecked() && name.startsWith('P')) return std::max(0, name.mid(1).toInt() - 1); return 0; }
  void loadSound(int at, const QString& file) { if (ctx_->loadSound) ctx_->loadSound(q(track_), q(fx_), at, file); }
  void showSound() {
    if (!sound_ || !slot()) return;
    const bool drums = pid_ == "sonora.drums";
    const std::string id = js(jo(jo(*slot(), "samples"), std::to_string(pad()).c_str()), "mediaId");
    QString name;
    for (const auto& m : ja(jo(ctx_->doc->p(), "pool"), "sources")) if (js(m, "id") == id) name = jq(m, "name") + (ctx_->readable && !ctx_->readable(js(m, "path")) ? ' ' + tr("(file missing)") : QString());
    sound_->setText((drums ? QString("Pad %1: ").arg(pad() + 1) : QString()) + (!name.isEmpty() ? name : drums ? QObject::tr("built-in sound") : QObject::tr("No sound. Load one, or drop a file here")));
    unload_->setEnabled(!id.empty());
  }
  QString dropped(const QMimeData* m) const {
    for (const QUrl& u : m->urls()) if (u.isLocalFile() && sounds().contains("*." + QFileInfo(u.toLocalFile()).suffix().toLower())) return u.toLocalFile();
    return {};
  }
  void dragEnterEvent(QDragEnterEvent* e) override { if (!dropped(e->mimeData()).isEmpty()) e->acceptProposedAction(); }
  void dropEvent(QDropEvent* e) override {
    const QString f = dropped(e->mimeData());
    if (f.isEmpty()) return;
    e->acceptProposedAction();
    if (const QWidget* w = childAt(e->position().toPoint()); w && w->objectName().startsWith("tab.P")) showGroup(w->objectName().mid(4));  // on the name of a pad: that one
    loadSound(pad(), f);
  }
  void sync() {
    const json* x = slot();
    setEnabled(x != nullptr);
    if (!x || !power_) return;
    const bool on = !jv(*x, "bypass", false);
    power_->setState(on);
    title_->setText(jq(*x, "name").isEmpty() ? q(pid_) : jq(*x, "name").section(" (", 0, 0));
    ab_->setText(js(jo(*x, "extra"), "abSide", "A") == "A" ? "[A]  B" : " A  [B]");
    if (!preset_->view()->isVisible()) fillPresets();
    const json& p = ctx_->doc->p();
    side_->clear();
    side_->addItem(QObject::tr("No sidechain"), "");
    for (const auto& t : ja(p, "tracks")) if (mix::isChannel(t) && js(t, "kind") != "VCA" && js(t, "id") != track_ && (js(*x, "sidechainSource") == js(t, "id") || !mix::feeds(p, track_, js(t, "id")))) side_->addItem(jq(t, "name"), jq(t, "id"));
    side_->setCurrentIndex(std::max(0, side_->findData(jq(*x, "sidechainSource"))));
    for (auto& f : sync_) f(*x);
  }

  std::function<void(const QString&)> show_;
  AppContext* ctx_;
  std::string track_, fx_, pid_;
  KeyRouter keys_;
  Toggle* power_ = nullptr;
  QLabel* title_ = nullptr;
  QComboBox *preset_ = nullptr, *side_ = nullptr;
  QToolButton* ab_ = nullptr;
  QLabel* sound_ = nullptr;
  QToolButton* unload_ = nullptr;
  Graph* graph_ = nullptr;
  QHBoxLayout* tabs_ = nullptr;
  std::vector<std::tuple<QString, QWidget*, QToolButton*>> pages_;
  std::vector<std::function<void(const json&)>> sync_;
};
}  // namespace

QWidget* createPluginEditor(AppContext* ctx, const QString& trackId, const QString& fxId, QWidget* parent, std::function<void(const QString&)> show) { return new PluginEditor(ctx, trackId, fxId, parent, std::move(show)); }
}  // namespace tram

namespace tram::ui {
namespace { QString presetFile(const std::string& pid) { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/presets/" + QString::fromLatin1(QUrl::toPercentEncoding(QString::fromStdString(pid))) + ".json"; } }
json presetLibrary(const std::string& pid) {
  QFile f(presetFile(pid));
  json j = f.open(QIODevice::ReadOnly) ? json::parse(f.readAll().toStdString(), nullptr, false) : json();
  return j.is_array() ? j : json::array();
}
bool storePresetLibrary(const std::string& pid, const json& l, QString* err) {
  const QString file = presetFile(pid);
  QDir().mkpath(QFileInfo(file).path());
  if (QFile old(file); old.open(QIODevice::ReadOnly) && !json::parse(old.readAll().toStdString(), nullptr, false).is_array()) {  // damaged: keep it, it may be repairable
    old.close();
    if (!QFile::rename(file, file + ".damaged-" + QDateTime::currentDateTime().toString("yyyyMMddHHmmsszzz"))) { if (err) *err = "the preset file is damaged and could not be set aside"; return false; }
  }
  QSaveFile f(file);
  const std::string t = l.dump(1);
  if (f.open(QIODevice::WriteOnly) && f.write(t.data(), qint64(t.size())) == qint64(t.size()) && f.commit()) return true;
  if (err) *err = f.errorString();
  return false;
}
namespace {
json settingsOf(const json& slot) {  // a plug-in with a window of its own hands over a state, ours have parameters
  if (const std::string state = js(slot, "stateBase64"); !state.empty()) return {{"state", state}};
  json m = json::object();
  for (const Param& p : pluginParams(js(slot, "pluginId"))) m[std::to_string(p.id)] = fxParam(slot, p);
  return {{"params", m}};
}
void putSettings(json& slot, const json& o) {
  if (o.contains("state")) { slot["stateBase64"] = o["state"]; slot.erase("params"); }
  else { slot["params"] = jo(o, "params"); slot.erase("stateBase64"); }
}
json clip;  // {pluginId, params or state}
}
void startPreset(json& slot) {
  const json l = presetLibrary(js(slot, "pluginId") + " default");
  if (l.empty()) return;
  putSettings(slot, l[0]);
  if (const std::string n = js(l[0], "name"); !n.empty()) slot["presetName"] = n;
}
bool hasDefaultPreset(const std::string& pid) { return !presetLibrary(pid + " default").empty(); }
bool setDefaultPreset(const std::string& pid, const json& slot, QString* err) {
  json l = json::array();
  if (slot.is_object()) { json o = settingsOf(slot); o["name"] = js(slot, "presetName"); l.push_back(o); }
  return storePresetLibrary(pid + " default", l, err);
}
void copySettings(const json& slot) { clip = settingsOf(slot); clip["pluginId"] = js(slot, "pluginId"); }
bool canPasteSettings(const std::string& pid) { return clip.is_object() && js(clip, "pluginId") == pid; }
void pasteSettings(json& slot) { if (canPasteSettings(js(slot, "pluginId"))) { putSettings(slot, clip); slot.erase("presetName"); } }
QStringList hiddenPlugins() { return QSettings().value("hiddenPlugins").toStringList(); }
}  // namespace tram::ui
