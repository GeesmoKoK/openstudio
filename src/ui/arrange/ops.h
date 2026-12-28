// Pure edits on the project JSON. No Qt widgets and no engine: everything here runs inside Doc::edit and is unit tested.
// Positions are quarter notes (qn) unless a name says sec.
#pragma once
#include <set>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <functional>
#include "timemap.h"

namespace tram::ops {
using Ids = QSet<QString>;
bool isMidi(const json& clip);
// Audio part: one event whose take holds others (source.kind PART, source.clips, placed in seconds from the content start).
bool isPart(const json& clip);
std::vector<json> partEvents(const json& part, const TimeMap&);  // what it plays, as plain events in the project
bool hasParts(const json& project);
json flattened(json project);                                      // every part replaced by its events: for the engine and file formats
Ids dissolve(json& p, const Ids& ids, const TimeMap&);
double fadeGain(const std::string& shape, double x);
const json* activeTake(const json& clip);
json* activeTake(json& clip);
double q0(const json& clip, const TimeMap&);
double q1(const json& clip, const TimeMap&);
double secStart(const json& clip, const TimeMap&);
double secLen(const json& clip, const TimeMap&);
void setStart(json& clip, double q, const TimeMap&);               // keeps length in the clip's own time base
void setBounds(json& clip, double q0, double q1, const TimeMap&);  // moves edges over fixed content
void slip(json& clip, double dq, const TimeMap&);
void stretch(json& clip, double newQ1, const TimeMap&);
// Replaces a clip by the given stretches of it (seconds from its start), each where it was, with short fades.
Ids keepParts(json& p, const std::string& clipId, const std::vector<std::pair<double, double>>& sec, double fade, const TimeMap&);
json splitClip(json& clip, double q, const TimeMap&);              // clip keeps the left part; returns the right one
double sourceSeconds(const json& project, const json& clip);       // 0 if unknown or MIDI
json newMidiClip(double q0, double len, const std::string& name);
json newAudioClip(const std::string& mediaId, double sec, double lenSec, const std::string& name);
// Notes as heard: loop expanded, trimmed to the clip, startQn relative to the clip start.
// MIDI content lives in the take, or in midiPool when several parts share it (source.midiId).
const json* midiOf(const json& p, const json& take);
json* midiOf(json& p, json& take);
void separate(const json& p, json& clip);        // gives the clip its own copy of shared content
void share(json& p, json& clip);                 // moves the content to the pool, so that copies follow each other
std::set<std::string> sharedContent(const json& p);  // pool ids used by more than one clip
json heardNotes(const json& clip, const TimeMap&);
void asPlayed(const json& take, json& note);     // the other way round: what to store so that the part's transpose and velocity give this note

void forClips(json& p, const Ids& ids, const std::function<void(json& track, json& clip)>& fn);
const json* findClip(const json& p, const std::string& id, const json** owner = nullptr);
Ids expandGroups(const json& p, Ids ids, const TimeMap&);          // clip groups and tracks linked for editing
Ids splitAt(json& p, const Ids& ids, double q, const TimeMap&);    // ids of the right-hand parts
void removeClips(json& p, const Ids& ids, bool ripple, const TimeMap&);  // with ripple, takes go with their event when layers follow
void dropTakes(json& p, const Ids& ids, const TimeMap&);
void eraseRange(json& track, int lane, double a, double b, const TimeMap&, const Ids& keep = {});
void rippleShift(json& track, int lane, double from, double dq, const TimeMap&, const Ids& except = {});
void resolveOverlaps(json& p, const Ids& moved, bool crossfade, const TimeMap&);
bool glue(json& p, const Ids& ids, const TimeMap&, QString* newId_ = nullptr);  // false: needs a bounce
int crossfadeRange(json& p, const Ids& tracks, double a, double b, const TimeMap&);  // each seam in it: a crossfade from a to b (qn), as far as the material goes
int crossfade(json& p, const Ids& ids, double seconds, const TimeMap&);
// `hits` gives the transients of an audio event in source seconds. Events with hits inside keep their place and are bent
// so the hits land on the grid; the others move as a whole. Events of one group follow the hits of the first that has any.
using Hits = std::function<std::vector<double>(const json& clip)>;
const json* groove(const json& p);  // the one chosen for quantizing, or none
void quantize(json& p, const Ids& ids, double grid, double strength, double swing, const TimeMap& m, const Hits& hits = {}, double range = 0, bool ends = false);  // range: what is further off stays (0: all moves)
void remember(json& o, double was, double now, double len = 0);  // for restoreTiming
void restoreTiming(json& p, const Ids& ids, const TimeMap& m);    // undoes quantize; also takes out all bend markers

json copyClips(const json& p, const Ids& ids, const TimeMap&, bool keepShared = false, bool under = false);  // under: with their takes
void moveSection(json& p, const std::string& id, double at, bool copy);  // with all that is in it; at: where it starts afterwards. The rest closes up and makes room
bool fitBar(json& p, double bar, double sec, double since = -1);  // since: one tempo from there on, whatever changes were in between. the tempo before that bar line changes so that it falls at sec; audio stays where it is in time
bool followBeats(json& p, const std::vector<double>& sec, bool each);  // quarter notes from the bar line nearest to the first fall at those times: one tempo per bar, or for each
json copyRange(const json& p, const Ids& tracks, double a, double b, const TimeMap&, bool automation, bool keepShared = false, bool allLayers = false);  // takes come along when layers follow the events of the track, or with allLayers
double spanOf(const json& clipboard);
using Copies = QHash<QString, QString>;  // id of a copy -> id of what it was made from
Ids paste(json& p, const json& clipboard, double at, const std::string& firstTrack, const TimeMap&, Copies* made = nullptr);
void push(json& p, const json& clipboard, double at, const std::string& firstTrack, const TimeMap&);  // ripple: makes way for a paste
void moveRange(json& p, const Ids& tracks, double a, double b, double d, bool copy, bool autos, const TimeMap&);
void cutRange(const json& p, json& track, double a, double b, bool autos, const TimeMap&);  // with the takes, when layers follow
bool insertsOff(const json& p);                                    // all inserts are off for now
void toggleInserts(json& p);                                      // off, all but instruments; then back to what each one was
// Room for `len` on these tracks: everything after `at` is later, layers and automation too; what crosses it is split.
void makeRoom(json& p, const Ids& tracks, double at, double len, const TimeMap&);
// Call after events were moved or copied. `before` is the project as it was; every event on a main lane that starts
// elsewhere since then takes along the automation over it (`autos`) and, on tracks set so, the layer events under it.
void follow(const json& before, json& p, bool autos, const Copies& copies = {});

// Global time edits, used by the arranger track and by insert / delete time.
void retime(json& p, const TimeMap& from, const std::function<double(double)>& map);
// The three below unfreeze the tracks whose rendering they would put out of place.
void insertTime(json& p, double at, double len);
void removeTime(json& p, double a, double b);
void editTempo(json& p, const std::function<void(json& tempoMap)>& fn);  // clips keep their bars
void setTempoAt(json& p, double q, double bpm);
void setSignature(json& p, int bar, int num, int den);

// Speeds an audio clip up or down from the tempo of its file (pool source "bpm") to the session tempo where it starts.
bool fitTempo(const json& p, json& clip, const TimeMap&);
double tempoInName(const QString& fileName);  // "loop_100bpm" -> 100; 0 when it says nothing
// Earliest start and latest end a clip can be given without leaving its recording.
std::pair<double, double> room(const json& p, const json& clip, const TimeMap&);
json newTrack(const char* kind, const QString& name, int index);
void insertTrack(json& p, json t, const std::string& after = {});
QStringList subtree(const json& p, const QString& trackId);  // the track and everything inside it
void removeTracks(json& p, const Ids& ids);
Ids duplicateTracks(json& p, const Ids& ids, bool events = true);  // without: same settings, nothing on it
bool isFrozen(const json& track);
bool layerSolo(const json& track);                      // one layer is heard, and not the main lane
void endLayerSolo(json& track);
bool isDisabled(const json& track);                     // silent, with its plug-ins unloaded
void disableTracks(json& p, const Ids& tracks, bool off);  // with all that is in a folder
void soloLayer(json& track, int lane);                   // only that layer is heard; again to stop
// Back to its events. Events, layers and inserts added while it was frozen stay; audio that an instrument track cannot
// hold comes back as a track of its own (null when there is none), which the second form puts below.
json unfreeze(json& track);
void unfreeze(json& p, const std::function<bool(const json& track)>& which);
json thawed(json p, double from);                                // no track frozen that has something after that beat
// Other audio under the same events: place, length, fades and gain stay. Parts and locked events are left alone.
int replaceAudio(json& p, const Ids& ids, const std::string& mediaId, double seconds);
// Tracks of another session, with everything they need and ids of their own. Media paths in `from` must be absolute.
struct ImportWhat { Ids tracks; bool events = true, layers = true, automation = true, levels = true, inserts = true, sends = true, instruments = true, tempo = false, markers = false, chords = false; };
Ids importTracks(json& p, json from, const ImportWhat&);
std::set<std::string> mediaOf(const json& piece, const char* key = "mediaId");  // ids of the files it uses, at any depth
void moveTrack(json& p, const std::string& id, const std::string& before, const std::string& parent);  // before "" = end
bool inFolder(const json& p, const json& track, const std::string& folder);
bool holdsEvents(const json& track);                          // audio, instrument or MIDI track
QStringList sources(const json& p, const QString& trackId);  // the track; for a folder, the tracks with events inside it
// What a closed folder shows: one block per stretch in which its tracks have events that overlap.
struct Passage { double a, b; Ids clips; };
std::vector<Passage> passages(const json& p, const std::string& folder, const TimeMap&);
// Hides every track but these, what is in them and the folders they are in. False, and no change, when there is none.
bool showOnly(json& p, const Ids& tracks);
void hideEmpty(json& p);                                      // tracks without events, and folders left with nothing
Ids named(const json& p, const QString& filter);             // tracks with one of the comma separated words in their name

QStringList linked(const json& p, const QString& trackId, const char* param);  // the track plus its active group peers
double srcAt(const json& take, double t, double len);  // source second heard t seconds into a clip of len seconds
bool isTape(const json& track, const json& take);  // stretched like tape: its pitch is that of its speed
double heardAt(const json& take, double src, double len);  // the other way round
std::vector<double> heardTimes(const json& project, const json& clip, double src, double len);  // every one of a looped event, which goes round the whole file
std::set<std::string> hiddenTracks(const json& p);     // also those inside a hidden folder
QString inputCode(const json& track);                  // "NONE", "MIDI_ALL", "midi:<port>", "hw:<first>:<count>" or "ch:<track>"
QString midiPortName(const QString& id);
void setMidiChannel(json& track, int channel);         // of what it takes in; 0 = all
void setInput(json& track, const QString& code);

int addLayer(json& track, const std::string& name);
void compFromLayer(json& track, int lane, double a, double b, const TimeMap&, const Ids& keep = {});
void useLayer(json& track, int lane, double end, const TimeMap&);        // the whole of it; what the main lane had is kept in a layer
Ids swapTakes(json& p, const Ids& ids, int dir, const TimeMap&);         // events of the main lane: the same stretch of the next layer that has it
void removeLayer(json& track, int lane);

void targetRange(const json& track, const std::string& target, double* lo, double* hi, double* def);
json* autoLane(json& track, const std::string& target, bool create = true);  // a plug-in parameter gets its own range
double autoValue(const json& lane, double t);
void shiftAuto(json& lane, double a, double b, const std::function<double(double)>& fn);  // the values from a to b, and only those
void autoRange(const std::string& target, double* lo, double* hi, double* def);
double laneQ(const json& lane, double t, const TimeMap&);   // lane time -> qn
double laneT(const json& lane, double q, const TimeMap&);
void eraseAuto(json& lane, double t0, double t1);
void addPoint(json& lane, double t, double v, const char* shape = "LINEAR", double tension = 0);
}  // namespace tram::ops
