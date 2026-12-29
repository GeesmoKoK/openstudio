#include "prep.h"
#include "models.h"
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include "ui/arrange/ops.h"

namespace tram::prep {
namespace {
QString plain(const QString& s) {  // lower case, without accents, words apart
  QString out;
  for (const QChar c : s.normalized(QString::NormalizationForm_D).toLower()) if (c.category() != QChar::Mark_NonSpacing) out += c.isLetterOrNumber() ? c : QChar(' ');
  return out.simplified();
}
double median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
  return v[v.size() / 2];
}
}  // namespace

// ---------------- files ----------------
QStringList buses() { return {"CLICK", "GUIDE", "MD", "DRUMS", "PERC", "BASS", "AG", "EG", "KEYS", "CHOIR", "VOICE", "OTHERS", "ORIGINAL"}; }
Place placeOf(const QString& fileName) {
  static const std::vector<std::pair<QRegularExpression, Place>> rules = [] {
    std::vector<std::pair<QRegularExpression, Place>> r;
    auto add = [&](const char* re, const char* bus, Role role = Role::Stem) { r.emplace_back(QRegularExpression(QStringLiteral("\\b(?:%1)\\b").arg(QLatin1String(re))), Place{QLatin1String(bus), role}); };
    // The first that fits wins: "synth bass" is a bass, "guide vocal" is no guide, "electric piano" is a keyboard.
    add("click(?: ?track)?|clic|claqueta|metronom[eo]?|metro", "CLICK", Role::Click);
    add("(?:guide|guia|scratch|lead) (?:voc\\w*|vox|voz|veu)|(?:voc\\w*|vox|voz|veu) guia", "VOICE");
    add("guide|guides|guia|guias|cues?|cue ?track|spoken|indicaciones|avisos", "GUIDE", Role::Guide);
    add("md|musical director|talk ?back", "MD");
    add("original|master|full ?mix|mix|mezcla|reference|referencia|ref", "ORIGINAL", Role::Reference);
    add("(?:\\w+ )*(?:bass|bajo|baix|baixo|sub ?bass|sub|808)(?: \\w+)*", "BASS");
    add("(?:bgvs?|bvs?|backing|background|coros|choir|choirs|gang|harmon\\w*|voces|veus|crowd|vocals bg|choir\\w*)(?: \\w+)*", "CHOIR");
    add("lead|vocals?|vox|voz|veu|voice|soprano|alto|contralto|tenor", "VOICE");
    add("electric piano|piano electrico|e piano|ep|rhodes|wurli\\w*|pianos?|keys?|keyboards?|teclados?|teclats?|teclas|organs?|organo|orgue|orgao|hammond|b3|synths?|sintetizador\\w*|sinte|sint|pads?|leads?|arps?|arpegg?i\\w*|plucks?|bells|strings?|cuerdas|cordes|cordas|celesta|clav\\w*|mellotron", "KEYS");
    add("ag|acoustics?|acustica|guitarra acustica|acoustic guitars?|ac gtr|nylon|ukelele|ukulele|mandolin\\w*|banjo", "AG");
    add("eg|electrics?|electrica|eletrica|guitars?|guitarras?|guitarres?|gtrs?|gtr|eg midi|slide|lap steel", "EG");
    add("drums?|drum ?kit|bateria|kick|snare|bombo|caja|toms?|hats?|hi ?hats?|overheads?|cymbals?|platos", "DRUMS");
    add("perc\\w*|loops?|shakers?|tambourine|pandero|pandereta|congas?|bongos?|claps?|palmas|beats?|programming|ritmos?|cajon", "PERC");
    return r;
  }();
  QString n = plain(QFileInfo(fileName).completeBaseName().replace('_', ' '));
  n.replace(QRegularExpression("([a-z])(\\d)"), "\\1 \\2");  // "EG1"
  for (const auto& [re, place] : rules) if (re.match(n).hasMatch()) return place;
  return {"OTHERS", Role::Stem};
}

// ---------------- click ----------------
Pulses pulsesOf(const Audio& x, double sr) {
  Pulses out;
  const int hop = std::max(1, int(sr / 1000));
  std::vector<float> y(x.size() / size_t(hop));
  for (size_t i = 0; i < y.size(); ++i) for (int k = 0; k < hop; ++k) y[i] = std::max(y[i], std::abs(x[i * size_t(hop) + size_t(k)]));
  if (y.size() < 1000) return out;
  auto sorted = y;
  const size_t top = size_t(double(sorted.size()) * .998);
  std::nth_element(sorted.begin(), sorted.begin() + long(top), sorted.end());
  if (sorted[top] < .002f) return out;
  const float th = .12f * sorted[top];
  const double ms = hop / sr;
  std::vector<double> at;
  std::vector<std::array<float, 2>> kind;  // how loud, how bright
  for (size_t i = 0, last = 0; i < y.size(); ++i) {
    if (y[i] <= th || (i && y[i - 1] > th)) continue;
    const bool fresh = at.empty() || double(i - last) * ms > .09;
    last = i;
    if (!fresh) continue;
    float loud = 0;
    for (size_t k = i; k < std::min(y.size(), i + 25); ++k) loud = std::max(loud, y[k]);
    double e = 1e-12, de = 0;  // the mean frequency, from the slope of the wave
    for (size_t k = i * size_t(hop) + 1; k < std::min(x.size(), (i + 20) * size_t(hop)); ++k) { e += double(x[k]) * x[k]; de += double(x[k] - x[k - 1]) * (x[k] - x[k - 1]); }
    at.push_back(double(i) * ms);
    kind.push_back({20 * std::log10(loud), float(6 * std::log2(std::sqrt(de / e) * sr))});
  }
  if (at.size() < 8) return out;
  std::vector<double> d(at.size() - 1);
  for (size_t i = 0; i < d.size(); ++i) d[i] = at[i + 1] - at[i];
  const double p = median(d);
  double now = p;
  int n = 0, good = 0, all = 0;
  auto put = [&](size_t i) { out.sec.push_back(at[i]); out.index.push_back(n); out.loud.push_back(kind[i][0]); out.bright.push_back(kind[i][1]); };
  put(0);
  size_t was = 0;
  for (size_t i = 1; i < at.size(); ++i) {
    const double g = at[i] - at[was];
    const int k = int(std::lround(g / now));
    const bool fits = k > 0 && std::abs(g - k * now) < .12 * now;
    if (!fits && g < .7 * now) {  // something between two beats, unless that is the pace from here on
      const bool faster = i + 2 < at.size() && std::abs(d[i] - g) < .04 * g && std::abs(d[i + 1] - g) < .04 * g;
      if (!faster) { ++all; continue; }
      now = g;
    } else if (!fits && i + 1 < at.size() && std::abs(d[i] - g) < .04 * g && g < 1.8 * now) now = g;  // another tempo
    ++all;
    good += fits;
    n += std::max(1, int(std::lround(g / now)));
    if (fits && k == 1) now += .15 * (g - now);
    put(i);
    was = i;
  }
  out.steady = all ? double(good) / all : 0;
  out.period = p;
  return out;
}
Pulses pulsesFrom(const std::vector<double>& beats) {
  Pulses p;
  p.sec = beats;
  p.index.resize(beats.size());
  std::iota(p.index.begin(), p.index.end(), 0);
  std::vector<double> d;
  for (size_t i = 1; i < beats.size(); ++i) d.push_back(beats[i] - beats[i - 1]);
  p.period = median(d);
  return p;
}
Pulses pulsesFrom(const Beats& b) {
  Pulses p;
  const size_t n = b.sec.size();
  if (n < 8) return p;
  std::vector<double> d;
  for (size_t i = 1; i < n; ++i) d.push_back(b.sec[i] - b.sec[i - 1]);
  const double mid = median(d);
  // Most songs keep one tempo: then all beats fall together on one grid, whatever is missing or stands between two
  auto together = [&](double period, double* phase) {
    double re = 0, im = 0;
    for (double t : b.sec) { const double a = 2 * M_PI * t / period; re += std::cos(a); im += std::sin(a); }
    if (phase) *phase = std::atan2(im, re) / (2 * M_PI) * period;
    return std::hypot(re, im) / double(n);
  };
  double period = mid, all = 0;
  for (double part : {1., .5}) {
    double top = 0, best = mid;
    for (double k = .96; k < 1.04; k *= 1 + .05 * mid / b.sec[n - 1]) if (const double here = together(mid * part * k, nullptr); here > top) { top = here; best = mid * part * k; }
    if (top > all + (all < .6 ? 0 : .15)) { all = top; period = best; }
  }
  std::vector<bool> first;
  if (double phase = 0; together(period, &phase) > .6) {  // about .2 when the tempo wanders
    for (int again = 0; again < 3; ++again) {  // the line through those that are on it
      double c = 0, sx = 0, sy = 0, xx = 0, xy = 0;
      for (double t : b.sec) { const double x = std::round((t - phase) / period); if (std::abs(t - phase - x * period) < .2 * period) { ++c; sx += x; sy += t; xx += x * x; xy += x * t; } }
      period = (c * xy - sx * sy) / (c * xx - sx * sx);
      phase = (sy - period * sx) / c;
    }
    const int last = int(std::floor((b.sec[n - 1] - phase) / period + .5));
    std::vector<int> at;
    for (double t : b.sec) at.push_back(int(std::lround((t - phase) / period)));
    for (int i = at[0]; i <= last; ++i) { p.sec.push_back(phase + i * period); p.index.push_back(i - at[0]); }
    first.resize(p.sec.size());
    for (size_t i = 0; i < n; ++i) if (b.first[i] && at[i] <= last) first[size_t(at[i] - at[0])] = true;
    p.steady = 1;
  } else {
    double now = mid;
    size_t was = 0, lost = 0;
    int at = 0;
    auto put = [&](size_t i) { p.sec.push_back(b.sec[i]); p.index.push_back(at); first.push_back(b.first[i]); was = i; lost = 0; };
    put(0);
    for (size_t i = 1; i < n; ++i) {
      double g = b.sec[i] - b.sec[was];
      const int k = int(std::lround(g / now));
      if (k > 0 && std::abs(g - k * now) < .18 * now) { at += k; if (k < 3) now += .3 * (g / k - now); put(i); continue; }
      if (++lost < 6 || i + 6 >= n) continue;  // some beats beside: go on. Many: another tempo from here
      std::vector<double> next(d.begin() + long(i), d.begin() + long(i + 6));
      now = median(next);
      for (double r : {.5, 2.}) if (std::abs(std::log2(now * r / mid)) < std::abs(std::log2(now / mid)) - .1) now *= r;
      at += std::max(1, int(std::lround(g / now)));
      put(i);
    }
    p.steady = double(p.sec.size()) / double(n);
    const std::vector<double> raw = p.sec;  // to 20 ms: a line through the neighbours, as many as hold the same tempo
    const int m = int(raw.size());
    for (int i = 0; i < m; ++i) for (int k = 8; k > 1; k /= 2) {
      const int from = std::max(0, i - k), to = std::min(m - 1, i + k);
      double c = to - from + 1, sx = 0, sy = 0, xx = 0, xy = 0, off = 0;
      for (int j = from; j <= to; ++j) { const double x = p.index[size_t(j)] - p.index[size_t(i)], y = raw[size_t(j)]; sx += x; sy += y; xx += x * x; xy += x * y; }
      const double slope = (c * xy - sx * sy) / (c * xx - sx * sx), t = (sy - slope * sx) / c;
      for (int j = from; j <= to; ++j) off = std::max(off, std::abs(t + slope * (p.index[size_t(j)] - p.index[size_t(i)]) - raw[size_t(j)]));
      if (off < .03) { p.sec[size_t(i)] = t; break; }
    }
    d.clear();
    for (int i = 1; i < m; ++i) d.push_back((p.sec[size_t(i)] - p.sec[size_t(i - 1)]) / (p.index[size_t(i)] - p.index[size_t(i - 1)]));
    period = median(d);
    // A beat lost or counted twice moves every bar after it: go back to the first beats that were heard, when some agree
    std::array<int, 9> apart{};
    for (int i = 0, was = -1; i < m; ++i) if (first[size_t(i)]) { if (was >= 0 && p.index[size_t(i)] - was < 9) ++apart[size_t(p.index[size_t(i)] - was)]; was = p.index[size_t(i)]; }
    const int bar = apart[3] > apart[4] + apart[2] ? 3 : 4;
    std::vector<double> score(static_cast<size_t>(bar));
    std::vector<std::array<int, 4>> from(p.index.size());
    for (size_t i = 0; i < p.index.size(); ++i) {
      const int best = int(std::max_element(score.begin(), score.end()) - score.begin());
      const double jump = score[size_t(best)] - 4;
      for (int k = 0; k < bar; ++k) {
        double& here = score[size_t(k)];
        from[i][size_t(k)] = here >= jump ? k : best;
        here = std::max(here, jump) + ((p.index[i] - k) % bar == 0 ? (first[i] ? 1 : -.3) : first[i] ? -.5 : 0);
      }
    }
    std::vector<int> stands(p.index.size());
    for (int i = m - 1, k = int(std::max_element(score.begin(), score.end()) - score.begin()); i >= 0; --i) { stands[size_t(i)] = k; k = from[size_t(i)][size_t(k)]; }
    for (int i = 1, more = 0; i < m; ++i) { more += (stands[size_t(i - 1)] - stands[size_t(i)] + bar) % bar; p.index[size_t(i)] += more; }
  }
  p.period = period;
  p.music = true;
  for (bool f : first) { p.loud.push_back(f ? 6.f : 0.f); p.bright.push_back(0); }  // as a click whose first beat is louder
  return p;
}
static double paceOf(const std::vector<Phrase>& said);
Pulses pulsesIn(const Audio& mix, double sr, const std::vector<Phrase>& said, double rough) {
  const size_t hop = 64, n = mix.size() / hop;
  const double fr = sr / double(hop);
  if (n < size_t(fr * 20) || rough <= 0) return {};
  std::vector<float> e(n), on(n);
  for (size_t i = 0; i < n; ++i) { double s = 0; for (size_t k = i * hop; k < (i + 1) * hop; ++k) s += double(mix[k]) * mix[k]; e[i] = float(std::log(s / double(hop) + 1e-6)); }
  for (size_t i = 3; i < n; ++i) on[i] = std::min(3.f, std::max(0.f, e[i] - std::min({e[i - 1], e[i - 2], e[i - 3]})));
  const double mean = std::accumulate(on.begin(), on.end(), 0.) / double(n);
  if (mean <= 0) return {};
  // Songs made with a computer keep one tempo to the last beat: folded by the right one, all attacks fall together. So do
  // the words of a guide, which are put exactly on the beats.
  const double pace = paceOf(said);
  double top = 0, period = 0, phase = 0;
  constexpr int B = 48;
  for (double ratio : {.5, 2 / 3., .75, 1., 4 / 3., 1.5, 2.}) {
    if (const double b = rough * ratio; b < 62 || b > 185) continue;
    for (double k = .97; k < 1.03; k *= 1 + .006 * fr / double(n)) {
      const double per = 60 / (rough * ratio * k);
      std::array<float, B> sum{};
      double at = 0;
      const double step = B / (per * fr);
      for (size_t i = 0; i < n; ++i, at += step) { if (at >= B) at -= B; sum[size_t(at)] += on[i]; }
      double re = 0, im = 0;
      for (const Phrase& s : said) { re += std::cos(2 * M_PI * s.a / per); im += std::sin(2 * M_PI * s.a / per); }
      const bool voiced = said.size() >= 6;
      const double voice = voiced ? std::hypot(re, im) / double(said.size()) : 0, spoken = std::atan2(im, re) / (2 * M_PI) * B;
      for (int b = 0; b < B; ++b) {
        if (voiced && std::abs(std::remainder(b + 1 - spoken, B)) > 3) continue;
        const double here = (sum[size_t(b)] + sum[size_t((b + 1) % B)]) / (2 * mean * double(n) / B);
        const double score = here + 6 * voice + (pace > .1 && std::abs(std::log2(pace / per)) < .2 ? 3 : 0) - .3 * std::abs(std::log2(60 / per / 105));
        if (score > top) { top = score; period = per; phase = (b + .7) / B * per; }
      }
    }
  }
  if (top < (said.size() >= 6 ? 6 : 1.8)) return {};
  std::vector<double> beats;
  for (double t = phase; t < double(n) / fr; t += period) beats.push_back(t);
  return pulsesFrom(beats);
}
double timeAt(const Pulses& p, double index) {
  if (p.sec.empty()) return index * .5;
  if (p.sec.size() == 1) return p.sec[0] + (index - p.index[0]) * (p.period > 0 ? p.period : .5);
  size_t i = size_t(std::upper_bound(p.index.begin(), p.index.end(), index) - p.index.begin());
  const size_t n = p.sec.size(), far = std::min<size_t>(n - 1, 16);
  if (i == 0) return p.sec[0] - (p.index[0] - index) * (p.sec[far] - p.sec[0]) / (p.index[far] - p.index[0]);
  if (i == n) return p.sec[n - 1] + (index - p.index[n - 1]) * (p.sec[n - 1] - p.sec[n - 1 - far]) / (p.index[n - 1] - p.index[n - 1 - far]);
  return p.sec[i - 1] + (index - p.index[i - 1]) * (p.sec[i] - p.sec[i - 1]) / (p.index[i] - p.index[i - 1]);
}
static double indexAt(const Pulses& p, double sec) {
  if (p.sec.size() < 2) return p.period > 0 && !p.sec.empty() ? (sec - p.sec[0]) / p.period : 0;
  double lo = p.index.front() - std::max(0., p.sec.front() - sec) / p.period * 2 - 2, hi = p.index.back() + std::max(0., sec - p.sec.back()) / p.period * 2 + 2;
  for (int i = 0; i < 50; ++i) { const double m = (lo + hi) / 2; (timeAt(p, m) < sec ? lo : hi) = m; }
  return (lo + hi) / 2;
}

// ---------------- guide ----------------
std::vector<Phrase> phrasesOf(const Audio& x, double sr) {
  const size_t hop = size_t(sr / 50);
  std::vector<float> e(hop ? x.size() / hop : 0);
  for (size_t i = 0; i < e.size(); ++i) { double s = 0; for (size_t k = 0; k < hop; ++k) s += double(x[i * hop + k]) * x[i * hop + k]; e[i] = float(std::sqrt(s / double(hop))); }
  std::vector<float> loud;
  for (float v : e) if (v > 1e-5f) loud.push_back(v);
  if (loud.empty()) return {};
  const size_t top = size_t(double(loud.size() - 1) * .99);
  std::nth_element(loud.begin(), loud.begin() + long(top), loud.end());
  const float th = std::max(.06f * loud[top], 1e-4f);
  std::vector<std::pair<int, int>> seg;
  for (int i = 0; i < int(e.size()); ++i) {
    if (e[size_t(i)] <= th) continue;
    if (!seg.empty() && i - seg.back().second < 20) seg.back().second = i; else seg.emplace_back(i, i);
  }
  std::vector<Phrase> out;
  for (auto [a, b] : seg) if (b - a >= 5) out.push_back({a / 50., (b + 1) / 50., {}});
  return out;
}

namespace {
struct Kind { const char *re, *es, *en; };
const std::vector<Kind>& kinds() {
  static const std::vector<Kind> k{
      {"pre ?(?:chorus|coros?|cor)", "PRE-CORO", "PRE-CHORUS"}, {"post ?(?:chorus|coro)", "POST-CORO", "POST-CHORUS"}, {"instrumental", "INSTRUMENTAL", "INSTRUMENTAL"},
      {"interlud\\w*", "INTERLUDIO", "INTERLUDE"}, {"intro\\w*", "INTRO", "INTRO"}, {"vers[eo]s?|estrofa|verse", "VERSO", "VERSE"}, {"chorus|coros?|estribillo|korus|core", "CORO", "CHORUS"},
      {"bridge|puente|brich|brigde|pont|ponte", "PUENTE", "BRIDGE"}, {"refr[ae]in|refran|the frame", "REFRAIN", "REFRAIN"}, {"tag|tac", "TAG", "TAG"}, {"vamp\\w*|bamp", "VAMP", "VAMP"}, {"solo", "SOLO", "SOLO"},
      {"turn ?around", "TURNAROUND", "TURNAROUND"}, {"break ?down|baja intensidad", "BREAKDOWN", "BREAKDOWN"}, {"a ?cap+el+a", "ACAPELLA", "ACAPELLA"},
      {"outro|salida", "OUTRO", "OUTRO"}, {"end|ending|final|fin", "FINAL", "ENDING"}, {"repetir|repite|repeat", "REFRAIN", "REFRAIN"}};
  return k;
}
std::vector<int> numbersIn(const QString& t) {  // plain text
  static const QHash<QString, int> words{{"uno", 1}, {"un", 1}, {"one", 1}, {"dos", 2}, {"two", 2}, {"tres", 3}, {"three", 3}, {"cuatro", 4}, {"four", 4}, {"cinco", 5}, {"five", 5}, {"seis", 6}, {"six", 6}, {"siete", 7}, {"seven", 7}, {"ocho", 8}, {"eight", 8}};
  std::vector<int> n;
  for (const QString& w : t.split(' ', Qt::SkipEmptyParts)) {
    if (words.contains(w)) n.push_back(words[w]);
    else if (w[0].isDigit()) { if (w.size() == 1) n.push_back(w.toInt()); else if (QStringLiteral("12345678").contains(w)) for (QChar c : w) n.push_back(c.digitValue()); }
  }
  return n;
}
std::vector<int> countOf(const Phrase& s) {  // nobody says more than three numbers in a second: the rest was made up
  auto n = numbersIn(plain(s.text));
  if (sectionName(s.text, false).isEmpty()) n.resize(std::min(n.size(), std::max<size_t>(1, size_t((s.b - s.a) / .3))));
  return n;
}
bool counting(const std::vector<int>& n) { return n.size() >= 2 && std::adjacent_find(n.begin(), n.end(), [](int a, int b) { return b != a + 1; }) == n.end(); }
}  // namespace
QString sectionName(const QString& heard, bool spanish) {
  static const std::vector<QRegularExpression> re = [] { std::vector<QRegularExpression> r; for (const Kind& k : kinds()) r.emplace_back(QStringLiteral("\\b(?:%1)\\b").arg(QLatin1String(k.re))); return r; }();
  const QString t = plain(heard);
  for (size_t i = 0; i < re.size(); ++i) {
    const auto m = re[i].match(t);
    if (!m.hasMatch()) continue;
    const auto n = numbersIn(t.mid(m.capturedEnd()));
    // "chorus 2 3 4" is a chorus with a count after it, "chorus 2 2 3 4" is the second
    const int number = n.empty() || counting(n) ? 0 : n[0];
    return QLatin1String(spanish ? kinds()[i].es : kinds()[i].en) + (number ? ' ' + QString::number(number) : QString());
  }
  return {};
}
int countIn(const QString& heard) {
  const auto n = numbersIn(plain(heard));
  int best = 0;
  for (size_t i = 0, from = 0; i < n.size(); ++i) { if (i && n[i] != n[i - 1] + 1) from = i; if (i > from) best = std::max(best, n[i]); }
  return best;
}

// ---------------- bars ----------------
static double paceOf(const std::vector<Phrase>& said) {  // seconds from one counted number to the next, 0 when nobody counts
  std::vector<double> paces;
  for (size_t i = 0; i < said.size(); ++i) {
    const Phrase& s = said[i];
    const int c = countIn(s.text), k = int(numbersIn(plain(s.text)).size()) + !sectionName(s.text, false).isEmpty();
    if (c > 2 && k == c && s.b - s.a >= 1) paces.push_back((s.b - s.a - .35) / (c - 1));  // "chorus 2 3 4"
    if (!i) continue;
    const auto a = countOf(said[i - 1]), b = countOf(s);                                 // or number by number
    if (a.size() == 1 && b.size() == 1 && b[0] == a[0] + 1 && s.a - said[i - 1].a < 1.5) paces.push_back(s.a - said[i - 1].a);
  }
  std::sort(paces.begin(), paces.end());  // often one count at half speed comes first
  return paces.empty() ? 0 : paces[paces.size() / 4];
}
Meter meterOf(const Pulses& p, const std::vector<Phrase>& said) {
  Meter best;
  if (p.sec.size() < 8) return best;
  const double rate = 60 / p.period;
  std::vector<double> starts;                       // of what names a section, in pulses: it is said on the first beat of a bar
  std::vector<double> ones;                         // of the first beat of a count, and of the start of the files: those begin with a bar
  if (!p.music) ones.push_back(std::abs(timeAt(p, std::round(indexAt(p, 0)))) < .15 * p.period ? std::round(indexAt(p, 0)) : p.index[0]);
  std::array<int, 9> counted{};
  for (const Phrase& s : said) {
    if (!sectionName(s.text, false).isEmpty()) starts.push_back(indexAt(p, s.a));
  }
  for (size_t i = 0, run = 0; i < said.size(); ++i) {  // where each count ends, also when it is spread over some phrases
    const auto n = countOf(said[i]);
    if (!n.empty() && n[0] == 1 && sectionName(said[i].text, false).isEmpty()) ones.push_back(indexAt(p, said[i].a));
    const auto next = i + 1 < said.size() ? countOf(said[i + 1]) : std::vector<int>();
    run = n.empty() ? 0 : run + n.size();
    if (n.empty() || (!next.empty() && next[0] == n.back() + 1 && said[i + 1].a - said[i].b < 2)) continue;
    if (run > 1 && n.back() > 2 && n.back() < 9) ++counted[size_t(n.back())];
    run = 0;
  }
  const double pace = paceOf(said);
  const int counts = std::max(1, std::accumulate(counted.begin(), counted.end(), 0));
  struct Try { int n, num, den, quarter; double prior; };
  const Try tries[] = {{4, 4, 4, 1, rate > 170 ? -.3 : .15}, {8, 4, 4, 2, rate > 125 ? .1 : -.3}, {6, 6, 8, 2, rate > 100 && rate < 300 ? .05 : -.4}, {3, 3, 4, 1, -.05}};
  double top = -9;
  for (const Try& t : tries) {
    double fits = -9;
    int first = 0;
    for (int k = 0; k < t.n; ++k) {
      auto stands = [&](const std::vector<float>& v) {  // how well "every n-th is different" explains the clicks
        double sx = 0, sy = 0, sxy = 0, syy = 0;
        const double N = double(v.size());
        for (size_t i = 0; i < v.size(); ++i) { const double x = (p.index[i] - k) % t.n == 0; sx += x; sy += v[i]; sxy += x * v[i]; syy += double(v[i]) * v[i]; }
        const double vy = syy - sy * sy / N, vx = sx - sx * sx / N;
        return v.empty() || vy < N * .25 || vx <= 0 ? 0. : std::abs((sxy - sx * sy / N) / std::sqrt(vx * vy));
      };
      double on = 0;
      for (double s : starts) { const double r = std::remainder(s - k, t.n); on += r > -.6 && r < .6; }
      const double voice = starts.size() < 3 ? 0 : (on / double(starts.size()) - 1. / t.n);
      double first1 = 0;
      for (double s : ones) first1 += std::abs(std::remainder(s - k, t.n)) < .6;
      const double f = std::max(stands(p.loud), stands(p.bright)) + 1.5 * voice + 1.6 * first1 / double(std::max<size_t>(1, ones.size()));
      if (f > fits + 1e-9) { fits = f; first = k; }
    }
    double num = 0;
    if (t.n == 6) num = counted[6] + counted[5]; else if (t.n == 3) num = counted[3]; else num = counted[4] + .5 * counted[8];
    const double beat = p.period * (t.n == 8 ? 2 : 1), score = fits + t.prior + num / counts + (pace > .1 && std::abs(std::log2(pace / beat)) < .4 ? .5 : 0);
    if (score > top) { top = score; best = {t.num, t.den, t.n, first, t.quarter, fits - 1}; }
  }
  return best;
}
std::vector<double> barLines(const Pulses& p, const Meter& m, double length) {
  std::vector<double> out;
  if (p.sec.size() < 2) return out;
  int i = m.first;
  while (timeAt(p, i - m.pulses) > -.05) i -= m.pulses;
  while (timeAt(p, i) < -.05) i += m.pulses;
  for (;; i += m.pulses) { out.push_back(timeAt(p, i)); if (out.back() >= length - .01 || out.size() > 5000) break; }
  return out;
}
std::vector<double> changes(const std::vector<std::vector<float>>& levels, double perSec, const std::vector<double>& bars) {
  const size_t n = bars.size();
  std::vector<double> out(n), row(n);
  for (const auto& l : levels) {
    for (size_t b = 0; b + 1 < n; ++b) {
      const size_t a = size_t(std::max(0., bars[b]) * perSec), z = std::min(l.size(), size_t(std::max(0., bars[b + 1]) * perSec));
      double s = 0;
      for (size_t i = a; i < z; ++i) s += double(l[i]) * l[i];
      row[b] = std::max(-50., 10 * std::log10(s / double(std::max<size_t>(1, z > a ? z - a : 1)) + 1e-9));
    }
    if (n > 1) row[n - 1] = -50;
    for (size_t b = 1; b < n; ++b) {
      const double was = b > 1 ? (row[b - 1] + row[b - 2]) / 2 : row[b - 1], is = b + 1 < n ? (row[b] + row[b + 1]) / 2 : row[b];
      out[b] += std::min(12., std::abs(is - was));
    }
  }
  const double most = out.empty() ? 0 : *std::max_element(out.begin(), out.end());
  if (most > 0) for (double& v : out) v /= most;
  return out;
}
std::vector<Section> sectionsOf(const std::vector<Phrase>& said, const std::vector<double>& bars, const std::vector<double>& change, double sounds, bool spanish) {
  struct C { int bar; QString name; int counted; bool inside; };  // the bar it is said in, the bar after its count (or -1), said in the middle of the bar
  std::vector<C> cues;
  const int n = int(bars.size());
  if (n < 2) return {};
  auto barOf = [&](double s, double early) {  // a voice may start a little before its beat
    int b = int(std::upper_bound(bars.begin(), bars.end(), s) - bars.begin()) - 1;
    const int k = std::clamp(b, 0, n - 2);
    if (b + 1 < n && s > bars[size_t(b + 1)] - early * (bars[size_t(k + 1)] - bars[size_t(k)])) ++b;
    return b;
  };
  for (size_t i = 0; i < said.size(); ++i) {
    const QString name = sectionName(said[i].text, spanish);
    if (name.isEmpty()) continue;
    C c{barOf(said[i].a, .12), name, -1, false};
    if (c.bar >= 0 && c.bar + 1 < n) c.inside = (said[i].a - bars[size_t(c.bar)]) / (bars[size_t(c.bar + 1)] - bars[size_t(c.bar)]) > .3;
    // "Intro. Two, three." - "Four.": the count may go on in the next phrases
    auto nums = countOf(said[i]);
    double end = said[i].b;
    for (size_t k = i + 1; k < said.size() && sectionName(said[k].text, spanish).isEmpty(); ++k) {
      const auto more = countOf(said[k]);
      if (more.empty() || barOf(said[k].a, .12) > barOf(end, 0) + 1 || (!nums.empty() && more[0] != nums.back() + 1 && more[0] != 1)) break;
      nums = more[0] == 1 ? more : [&] { auto v = nums; v.insert(v.end(), more.begin(), more.end()); return v; }();
      end = said[k].b;
    }
    if (nums.size() > 1 && nums.back() >= 3 && nums[nums.size() - 2] == nums.back() - 1) c.counted = barOf(end - .3, 0) + 1;
    if (c.counted > c.bar + 3 || c.counted <= c.bar) c.counted = -1;
    cues.push_back(c);
  }
  if (cues.empty()) return {};
  auto at = [&](int b) { return b >= 0 && b < int(change.size()) ? change[size_t(b)] : 0.; };
  // Most guides speak one bar ahead all through the song, some two: the counts tell, the first sound of the music, and what
  // changes in it. A bar that is too short to get ready in makes two likely.
  const double bar = (bars.back() - bars[0]) / (n - 1);
  double one = bar > 2.9 ? 8 : bar > 2.1 ? 2 : 0, two = bar < 2 ? 1 : 0;
  for (const C& c : cues) {
    one += at(c.bar + 1);
    two += at(c.bar + 2);
    if (c.counted == c.bar + 1) one += 1.5;
    if (c.counted == c.bar + 2) two += 1.5;
  }
  if (sounds >= 0) { const int b = barOf(sounds, .12); if (b == cues[0].bar + 1) one += 1.5; if (b == cues[0].bar + 2) two += 1.5; }
  const int lead = two > one ? 2 : 1;
  const bool strict = std::count_if(cues.begin(), cues.end(), [](const C& c) { return c.inside; }) * 2 < long(cues.size());
  const bool unsure = std::abs(two - one) < .5;
  std::vector<Section> out;
  for (size_t i = 0; i < cues.size(); ++i) {
    const C& c = cues[i];
    int to = c.counted > 0 ? c.counted : c.bar + lead;
    double sure = unsure && c.counted < 0 ? .5 : 1;
    if (c.inside && strict && c.counted < 0) {  // not where the others are said: half a bar ahead, or a bar and a half
      sure = .5;
      to = c.bar + (at(c.bar + 2) > at(c.bar + 1) ? 2 : 1);
    }
    if (to > c.bar + 1 && i + 1 < cues.size() && cues[i + 1].bar < to) { to = c.bar + 1; sure = .5; }  // the next is already announced
    if (to >= n - 1) continue;
    if (!out.empty() && out.back().bar >= to) { if (out.back().bar == to) out.back() = {to, c.name, .5}; continue; }  // corrected at once
    out.push_back({to, c.name, sure});
  }
  if (sounds >= 0 && !out.empty()) if (const int b = barOf(sounds, .12); b > 0 && b + 2 <= out[0].bar) out.insert(out.begin(), {b, "INTRO", .5});  // nobody announced it
  return out;
}

// ---------------- session ----------------
std::vector<std::pair<int, double>> temposOf(const std::vector<double>& bars, double quarters) {  // {from bar, bpm}: as few as keep every bar line where it is heard
  constexpr double kHeard = .02;  // recorded clicks waver by some 10 ms
  std::vector<std::pair<int, double>> out;
  const int n = int(bars.size());
  double at = n ? bars[0] : 0;  // where the bar line falls that the next tempo starts from
  for (int i = 0; i + 1 < n;) {
    auto off = [&](double len, int j) { double m = 0; for (int k = i + 1; k <= j; ++k) m = std::max(m, std::abs(at + len * (k - i) - bars[size_t(k)])); return m; };
    int to = i + 1;
    double len = bars[size_t(i + 1)] - at, xy = 0, xx = 0;
    for (int j = i + 1; j < n; ++j) {
      const double x = j - i;
      xy += x * (bars[size_t(j)] - at);
      xx += x * x;
      if (off(xy / xx, j) < kHeard) { to = j; len = xy / xx; }
      else if (j - to > 8) break;
    }
    double bpm = 60 * quarters / len;
    const double exact = off(len, to);
    for (double r : {1., 2., 10., 100., 1000.}) if (const double b = std::round(bpm * r) / r; b > 0 && off(60 * quarters / b, to) < std::max(.006, exact + .004)) { bpm = b; break; }
    bpm = std::clamp(bpm, 10., 999.);
    if (out.empty() || std::abs(out.back().second - bpm) > 1e-6) out.emplace_back(i, bpm);
    at += (to - i) * 60 * quarters / bpm;
    i = to;
  }
  if (out.empty()) out.emplace_back(0, 120.);
  return out;
}
Audio clickOf(const Song& s, int rate, double length) {
  Audio x(size_t(std::max(0., length) * rate));
  const int beats = s.den == 8 && s.num % 3 == 0 ? s.num : std::max(1, s.num);
  for (size_t b = 0; b + 1 < s.bars.size(); ++b) for (int k = 0; k < beats; ++k) {
    const double t = s.bars[b] + (s.bars[b + 1] - s.bars[b]) * k / beats, hz = k ? 1000 : 1500;
    for (int i = 0; i < rate / 25; ++i) if (const long at = std::lround(t * rate) + i; at >= 0 && at < long(x.size())) x[size_t(at)] = float(.6 * std::sin(2 * M_PI * hz * i / rate) * std::exp(-i / (.008 * rate)));
  }
  return x;
}
json build(const Song& s, const std::vector<Stem>& stems, const QString& root) {
  json p = emptyProject();
  p["name"] = s.title.toStdString();
  p["root"] = root.toStdString();
  if (!stems.empty()) p["sampleRate"] = stems[0].rate;
  const double quarters = s.num * 4. / s.den;
  const auto tempi = temposOf(s.bars, quarters);
  // What sounds before the first beat is kept: the song then starts some bars later
  const double first = 60 * quarters / tempi[0].second;
  const int lead = s.start > .012 ? int(std::ceil(s.start / first - 1e-6)) : 0;
  const double shift = lead * first - s.start;
  p["tempoMap"] = {{"tempi", json::array()}, {"timeSigs", json::array({json{{"bar", 0}, {"num", s.num}, {"den", s.den}}})}};
  for (const auto& [bar, bpm] : tempi) p["tempoMap"]["tempi"].push_back({{"qn", bar ? (bar + lead) * quarters : 0.}, {"bpm", bpm}});
  p["markers"].push_back({{"id", newId("mrk")}, {"name", s.title.toStdString()}, {"position", 0.}, {"timeBase", "BEATS"}});
  const int last = std::max(1, int(s.bars.size()) - 1);
  for (size_t i = 0; i < s.sections.size(); ++i) {
    const int a = s.sections[i].bar, b = i + 1 < s.sections.size() ? s.sections[i + 1].bar : last;
    if (b > a) p["regions"].push_back({{"id", newId("reg")}, {"name", s.sections[i].name.toStdString()}, {"start", (a + lead) * quarters}, {"end", (b + lead) * quarters}, {"timeBase", "BEATS"}, {"kind", "SECTION"}});
  }
  QStringList order = buses();
  for (const Stem& t : stems) if (!order.contains(t.bus)) order << t.bus;
  for (const QString& bus : order) {
    std::string folder;
    for (const Stem& t : stems) {
      if (t.bus != bus) continue;
      if (folder.empty()) {
        json f = ops::newTrack("FOLDER", bus, int(order.indexOf(bus)));
        folder = f["id"];
        f["extra"]["liveBus"] = bus.toStdString();
        if (t.role == Role::Reference) f["mute"] = true;
        p["tracks"].push_back(std::move(f));
      }
      const std::string src = newId("src"), name = t.name.toStdString();
      p["pool"]["sources"].push_back({{"id", src}, {"name", name}, {"path", t.file.toStdString()}, {"sampleRate", t.rate}, {"lengthFrames", qint64(std::llround(t.seconds * t.rate))}, {"channels", t.channels}});
      json k = ops::newTrack("AUDIO", t.name, int(order.indexOf(bus)));
      k["parentId"] = folder;
      k["input"] = {{"kind", "NONE"}};
      json c = ops::newAudioClip(src, std::max(0., shift), t.seconds + std::min(0., shift), name);
      if (shift < 0) c["takes"][0]["startOffset"] = -shift;
      k["clips"].push_back(std::move(c));
      p["tracks"].push_back(std::move(k));
    }
  }
  p["extra"]["live"] = {{"title", s.title.toStdString()}, {"atEnd", "stop"}, {"endBar", last + lead}};
  return p;
}
}  // namespace tram::prep
