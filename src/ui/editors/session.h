// What the editor panel shares with its views: open clip, note selection, tool and entry settings.
#pragma once
#include <QWidget>
#include <optional>
#include "midi_ops.h"
#include "ui/mixer/controls.h"

namespace tram::ed {
class View;

class Session {
 public:
  enum Tool { Select, Draw, Erase, Split, Mute, Line };
  explicit Session(AppContext* c) : ctx(c) {}
  AppContext* const ctx;
  std::string clip;                 // clip being edited
  std::vector<std::string> parts;   // clips shown together (includes `clip`)
  Sel sel;
  Tool tool = Select;
  int velocity = 100, chord = -1, inversion = 0;
  double noteLen = 0;               // 0 = grid
  bool step = false, audition = true, fold = false;
  double stepQn = 0;                // project time of the step cursor
  double playQn = 0;
  std::set<int> held;               // step input: notes down
  std::function<void()> changed;    // view state changed, repaint and refresh the toolbars
  std::function<void(const std::string&)> activate;  // switch to another shown part

  const json& p() const { return ctx->doc->p(); }
  const json* source() const { return midiOf(p(), clip); }
  const json* clipJson(const json** t = nullptr) const { return findClip(p(), clip, t); }
  const json* track() const { const json* t = nullptr; findClip(p(), clip, &t); return t; }
  double originOf(const std::string& id) const {  // project time of source time 0
    const json* c = findClip(p(), id);
    const json* t = c ? activeTake(*c) : nullptr;
    return c ? clipStartQn(ctx, *c) - (t ? ui::jv(*t, "startOffset", 0.0) : 0) : 0;
  }
  double origin() const { return originOf(clip); }
  double turnAt(double t) const {  // start of the pass source time t falls in: a looped part repeats its content, and only the first pass holds notes
    const json *c = clipJson(), *m = source();
    const double len = m ? ui::jv(*m, "lengthQn", 4.0) : 0;
    return c && ui::jv(*c, "loopSource", false) && len > 1e-6 && t > 0 ? std::floor(t / len + 1e-9) * len : 0;
  }
  double grid() const { return ctx->gridQn > 0 ? ctx->gridQn : .25; }
  double entryLen() const { return noteLen > 0 ? noteLen : grid(); }
  double snap(double qn, bool free = false) const { return free ? qn : ctx->snapQn(qn); }
  double snapDown(double qn, bool free = false) const { return free || !ctx->snap ? qn : std::floor(qn / grid() + 1e-6) * grid(); }
  void edit(const QString& name, const std::function<void(json&)>& fn, const QString& key = {}) {
    ctx->doc->edit(name, [&](json& j) { if (json* m = midiOf(j, clip)) { ensureIds(*m); fn(*m); } }, key.isEmpty() ? key : key + "." + QString::fromStdString(clip));
  }
  // Clip that ends before its notes do gets longer; the clip's own time base is kept.
  void growTo(json& project, double projectQn) const;
  const json& scale() const { const json* m = source(); return m ? ui::jo(*m, "scale") : ui::jo(json(), ""); }
  int fitPitch(int pitch) const { const json& s = scale(); return ui::jv(s, "snapToScale", false) ? snapToScale(pitch, ui::jv(s, "root", 0), ui::js(s, "name", "major")) : pitch; }
  Quantize quantizeSettings() const;
  void toNotes() const {  // the cursor goes to the first selected note, when it is told to
    const json* m = source();
    if (!ctx->cursorFollows || sel.empty() || !m || ctx->engine->engine().isPlaying()) return;
    double a = 1e18;
    const json& n = ui::ja(*m, "notes");
    for (size_t k = 0; k < n.size(); ++k) if (sel.count(noteId(n[k], k))) a = std::min(a, ui::jv(n[k], "startQn", 0.0));
    if (a > 1e17) return;
    ctx->cursorQn = std::max(0.0, origin() + a);
    ctx->engine->command({{"op", "seek"}, {"qn", ctx->cursorQn}});
  }
  void preview(int pitch, int vel, bool on) const {
    if (!audition) return;
    if (const json* t = track()) ctx->engine->command({{"op", "sendMidi"}, {"trackId", ui::js(*t, "id")}, {"status", on ? 0x90 : 0x80}, {"d1", pitch}, {"d2", on ? vel : 0}});
  }
};

class View : public QWidget {
 public:
  View(Session* s, QWidget* p) : QWidget(p), s_(s) { setFocusPolicy(Qt::ClickFocus); setMouseTracking(true); }
  virtual void sync() { update(); }       // document or session changed
  virtual void opened() {}                // another clip: reset the viewport
  virtual void zoom(double) {}
  virtual void playhead() { update(); }
  virtual QPointF pointAt(double, int) const { return {}; }  // widget position of (project time, pitch or row), for tests
  virtual QRectF laneArea(int) const { return {}; }
  virtual QString savePdf(const QString&) { return "Only a score can be saved"; }  // empty when done

 protected:
  Session* s_;
};

View* createNoteView(Session*, bool drums, QWidget* parent);
View* createPatternView(Session*, QWidget* parent);
View* createScoreView(Session*, QWidget* parent);
View* createAudioView(Session*, QWidget* parent);
}  // namespace tram::ed
