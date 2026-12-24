// Edits on one MidiSource (docs/model.md) plus the music theory they need. Pure functions.
#pragma once
#include <QString>
#include <set>
#include <string>
#include <vector>
#include "core/app_context.h"

namespace tram::ed {
using Sel = std::set<std::string>;  // note ids; empty = every note

// --- clip access
const json* findClip(const json& p, const std::string& clip, const json** track = nullptr);
const json* activeTake(const json& clip);
json* activeTake(json& clip);
const json* midiOf(const json& p, const std::string& clip);  // inline or pooled source; nullptr when the clip is not MIDI
json* midiOf(json& p, const std::string& clip);
std::string noteId(const json& note, size_t index);          // imported notes may have none: "#index" until first edited
void ensureIds(json& midi);
double clipStartQn(const AppContext* ctx, const json& clip);
double clipLengthQn(const AppContext* ctx, const json& clip);

// --- bars
struct Bar { double qn, len; int num, den, index; };
std::vector<Bar> bars(const json& p, double fromQn, double toQn);
int keyAt(const json& p, double qn, bool* minor);  // tonic 0..11 of the key track, default C major

// --- scales and chords
struct Scale { const char* name; std::vector<int> steps; };
const std::vector<Scale>& scales();
bool inScale(int pitch, int root, const std::string& name);
int snapToScale(int pitch, int root, const std::string& name);
int moveInScale(int pitch, int degrees, int root, const std::string& name);
struct Chord { const char* name; std::vector<int> steps; };
const std::vector<Chord>& chords();
QString chordName(std::vector<int> pitches);  // "" when unknown

// --- note edits
struct Quantize { double grid = .25, strength = 1, swing = 0, range = 0; bool ends = false; json groove; };
double quantized(double qn, const Quantize& q, double* velScale = nullptr);  // project time -> target
void quantize(json& m, const Sel& s, const Quantize& q, double origin);
void restoreTiming(json& m, const Sel& s);  // to where the notes were before they were first quantized
json grooveFrom(const json& m, const Sel& s, const std::string& name, double lengthQn, double gridQn, double origin);
std::string addNote(json& m, int pitch, double start, double len, int vel, int channel = 0);
std::vector<std::string> addChord(json& m, int root, const Chord& c, int inversion, double start, double len, int vel);
void removeNotes(json& m, const Sel& s);
void transpose(json& m, const Sel& s, int semis);
void transposeInScale(json& m, const Sel& s, int degrees, int root, const std::string& name);
void fitToScale(json& m, const Sel& s, int root, const std::string& name);
void legato(json& m, const Sel& s, double gap = 0);
void humanize(json& m, const Sel& s, double timeQn, int vel, unsigned seed);
void scaleTime(json& m, const Sel& s, double factor);
void setLengths(json& m, const Sel& s, double len);
void scaleVelocity(json& m, const Sel& s, double factor, int add = 0);
void rampVelocity(json& m, const Sel& s, int from, int to);
void retrograde(json& m, const Sel& s);
void invert(json& m, const Sel& s);
void splitNotes(json& m, const Sel& s, double at);
void joinNotes(json& m, const Sel& s);
Sel duplicate(json& m, const Sel& s, double offset);
void toggleMute(json& m, const Sel& s);
void removeOverlaps(json& m);

// --- controller lanes: 0..127 CC, 128 pitch bend, 129 channel pressure
struct LanePoint { double qn; int value; };
int laneMin(int ctrl);
int laneMax(int ctrl);
QString laneName(int ctrl);
bool onLane(const json& event, int ctrl);
std::vector<LanePoint> lane(const json& m, int ctrl);
void eraseLane(json& m, int ctrl, double from, double to);
void drawLane(json& m, int ctrl, LanePoint a, LanePoint b, double step);  // replaces the range with a line of events

// --- drum maps
json drumMap(const char* preset);  // "gm" or "pads"
}  // namespace tram::ed
