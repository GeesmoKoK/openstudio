// Shared arrangement state: view position, edit modes, range selection, peak cache, background jobs and take recording.
// One per window; the timeline, the track list, the toolbar and every arrange command work on this object.
#pragma once
#include <set>
#include <optional>
#include <map>
#include <QHash>
#include <QObject>
#include <QThreadPool>
#include <memory>
#include "core/app_context.h"
#include "ops.h"

namespace tram::arrange {
struct Peaks {
  int channels = 0, framesPerPeak = 0;
  qint64 frames = 0;
  std::vector<std::vector<qint16>> levels;  // each level is 4x coarser; interleaved min,max per channel
  std::pair<float, float> range(int ch, double f0, double f1) const;
};
// Waveform overviews, computed once per file version by the engine's `peaks` command on a worker thread.
class PeakCache : public QObject {
  Q_OBJECT
 public:
  PeakCache(EngineBridge* e, QObject* parent) : QObject(parent), engine_(e) { pool_.setMaxThreadCount(2); }
  ~PeakCache() override { pool_.clear(); pool_.waitForDone(); }
  const Peaks* get(const QString& absPath);  // nullptr while computing or when unreadable
  bool idle() const { return pending_ == 0; }
  static std::shared_ptr<Peaks> read(const QString& peakFile);
 signals:
  void ready(const QString& absPath);
 private:
  EngineBridge* engine_;
  QHash<QString, std::shared_ptr<Peaks>> map_;
  QThreadPool pool_;
  int pending_ = 0;
};

}  // namespace tram::arrange

namespace tram {
struct FreezeWhat { bool keep = true, autoTail = true; double tail = 10; };  // keep: can be unfrozen; tail: seconds, the most when automatic
class ArrangeState : public QObject {
  Q_OBJECT
 public:
  explicit ArrangeState(AppContext* c);
  ~ArrangeState() override;
  AppContext* const ctx;
  arrange::PeakCache peaks;
  const TimeMap& tm() const { return tm_; }
  const json& p() const { return ctx->doc->p(); }

  // view (quarter-note linear axis)
  double pxQn = 24, x0 = 0;
  int y0 = 0;
  double x(double q) const { return (q - x0) * pxQn; }
  double qAt(double x) const { return x0 + x / pxQn; }
  void zoom(double factor, double anchorPx);
  void scrollTo(double q, int y);
  void zoomTracks(double factor, double anchorPx = 0);  // height of every track

  // edit modes
  bool ripple = false, autoCrossfade = true, autoFollow = true, instrumentFollows = false, audioFollows = false, loopFollows = false, relativeSnap = false, snapEvents = false, snapMarkers = false, snapEnds = false, adaptiveGrid = false;
  int followMode = 0;  // 0 turns the page, 1 keeps the playhead in the middle, 2 at the left
  bool keepCountIn = false;  // notes played during the count-in stay in the recording
  bool follow = true, tracksToLayers = true;
  enum Ruler { Bars, Seconds, Frames, Samples };
  int ruler = Bars, fps = 25;                                // what the ruler and the clock count in
  QString clock(double sec) const;
  double parseClock(const QString& text, bool* ok) const;    // a typed position: bars, or what the clock shows
  double fadeMs = 20;
  enum Shape { Free, Line, Curve, Sine, Triangle, Saw, Square };
  Shape shape = Free;
  QHash<QString, bool> globals;  // visible global lanes by key
  struct Range { double a = 0, b = 0; QSet<QString> tracks; bool valid() const { return b > a + 1e-6 && !tracks.isEmpty(); } } range;
  void setRange(double a, double b, QSet<QString> tracks);
  void clearRange() { setRange(0, 0, {}); }
  // Shows only tracks with one of these words in their name, for as long as it is set. Not part of the session.
  void setTrackFilter(const QString& words);
  const QString& trackFilter() const { return trackFilter_; }
  ops::Ids filtered() const;                 // the tracks the filter lets through: by name, in a folder with that name, or the folder of one
  QStringList drawn() const;                // the tracks that have a row, in order
  std::set<std::string> away() const;        // tracks that cannot be seen: hidden, or left out by the filter
  struct Points {  // selected automation points, by their time on the lane: gone after an undo, or when something else is selected
    std::string track; int lane = -1; std::set<double> times;
    bool has(const std::string& t, int l, double at) const { if (t != track || l != lane) return false; const auto i = times.lower_bound(at - 1e-6); return i != times.end() && *i <= at + 1e-6; }
  } points;
  bool pointsShown() const;
  bool dropPoints(json& p) const;   // false when none of them is there
  void exportEvents(const ops::Ids& ids, const QString& folder);  // one WAV or MIDI file each, before the channel
  QString globalKind, globalId;  // selected item on a global track
  double snap(double q, const ops::Ids& ignore = {}) const;
  double snap(double q, const ops::Ids& ignore, bool* caught) const;  // caught: by an event, marker, the loop or the cursor, not the grid
  double snapDelta(double origin, double dq, const ops::Ids& ignore = {}) const;  // honours relative snap
  double gridFor(double pxPerQn) const;
  // Checked state of toggle commands, for menus and toolbar buttons.
  QMap<QString, std::function<bool()>> checks;

  // transport mirror, refreshed from EngineBridge::polled
  double posSec = 0, posQn = 0, cpu = 0;
  bool playing = false, recording = false;
  json last;  // last polled state
  struct LiveTake { double startSec; };
  QHash<QString, LiveTake> live;  // tracks being recorded
  // Moves the cursor to the next (dir 1) or previous (-1) transient on the selected tracks, or on all when none is selected.
  // With `span` it is the end of the range that moves: from the cursor when there is none.
  void toTransient(int dir, bool span = false);
  void extractChords();  // from the selected instrument parts to the chord track
  void takeRecorded(const json& ev);  // the event of the engine: an audio take is on disk
  void takeGroove();                          // the feel of the selected events, for Quantize to follow
  void setGroove(const std::string& id);      // empty: the grid again
  QString keyText(double q, int* index = nullptr) const;  // of the key track there; empty and -1 without one
  void quantizeClips(const ops::Ids& clips, double strength);  // looks for transients first when there is audio among them
  QList<std::pair<QString, QString>> inputChoices(const std::string& trackKind, const std::string& track = {}) const;  // {name, code of ops::setInput}; with a track, also the channels it can take in
  bool canTake(const std::string& track, const QString& code) const;  // false for a channel that hears this track
  // Stretches of an audio clip louder than `db`, seconds from its start: quiet gaps shorter than `gap` are kept, and every
  // stretch grows by `before` and `after`. nullopt while the waveform is not ready.
  std::optional<std::vector<std::pair<double, double>>> loudParts(const json& clip, double db, double gap, double before, double after);
  void setCursor(double q, bool seek = true);

  // background work: `work` runs on a worker thread, `done` on the UI thread
  void job(const QString& title, std::function<void()> work, std::function<void()> done);
  int busy() const { return jobs_; }
  QString mediaDir() const;
  QString absPath(const std::string& path) const;
  const json* source(const std::string& mediaId) const;
  void cursorToEvents();  // to the first selected one, when the cursor follows
  void importAudio(const QStringList& files, const QString& trackId, double q, bool print = false);  // print: a mix of the session itself, muted and at its own tempo
  void bounce(const ops::Ids& clips, bool replace);   // renders events to audio; replace keeps the place on audio tracks
  void renderClick();                                 // the metronome to a new audio track: the loop, or the song
  void bounceTracks(const ops::Ids& tracks);          // instrument or audio track to a new audio track
  void freeze(const QString& trackId, bool on, FreezeWhat w = {});
  void replaceAudio(const ops::Ids& ids, const QString& file, const std::string& pooled = {});  // a file, or one already in the pool
  static json isolate(const json& project, json track, bool withFx);  // one-track project for offline renders

  std::vector<std::string> missingMedia() const;       // sources of the pool whose file is not there
  int locateMissing(const QString& folder);            // looks for them by name, subfolders included; how many it found
  void poolAudio(const QString& file);  // into the pool, without an event
  void loadSound(const QString& trackId, const QString& fxId, int pad, const QString& file);
  void addPlugin(const QString& pluginId, const QString& name, bool instrument, const QString& format, const QString& trackId);
  // Creates (id empty) or edits a chord, key, signature or lyric from what the user typed; renames markers and sections.
  void setGlobalText(const QString& key, const QString& id, double q, const QString& text);
  std::function<void()> beforeRender = [] {};  // plug-in states -> document; set by the main window
  std::function<void(const QString& path)> openFile;  // sessions and MIDI files; set by the main window
  json clipboard, cutShared;  // cutShared: the last cut with its links, until it is pasted
  bool returnToStart = true, fitImports = false;
  void tempoFromAudio(const QSet<QString>& clips, bool beats);  // the tempo track follows what one event plays
  void detectTempo(const QSet<QString>& clips);  // of the files they play, kept in the pool

 signals:
  void viewChanged();
  void filterChanged();
  void flagsChanged();   // edit modes, range, shapes, global lanes
  void message(const QString& text);
  void jobsChanged(int running, const QString& title);
  void ticked();         // transport moved or meters updated

 private:
  void onPolled(const json& s);
  void armSelected();    // the tracks chosen by "input follows the selection"
  void stopAtMarker();
  void followSelection();  // cursor and loop go where the selection is, when they are told to
  void loopTo();
  ops::Ids followed_;
  Range looped_;
  bool loopDue_ = false;
  json loopWas_;  // one set since then wins
  double stopAt_ = -1;  // seconds, as the engine was told
  void midiRecorded(const json& ev);
  void autoWritten(const json& ev);
  std::map<std::string, double> autoPass_;  // "track|target" -> last second written in this pass
  bool autoStep_ = false;
  int autoCount_ = 0;
  QHash<QString, std::vector<double>> hits_;  // transients per file, source seconds
  void withHits(QStringList files, std::function<void()> then);  // `then` runs once hits_ has all of them
  QString fileOf(const json& clip) const;      // empty unless it plays an audio file
  QString trackFilter_;
  size_t tracks_ = 0;
  std::set<std::string> hidden_;
  std::set<std::string> frozen_;
  bool asked_ = false;  // the user is unfreezing
  TimeMap tm_;
  json tempoSeen_;
  QThreadPool pool_;
  int jobs_ = 0;
};

void registerArrangeCommands(ArrangeState* s);
}  // namespace tram
