// From the separate tracks of a song to a session that is ready to be played live: which bus each file goes to, tempo and
// bars from the click, sections from what the guide says. No widgets and no engine: all of it runs in a worker and is unit tested.
#pragma once
#include <QString>
#include <QStringList>
#include <vector>
#include "ui/arrange/jx.h"

namespace tram::prep {
using Audio = std::vector<float>;                       // mono

// ---- files
enum class Role { Stem, Click, Guide, Reference };      // Reference: the finished recording, kept muted
struct Place { QString bus; Role role = Role::Stem; };
Place placeOf(const QString& fileName);                 // by its name, in Spanish, Catalan, Portuguese or English
QStringList buses();                                    // in the order they get in the session

// ---- click
struct Phrase { double a = 0, b = 0; QString text; };    // something the guide says
struct Pulses { std::vector<double> sec; std::vector<int> index; std::vector<float> loud, bright; double period = 0; double steady = 0; bool music = false; };  // steady: 0..1, share that is where it is due; music: found in it, so the file may start anywhere in a bar
Pulses pulsesOf(const Audio& x, double sr);             // attacks of a click track; index counts the ones that are missing too
Pulses pulsesIn(const Audio& mix, double sr, const std::vector<Phrase>& said, double roughBpm);  // of music with one tempo; none when it has not
Pulses pulsesFrom(const std::vector<double>& beats);    // beats found by other means

// ---- guide
std::vector<Phrase> phrasesOf(const Audio& x, double sr);
QString sectionName(const QString& heard, bool spanish);        // "coro dos" -> "CORO 2"; empty when it names none
int countIn(const QString& heard);                              // the highest number of "... 2, 3, 4"; 0 when nobody counts

// ---- bars
struct Meter { int num = 4, den = 4; int pulses = 4, first = 0; int quarter = 1; double sure = 0; };  // pulses in a bar, index of the first downbeat, pulses in 1/4 (6/8: 2 per count)
Meter meterOf(const Pulses& p, const std::vector<Phrase>& said);
struct Section { int bar = 0; QString name; double sure = 1; }; // bar 0 is the first downbeat
struct Song {
  QString title;
  double start = 0;                                              // seconds of the first downbeat in the files
  int num = 4, den = 4;
  std::vector<double> bars;                                      // seconds of each bar line, one more than there are bars
  std::vector<Section> sections;
};
std::vector<double> barLines(const Pulses& p, const Meter& m, double length);
double timeAt(const Pulses& p, double index);
std::vector<double> changes(const std::vector<std::vector<float>>& levels, double perSec, const std::vector<double>& bars);  // 0..1 for each bar line: how much the music changes there
std::vector<Section> sectionsOf(const std::vector<Phrase>& said, const std::vector<double>& bars, const std::vector<double>& change, double sounds, bool spanish);  // sounds: when the music starts, below zero when that says nothing

// ---- session
struct Stem { QString file, name, bus; Role role = Role::Stem; double seconds = 0; int rate = 48000, channels = 2; };  // file: relative to the session
std::vector<std::pair<int, double>> temposOf(const std::vector<double>& bars, double quartersInBar);  // {from bar, bpm}
Audio clickOf(const Song& song, int rate, double length);  // for a song that came without one
json build(const Song& song, const std::vector<Stem>& stems, const QString& root);
}  // namespace tram::prep
