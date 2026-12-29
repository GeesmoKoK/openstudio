#include "score.h"

#include <QBuffer>
#include <functional>
#include <QLocale>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPdfWriter>
#include <QSaveFile>
#include <map>
#include "session.h"

namespace tram::ed {
using namespace tram::ui;
namespace {
constexpr int kSharps[7] = {3, 0, 4, 1, 5, 2, 6};  // F C G D A E B
constexpr int kPc[7] = {0, 2, 4, 5, 7, 9, 11};
constexpr double kEps = 1e-6;
bool onGrid(double v, double g) { const double r = v / g; return std::fabs(r - std::round(r)) < 1e-4; }
struct Piece { double len; int base, dots; };
// Splits a duration that starts `pos` into the bar into printable values aligned to the metre.
std::vector<Piece> pieces(double pos, double len, bool rest, double barLen) {
  std::vector<Piece> v;
  if (rest && pos < kEps && std::fabs(len - barLen) < kEps) return {{len, 1, 0}};  // a whole-bar rest whatever the metre
  static const std::vector<Piece> values = {{4, 1, 0}, {3, 2, 1}, {2, 2, 0}, {1.5, 4, 1}, {1, 4, 0}, {.75, 8, 1}, {.5, 8, 0}, {.375, 16, 1}, {.25, 16, 0}, {.125, 32, 0}};
  while (len > .06) {
    const Piece* pick = &values.back();
    for (const Piece& c : values) {
      if (c.len > len + kEps || (rest && c.dots)) continue;
      const double align = c.dots ? c.len / 1.5 : c.len;
      if (onGrid(pos, std::min(align, 2.0)) && !(c.len > 2 + kEps && pos > kEps)) { pick = &c; break; }
    }
    v.push_back(*pick);
    pos += pick->len; len -= pick->len;
  }
  return v;
}
}  // namespace
int fifthsOf(int tonic, bool minor) {
  static const int maj[12] = {0, -5, 2, -3, 4, -1, 6, 1, -4, 3, -2, 5};
  return maj[((minor ? tonic + 3 : tonic) % 12 + 12) % 12];
}
int keyAlter(int letter, int f) {
  for (int i = 0; i < std::abs(f) && i < 7; ++i) if (kSharps[f > 0 ? i : 6 - i] == letter) return f > 0 ? 1 : -1;
  return 0;
}
ScoreHead spell(int pitch, int f) {
  auto make = [&](int l, int a) { const int nat = pitch - a; return ScoreHead{"", pitch, l + 7 * (nat / 12 - 1), a, false}; };
  const int pc = pitch % 12;
  for (int l = 0; l < 7; ++l) { const int a = keyAlter(l, f); if ((kPc[l] + a + 12) % 12 == pc) return make(l, a); }
  for (int l = 0; l < 7; ++l) if (kPc[l] == pc) return make(l, 0);
  const int a = f >= 0 ? 1 : -1;
  for (int l = 0; l < 7; ++l) if ((kPc[l] + a + 12) % 12 == pc) return make(l, a);
  return make(0, 0);
}
int clefBottom(int c) { static const int b[5] = {30, 18, 24, 22, 30}; return b[std::clamp(c, 0, 4)]; }

Score engrave(const json& p, const json& m, double origin, double start, double end, double pass) {
  Score sc;
  const json& nt = jo(m, "notation");
  const double grid = std::max(.125, jv(nt, "displayQuantizeQn", .25));
  const int shift = jv(nt, "transposeSemis", 0);
  const std::string clef = js(nt, "clef", "AUTO");
  struct N { double a, b; int pitch; std::string id; };
  std::vector<N> all;
  int lo = 127, hi = 0;
  const json& notes = ja(m, "notes");
  const int passes = pass > 0 ? std::clamp(int(std::ceil((end - origin) / pass - kEps)), 1, 4096) : 1;
  for (int r = 0; r < passes; ++r) for (size_t i = 0; i < notes.size(); ++i) {
    if (jv(notes[i], "muted", false) || (pass > 0 && jv(notes[i], "startQn", 0.0) >= pass)) continue;
    const double t = origin + r * std::max(0.0, pass) + jv(notes[i], "startQn", 0.0), a = std::round(t / grid) * grid, b = std::max(a + grid, std::round((t + jv(notes[i], "lengthQn", .25)) / grid) * grid);
    if (a < start - kEps || a >= end - kEps) continue;
    const int pitch = std::clamp(jv(notes[i], "pitch", 60) + shift, 0, 127);
    all.push_back({a, std::min(b, end), pitch, noteId(notes[i], i)});
    lo = std::min(lo, pitch); hi = std::max(hi, pitch);
  }
  if (clef == "AUTO") {
    if (lo < 55 && hi > 64) sc.staves = 2;
    else sc.clef[0] = !all.empty() && hi <= 64 && lo < 57 ? 1 : 0;
  } else sc.clef[0] = clef == "BASS" ? 1 : clef == "ALTO" ? 2 : clef == "TENOR" ? 3 : clef == "PERCUSSION" ? 4 : 0;

  for (const Bar& b : bars(p, start, end)) {
    bool minor = false;
    const int root = keyAt(p, b.qn, &minor);
    sc.measures.push_back({b, nt.contains("keyFifths") && jv(nt, "keyFifths", 0) != 0 ? jv(nt, "keyFifths", 0) : fifthsOf(root, minor), {}});
  }
  for (int st = 0; st < sc.staves; ++st) {
    std::map<int64_t, std::vector<const N*>> at;  // grid index -> chord
    for (const N& n : all) if (sc.staves == 1 || (n.pitch >= 60) == (st == 0)) at[std::llround(n.a / grid)].push_back(&n);
    struct Span { double a, b; const std::vector<const N*>* c; };
    std::vector<Span> spans;
    for (auto it = at.begin(); it != at.end(); ++it) {
      double e = 0;
      for (const N* n : it->second) e = std::max(e, n->b);
      if (auto nx = std::next(it); nx != at.end()) e = std::min(e, nx->first * grid);
      spans.push_back({it->first * grid, e, &it->second});
    }
    size_t k = 0;
    for (ScoreMeasure& me : sc.measures) {
      const double b0 = me.bar.qn, b1 = b0 + me.bar.len;
      auto put = [&](double a, double b, const std::vector<const N*>* c, bool goesOn) {
        const auto ps = pieces(a - b0, b - a, !c, me.bar.len);
        for (size_t i = 0; i < ps.size(); ++i) {
          ScoreEvent ev{a, ps[i].len, ps[i].base, ps[i].dots, !c, c && (goesOn || i + 1 < ps.size()), -1, {}};
          if (c) for (const N* n : *c) { ScoreHead h = spell(n->pitch, me.fifths); h.id = n->id; ev.heads.push_back(h); }
          std::sort(ev.heads.begin(), ev.heads.end(), [](auto& x, auto& y) { return x.step < y.step; });
          me.staff[st].push_back(ev);
          a += ps[i].len;
        }
      };
      double t = b0;
      while (t < b1 - kEps) {
        while (k < spans.size() && spans[k].b <= t + kEps) ++k;
        if (k >= spans.size() || spans[k].a >= b1 - kEps) { put(t, b1, nullptr, false); break; }
        if (spans[k].a > t + kEps) { put(t, spans[k].a, nullptr, false); t = spans[k].a; continue; }
        const double e = std::min(spans[k].b, b1);
        put(t, e, spans[k].c, spans[k].b > b1 + kEps);
        t = e;
      }
      // accidentals hold until the bar line
      std::map<int, int> now;
      bool tiedIn = false;
      for (ScoreEvent& ev : me.staff[st]) {
        for (ScoreHead& h : ev.heads) { const int cur = now.count(h.step) ? now[h.step] : keyAlter(h.step % 7, me.fifths); h.showAccidental = h.alter != cur && !tiedIn; now[h.step] = h.alter; }
        tiedIn = ev.tied;
      }
      // beams: neighbouring short notes inside one beat
      const double beat = me.bar.den == 8 && me.bar.num % 3 == 0 ? 1.5 : me.bar.den >= 8 ? .5 : 1;
      int id = 0;
      auto& v = me.staff[st];
      for (size_t i = 0; i < v.size();) {
        size_t j = i;
        while (j < v.size() && !v[j].rest && v[j].base >= 8 && int((v[j].qn - b0 + kEps) / beat) == int((v[i].qn - b0 + kEps) / beat)) ++j;
        if (j - i >= 2) { for (size_t x = i; x < j; ++x) v[x].beam = id; ++id; }
        i = std::max(j, i + 1);
      }
    }
  }
  return sc;
}

// ================================================================ view
namespace {
class ScoreView : public View {
 public:
  ScoreView(Session* s, QWidget* p) : View(s, p) { setObjectName("scoreView"); setMinimumSize(300, 160); setAccessibleName(QObject::tr("Score editor")); }
  void opened() override { scroll_ = 0; update(); }
  void zoom(double f) override { sp_ = std::clamp(sp_ * f, 5.0, 16.0); update(); }
  QPointF pointAt(double qn, int pitch) const override { for (const auto& h : heads_) if (h.pitch == pitch && std::fabs(h.qn - qn) < 1e-3) return h.r.center(); return {}; }

 protected:
  struct Head { QRectF r; std::string id; int pitch; double qn; };
  struct Slot { QRectF r; double qn, len; int clef; double bottom; int fifths; };  // where a click inserts
  double sp_ = 9, scroll_ = 0, total_ = 0;
  std::vector<Head> heads_;
  std::vector<Slot> slots_;
  std::string grab_;
  bool print_ = false;
  int startStep_ = 0;
  double pressY_ = 0;
  json base_;
  static QColor ink() { return {0x2b, 0x26, 0x20}; }

  void drawClef(QPainter& g, int c, double x, double bottom) const {  // all three signs drawn here, in staff spaces
    g.save();
    const QColor col = ink();
    QPen pen(col, .26, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const double line = c == 0 ? 1 : c == 1 ? 3 : c == 2 ? 2 : c == 3 ? 3 : 2;
    g.translate(x, bottom - line * sp_);
    g.scale(sp_, sp_);
    g.setPen(pen);
    g.setBrush(Qt::NoBrush);  // the notes before it left theirs
    if (c == 0) {
      QPainterPath p({.35, .55});
      p.cubicTo(-.45, .55, -.5, -.6, .4, -.62); p.cubicTo(1.55, -.6, 1.5, 1.05, .25, 1.05); p.cubicTo(-1.35, 1.05, -1.4, -.8, -.35, -1.75);
      p.cubicTo(.5, -2.5, .95, -3.1, .75, -3.9); p.cubicTo(.55, -4.6, -.05, -4.0, .02, -2.9); p.lineTo(.6, 1.9); p.cubicTo(.7, 2.9, -.45, 3.0, -.5, 2.3);
      g.drawPath(p); g.setBrush(col); g.drawEllipse(QPointF(-.35, 2.25), .18, .18);
    } else if (c == 1) {
      QPainterPath p({-.75, -.1}); p.cubicTo(-.7, -1.35, 1.15, -1.35, 1.1, .15); p.cubicTo(1.05, 1.5, .1, 2.2, -.9, 2.7);
      g.drawPath(p); g.setBrush(col); g.drawEllipse(QPointF(-.6, .05), .24, .24); g.drawEllipse(QPointF(1.75, -.5), .1, .1); g.drawEllipse(QPointF(1.75, .5), .1, .1);
    } else if (c < 4) {
      g.fillRect(QRectF(-.9, -2, .42, 4), col); g.fillRect(QRectF(-.25, -2, .13, 4), col);
      for (int s : {-1, 1}) { QPainterPath p({-.1, 0}); p.lineTo(.3, s * .45); p.cubicTo(1.7, s * .1, 1.6, s * 2.3, .55, s * 1.95); p.cubicTo(.3, s * 1.85, .3, s * 1.5, .5, s * 1.45); g.drawPath(p); }
    } else { g.fillRect(QRectF(-.5, -1, .4, 2), col); g.fillRect(QRectF(.2, -1, .4, 2), col); }
    g.restore();
  }
  void drawAccidental(QPainter& g, int a, double x, double y) const {
    const double u = sp_;
    g.setPen(QPen(ink(), u * .14));
    if (a > 0) { for (double d : {-.2, .2}) g.drawLine(QPointF(x + d * u, y - u * (1.2 - d * .5)), QPointF(x + d * u, y + u * (1.2 + d * .5))); g.setPen(QPen(ink(), u * .3)); for (double d : {-.42, .42}) g.drawLine(QPointF(x - .45 * u, y + (d + .12) * u), QPointF(x + .45 * u, y + (d - .12) * u)); }
    else if (a < 0) { g.drawLine(QPointF(x - .25 * u, y - 1.7 * u), QPointF(x - .25 * u, y + .55 * u)); QPainterPath p({x - .25 * u, y - .2 * u}); p.cubicTo(x + .55 * u, y - .75 * u, x + .5 * u, y + .15 * u, x - .25 * u, y + .55 * u); g.drawPath(p); }
    else { g.drawLine(QPointF(x - .22 * u, y - 1.3 * u), QPointF(x - .22 * u, y + .5 * u)); g.drawLine(QPointF(x + .22 * u, y - .5 * u), QPointF(x + .22 * u, y + 1.3 * u)); g.setPen(QPen(ink(), u * .28)); g.drawLine(QPointF(x - .22 * u, y - .38 * u), QPointF(x + .22 * u, y - .5 * u)); g.drawLine(QPointF(x - .22 * u, y + .5 * u), QPointF(x + .22 * u, y + .38 * u)); }
  }
  void drawRest(QPainter& g, const ScoreEvent& e, double x, double bottom) const {
    const double u = sp_, mid = bottom - 2 * u;
    g.setPen(Qt::NoPen); g.setBrush(ink());
    if (e.base == 1) g.drawRect(QRectF(x - .6 * u, mid - u, 1.2 * u, .5 * u));
    else if (e.base == 2) g.drawRect(QRectF(x - .6 * u, mid - .5 * u, 1.2 * u, .5 * u));
    else if (e.base == 4) { QPainterPath p({x - .3 * u, mid - 1.4 * u}); p.lineTo(x + .35 * u, mid - .5 * u); p.lineTo(x - .1 * u, mid + .05 * u); p.lineTo(x + .45 * u, mid + .8 * u); g.setPen(QPen(ink(), u * .32, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); g.setBrush(Qt::NoBrush); g.drawPath(p); g.drawArc(QRectF(x - .35 * u, mid + .7 * u, .8 * u, .8 * u), 70 * 16, 170 * 16); }
    else { const int n = e.base == 8 ? 1 : e.base == 16 ? 2 : 3; g.setPen(QPen(ink(), u * .16)); g.drawLine(QPointF(x + .4 * u, mid - .8 * u), QPointF(x - .1 * u, mid + (n > 1 ? 1.6 : 1) * u)); for (int i = 0; i < n; ++i) { g.setBrush(ink()); g.drawEllipse(QPointF(x - .4 * u, mid + (i - .6) * u), .2 * u, .2 * u); g.setBrush(Qt::NoBrush); g.drawLine(QPointF(x - .4 * u, mid + (i - .45) * u), QPointF(x + (.32 - i * .15) * u, mid + (i - .75) * u)); } }
    if (e.dots) { g.setPen(Qt::NoPen); g.setBrush(ink()); g.drawEllipse(QPointF(x + .95 * u, mid - .5 * u), .16 * u, .16 * u); }
  }
  void paintEvent(QPaintEvent*) override {
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.fillRect(rect(), QColor(0xe9, 0xe1, 0xd0));
    heads_.clear(); slots_.clear();
    const json *m = s_->source(), *c = s_->clipJson();
    if (!m || !c) { g.setPen(ink()); g.drawText(rect(), Qt::AlignCenter, QObject::tr("Open an event with notes to see its score")); return; }
    total_ = draw(g, width(), 5 * sp_ - scroll_, {}) + scroll_;
  }
  // Draws the part in lines as wide as `wide`, the first staff at y; `place` may move a line, given its place and height, to another page.
  double draw(QPainter& g, double wide, double y, const std::function<double(double, double)>& place) {
    const json *m = s_->source(), *c = s_->clipJson();
    const double cs = clipStartQn(s_->ctx, *c), ce = cs + clipLengthQn(s_->ctx, *c), u = sp_;
    const Score sc = engrave(s_->p(), *m, s_->origin(), cs, ce, jv(*c, "loopSource", false) ? std::max(1e-3, jv(*m, "lengthQn", 4.0)) : 0);
    if (sc.measures.empty()) return y;
    const double left = 34, right = wide - 14, gap = 6 * u, sysH = sc.staves == 2 ? 4 * u * 2 + gap + 9 * u : 4 * u + 9 * u;
    // measure widths from their densest staff
    auto width1 = [&](const ScoreMeasure& me) { size_t n = 1; for (auto& s0 : me.staff) n = std::max(n, s0.size()); return std::max(7 * u, double(n) * 3.1 * u + 2 * u); };
    // a change of key: the signs of the old one that no longer hold are taken back, then come those of the new one
    auto keySigns = [&](size_t k, bool head) {
      std::vector<std::pair<int, int>> v;  // letter, sign
      const int f = sc.measures[k].fifths, was = k ? sc.measures[k - 1].fifths : f;
      if (sc.staves == 1 && sc.clef[0] == 4) return v;
      auto each = [](int x, const std::function<void(int, int)>& fn) { for (int n = 0; n < std::min(7, std::abs(x)); ++n) fn(kSharps[x > 0 ? n : 6 - n], x > 0 ? 1 : -1); };
      if (f != was) each(was, [&](int l, int a) { if (keyAlter(l, f) != a) v.push_back({l, 0}); });
      if (f != was || head) each(f, [&](int l, int a) { v.push_back({l, a}); });
      return v;
    };
    auto newMetre = [&](size_t k) { return !k || sc.measures[k].bar.num != sc.measures[k - 1].bar.num || sc.measures[k].bar.den != sc.measures[k - 1].bar.den; };
    auto room = [&](size_t k) { const size_t n = keySigns(k, false).size(); return n ? (n * .95 + .6) * u : 0; };
    size_t i = 0;
    while (i < sc.measures.size()) {
      const auto signs = keySigns(i, true);
      const double head = 4.2 * u + signs.size() * .95 * u + (newMetre(i) ? 2.4 * u : 0) + u;
      size_t j = i;
      double need = 0;
      while (j < sc.measures.size() && (j == i || need + width1(sc.measures[j]) + room(j) < right - left - head)) { need += width1(sc.measures[j]) + (j == i ? 0 : room(j)); ++j; }
      const double stretch = j == sc.measures.size() ? std::min(1.6, (right - left - head) / need) : (right - left - head) / need;
      const double lineEnd = left + head + need * stretch;
      if (place) y = place(y, sysH);
      for (int st = 0; st < sc.staves; ++st) {
        const double bottom = y + 4 * u + st * (4 * u + gap);
        const int clef = sc.clef[st];
        auto Y = [&](int step) { return bottom - (step - clefBottom(clef)) * u / 2; };
        g.setPen(QPen(ink(), .9));
        for (int l = 0; l < 5; ++l) g.drawLine(QPointF(left, bottom - l * u), QPointF(lineEnd, bottom - l * u));
        drawClef(g, clef, left + 1.7 * u, bottom);
        auto drawKey = [&](const std::vector<std::pair<int, int>>& v, double x) {
          for (const auto& [letter, a] : v) {
            int step = letter;
            const int top = clefBottom(clef) + (a > 0 || (!a && v.back().second >= 0) ? 9 : 7);
            while (step + 7 <= top) step += 7;
            drawAccidental(g, a, x, Y(step));
            x += .95 * u;
          }
          return x;
        };
        const double x = drawKey(signs, left + 4 * u);
        if (newMetre(i)) {
          QFont f("serif"); f.setPixelSize(int(2.4 * u)); f.setBold(true); g.setFont(f); g.setPen(ink());
          g.drawText(QRectF(x, bottom - 4 * u, 2 * u, 2 * u), Qt::AlignCenter, QString::number(sc.measures[i].bar.num));
          g.drawText(QRectF(x, bottom - 2 * u, 2 * u, 2 * u), Qt::AlignCenter, QString::number(sc.measures[i].bar.den));
        }
        double mx = left + head;
        std::map<std::string, QPointF> tieFrom;  // note id -> right side of the previous head
        for (size_t k = i; k < j; ++k) {
          const ScoreMeasure& me = sc.measures[k];
          const double w = width1(me) * stretch;
          if (k > i && newMetre(k)) {
            QFont f("serif"); f.setPixelSize(int(1.6 * u)); g.setFont(f); g.setPen(ink()); g.drawText(QPointF(mx, bottom - 5 * u), QString("%1/%2").arg(me.bar.num).arg(me.bar.den));
          }
          if (st == 0) { QFont f = font(); f.setPixelSize(9); g.setFont(f); g.setPen(QColor(0x90, 0x80, 0x68)); g.drawText(QPointF(mx - 2, bottom - 4 * u - 6), QString::number(me.bar.index + 1)); }
          if (k > i) { drawKey(keySigns(k, false), mx + .9 * u); mx += room(k) * stretch; }
          measure(g, me, st, clef, bottom, mx, w, tieFrom);
          slots_.push_back({QRectF(mx, bottom - 7 * u, w, 10 * u), me.bar.qn, me.bar.len, clef, bottom, me.fifths});
          mx += w;
          g.setPen(QPen(ink(), k + 1 == sc.measures.size() ? 2.4 : 1.1));
          g.drawLine(QPointF(mx, st ? bottom - 4 * u - gap - (4 * u) * 0 : bottom - 4 * u), QPointF(mx, bottom));
        }
        for (auto& [id, a] : tieFrom) arc(g, a, QPointF(lineEnd + u, a.y()), false);  // continues on the next line
      }
      if (sc.staves == 2) { g.setPen(QPen(ink(), 1.4)); g.drawLine(QPointF(left, y), QPointF(left, y + 8 * u + gap)); QPainterPath br({left - 5, y}); br.cubicTo(left - 18, y + (4 * u + gap / 2) * .6, left - 4, y + 4 * u + gap / 2 - 6, left - 16, y + 4 * u + gap / 2); br.cubicTo(left - 4, y + 4 * u + gap / 2 + 6, left - 18, y + (4 * u + gap / 2) * 1.4, left - 5, y + 8 * u + gap); g.setPen(QPen(ink(), 2)); g.setBrush(Qt::NoBrush); g.drawPath(br); }
      y += sysH;
      i = j;
    }
    return y;
  }
  QString savePdf(const QString& file) override {
    if (!s_->source() || !s_->clipJson()) return QObject::tr("Open an event with notes first");
    QByteArray bytes;
    QBuffer out(&bytes);
    out.open(QIODevice::WriteOnly);
    QPdfWriter pdf(&out);
    pdf.setResolution(144);
    pdf.setPageSize(QPageSize(QLocale().measurementSystem() == QLocale::ImperialUSSystem ? QPageSize::Letter : QPageSize::A4));
    pdf.setPageMargins(QMarginsF(12, 14, 12, 14), QPageLayout::Millimeter);
    const QString part = jq(*s_->track(), "name"), name = jq(*s_->clipJson(), "name").isEmpty() ? part : jq(*s_->clipJson(), "name");
    pdf.setTitle(name);
    pdf.setCreator("OpenStudio");
    QPainter g;
    if (!g.begin(&pdf)) return QObject::tr("The page could not be drawn");
    g.setRenderHint(QPainter::Antialiasing);
    const double was = std::exchange(sp_, 10.0), w = pdf.width(), h = pdf.height();
    print_ = true;
    auto put = [&](double y, int px, int align, const QString& t) { QFont f("serif"); f.setPixelSize(px); g.setFont(f); g.setPen(ink()); g.drawText(QRectF(0, y, w, px * 1.5), align, g.fontMetrics().elidedText(t, Qt::ElideRight, int(w))); };
    int page = 1;
    auto number = [&] { put(h - 24, 16, Qt::AlignHCenter, QString::number(page)); };
    put(0, 34, Qt::AlignHCenter, name);
    if (part != name) put(54, 20, Qt::AlignLeft, part);
    number();
    draw(g, w, 90 + 5 * sp_, [&](double y, double line) {
      if (y - 5 * sp_ + line <= h - 30) return y;
      pdf.newPage(); ++page; number();
      return 5 * sp_;
    });
    g.end();
    print_ = false; sp_ = was;
    update();  // the places of the notes are those of the screen again
    QSaveFile f(file);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit() ? QString() : f.errorString();
  }
  void arc(QPainter& g, QPointF a, QPointF b, bool up) const {
    const double h = (up ? -1 : 1) * sp_ * .9;
    QPainterPath p(a + QPointF(0, h * .3)); p.quadTo((a + b) / 2 + QPointF(0, h * 1.3), b + QPointF(0, h * .3)); p.quadTo((a + b) / 2 + QPointF(0, h * 1.02), a + QPointF(0, h * .3));
    g.setPen(QPen(ink(), .8)); g.setBrush(ink()); g.drawPath(p);
  }
  void measure(QPainter& g, const ScoreMeasure& me, int st, int clef, double bottom, double x0, double w, std::map<std::string, QPointF>& ties) {
    const double u = sp_;
    const auto& ev = me.staff[st];
    auto Y = [&](int step) { return bottom - (step - clefBottom(clef)) * u / 2; };
    // horizontal position: half proportional to time, half evenly spaced
    auto X = [&](size_t i) { return x0 + 2 * u + (w - 2.5 * u) * (.5 * (ev[i].qn - me.bar.qn) / me.bar.len + .5 * double(i) / double(std::max<size_t>(1, ev.size()))); };
    const int midStep = clefBottom(clef) + 4;
    struct Stem { double x, y0, y1; bool up; };
    std::vector<Stem> stems(ev.size());
    std::map<int, std::vector<size_t>> beams;
    for (size_t i = 0; i < ev.size(); ++i) if (ev[i].beam >= 0) beams[ev[i].beam].push_back(i);
    auto up = [&](const std::vector<size_t>& v) { int far = 0; for (size_t i : v) for (auto& h : ev[i].heads) if (std::abs(h.step - midStep) >= std::abs(far)) far = h.step - midStep; return far < 0; };
    for (size_t i = 0; i < ev.size(); ++i) {
      const ScoreEvent& e = ev[i];
      if (e.rest) { drawRest(g, e, ev.size() == 1 ? x0 + w / 2 : X(i), bottom); continue; }
      const double x = X(i);
      const bool dirUp = up(e.beam >= 0 ? beams[e.beam] : std::vector<size_t>{i});
      const int lo = e.heads.front().step, hi = e.heads.back().step;
      g.setPen(QPen(ink(), 1));
      for (int l = clefBottom(clef) - 2; l >= lo; l -= 2) g.drawLine(QPointF(x - u, Y(l)), QPointF(x + u, Y(l)));
      for (int l = clefBottom(clef) + 10; l <= hi; l += 2) g.drawLine(QPointF(x - u, Y(l)), QPointF(x + u, Y(l)));
      int prev = -99; bool side = false;
      for (const ScoreHead& h : e.heads) {
        side = h.step - prev == 1 ? !side : false;  // seconds sit on opposite sides of the stem
        prev = h.step;
        const double hx = x + (side ? 1.15 * u * (dirUp ? 1 : -1) : 0), hy = Y(h.step);
        const bool sel = !print_ && s_->sel.count(h.id);
        const QColor col = sel ? theme::accent.darker(110) : ink();
        g.save(); g.translate(hx, hy); g.rotate(-18);
        g.setPen(QPen(col, u * .16)); g.setBrush(e.base >= 4 ? QBrush(col) : QBrush(Qt::NoBrush));
        g.drawEllipse(QPointF(0, 0), .58 * u, .4 * u);
        g.restore();
        if (h.showAccidental) drawAccidental(g, h.alter, x - 1.35 * u, hy);
        if (e.dots) { g.setPen(Qt::NoPen); g.setBrush(col); g.drawEllipse(QPointF(x + 1.15 * u + (side ? u : 0), hy - (h.step % 2 == clefBottom(clef) % 2 ? .5 * u : 0)), .15 * u, .15 * u); }
        if (auto t = ties.find(h.id); t != ties.end()) { arc(g, t->second, QPointF(hx - .7 * u, hy), !dirUp); ties.erase(t); }
        if (e.tied) ties[h.id] = QPointF(hx + .7 * u, hy);
        heads_.push_back({QRectF(hx - .8 * u, hy - .6 * u, 1.6 * u, 1.2 * u), h.id, h.pitch, e.qn});
      }
      stems[i] = {x + (dirUp ? .52 : -.52) * u, dirUp ? Y(lo) : Y(hi), dirUp ? Y(hi) - 3.3 * u : Y(lo) + 3.3 * u, dirUp};
      if (e.base == 1 || e.beam >= 0) continue;
      g.setPen(QPen(ink(), 1.2)); g.drawLine(QPointF(stems[i].x, stems[i].y0), QPointF(stems[i].x, stems[i].y1));
      for (int n = 0, cnt = e.base == 8 ? 1 : e.base == 16 ? 2 : e.base == 32 ? 3 : 0; n < cnt; ++n) {
        const double d = dirUp ? 1 : -1, fy = stems[i].y1 + d * n * .75 * u;
        QPainterPath p({stems[i].x, fy}); p.cubicTo(stems[i].x + .2 * u, fy + d * .8 * u, stems[i].x + 1.3 * u, fy + d * 1.0 * u, stems[i].x + .8 * u, fy + d * 2.1 * u); p.cubicTo(stems[i].x + 1.0 * u, fy + d * 1.2 * u, stems[i].x + .3 * u, fy + d * 1.1 * u, stems[i].x, fy + d * .7 * u);
        g.setPen(Qt::NoPen); g.setBrush(ink()); g.drawPath(p);
      }
    }
    for (auto& [id, v] : beams) {
      const bool dirUp = stems[v[0]].up;
      const double d = dirUp ? 1 : -1;
      // straight beam following the outer notes, moved out until every stem is long enough
      const Stem &a = stems[v.front()], &b = stems[v.back()];
      const double slope = std::clamp((b.y1 - a.y1) / std::max(1.0, b.x - a.x), -.22, .22);
      double off = 0;
      for (size_t i : v) { const double yb = a.y1 + slope * (stems[i].x - a.x); off = dirUp ? std::min(off, stems[i].y1 - yb) : std::max(off, stems[i].y1 - yb); }
      auto yb = [&](double x) { return a.y1 + off + slope * (x - a.x); };
      g.setPen(QPen(ink(), 1.2));
      for (size_t i : v) g.drawLine(QPointF(stems[i].x, stems[i].y0), QPointF(stems[i].x, yb(stems[i].x)));
      g.setPen(Qt::NoPen); g.setBrush(ink());
      auto bar = [&](double x1, double x2, int level) { const double o = d * level * .75 * u, t = d * .48 * u; g.drawPolygon(QPolygonF({{x1, yb(x1) + o}, {x2, yb(x2) + o}, {x2, yb(x2) + o + t}, {x1, yb(x1) + o + t}})); };
      bar(a.x - .6, b.x + .6, 0);
      for (int level = 1; level < 3; ++level) {
        const int need = level == 1 ? 16 : 32;
        for (size_t n = 0; n < v.size(); ++n) {
          if (ev[v[n]].base < need) continue;
          if (n + 1 < v.size() && ev[v[n + 1]].base >= need) bar(stems[v[n]].x, stems[v[n + 1]].x, level);
          else if (n == 0 || ev[v[n - 1]].base < need) { const double x = stems[v[n]].x; if (n) bar(x - 1.1 * u, x, level); else bar(x, x + 1.1 * u, level); }
        }
      }
    }
  }

  void mousePressEvent(QMouseEvent* e) override {
    grab_.clear();
    const QPointF p = e->position();
    for (const Head& h : heads_) if (h.r.contains(p)) {
      if (s_->tool == Session::Erase) { s_->edit("Erase notes", [&](json& m) { removeNotes(m, {h.id}); }); return; }
      if (e->modifiers() & Qt::ControlModifier) { if (!s_->sel.erase(h.id)) s_->sel.insert(h.id); } else if (!s_->sel.count(h.id)) s_->sel = {h.id};
      grab_ = h.id; pressY_ = p.y(); base_ = *s_->source(); ensureIds(base_);
      s_->preview(h.pitch, 100, true); s_->preview(h.pitch, 0, false);
      s_->changed();
      return;
    }
    if (s_->tool != Session::Draw) { s_->sel.clear(); s_->changed(); return; }
    for (const Slot& t : slots_) if (t.r.contains(p)) {
      const int step = clefBottom(t.clef) + int(std::lround((t.bottom - p.y()) / (sp_ / 2))), letter = ((step % 7) + 7) % 7;
      const int pitch = 12 * ((step - letter) / 7 + 1) + kPc[letter] + keyAlter(letter, t.fifths) - jv(jo(*s_->source(), "notation"), "transposeSemis", 0);
      const double u = std::clamp((p.x() - t.r.x() - 2 * sp_) / (t.r.width() - 2.5 * sp_), 0.0, .999), q = t.qn + std::floor(u * t.len / s_->grid() + .25) * s_->grid();
      std::string id;
      s_->edit("Write note", [&](json& m) { const double t = q - s_->origin(); id = addNote(m, pitch, t - s_->turnAt(t), s_->entryLen(), s_->velocity); });
      s_->sel = {id};
      s_->changed();
      return;
    }
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (grab_.empty() || !(e->buttons() & Qt::LeftButton)) return;
    const int steps = int(std::lround((pressY_ - e->position().y()) / (sp_ / 2)));
    if (steps == 0 && startStep_ == 0) return;
    startStep_ = steps;
    bool minor = false;
    const int root = keyAt(s_->p(), s_->origin(), &minor);
    s_->edit("Move notes", [&](json& m) { m = base_; if (steps) transposeInScale(m, s_->sel, steps, root, minor ? "minor" : "major"); }, "score.move");
  }
  void mouseReleaseEvent(QMouseEvent*) override { grab_.clear(); startStep_ = 0; s_->ctx->doc->endMerge(); }
  void wheelEvent(QWheelEvent* e) override { if (e->modifiers() & Qt::ControlModifier) { zoom(e->angleDelta().y() > 0 ? 1.1 : 1 / 1.1); return; } scroll_ = std::clamp(scroll_ - e->angleDelta().y() / 2.0, 0.0, std::max(0.0, total_ - height() * .7)); update(); }
};
}  // namespace
View* createScoreView(Session* s, QWidget* p) { return new ScoreView(s, p); }
}  // namespace tram::ed
