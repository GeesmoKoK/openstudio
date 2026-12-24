// Step patterns. Stored in MidiSource.extra.pattern and expanded to ordinary notes, which is what the engine plays.
//   {steps, stepQn, swing, seed, active, chain:[variation...], variations:[{name, rows:[{pitch, name, mute, cells:[null|{vel, prob, rep, len}]}]}]}
#pragma once
#include "midi_ops.h"

namespace tram::ed {
bool hasPattern(const json& midi);
const json& patternOf(const json& midi);
json newPattern(int steps, double stepQn, const std::vector<std::pair<int, std::string>>& rows);
json patternFromNotes(const json& midi, double stepQn);              // one variation, as many steps as the notes need
json expandPattern(const json& pattern, double lengthQn);            // notes; probability is drawn once per pass from the seed
void applyPattern(json& midi, double lengthQn);                      // rewrites `notes` from the pattern
json& activeVariation(json& pattern);
const json& activeVariation(const json& pattern);
}  // namespace tram::ed
