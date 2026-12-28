// Reading what the guide says, on this computer. The model is a download that the user asks for in the options.
#pragma once
#include <QString>
#include <atomic>
#include <functional>
#include "prep.h"

namespace tram::prep {
struct Model { const char* file; const char* url; const char* sha256; qint64 size; };
const Model& speechModel();
QString speechFile();                 // where it is, or would be
bool speechBuilt();                   // false: this program was built without it, or this processor is too old
bool speechReady();                   // built and downloaded
// Fills `text`. Language: "es", "en" or empty (decided from what is heard). Returns an error, or nothing.
QString hear(std::vector<Phrase>& said, const Audio& guide, double sr, QString* language, const std::function<void(double)>& progress, const std::atomic<bool>& stop);
}  // namespace tram::prep
