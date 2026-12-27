// Edits on one audio clip. Times are seconds from the clip start unless noted. Pure functions on the project.
#pragma once
#include "midi_ops.h"
namespace tram::ed {
struct AudioRef { std::string path; double offset = 0, rate = 1, length = 0; bool reverse = false; };  // offset: source seconds
bool audioRef(const AppContext* ctx, const json& project, const std::string& clip, AudioRef& out);
std::vector<std::string> sliceClip(const AppContext* ctx, json& project, const std::string& clip, std::vector<double> at);
double sourceAt(const json& take, double t);     // source second heard at clip time t, bend markers included
double clipTimeOf(const json& take, double src);  // inverse
double gainAt(const json& clip, double t);
void setGainPoint(json& clip, double t, double gain, double grab);  // moves the point within `grab` seconds or adds one
void rangeGain(json& clip, double a, double b, double factor);  // from a to b only, over the gain drawn there
void clearGain(json& clip);
}  // namespace tram::ed
