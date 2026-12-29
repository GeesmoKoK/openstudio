// Audio event editor: waveform, transients, slicing, gain envelope, bend markers.
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QSlider>
#include <QWheelEvent>
#include <filesystem>
#include <thread>
#include "audio_ops.h"
#include "session.h"
#include "sonora/dsp_api.h"

namespace tram::ed {
using namespace tram::ui;

bool audioRef(const AppContext* ctx, const json& p, const std::string& id, AudioRef& o) {
  const json* c = findClip(p, id);
  const json* t = c ? activeTake(*c) : nullptr;
  if (!t || js(jo(*t, "source"), "kind") != "AUDIO") return false;
  const std::string media = js(jo(*t, "source"), "mediaId");
  for (const auto& s : ja(jo(p, "pool"), "sources")) if (js(s, "id") == media) o.path = js(s, "path");
  if (o.path.empty()) return false;
  if (std::filesystem::path f(o.path); f.is_relative() && !js(p, "root").empty()) o.path = (std::filesystem::path(js(p, "root")) / f).string();
  const double q = clipStartQn(ctx, *c);
  o.offset = jv(*t, "startOffset", 0.0);
  o.rate = std::max(1e-3, jv(*t, "playRate", 1.0));
  o.reverse = jv(*t, "reverse", false);
  o.length = ctx->qnToSec(q + clipLengthQn(ctx, *c)) - ctx->qnToSec(q);
  return true;
}

namespace {
json* gainLane(json& c, bool create) {
  json& e = arr(c, "envelopes");
  for (auto& l : e) if (js(l, "target") == "clip:gain") return &l;
  if (!create) return nullptr;
  e.push_back({{"id", newId("aut")}, {"target", "clip:gain"}, {"points", json::array()}, {"min", 0.0}, {"max", 4.0}, {"default", 1.0}});
  return &e.back();
}
double valueAt(const json& pts, double t) {
  if (pts.empty()) return 1;
  if (t <= jv(pts.front(), "time", 0.0)) return jv(pts.front(), "value", 1.0);
  for (size_t i = 1; i < pts.size(); ++i) {
    const double a = jv(pts[i - 1], "time", 0.0), b = jv(pts[i], "time", 0.0);
    if (t <= b) { const double u = b > a ? (t - a) / (b - a) : 1; return jv(pts[i - 1], "value", 1.0) * (1 - u) + jv(pts[i], "value", 1.0) * u; }
  }
  return jv(pts.back(), "value", 1.0);
}
}  // namespace

static double warp(const json& take, double x, const char* from, const char* to, bool toSource) {
  double a = toSource ? 0 : jv(take, "startOffset", 0.0), b = toSource ? jv(take, "startOffset", 0.0) : 0;
  for (const auto& m : ja(take, "stretchMarkers")) {
    const double c = jv(m, from, 0.0), d = jv(m, to, 0.0);
    if (c <= a || d <= b) continue;
    if (x <= c) return b + (x - a) * (d - b) / (c - a);
    a = c; b = d;
  }
  const double rate = std::max(1e-3, jv(take, "playRate", 1.0));
  return b + (x - a) * (toSource ? rate : 1 / rate);
}
double sourceAt(const json& take, double t) { return warp(take, t, "dstPos", "srcPos", true); }
double clipTimeOf(const json& take, double src) { return warp(take, src, "srcPos", "dstPos", false); }

double gainAt(const json& c, double t) {
  for (const auto& l : ja(c, "envelopes")) if (js(l, "target") == "clip:gain") return jv(l, "bypass", false) ? 1 : valueAt(ja(l, "points"), t);
  return 1;
}
void setGainPoint(json& c, double t, double g, double grab) {
  json& pts = arr(*gainLane(c, true), "points");
  for (auto& p : pts) if (std::fabs(jv(p, "time", 0.0) - t) <= grab) { p["value"] = g; return; }
  size_t i = 0;
  while (i < pts.size() && jv(pts[i], "time", 0.0) < t) ++i;
  pts.insert(pts.begin() + long(i), json{{"time", t}, {"value", g}});
}
void rangeGain(json& c, double a, double b, double factor) {
  constexpr double edge = .002;  // so that it does not click
  json& pts = arr(*gainLane(c, true), "points");
  const json old = pts;
  auto put = [&](double t, double v) { pts.push_back({{"time", t}, {"value", v}}); };
  auto up = [&](double t) { put(t, std::clamp(valueAt(old, t) * factor, 0.0, 4.0)); };
  pts = json::array();
  for (const json& q : old) if (jv(q, "time", 0.0) < a - edge - 1e-9) pts.push_back(q);
  if (a > edge) put(a - edge, valueAt(old, a - edge));
  up(a);
  for (const json& q : old) if (const double t = jv(q, "time", 0.0); t > a + 1e-9 && t < b - 1e-9) up(t);
  up(b);
  put(b + edge, valueAt(old, b + edge));
  for (const json& q : old) if (jv(q, "time", 0.0) > b + edge + 1e-9) pts.push_back(q);
}
void clearGain(json& c) {
  json& e = arr(c, "envelopes");
  e.erase(std::remove_if(e.begin(), e.end(), [](const json& l) { return js(l, "target") == "clip:gain"; }), e.end());
}

std::vector<std::string> sliceClip(const AppContext* ctx, json& p, const std::string& id, std::vector<double> at) {
  AudioRef a;
  json* track = nullptr;
  json* c = Doc::clip(p, id, &track);
  if (!c || !audioRef(ctx, p, id, a) || a.reverse || jv(*c, "locked", false)) return {};
  std::sort(at.begin(), at.end());
  std::vector<double> cut{0};
  for (double t : at) if (t > cut.back() + .005 && t < a.length - .005) cut.push_back(t);
  if (cut.size() < 2) return {};
  cut.push_back(a.length);
  const json src = *c;
  const bool beats = js(src, "timeBase", "TIME") == "BEATS";
  const double s0 = ctx->qnToSec(clipStartQn(ctx, src));
  std::vector<json> parts;
  std::vector<std::string> ids;
  for (size_t i = 0; i + 1 < cut.size(); ++i) {
    json n = src;
    const double x = s0 + cut[i], y = s0 + cut[i + 1];
    n["position"] = beats ? ctx->secToQn(x) : x;
    n["length"] = beats ? ctx->secToQn(y) - ctx->secToQn(x) : y - x;
    if (i) n["id"] = newId("clp");
    for (auto& t : arr(n, "takes")) {
      const json old = t;
      t["startOffset"] = sourceAt(old, cut[i]);
      if (ja(old, "stretchMarkers").empty()) continue;
      json ms = json::array();
      for (json m : old["stretchMarkers"]) if (const double d = jv(m, "dstPos", 0.0); d > cut[i] + 1e-6 && d < cut[i + 1] - 1e-6) { m["dstPos"] = d - cut[i]; ms.push_back(m); }
      ms.push_back({{"dstPos", cut[i + 1] - cut[i]}, {"srcPos", sourceAt(old, cut[i + 1])}});  // keeps the speed of a cut span
      t["stretchMarkers"] = ms;
    }
    if (i) n.erase("fadeIn");
    if (i + 2 < cut.size()) n.erase("fadeOut");
    for (auto& l : arr(n, "envelopes")) {
      const json old = ja(l, "points");
      if (old.empty()) continue;
      json pts = json::array({{{"time", 0.0}, {"value", valueAt(old, cut[i])}}});
      for (json q : old) if (const double t = jv(q, "time", 0.0); t > cut[i] && t < cut[i + 1]) { q["time"] = t - cut[i]; pts.push_back(q); }
      pts.push_back({{"time", cut[i + 1] - cut[i]}, {"value", valueAt(old, cut[i + 1])}});
      l["points"] = pts;
    }
    ids.push_back(js(n, "id"));
    parts.push_back(std::move(n));
  }
  json& clips = (*track)["clips"];
  for (size_t i = 0; i < clips.size(); ++i) if (js(clips[i], "id") == id) {
    clips.erase(i);
    for (size_t k = 0; k < parts.size(); ++k) clips.insert(clips.begin() + long(i + k), parts[k]);
    break;
  }
  return ids;
}

namespace {
constexpr int kRuler = 22, kStrip = 18;
struct Wave { std::string path; sonora::dsp::WavData d; std::vector<float> mono; std::vector<double> hits; bool ok = false; };

class AudioView : public View {
 public:
  AudioView(Session* s, QWidget* p) : View(s, p) {
    setObjectName("audioView");
    setAccessibleName(QObject::tr("Audio editor"));
    setMinimumSize(300, 140);
    amp_ = new QSlider(Qt::Horizontal, this);
    amp_->setObjectName("waveHeight");
    amp_->setRange(0, 36);
    amp_->setFocusPolicy(Qt::TabFocus);
    amp_->setAccessibleName(tr("Waveform height"));
    amp_->setToolTip(tr("Waveform height (Alt+wheel). Only the drawing changes"));
    connect(amp_, &QSlider::valueChanged, this, qOverload<>(&QWidget::update));
    auto* c = s->ctx;
    reg(c, this, "audio.transients", "Audio", "Detect transients", "", [this] { detect(); });
    reg(c, this, "audio.slice", "Audio", "Slice at transients", "", [this] {
      detect();
      AudioRef a;
      if (!ref(a) || locked()) return;
      std::vector<double> at;
      for (double h : wave_->hits) at.push_back(clipTimeOf(*activeTake(*s_->clipJson()), h));
      s_->ctx->doc->edit("Slice event", [&](json& p) { sliceClip(s_->ctx, p, s_->clip, at); });
    });
    reg(c, this, "audio.normalize", "Audio", "Normalize to 0 dB", "", [this] {
      AudioRef a;
      if (!ref(a)) return;
      const auto& m = wave_->d;
      const size_t f0 = size_t(std::max(0.0, a.offset) * m.sampleRate), f1 = std::min(size_t(m.frames), size_t((a.offset + a.length * a.rate) * m.sampleRate));
      float pk = 0;
      for (size_t i = f0 * size_t(m.channels); i < f1 * size_t(m.channels); ++i) pk = std::max(pk, std::fabs(m.data[i]));
      if (pk > 1e-6f) clipEdit("Normalize", [&](json& x) { x["gain"] = 1.0 / pk; });
    });
    reg(c, this, "audio.reverse", "Audio", "Reverse", "", [this] { clipEdit("Reverse", [](json& x) { if (json* t = activeTake(x)) (*t)["reverse"] = !jv(*t, "reverse", false); }); });
    reg(c, this, "audio.gain.clear", "Audio", "Clear gain envelope", "", [this] { clipEdit("Clear gain envelope", [](json& x) { clearGain(x); }); });
    reg(c, this, "audio.gain.bypass", "Audio", "Bypass gain envelope", "", [this] {
      if (!gained()) { emit s_->ctx->message(QObject::tr("This event has no gain envelope")); return; }
      clipEdit("Bypass gain envelope", [](json& x) { json& l = *gainLane(x, false); if (jv(l, "bypass", false)) l.erase("bypass"); else l["bypass"] = true; });
    });
    reg(c, this, "audio.range.delete", "Audio", "Delete the range", "", [this] { cutOut("Delete range", [](json& p, const std::string& id) { json* t = nullptr; if (Doc::clip(p, id, &t)) { json& l = (*t)["clips"]; l.erase(std::remove_if(l.begin(), l.end(), [&](const json& x) { return js(x, "id") == id; }), l.end()); } }); });
    reg(c, this, "audio.range.split", "Audio", "Split at the ends of the range", "", [this] { cutOut("Split at range", [](json&, const std::string&) {}); });
    reg(c, this, "audio.range.mute", "Audio", "Mute the range", "", [this] { cutOut("Mute range", [](json& p, const std::string& id) { if (json* x = Doc::clip(p, id)) (*x)["mute"] = true; }); });
    for (const auto& [id, title, db] : {std::tuple{"audio.range.louder", "Range 1 dB louder", 1.0}, {"audio.range.quieter", "Range 1 dB quieter", -1.0}})
      reg(c, this, id, "Audio", title, "", [this, db = db] { AudioRef a; double x, y; if (marked(a, x, y)) clipEdit("Gain of the range", [&](json& k) { rangeGain(k, x, y, toGain(db)); }); });
    reg(c, this, "audio.bend.transients", "Audio", "Add bend markers at transients", "", [this] {
      detect();
      AudioRef a;
      if (!ref(a)) return;
      clipEdit("Add bend markers", [&](json& x) {
        json m = json::array();
        for (double h : wave_->hits) if (const double t = clipTimeOf(*activeTake(x), h); t > 0 && t < a.length) m.push_back({{"srcPos", h}, {"dstPos", t}});
        (*activeTake(x))["stretchMarkers"] = m;
      });
    });
  }
  void sync() override { load(); update(); }
  void opened() override { ra_ = rb_ = 0; x0_ = 0; pps_ = 0; load(); update(); }
  void zoom(double f) override { fit(); const double mid = tAt(width() / 2.0); pps_ = std::clamp(pps_ * f, 2.0, 48000.0); x0_ = std::max(0.0, mid - width() / 2.0 / pps_); update(); }
  QPointF pointAt(double qn, int db) const override { return {xOf(s_->ctx->qnToSec(qn) - start()), yOf(toGain(db))}; }

 protected:
  double start() const { const json* c = s_->clipJson(); return c ? s_->ctx->qnToSec(clipStartQn(s_->ctx, *c)) : 0; }
  double xOf(double t) const { return (t - x0_) * pps_; }
  double tAt(double x) const { return x0_ + x / pps_; }
  QRectF body() const { return {0, double(kRuler), double(width()), double(height() - kRuler - kStrip)}; }
  double yOf(double g) const { const QRectF b = body(); return b.bottom() - std::clamp((toDb(g) + 36) / 48, 0.0, 1.0) * b.height(); }  // -36..+12 dB
  double gainOf(double y) const { const QRectF b = body(); const double db = (b.bottom() - y) / b.height() * 48 - 36; return db <= -36 ? 0 : std::pow(10, std::min(12.0, db) / 20); }
  bool ref(AudioRef& a) const { return audioRef(s_->ctx, s_->p(), s_->clip, a) && wave_ && wave_->ok && wave_->path == a.path; }
  const json* gained() const { if (const json* c = s_->clipJson()) for (const json& l : ja(*c, "envelopes")) if (js(l, "target") == "clip:gain" && !ja(l, "points").empty()) return &l; return nullptr; }
  bool locked() const { const json* c = s_->clipJson(); if (!c || !jv(*c, "locked", false)) return false; emit s_->ctx->message(QObject::tr("This event is locked")); return true; }
  void clipEdit(const QString& n, const std::function<void(json&)>& fn, const QString& key = {}) { if (!locked()) s_->ctx->doc->edit(n, [&](json& p) { if (json* c = Doc::clip(p, s_->clip)) fn(*c); }, key); }
  bool marked(AudioRef& a, double& x, double& y) {
    if (audioRef(s_->ctx, s_->p(), s_->clip, a)) { x = std::clamp(std::min(ra_, rb_), 0.0, a.length); y = std::clamp(std::max(ra_, rb_), 0.0, a.length); if (y - x > .006) return true; }
    emit s_->ctx->message(QObject::tr("Drag over the waveform to mark a range first"));
    return false;
  }
  void cutOut(const QString& name, const std::function<void(json&, const std::string&)>& fn) {  // the range as an event of its own
    AudioRef a; double x, y;
    if (!marked(a, x, y)) return;
    if (locked()) return;
    if (a.reverse) { emit s_->ctx->message(QObject::tr("A reversed event cannot be cut")); return; }
    std::string shown = s_->clip;
    s_->ctx->doc->edit(name, [&](json& p) {
      const auto ids = sliceClip(s_->ctx, p, s_->clip, {x, y});
      const bool from0 = x <= .005;
      if (ids.empty() && !from0) return;
      const std::string id = ids.empty() ? s_->clip : ids[from0 ? 0 : 1];
      fn(p, id);
      if (!Doc::clip(p, shown) && ids.size() > 1) shown = ids[1];
    });
    s_->clip = shown; ra_ = rb_ = 0;
    s_->changed();
  }
  void fit() { AudioRef a; if (pps_ <= 0 && audioRef(s_->ctx, s_->p(), s_->clip, a)) pps_ = std::max(2.0, (width() - 12) / std::max(.05, a.length)); }
  void load() {
    AudioRef a;
    if (!audioRef(s_->ctx, s_->p(), s_->clip, a)) { wave_.reset(); return; }
    if (wave_ && wave_->path == a.path) return;
    auto w = std::make_shared<Wave>();
    w->path = a.path;
    wave_ = w;
    // ponytail: WAV only; decode through the engine's importer if other formats reach the pool unconverted.
    std::thread([w, self = QPointer<AudioView>(this), app = qApp] {
      auto r = std::make_shared<Wave>();
      r->ok = sonora::dsp::loadWavFile(w->path, r->d) && r->d.channels > 0;
      if (r->ok) { r->mono.resize(size_t(r->d.frames)); for (int i = 0; i < r->d.frames; ++i) { float x = 0; for (int c = 0; c < r->d.channels; ++c) x += r->d.data[size_t(i * r->d.channels + c)]; r->mono[size_t(i)] = x / float(r->d.channels); } }
      QMetaObject::invokeMethod(app, [w, r, self] { w->d = std::move(r->d); w->mono = std::move(r->mono); w->ok = r->ok; if (self) { self->failed_ = !w->ok; self->update(); } }, Qt::QueuedConnection);
    }).detach();
  }
  void detect() { if (wave_ && wave_->ok) { wave_->hits = sonora::dsp::detectTransients(wave_->mono.data(), int(wave_->mono.size()), wave_->d.sampleRate).timesSec; update(); } }

  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.fillRect(rect(), theme::bg);
    AudioRef a;
    const json* c = s_->clipJson();
    if (!c || !audioRef(s_->ctx, s_->p(), s_->clip, a)) { g.setPen(theme::dim); g.drawText(rect(), Qt::AlignCenter, QObject::tr("Open an audio event to edit it here")); return; }
    fit();
    const QRectF b = body();
    g.fillRect(QRectF(xOf(0), b.y(), a.length * pps_, b.height()), theme::panel);
    const double q0 = s_->ctx->secToQn(start() + std::max(0.0, tAt(0))), q1 = s_->ctx->secToQn(start() + tAt(width()));
    for (const Bar& bar : bars(s_->p(), q0, q1)) {
      const double x = xOf(s_->ctx->qnToSec(bar.qn) - start());
      g.setPen(theme::raised); g.drawLine(QPointF(x, 4), QPointF(x, b.bottom()));
      g.setPen(theme::dim); g.drawText(QPointF(x + 4, 14), QString::number(bar.index + 1));
    }
    if (ref(a)) {
      const auto& d = wave_->d;
      const json& take = *activeTake(*c);
      const double gain = jv(*c, "gain", 1.0), chH = b.height() / d.channels, tall = std::pow(10, amp_->value() / 20.0);
      g.setPen(colorOf(*s_->track()));
      for (int x = std::max(0, int(xOf(0))); x < std::min(double(width()), xOf(a.length)); ++x) {
        const double t = tAt(x), k = gain * gainAt(*c, t) * tall;
        double s0 = a.reverse ? a.offset + (a.length - t) * a.rate : sourceAt(take, t), s1 = a.reverse ? s0 - a.rate / pps_ : sourceAt(take, t + 1 / pps_);
        if (s1 < s0) std::swap(s0, s1);
        const long f0 = std::max(0L, long(s0 * d.sampleRate)), f1 = std::min(long(d.frames), std::max(f0 + 1, long(s1 * d.sampleRate)));
        const long hop = std::max(1L, (f1 - f0) / 400);  // enough detail for one pixel column
        for (int ch = 0; ch < d.channels; ++ch) {
          float lo = 1, hi = -1;
          for (long f = f0; f < f1; f += hop) { const float v = d.data[size_t(f * d.channels + ch)]; lo = std::min(lo, v); hi = std::max(hi, v); }
          if (hi < lo) continue;
          const double mid = b.y() + (ch + .5) * chH;
          g.drawLine(QPointF(x, mid - std::clamp(hi * k, -1.0, 1.0) * chH * .48), QPointF(x, mid - std::clamp(lo * k, -1.0, 1.0) * chH * .48 + 1));
        }
      }
      g.setPen(QPen(theme::solo, 1, Qt::DotLine));
      for (double h : wave_->hits) { const double x = xOf(clipTimeOf(take, h)); if (x >= xOf(0) && x <= xOf(a.length)) g.drawLine(QPointF(x, b.y()), QPointF(x, b.bottom())); }
      if (ra_ != rb_) { QColor k = theme::accent; k.setAlpha(70); g.fillRect(QRectF(QPointF(xOf(std::min(ra_, rb_)), b.y()), QPointF(xOf(std::min(a.length, std::max(ra_, rb_))), b.bottom())), k); }
    } else { g.setPen(theme::dim); g.drawText(b, Qt::AlignCenter, failed_ ? QObject::tr("The audio file could not be read") : QObject::tr("Reading audio...")); }
    g.setRenderHint(QPainter::Antialiasing);
    const json& bends = ja(*activeTake(*c), "stretchMarkers");
    for (const auto& m : bends) { const double x = xOf(jv(m, "dstPos", 0.0)); g.setPen(QPen(theme::mute, 1.5)); g.drawLine(QPointF(x, b.y()), QPointF(x, b.bottom())); g.setBrush(theme::mute); g.drawPolygon(QPolygonF({{x - 5, b.y()}, {x + 5, b.y()}, {x, b.y() + 8}})); }
    for (const auto& l : ja(*c, "envelopes")) if (js(l, "target") == "clip:gain") {
      QPolygonF line;
      const json& pts = ja(l, "points");
      const bool off = jv(l, "bypass", false);
      line << QPointF(xOf(0), yOf(valueAt(pts, 0)));
      for (const auto& p : pts) line << QPointF(xOf(jv(p, "time", 0.0)), yOf(jv(p, "value", 1.0)));
      line << QPointF(xOf(a.length), yOf(valueAt(pts, a.length)));
      g.setBrush(Qt::NoBrush); g.setPen(QPen(off ? theme::dim : theme::accent, 1.6, off ? Qt::DashLine : Qt::SolidLine)); g.drawPolyline(line);
      g.setBrush(off ? theme::dim : theme::accent);
      for (int i = 1; i + 1 < line.size(); ++i) g.drawEllipse(line[i], 3.5, 3.5);
    }
    g.setPen(theme::dim);
    g.drawText(QRectF(102, height() - kStrip, width() - 108, kStrip), Qt::AlignVCenter,
               a.reverse && !bends.empty() ? QObject::tr("Bend markers have no effect on a reversed event") : QObject::tr("Drag: mark a range    Pencil: draw gain    Knife: split    Double-click: bend marker, then drag it"));
    const double px = xOf(s_->ctx->qnToSec(s_->playQn) - start());
    g.setPen(QPen(theme::play, 1.5)); g.drawLine(QPointF(px, 0), QPointF(px, b.bottom()));
  }
  double near(double t, QMouseEvent* e) const { return s_->ctx->qnToSec(s_->snap(s_->ctx->secToQn(start() + t), e->modifiers() & Qt::ShiftModifier)) - start(); }
  void mousePressEvent(QMouseEvent* e) override {
    AudioRef a;
    if (!audioRef(s_->ctx, s_->p(), s_->clip, a)) return;
    fit();
    s_->ctx->doc->endMerge();
    const double t = tAt(e->position().x());
    bend_ = -1; drawing_ = false;
    if (e->position().y() < kRuler) { ruler_ = true; zoomY_ = rulerY_ = e->position().y(); zoomT_ = t; s_->playQn = s_->ctx->secToQn(start() + std::max(0.0, t)); s_->ctx->engine->command({{"op", "seek"}, {"qn", s_->playQn}}); update(); return; }
    if (t < 0 || t > a.length) return;
    const auto bend = [&] { const json& m = ja(*activeTake(*s_->clipJson()), "stretchMarkers"); return std::any_of(m.begin(), m.end(), [&](const json& x) { return std::fabs(xOf(jv(x, "dstPos", 0.0)) - e->position().x()) < 6; }); };
    if (const json* l = gained(); e->button() == Qt::RightButton && (ra_ != rb_ || (l && !bend()))) {
      auto* m = new QMenu(this); m->setAttribute(Qt::WA_DeleteOnClose); m->setObjectName("rangeMenu");
      if (l) for (const char* id : {"audio.gain.bypass", "audio.gain.clear"}) {
        QAction* x = m->addAction(s_->ctx->commands.value(id).title, this, [this, id] { s_->ctx->run(id); });
        if (id[11] == 'b') { x->setCheckable(true); x->setChecked(jv(*l, "bypass", false)); }
      }
      if (l && ra_ != rb_) m->addSeparator();
      if (ra_ != rb_)
      for (const char* id : {"audio.range.delete", "audio.range.split", "audio.range.mute", "audio.range.louder", "audio.range.quieter"}) m->addAction(s_->ctx->commands.value(id).title, this, [this, id] { s_->ctx->run(id); });
      m->popup(e->globalPosition().toPoint());
      return;
    }
    if (s_->tool == Session::Split) {
      const double at = near(t, e);
      if (locked()) return;
      s_->ctx->doc->edit("Split event", [&](json& p) { sliceClip(s_->ctx, p, s_->clip, {at}); });
      return;
    }
    if (s_->tool == Session::Draw || s_->tool == Session::Line) { drawing_ = true; mouseMoveEvent(e); return; }
    const json& m = ja(*activeTake(*s_->clipJson()), "stretchMarkers");
    for (size_t i = 0; i < m.size(); ++i) if (std::fabs(xOf(jv(m[i], "dstPos", 0.0)) - e->position().x()) < 6) bend_ = int(i);
    if (bend_ >= 0 && (e->button() == Qt::RightButton || s_->tool == Session::Erase)) { const size_t i = size_t(bend_); bend_ = -1; clipEdit("Remove bend marker", [&](json& c) { (*activeTake(c))["stretchMarkers"].erase(i); }); }
    else if (bend_ < 0 && e->button() == Qt::LeftButton && s_->tool == Session::Select) { marking_ = true; ra_ = rb_ = std::clamp(near(t, e), 0.0, a.length); update(); }
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (ruler_ && (e->buttons() & Qt::LeftButton)) {
      const double y = e->position().y(), x = xOf(zoomT_);
      if (std::fabs(y - rulerY_) <= 5 && zoomY_ == rulerY_) return;
      pps_ = std::clamp(pps_ * std::pow(1.012, y - zoomY_), 2.0, 48000.0);
      x0_ = std::max(0.0, zoomT_ - x / pps_);
      zoomY_ = y; update();
      return;
    }
    ruler_ = false;
    AudioRef a;
    if (!(e->buttons() & Qt::LeftButton) || !audioRef(s_->ctx, s_->p(), s_->clip, a)) return;
    const double t = std::clamp(tAt(e->position().x()), 0.0, a.length);
    if (marking_) { rb_ = std::clamp(near(t, e), 0.0, a.length); update(); }
    else if (drawing_) { const double g = gainOf(e->position().y()); clipEdit("Draw gain", [&](json& c) { setGainPoint(c, t, g, 5 / pps_); }, "audio.gain"); }
    else if (bend_ >= 0) clipEdit("Move bend marker", [&](json& c) {
      json& m = (*activeTake(c))["stretchMarkers"];
      const size_t i = size_t(bend_);
      const double lo = i ? jv(m[i - 1], "dstPos", 0.0) + .005 : 0, hi = i + 1 < m.size() ? jv(m[i + 1], "dstPos", 0.0) - .005 : a.length;
      if (lo < hi) m[i]["dstPos"] = std::clamp(t, lo, hi);
    }, "audio.bend");
  }
  void mouseReleaseEvent(QMouseEvent*) override { marking_ = drawing_ = false; bend_ = -1; s_->ctx->doc->endMerge(); }
  void keyPressEvent(QKeyEvent* e) override {
    if (e->key() == Qt::Key_Escape && ra_ != rb_) { marking_ = false; ra_ = rb_ = 0; update(); return; }
    if (e->key() != Qt::Key_Escape || (!drawing_ && bend_ < 0)) { View::keyPressEvent(e); return; }
    drawing_ = false; bend_ = -1;
    if (s_->ctx->doc->inGesture()) s_->ctx->doc->cancel();
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override {
    AudioRef a;
    if (s_->tool != Session::Select || e->position().y() < kRuler || !audioRef(s_->ctx, s_->p(), s_->clip, a)) return;
    const double t = tAt(e->position().x());
    if (t <= 0 || t >= a.length) return;
    clipEdit("Add bend marker", [&](json& c) {
      json& m = arr(*activeTake(c), "stretchMarkers");
      size_t i = 0;
      while (i < m.size() && jv(m[i], "dstPos", 0.0) < t) ++i;
      const double src = sourceAt(*activeTake(std::as_const(c)), t);
      m.insert(m.begin() + long(i), json{{"srcPos", src}, {"dstPos", t}});
    });
  }
  void resizeEvent(QResizeEvent*) override { amp_->setGeometry(4, height() - kStrip + 1, 90, kStrip - 2); }
  void wheelEvent(QWheelEvent* e) override {
    if (e->modifiers() == Qt::AltModifier) { const int d = e->angleDelta().y() ? e->angleDelta().y() : e->angleDelta().x(); amp_->setValue(amp_->value() + (d > 0 ? 3 : d < 0 ? -3 : 0)); return; }  // Alt may turn the wheel sideways
    if (e->modifiers() & Qt::ControlModifier) { zoom(e->angleDelta().y() > 0 ? 1.2 : 1 / 1.2); return; }
    fit(); x0_ = std::max(0.0, x0_ - e->angleDelta().y() / pps_); update();
  }

 private:
  QSlider* amp_;  // how much the waveform is magnified, in dB: only the drawing
  bool ruler_ = false;
  double zoomY_ = 0, rulerY_ = 0, zoomT_ = 0;
  std::shared_ptr<Wave> wave_;
  double x0_ = 0, pps_ = 0;
  int bend_ = -1;
  double ra_ = 0, rb_ = 0;  // the marked range, in seconds of the event; none when equal
  bool drawing_ = false, marking_ = false, failed_ = false;
};
}  // namespace
View* createAudioView(Session* s, QWidget* p) { return new AudioView(s, p); }
}  // namespace tram::ed
