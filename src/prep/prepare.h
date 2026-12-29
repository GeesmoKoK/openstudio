// The slow half of preparing a song, for a worker: reads the files, writes them where the session will have them and finds
// out what can be found out. Nothing here is final: the user goes over the result before it is saved.
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include "prep.h"

namespace tram::prep {
struct Loaded {
  QString source, error;                // error: could not be read, left out
  Stem stem;
  bool silent = false;
  Audio mono;                           // of the click and the guide, at `rate`
  std::vector<std::vector<float>> levels;  // low and high, kLevels per second
};
inline constexpr double kLevels = 20;
struct Prepared {
  QString title, language;              // of the guide: "es", "en" or empty
  int rate = 48000;
  double length = 0;                    // of the longest file
  std::vector<Loaded> files;
  Pulses pulses;
  bool clicked = false;                 // the pulses come from a click track, else from the music
  std::vector<Phrase> said;
  Meter meter;
  QString speechError;
};
struct Progress { std::function<void(double, const QString&)> tell; std::atomic<bool> stop = false; };
// What a voice says: `hear` of speech.h, or none
using Listen = std::function<QString(std::vector<Phrase>&, const Audio&, double rate, QString* language, const std::function<void(double)>&, const std::atomic<bool>& stop)>;
QStringList audioFiles(const QString& folder);
std::shared_ptr<Prepared> prepare(const QStringList& files, const QString& title, const QString& mediaDir, int rate, const Listen& listen, Progress& progress, bool apart = false);  // apart: the only file is a finished song, to be separated
Song songOf(const Prepared& p, const Meter& meter, bool spanish);   // again after a correction: takes no time
}  // namespace tram::prep
