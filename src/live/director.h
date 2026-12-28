// Plays a list of songs (setlist.h): what comes after each section and each song, with jumps the engine makes without a
// gap. The window, the web page and the MIDI buttons all go through command().
#pragma once
#include <QObject>
#include <QTimer>
#include "core/app_context.h"
#include "setlist.h"

namespace tram::live {
class Director : public QObject {
  Q_OBJECT
 public:
  Director(AppContext* ctx, QObject* parent);
  bool active() const { return !songs_.empty(); }        // the session is a list of songs
  const std::vector<Song>& songs() const { return songs_; }  // in the order they are played
  const json& item(int song) const;                       // its entry in the list
  double seconds(double qn) const { return map_.sec(qn); }
  double position() const;                                // quarter notes; where it goes to while a move is on its way
  int song() const { return song_; }                      // -1: between songs
  int section() const { return section_; }                // of that song, or -1
  bool playing() const { return playing_; }
  const QString& queued() const { return queued_; }       // section or song that comes when this section ends
  double waiting() const;                                 // seconds until the next song starts by itself; -1: it does not
  bool option(const char* key) const;                     // "queue": a choice waits for the end of the section; "autoStop": songs that say nothing else stop at their end
  bool flag(int song, int section, const char* key) const;  // "skip" or "loop"; section -1: of the song
  // {op}: play, stop (at the start of the song), pause, toggle, next, prev, nextSection, prevSection, restart, cancel, loop (where it is)
  // {op:"go", id, when:"now"|"end", play:bool}: a song or section; without `when` as the option says
  // {op:"cue", id}: stops, ready there
  // {op:"set", id, skip|loop|atEnd|wait: value}, {op:"order", ids:[...]}, {op:"option", key, value}
  bool command(const json& c);
  void addCommands();                                     // live.*, for keys and MIDI buttons

 signals:
  void listChanged();                                     // songs, order or what is set on them
  void moved();                                           // song, section, what is queued, playing or not

 private:
  void read();
  void tick();
  void plan();
  void go(double qn, bool play);
  int next(int song, int by) const;                       // the one after it that is not skipped, or -1
  double entry(int song) const;                           // where it starts: the first section that is not skipped
  bool find(const QString& id, int* song, int* section) const;
  void set(const QString& name, const std::function<void(json& setlist)>& fn);
  void send(const json& c);
  AppContext* ctx_;
  std::vector<Song> songs_;
  json list_;                                             // extra.setlist
  json seen_;                                             // regions it was read with
  json tempo_;
  TimeMap map_;
  QTimer timer_, wait_;
  int song_ = -1, section_ = -1;
  QString queued_;
  bool playing_ = false;
  double target_ = -1;                                    // quarter notes; the engine is not there yet
  double from_ = 0, stopAt_ = -1;                         // seconds the engine was at when asked; quarter notes of the stop
  int patience_ = 0;
  std::string sent_, stop_;
};
}  // namespace tram::live
