// Basic engraving: one voice per staff, chords, rests, ties over bar lines and beats, beams, key-aware spelling.
#pragma once
#include "midi_ops.h"

namespace tram::ed {
struct ScoreHead { std::string id; int pitch, step, alter; bool showAccidental; };  // step = letter + 7 * octave (C4 = 28)
struct ScoreEvent { double qn, len; int base, dots; bool rest, tied; int beam; std::vector<ScoreHead> heads; };  // base 1 2 4 8 16 32; tied to the next event; beam -1 = flag
struct ScoreMeasure { Bar bar; int fifths; std::vector<ScoreEvent> staff[2]; };
struct Score { std::vector<ScoreMeasure> measures; int staves = 1; int clef[2] = {0, 1}; };  // clef 0 treble 1 bass 2 alto 3 tenor 4 percussion
Score engrave(const json& project, const json& midi, double originQn, double startQn, double endQn, double passQn = 0);  // passQn: length of what the event repeats
int fifthsOf(int tonic, bool minor);
ScoreHead spell(int pitch, int fifths);
int keyAlter(int letter, int fifths);  // -1 0 1 from the key signature; letter 0..6 = C..B
int clefBottom(int clef);              // step of the lowest staff line
}  // namespace tram::ed
