// Networks that help to prepare a song, run on this computer. Their files are downloads that the user asks for.
#pragma once
#include <QString>
#include <atomic>
#include <functional>
#include "prep.h"

namespace tram::prep {
struct Model { const char* file; const char* url; const char* sha256; qint64 size; };
const Model& speechModel();           // what the guide says (Whisper)
const Model& beatModel();             // beats and first beats of music (Beat This!)
const Model& stemModel();             // drums, bass, voice and the rest out of a finished song (HTDemucs)
QString fileOf(const Model& m);       // where it is, or would be
bool modelsBuilt();                   // false: this program was built without them, or this processor is too old
bool modelReady(const Model& m);           // built and downloaded

struct Beats { std::vector<double> sec; std::vector<bool> first; };  // first: of a bar
QString beatsIn(Beats& out, const Audio& x, double sr, const std::function<void(double)>& progress, const std::atomic<bool>& stop);
Pulses pulsesFrom(const Beats& b);    // on straight lines wherever the tempo holds

inline constexpr int kStemRate = 44100;
using Stereo = std::vector<std::vector<float>>;
// `song`: two channels at kStemRate. Gives drums, bass, others, voice, as long as the song. Returns an error, or nothing.
QString separate(std::vector<Stereo>& out, const Stereo& song, const std::function<void(double)>& progress, const std::atomic<bool>& stop);
}  // namespace tram::prep
