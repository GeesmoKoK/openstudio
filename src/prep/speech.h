// Reading what the guide says, on this computer.
#pragma once
#include "models.h"

namespace tram::prep {
// Fills `text`. Language: "es", "en" or empty (decided from what is heard). Returns an error, or nothing.
QString hear(std::vector<Phrase>& said, const Audio& guide, double sr, QString* language, const std::function<void(double)>& progress, const std::atomic<bool>& stop);
}  // namespace tram::prep
