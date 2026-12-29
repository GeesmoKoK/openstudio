#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>
#include "sonora/processor_registry.h"
#include "ui/mixer/mixer_ops.h"
#include "ui/mixer/plugin_editor.h"
#include "ui/midi_links.h"
#include "ui/theme.h"
#include "view.h"

namespace tram::arrange {
using namespace theme;
namespace {
constexpr int kBlock = 22;  // the colour of the track, with its number
int headX(const Row& r) { return kBlock + 7 + r.depth * 12; }
QString targetName(const json& t, const std::string& g) {
  static const QHash<QString, QString> fixed{{"volume", "Volume"}, {"pan", "Pan"}, {"panR", "Pan right"}, {"width", "Width"}, {"trim", "Trim"}, {"mute", "Mute"}};
  const QString q = QString::fromStdString(g);
  if (fixed.contains(q)) return tl(fixed[q]);
  const QStringList f = q.split(':');
  if (f.size() >= 3 && f[0] == "send") return QObject::tr("Send %1").arg(f[2]);
  if (f.size() >= 3 && f[0] == "fx")
    for (const json& x : jx::arr(jx::at(t, "fx"), "slots"))
      if (jx::q(x, "id") == f[1]) {
        QString param = f[2];
        if (const auto* d = sonora::ProcessorRegistry::find(jx::s(x, "pluginId")); d && d->factory && param != "bypass" && param != "wet") {
          static QHash<QString, QString> cache;
          const QString key = jx::q(x, "pluginId") + ':' + param;
          if (!cache.contains(key)) { auto pr = d->factory(); QString n = param; for (int i = 0; i < pr->paramCount(); ++i) if (const auto pi = pr->paramInfo(i); QString::number(pi.id) == param && pi.name) n = pi.name; cache[key] = n; }
          param = cache[key];
        }
        return jx::q(x, "name") + ": " + param;
      }
  return q;
}
}  // namespace

TrackList::TrackList(ArrangeView* view) : QWidget(view), v(view), s(view->s) {
  setMouseTracking(true);
  setAcceptDrops(true);
  setAccessibleName(tr("Track list"));
  connect(s->ctx, &AppContext::selectionChanged, this, qOverload<>(&QWidget::update));
  connect(s->ctx->doc, &Doc::changed, this, qOverload<>(&QWidget::update));
  connect(s, &ArrangeState::ticked, this, [this] {
    for (const auto& [id, m] : jx::at(s->last, "meters").items()) if (jx::b(m, "clip")) clipped_.insert(QString::fromStdString(id));
    update(width() - 10, 0, 10, height());
  });
}

QStringList TrackList::buttons(const json& t) const {
  const std::string k = jx::s(t, "kind", "AUDIO");
  QStringList l{"mute", "solo"};
  if (ops::holdsEvents(t)) l << "arm" << "monitor" << "layers";
  else if (k == "FOLDER") l << "arm" << "monitor";
  l << "auto";
  return l;
}
QRect TrackList::button(const Row& r, const QString& name) const {
  const json* t = Doc::track(s->p(), r.track);
  const int left = headX(r), y = r.y - s->y0;
  if (name == "fold") return {left - 1, y + 5, 14, 14};
  const int i = t ? int(buttons(*t).indexOf(name)) : -1;
  if (i < 0) return {};
  if (r.h < 44) { const int n = int(buttons(*t).size()); return {width() - 14 - (n - i) * 21, y + 5, 19, 17}; }
  return {left + 2 + i * 22, y + 24, 20, 17};
}
QRect TrackList::input(const Row& r) const {
  const json* t = r.kind == Row::Track && r.h >= 76 ? Doc::track(s->p(), r.track) : nullptr;
  const std::string k = t ? jx::s(*t, "kind", "AUDIO") : "";
  if ((k != "AUDIO" && k != "INSTRUMENT" && k != "MIDI") || jx::at(jx::at(*t, "extra"), "frozen").is_object()) return {};  // a frozen track plays a file, it takes no input
  const int left = headX(r) + 2;
  return {left, r.y - s->y0 + 58, std::min(110, std::max(40, width() - left - 70)), 15};
}
QRect TrackList::instrument(const Row& r) const {
  const QRect in = input(r);
  if (in.isEmpty() || jx::s(*Doc::track(s->p(), r.track), "kind") != "INSTRUMENT") return {};
  return {in.right() + 5, in.top(), width() - 14 - in.right() - 5, in.height()};
}
QRect TrackList::fader(const Row& r) const {
  if (r.kind != Row::Track || r.h < 62) return {};
  const int left = headX(r) + 2;
  const int w = width() - left - 74;
  return {left, r.y - s->y0 + 47, w >= 110 ? w - 42 : std::max(40, w), 10};
}
QRect TrackList::pan(const Row& r) const {  // right of the level, where there is room for it
  const QRect f = fader(r);
  const json* t = f.isEmpty() ? nullptr : Doc::track(s->p(), r.track);
  if (!t || width() - f.left() - 74 < 110 || jx::s(*t, "kind") == "VCA" || jx::s(*t, "panMode") == "MONO") return {};
  return {f.right() + 9, f.top(), 34, 10};
}

void TrackList::paintEvent(QPaintEvent* e) {
  QPainter g(this);
  const json& p = s->p();
  const json& meters = jx::at(s->last, "meters");
  int number = 0;
  QHash<std::string, int> nums;
  for (const json& t : jx::arr(p, "tracks")) nums[jx::s(t, "id")] = ++number;
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * .82);
  g.setRenderHint(QPainter::Antialiasing);
  for (size_t ri = 0; ri < v->rows.size(); ++ri) {
    const Row& r = v->rows[ri];
    const QRect rr(0, r.y - s->y0, width(), r.h - 1);
    if (!rr.intersects(e->rect())) continue;
    const json* tp = Doc::track(p, r.track);
    if (!tp) continue;
    const json& t = *tp;
    const bool sel = s->ctx->tracks.contains(QString::fromStdString(r.track));
    const QColor k = jx::argb(t) ? QColor::fromRgb(jx::argb(t)) : meter;
    const int left = headX(r);
    if (r.kind != Row::Track) g.fillRect(rr, QColor(0, 0, 0, 46));
    else if (sel) g.fillRect(rr, QColor(255, 255, 255, 24));
    g.fillRect(QRect(0, rr.bottom() + 1, width(), 1), hair);
    const QRect block(left - kBlock - 7, rr.top(), kBlock, r.h - 1);
    g.fillRect(block, k);
    if (r.kind != Row::Track) {
      g.setFont(small);
      g.setPen(dim);
      if (r.kind == Row::Layer) {
        const json& l = jx::arr(t, "lanes")[r.index];
        const bool on = !jx::b(l, "muted");
        g.setPen(on ? text : dim);
        g.drawText(rr.adjusted(left + 51, 0, -70, 0), Qt::AlignVCenter, jx::q(l, "name"));
        const QRect alone(left + 27, rr.center().y() - 8, 18, 16);
        const bool solo_ = jx::b(l, "solo");
        g.setPen(Qt::NoPen); g.setBrush(solo_ ? solo : control); g.drawRoundedRect(alone, radius, radius); g.setBrush(Qt::NoBrush);
        g.setPen(solo_ ? line : dim); g.drawText(alone, Qt::AlignCenter, "S");
        const QRect b(left + 6, rr.center().y() - 8, 18, 16);
        g.setPen(Qt::NoPen); g.setBrush(on ? play : control); g.drawRoundedRect(b, radius, radius); g.setBrush(Qt::NoBrush);
        g.setPen(on ? line : dim); g.drawText(b, Qt::AlignCenter, "o");
        g.setPen(dim); g.drawText(rr.adjusted(0, 0, -12, 0), Qt::AlignVCenter | Qt::AlignRight, tr("use all"));
      } else if (const json& a = jx::arr(t, "automation"); r.index < int(a.size())) {
        const json& l = a[r.index];
        const std::string tg = jx::s(l, "target");
        g.setPen(text);
        const QString name = targetName(t, tg);
        g.drawText(QRect(left + 6, rr.top() + 5, width() - left - 40, 16), Qt::AlignVCenter, g.fontMetrics().elidedText(name, Qt::ElideRight, width() - left - 44));
        g.setPen(dim);
        g.drawText(QRect(width() - 30, rr.top() + 5, 14, 16), Qt::AlignCenter, "x");
        const double val = ops::autoValue(l, ops::laneT(l, s->posQn, s->tm()));
        if (r.h > 40) g.drawText(QRect(left + 6, rr.top() + 22, width() - left - 30, 16), Qt::AlignVCenter, tr("%1 points   %2").arg(jx::arr(l, "points").size()).arg(val, 0, 'f', 2));
      }
      g.setFont(font());
      continue;
    }
    const std::string kind = jx::s(t, "kind", "AUDIO");
    const bool folder = kind == "FOLDER", compact = r.h < 44;
    int tx = left + 2;
    if (folder) {
      const QRect f = button(r, "fold");
      const bool shut = jx::s(t, "folderCompact") == "COLLAPSED";
      g.setPen(Qt::NoPen); g.setBrush(text);
      const QPointF c = f.center() + QPointF(1, 1);
      if (shut) g.drawPolygon(QPolygonF{{c.x() - 3, c.y() - 5}, {c.x() + 4, c.y()}, {c.x() - 3, c.y() + 5}});
      else g.drawPolygon(QPolygonF{{c.x() - 5, c.y() - 3}, {c.x() + 5, c.y() - 3}, {c.x(), c.y() + 4}});
      g.setBrush(Qt::NoBrush);
      tx += 16;
    }
    { QFont b = small; b.setBold(true); g.setFont(b); g.setPen(k.lightness() > 100 ? line : text); g.drawText(block, Qt::AlignCenter, QString::number(nums[r.track])); g.setFont(font()); }
    const QStringList bs = buttons(t);
    const int nameW = (compact ? button(r, bs.first()).left() - 4 : width() - 14) - tx;
    QFont nf = font(); nf.setBold(sel); g.setFont(nf);
    const bool off = ops::isDisabled(t);
    g.setPen(off ? dim : text);
    QString name = jx::q(t, "name");
    if (off) name += tr(" (disabled)");
    if (jx::at(jx::at(t, "extra"), "frozen").is_object()) name = QStringLiteral("* ") + name;
    g.drawText(QRect(tx, rr.top() + 3, nameW, 18), Qt::AlignVCenter, g.fontMetrics().elidedText(name, Qt::ElideRight, nameW));
    g.setFont(small);
    for (const QString& b : bs) {
      const QRect q = button(r, b);
      bool on = false;
      QColor c = accent;
      QString glyph;
      if (b == "mute") { on = jx::b(t, "mute"); c = mute; glyph = "M"; }
      else if (b == "solo") { on = jx::b(t, "solo"); c = solo; glyph = "S"; }
      else if (b == "arm" || b == "monitor") {  // a folder is lit when all that is in it is
        const QStringList in = ops::sources(p, QString::fromStdString(r.track));
        on = !in.isEmpty() && std::all_of(in.begin(), in.end(), [&](const QString& k) { const json* x = Doc::track(p, k.toStdString()); return b == "arm" ? jx::b(*x, "recArm") : jx::s(*x, "monitor", "AUTO") == "ON"; });
        c = b == "arm" ? rec : play;
      }
      else if (b == "auto") { for (const json& l : jx::arr(t, "automation")) on |= jx::b(l, "visible"); c = accent; glyph = "A"; }
      else { on = jx::b(jx::at(t, "extra"), "layersOpen"); c = meter; glyph = "L"; }
      g.setPen(Qt::NoPen);
      g.setBrush(on ? c : control);
      g.drawRoundedRect(q, radius, radius);
      g.setBrush(Qt::NoBrush);
      g.setPen(on ? line : text);
      if (!glyph.isEmpty()) g.drawText(q, Qt::AlignCenter, glyph);
      else if (b == "arm") { g.setPen(Qt::NoPen); g.setBrush(on ? text : rec); g.drawEllipse(QRectF(q).center() + QPointF(.5, .5), 4, 4); g.setBrush(Qt::NoBrush); }
      else { const QPointF o = QRectF(q).center(); g.setPen(QPen(on ? line : text, 1.3)); g.drawArc(QRectF(o.x() - 6, o.y() - 5, 12, 12), 0, 180 * 16); g.drawLine(QPointF(o.x() - 6, o.y() + 1), QPointF(o.x() - 6, o.y() + 4)); g.drawLine(QPointF(o.x() + 6, o.y() + 1), QPointF(o.x() + 6, o.y() + 4)); }
    }
    if (const QRect f = fader(r); !f.isEmpty()) {
      const double vol = jx::d(t, "volume", 1), n = std::cbrt(std::clamp(vol / 2, 0.0, 1.0));
      const double y = f.center().y() + .5;
      g.setPen(QPen(well, 4, Qt::SolidLine, Qt::RoundCap)); g.drawLine(QPointF(f.left(), y), QPointF(f.right(), y));
      g.setPen(QPen(k, 4, Qt::SolidLine, Qt::RoundCap)); g.drawLine(QPointF(f.left(), y), QPointF(f.left() + n * f.width(), y));
      g.setPen(Qt::NoPen); g.setBrush(text); g.drawEllipse(QPointF(f.left() + n * f.width(), y), 5, 5); g.setBrush(Qt::NoBrush);
      g.setPen(dim);
      const QRect at = pan(r);
      if (!at.isEmpty()) {
        const double v = std::clamp(jx::d(t, "pan"), -1.0, 1.0), mid = at.center().x() + .5, x = mid + v * (at.width() / 2 - 2);
        g.setPen(QPen(well, 4, Qt::SolidLine, Qt::RoundCap)); g.drawLine(QPointF(at.left(), y), QPointF(at.right(), y));
        g.setPen(QPen(k, 4, Qt::SolidLine, Qt::RoundCap)); g.drawLine(QPointF(mid, y), QPointF(x, y));
        g.setPen(Qt::NoPen); g.setBrush(text); g.drawEllipse(QPointF(x, y), 4, 4); g.setBrush(Qt::NoBrush);
        g.setPen(dim);
      }
      g.drawText(QRect((at.isEmpty() ? f : at).right() + 6, f.top() - 4, 56, 18), Qt::AlignVCenter, vol <= 1e-5 ? QStringLiteral("-inf") : QString::number(20 * std::log10(vol), 'f', 1) + " dB");
    }
    if (r.h >= 76) {
      QString info;
      if (kind == "INSTRUMENT") { info = tr("No instrument"); const std::string own = mix::instrumentOf(t); for (const json& f : jx::arr(jx::at(t, "fx"), "slots")) if (jx::s(f, "id") == own) { info = jx::q(f, "name"); if (info.isEmpty()) info = jx::q(f, "pluginId"); } }
      else if (kind != "AUDIO") info = kind == "FOLDER" || kind == "BUS" ? tl(kind == "BUS" ? "Bus" : "Folder").toLower() : QString::fromStdString(kind).toLower();
      const QString code = jx::q(t, "automationMode", "READ"), mode = tl(code.left(1) + code.mid(1).toLower()).toLower();
      int x = left + 2;
      if (const QRect in = input(r); !in.isEmpty()) {
        const QString code = ops::inputCode(t);
        QString now = tr("No input");
        if (code != "NONE") { now = code; for (const auto& [n, c] : s->inputChoices(kind, r.track)) if (c == code) now = n; }
        if (const int ch = jx::i(jx::at(t, "input"), "midiChannel")) now += tr(", ch %1").arg(ch);
        g.setPen(Qt::NoPen); g.setBrush(well); g.drawRoundedRect(in, radius, radius);
        g.setBrush(dim); const QPointF c(in.right() - 7, in.center().y() + .5); g.drawPolygon(QPolygonF{{c.x() - 3, c.y() - 1.5}, {c.x() + 3, c.y() - 1.5}, {c.x(), c.y() + 2.5}}); g.setBrush(Qt::NoBrush);
        g.setPen(code == "NONE" ? dim : text);
        g.drawText(in.adjusted(5, 0, -14, 0), Qt::AlignVCenter, g.fontMetrics().elidedText(now, Qt::ElideRight, in.width() - 19));
        x = in.right() + 7;
      }
      if (const QRect i = instrument(r); !i.isEmpty()) {
        g.setPen(Qt::NoPen); g.setBrush(well); g.drawRoundedRect(i, radius, radius);
        g.setBrush(dim); const QPointF c(i.right() - 7, i.center().y() + .5); g.drawPolygon(QPolygonF{{c.x() - 3, c.y() - 1.5}, {c.x() + 3, c.y() - 1.5}, {c.x(), c.y() + 2.5}}); g.setBrush(Qt::NoBrush);
        g.setPen(text); g.drawText(i.adjusted(5, 0, -14, 0), Qt::AlignVCenter, g.fontMetrics().elidedText(code == "READ" ? info : info + "   " + mode, Qt::ElideRight, i.width() - 19));
      } else {
      g.setPen(dim);
      g.drawText(QRect(x, rr.top() + 58, width() - x - 14, 15), Qt::AlignVCenter, g.fontMetrics().elidedText(info.isEmpty() ? mode : info + "   " + mode, Qt::ElideRight, width() - x - 14));
      }
    }
    // meter
    const json& pk = jx::arr(jx::at(meters, r.track.c_str()), "peak");
    const QRect mr(width() - 9, rr.top() + 2, 6, r.h - 5);
    g.fillRect(mr, well);
    for (size_t c = 0; c < std::min<size_t>(2, pk.size()); ++c) {
      const double lv = pk[c].is_number() ? pk[c].get<double>() : 0, n = lv > 0 ? std::clamp(1 + 20 * std::log10(lv) / 60, 0.0, 1.0) : 0;
      const int h = int(n * mr.height());
      g.fillRect(QRect(mr.left() + int(c) * 3, mr.bottom() - h + 1, pk.size() > 1 ? 3 : 6, h), lv >= 1 ? rec : meter);
    }
    if (clipped_.contains(QString::fromStdString(r.track))) g.fillRect(QRect(mr.left(), mr.top(), 6, 5), rec);
    g.setFont(font());
  }
  if (dropY_ >= 0) { g.setPen(QPen(accent, 2)); if (dropParent_.empty()) g.drawLine(0, dropY_, width(), dropY_); else g.drawLine(24, dropY_, width(), dropY_); }
}

void TrackList::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  const QPoint pos = e->pos();
  const int i = v->rowAt(pos.y() + s->y0);
  AppContext* c = s->ctx;
  c->doc->endMerge();
  if (i < 0) { c->select({}, c->clips); return; }
  const Row r = v->rows[i];
  const QString id = QString::fromStdString(r.track);
  if (r.kind == Row::Track && pos.x() >= width() - 10 && clipped_.remove(id)) { update(); return; }
  row_ = i; y_ = pos.y();
  if (pos.y() + s->y0 >= r.y + r.h - 5 && r.kind != Row::Layer) { mode_ = Height; start_ = r.h; return; }
  const json* t = Doc::track(s->p(), r.track);
  if (!t) return;
  if (r.kind == Row::Layer) {
    if (pos.x() < headX(r) + 26) c->doc->edit(tr("Audition layer"), [&](json& p) { json& l = Doc::track(p, r.track)->at("lanes")[r.index]; l["muted"] = !jx::b(l, "muted"); });
    else if (pos.x() < headX(r) + 47) c->doc->edit(tr("Solo layer"), [&](json& p) { ops::soloLayer(*Doc::track(p, r.track), r.index); });
    else if (pos.x() > width() - 64) { const double end = projectEnd(s->p(), s->tm()) + 1; c->doc->edit(tr("Comp"), [&](json& p) { ops::useLayer(*Doc::track(p, r.track), r.index, end, s->tm()); }); }
    else c->select({id}, c->clips);
    return;
  }
  if (r.kind == Row::Auto) {
    if (pos.x() > width() - 34 && pos.y() + s->y0 < r.y + 24) c->doc->edit(tr("Hide automation"), [&](json& p) { Doc::track(p, r.track)->at("automation")[r.index]["visible"] = false; });
    else autoMenu(r, e->globalPosition().toPoint());
    return;
  }
  if (jx::s(*t, "kind") == "FOLDER" && button(r, "fold").adjusted(-3, -3, 3, 3).contains(pos)) {
    c->doc->edit(tr("Fold"), [&](json& p) { json& k = *Doc::track(p, r.track); k["folderCompact"] = jx::s(k, "folderCompact") == "COLLAPSED" ? "NORMAL" : "COLLAPSED"; });
    return;
  }
  for (const QString& b : buttons(*t)) {
    if (!button(r, b).contains(pos)) continue;
    if (b == "solo" && e->modifiers() & Qt::ControlModifier) { c->run("track.flipSolo"); return; }
    if (ops::isDisabled(*t) && (b == "solo" || b == "arm" || b == "monitor")) { emit s->message(tr("Enable the track first")); return; }
    static const QHash<QString, std::pair<const char*, const char*>> keys{{"mute", {"mute", "MUTE"}}, {"solo", {"solo", "SOLO"}}, {"arm", {"recArm", "REC_ARM"}}};
    if (e->modifiers() & Qt::AltModifier && (b == "arm" || b == "monitor")) {  // this one alone
      mix::Ids own;
      for (const QString& k : ops::sources(s->p(), id)) own.push_back(k.toStdString());
      c->doc->edit(b == "arm" ? tr("Record arm") : tr("Monitoring"), [&](json& p) { mix::onlyFlag(p, own, b == "arm" ? "recArm" : "monitor"); });
      return;
    }
    if (keys.contains(b)) {
      const auto [key, group] = keys[b];
      const QStringList own = b == "arm" ? ops::sources(s->p(), id) : QStringList{id};
      const bool on = !std::all_of(own.begin(), own.end(), [&, key = key](const QString& k) { return jx::b(*Doc::track(s->p(), k.toStdString()), key); });
      QStringList ids = ops::linked(s->p(), id, group);
      if (c->tracks.contains(id)) for (const QString& k : c->tracks) if (!ids.contains(k)) ids << k;
      if (e->modifiers() & Qt::AltModifier) { ids.clear(); for (const json& k : jx::arr(s->p(), "tracks")) if (jx::b(k, key) != (own.contains(jx::q(k, "id")) && on)) ids << jx::q(k, "id"); }  // exclusive
      else if (b == "arm") { QStringList in; for (const QString& k : ids) for (const QString& x : ops::sources(s->p(), k)) if (!in.contains(x)) in << x; ids = in; }
      c->doc->edit(b == "mute" ? tr("Mute") : b == "solo" ? tr("Solo") : tr("Record arm"), [&](json& p) {
        for (const QString& k : ids) if (json* q = Doc::track(p, k.toStdString()); q && (b == "mute" || !ops::isDisabled(*q))) (*q)[key] = e->modifiers() & Qt::AltModifier ? (own.contains(k) && on) : on;
      });
    } else {
      const QSet<QString> keep = c->tracks;
      if (!keep.contains(id)) c->select({id}, c->clips);
      c->run(b == "monitor" ? "track.monitor" : b == "layers" ? "track.showLayers" : "track.showAutomation");
    }
    return;
  }
  if (const QRect in = input(r); in.contains(pos)) {
    const std::string kind = jx::s(*t, "kind", "AUDIO"), now = ops::inputCode(*t).toStdString();
    QSet<QString> ids{id};
    if (c->tracks.contains(id)) for (const QString& k : c->tracks) if (const json* o = Doc::track(s->p(), k.toStdString()); o && (jx::s(*o, "kind", "AUDIO") == "AUDIO") == (kind == "AUDIO") && jx::at(*o, "input").is_object()) ids << k;
    auto* m = new QMenu(this);
    m->setAttribute(Qt::WA_DeleteOnClose);
    m->setObjectName("inputMenu");
    if (kind != "AUDIO" && c->links) c->links->refreshInputs();
    for (const auto& [n, code] : s->inputChoices(kind, r.track)) {
      QAction* a = m->addAction(QString(n).replace("&", "&&"));
      a->setCheckable(true);
      a->setChecked(code.toStdString() == now);
      connect(a, &QAction::triggered, this, [this, ids, code] { s->ctx->doc->edit(tr("Input"), [&](json& p) { for (const QString& k : ids) if (json* x = Doc::track(p, k.toStdString()); x && s->canTake(k.toStdString(), code)) ops::setInput(*x, code); }); });
    }
    if (kind != "AUDIO" && now != "NONE") {
      QMenu* chan = m->addMenu(tr("MIDI channel"));
      for (int i = 0; i <= 16; ++i) {
        QAction* a = chan->addAction(i ? QString::number(i) : tr("All"));
        a->setCheckable(true);
        a->setChecked(jx::i(jx::at(*t, "input"), "midiChannel") == i);
        connect(a, &QAction::triggered, this, [this, ids, i] { s->ctx->doc->edit(tr("Input channel"), [&](json& p) { for (const QString& k : ids) if (json* x = Doc::track(p, k.toStdString())) ops::setMidiChannel(*x, i); }); });
      }
    }
    m->popup(mapToGlobal(in.bottomLeft()));
    return;
  }
  if (const QRect i = instrument(r); i.contains(pos)) {
    const std::string own = mix::instrumentOf(*t);
    c->select({id}, c->clips);
    if (!own.empty() && pos.x() < i.right() - 15) { emit c->openPlugin(id, QString::fromStdString(own)); return; }
    auto* m = new QMenu(this);
    m->setAttribute(Qt::WA_DeleteOnClose);
    m->setObjectName("instrumentMenu");
    std::map<QString, QMenu*> kinds;
    for (const auto& k : ui::pluginList(c)) if (k.instrument) {
      QMenu*& sub = kinds[k.category];
      if (!sub) sub = m->addMenu(QString(k.category).replace("&", "&&"));
      connect(sub->addAction(QString(k.name).replace("&", "&&")), &QAction::triggered, this, [this, track = r.track, k] { s->ctx->doc->edit(tr("Set instrument"), [&](json& p) { if (Doc::track(p, track)) mix::setInstrument(p, track, k.id, k.name.toStdString()); }); });
    }
    m->popup(mapToGlobal(i.bottomLeft()));
    return;
  }
  if (const QRect f = pan(r); f.adjusted(-3, -4, 3, 4).contains(pos)) { mode_ = Pan; mouseMoveEvent(e); return; }
  if (const QRect f = fader(r); f.adjusted(-3, -4, 3, 4).contains(pos)) { mode_ = Volume; mouseMoveEvent(e); return; }
  QSet<QString> k = c->tracks;
  if (e->modifiers() & Qt::ControlModifier) { if (k.contains(id)) k.remove(id); else k.insert(id); }
  else if (e->modifiers() & Qt::ShiftModifier && !k.isEmpty()) {
    int a = -1;
    for (size_t j = 0; j < v->rows.size(); ++j) if (k.contains(QString::fromStdString(v->rows[j].track))) { a = int(j); break; }
    if (a >= 0) for (int j = std::min(a, i); j <= std::max(a, i); ++j) k.insert(QString::fromStdString(v->rows[j].track));
  } else if (!k.contains(id)) { k = {id}; for (const QString& l : ops::linked(s->p(), id, "SELECTION")) k.insert(l); }
  c->select(k, c->clips);
  mode_ = Armed;
}

void TrackList::mouseMoveEvent(QMouseEvent* e) {
  const QPoint pos = e->pos();
  if (mode_ == Idle) {
    const int i = v->rowAt(pos.y() + s->y0);
    setCursor(i >= 0 && v->rows[i].kind != Row::Layer && pos.y() + s->y0 >= v->rows[i].y + v->rows[i].h - 5 ? Qt::SizeVerCursor : Qt::ArrowCursor);
    return;
  }
  if (row_ < 0 || row_ >= int(v->rows.size())) { mode_ = Idle; return; }
  const Row r = v->rows[row_];
  if (mode_ == Height) {
    const double h = std::clamp(start_ + pos.y() - y_, 28.0, 400.0);
    s->ctx->doc->edit(tr("Track height"), [&](json& p) { json& t = *Doc::track(p, r.track); (r.kind == Row::Auto ? t["automation"][r.index] : t)["height"] = h; }, "height");
  } else if (mode_ == Volume) {
    const QRect f = fader(r);
    const double n = std::clamp(double(pos.x() - f.left()) / f.width(), 0.0, 1.0), val = std::abs(n - std::cbrt(.5)) < .012 ? 1.0 : 2 * n * n * n;  // catches unity
    const double was = jx::d(*Doc::track(s->p(), r.track), "volume", 1);
    s->ctx->doc->edit(tr("Volume"), [&](json& p) {
      for (const QString& id : ops::linked(p, QString::fromStdString(r.track), "VOLUME")) { json& t = *Doc::track(p, id.toStdString()); t["volume"] = id.toStdString() == r.track || was < 1e-6 ? val : std::clamp(jx::d(t, "volume", 1) * val / was, 0.0, 2.0); }
    }, "volume");
  } else if (mode_ == Pan) {
    const QRect f = pan(r);
    if (f.isEmpty()) return;
    const double n = std::clamp((pos.x() - f.center().x()) / (f.width() / 2.0 - 2), -1.0, 1.0), val = std::abs(n) < .07 ? 0 : n;  // catches the centre
    s->ctx->doc->edit(tr("Pan"), [&](json& p) {
      const double by = val - jx::d(*Doc::track(p, r.track), "pan");
      for (const QString& id : ops::linked(p, QString::fromStdString(r.track), "PAN")) { json& t = *Doc::track(p, id.toStdString()); t["pan"] = id.toStdString() == r.track ? val : std::clamp(jx::d(t, "pan") + by, -1.0, 1.0); }
    }, "pan");
  } else {
    if (mode_ == Armed && std::abs(pos.y() - y_) < 6) return;
    mode_ = Reorder;
    // drop between tracks, or on the middle of a folder to go inside
    const int i = v->rowAt(pos.y() + s->y0);
    dropBefore_.clear(); dropParent_.clear();
    dropY_ = v->totalH - s->y0;
    if (i >= 0) {
      const Row& o = v->rows[i];
      const json* t = Doc::track(s->p(), o.track);
      const int in = pos.y() + s->y0 - o.y;
      if (t && jx::s(*t, "kind") == "FOLDER" && in > o.h / 4) {
        dropParent_ = o.track; dropY_ = o.y + o.h - s->y0;
        for (const json& k : jx::arr(s->p(), "tracks")) if (jx::s(k, "parentId") == o.track) { dropBefore_ = jx::s(k, "id"); break; }
        if (dropBefore_.empty()) { bool hit = false; for (const json& k : jx::arr(s->p(), "tracks")) { if (hit) { dropBefore_ = jx::s(k, "id"); break; } hit = jx::s(k, "id") == o.track; } }
      } else if (t) {
        dropParent_ = jx::s(*t, "parentId");
        if (in < o.h / 2) { dropBefore_ = o.track; dropY_ = o.y - s->y0; }
        else {
          const QStringList sub = ops::subtree(s->p(), QString::fromStdString(o.track));
          bool past = false;
          for (const json& k : jx::arr(s->p(), "tracks")) { const bool inside = sub.contains(jx::q(k, "id")); if (past && !inside) { dropBefore_ = jx::s(k, "id"); break; } past |= inside; }
          dropY_ = o.y + o.h - s->y0;
        }
      }
    }
    update();
  }
}
void TrackList::mouseReleaseEvent(QMouseEvent*) {
  if (mode_ == Reorder && row_ >= 0 && row_ < int(v->rows.size())) {
    const std::string id = v->rows[row_].track;
    if (dropBefore_ != id) {
      json p = s->p();
      ops::moveTrack(p, id, dropBefore_, dropParent_);
      if (mix::inLoop(p, id) && !mix::inLoop(s->p(), id)) emit s->message(tr("The folder feeds this track: inside it, it would hear itself"));
      else s->ctx->doc->edit(tr("Move track"), [&](json& now) { now = std::move(p); });
    }
  }
  mode_ = Idle;
  dropY_ = -1;
  s->ctx->doc->endMerge();
  update();
}
void TrackList::rename(int i) {
  const Row r = v->rows[i];
  auto* ed = new NameBox(jx::q(*Doc::track(s->p(), r.track), "name"), this);
  ed->setObjectName("renameTrack");
  ed->setGeometry(22 + r.depth * 12, r.y - s->y0 + 2, width() - 40 - r.depth * 12, 21);
  ed->setToolTip(tr("Shift+Enter: its events take the name too"));
  ed->selectAll();
  ed->show();
  ed->setFocus();
  connect(ed, &QLineEdit::editingFinished, this, [this, ed, id = r.track] {
    if (!ed->isEnabled()) return;
    ed->setEnabled(false);  // editingFinished fires again when the box closes
    const std::string n = ed->text().trimmed().toStdString();
    const bool all = ed->more;
    if (!n.empty() && (all || ed->text().trimmed() != ed->was)) s->ctx->doc->edit(all ? tr("Rename track and its events") : tr("Rename track"), [&](json& p) {
      json* t = Doc::track(p, id);
      if (!t) return;
      (*t)["name"] = n;
      if (all && t->contains("clips")) for (json& k : (*t)["clips"]) k["name"] = n;
    });
    ed->deleteLater();
  });
}
void TrackList::mouseDoubleClickEvent(QMouseEvent* e) {
  const int i = v->rowAt(e->pos().y() + s->y0);
  if (i < 0) return;
  const Row r = v->rows[i];
  if (r.kind == Row::Track && e->pos().y() + s->y0 < r.y + 22) { mode_ = Idle; rename(i); }
  else if (r.kind == Row::Track && pan(r).adjusted(-3, -4, 3, 4).contains(e->pos())) { mode_ = Idle; s->ctx->doc->edit(tr("Centre pan"), [&](json& p) { (*Doc::track(p, r.track))["pan"] = 0.0; }); }
  else if (r.kind == Row::Track && fader(r).adjusted(-3, -4, 3, 4).contains(e->pos())) { mode_ = Idle; s->ctx->doc->edit(tr("Reset volume"), [&](json& p) { (*Doc::track(p, r.track))["volume"] = 1.0; }); }
}
void TrackList::contextMenuEvent(QContextMenuEvent* e) {
  const int i = v->rowAt(e->pos().y() + s->y0);
  if (i < 0) { v->menu({"track.addMany", "track.addInputs", "track.addAudio", "track.addInstrument", "track.addFolder", "track.addBus", "track.addFx", "track.addVca", "-", "track.showAll", "track.list"}, e->globalPos()); return; }
  const Row r = v->rows[i];
  const QString id = QString::fromStdString(r.track);
  if (r.kind == Row::Auto) { autoMenu(r, e->globalPos()); return; }
  if (!s->ctx->tracks.contains(id)) s->ctx->select({id}, s->ctx->clips);
  if (r.kind == Row::Layer) {
    QMenu m(this);
    m.addAction(tr("Rename layer..."), this, [&] { bool ok; const QString n = QInputDialog::getText(this, tr("Rename layer"), tr("Name"), QLineEdit::Normal, jx::q(jx::arr(*Doc::track(s->p(), r.track), "lanes")[r.index], "name"), &ok); if (ok) s->ctx->doc->edit(tr("Rename layer"), [&](json& p) { Doc::track(p, r.track)->at("lanes")[r.index]["name"] = n.toStdString(); }); });
    m.addAction(tr("Solo layer"), this, [&] { s->ctx->doc->edit(tr("Solo layer"), [&](json& p) { ops::soloLayer(*Doc::track(p, r.track), r.index); }); });
    m.addAction(tr("Delete layer"), this, [&] { s->ctx->doc->edit(tr("Delete layer"), [&](json& p) { ops::removeLayer(*Doc::track(p, r.track), r.index); }); });
    m.addAction(tr("Add layer"), this, [&] { s->ctx->run("track.addLayer"); });
    m.exec(e->globalPos());
    return;
  }
  v->menu({"track.addMany", "track.addInputs", "track.addAudio", "track.addInstrument", "track.addFolder", "-", "track.duplicateEmpty", "track.duplicate", "track.delete", "track.color", "track.hide", "track.showAll", "track.list", "-", "track.packFolder", "track.unpackFolder", "track.group", "track.ungroup", "-",
           "track.showAutomation", "track.clearAutomation", "midi.link.volume", "midi.link.pan", "track.showLayers", "track.addLayer", "track.mainToLayer", "-", "track.freeze", "track.bounce", "track.disable", "-", "track.clearSolo", "track.clearMute"}, e->globalPos());
}

void TrackList::autoMenu(const Row& r, const QPoint& at) {
  const json* t = Doc::track(s->p(), r.track);
  if (!t) return;
  const json& cur = jx::arr(*t, "automation")[r.index];
  const std::string now = jx::s(cur, "target");
  QMenu m(this);
  auto pick = [&](const std::string& target, double lo, double hi, double def, bool known) {
    s->ctx->doc->edit(tr("Show automation"), [&](json& p) {
      json& k = *Doc::track(p, r.track);
      json& l = *ops::autoLane(k, target);
      l["visible"] = true;
      if (known && jx::arr(l, "points").empty()) { l["min"] = lo; l["max"] = hi; l["default"] = def; }
      json& old = k["automation"][r.index];
      if (jx::arr(old, "points").empty() && jx::s(old, "target") != target) k["automation"].erase(k["automation"].begin() + r.index);  // an empty lane just changes target
    });
  };
  for (const char* g : {"volume", "pan", "mute", "width", "trim"}) {
    QAction* a = m.addAction(targetName(*t, g));
    a->setCheckable(true); a->setChecked(now == g);
    connect(a, &QAction::triggered, this, [=] { pick(g, 0, 0, 0, false); });
  }
  for (const json& x : jx::arr(*t, "sends")) {
    const std::string id = jx::s(x, "id");
    const json* to = Doc::track(s->p(), jx::s(x, "targetTrackId"));
    QMenu* sub = m.addMenu(tr("Send to %1").arg(to ? jx::q(*to, "name") : tr("output")));
    for (const char* w : {"level", "pan", "mute"}) sub->addAction(QString(w), this, [=] { pick("send:" + id + ":" + w, 0, 0, 0, false); });
  }
  for (const json& x : jx::arr(jx::at(*t, "fx"), "slots")) {
    const std::string id = jx::s(x, "id"), pid = jx::s(x, "pluginId");
    QMenu* sub = m.addMenu(jx::q(x, "name").isEmpty() ? jx::q(x, "pluginId") : jx::q(x, "name"));
    sub->addAction(tr("Bypass"), this, [=] { pick("fx:" + id + ":bypass", 0, 1, 0, true); });
    sub->addAction(tr("Dry / wet"), this, [=] { pick("fx:" + id + ":wet", 0, 1, 1, true); });
    sub->addSeparator();
    connect(sub, &QMenu::aboutToShow, this, [=, this] {  // a plugin is only instantiated when its submenu opens
      if (sub->actions().size() > 3) return;
      if (auto pr = sonora::ProcessorRegistry::create(pid))
        for (int i = 0; i < std::min(400, pr->paramCount()); ++i) { const auto pi = pr->paramInfo(i); sub->addAction(QString::fromUtf8(pi.name ? pi.name : "?"), this, [=] { pick("fx:" + id + ":" + std::to_string(pi.id), pi.min, pi.max, pi.def, true); }); }
    });
  }
  m.addSeparator();
  QMenu* mode = m.addMenu(tr("Track automation mode"));
  for (const char* k : {"OFF", "READ", "TOUCH", "LATCH", "WRITE", "TRIM"}) {
    QAction* a = mode->addAction(QString(k).toLower());
    a->setCheckable(true); a->setChecked(jx::s(*t, "automationMode", "READ") == k);
    connect(a, &QAction::triggered, this, [=, this] { s->ctx->doc->edit(tr("Automation mode"), [&](json& p) { (*Doc::track(p, r.track))["automationMode"] = k; }); });
  }
  m.addAction(tr("Clear lane"), this, [&] { s->ctx->doc->edit(tr("Clear automation"), [&](json& p) { Doc::track(p, r.track)->at("automation")[r.index]["points"] = json::array(); }); });
  m.addAction(tr("Delete lane"), this, [&] { s->ctx->doc->edit(tr("Delete automation"), [&](json& p) { json& a = Doc::track(p, r.track)->at("automation"); a.erase(a.begin() + r.index); }); });
  m.exec(at);
}
void TrackList::wheelEvent(QWheelEvent* e) { if (e->modifiers() & Qt::ControlModifier) { if (const int d = e->angleDelta().y()) s->zoomTracks(std::pow(1.0015, d), e->position().y()); } else s->scrollTo(s->x0, std::min(s->y0 - e->angleDelta().y() / 2, std::max(0, v->totalH + 80 - height()))); }
void TrackList::dragEnterEvent(QDragEnterEvent* e) { if (v->acceptsDrop(e->mimeData())) e->acceptProposedAction(); }
void TrackList::dragMoveEvent(QDragMoveEvent* e) { e->acceptProposedAction(); }
void TrackList::dropEvent(QDropEvent* e) { const int i = v->rowAt(int(e->position().y()) + s->y0); v->dropData(e->mimeData(), i >= 0 ? v->rows[i].track : std::string(), s->ctx->cursorQn); e->acceptProposedAction(); }
}  // namespace tram::arrange
