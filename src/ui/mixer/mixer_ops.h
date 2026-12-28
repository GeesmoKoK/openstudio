// Document operations of the console. Pure functions on the project JSON, so commands, widgets and tests share them.
#pragma once
#include <functional>
#include <QStringList>
#include <string>
#include <vector>
#include "core/doc.h"

namespace tram::mix {
using Ids = std::vector<std::string>;

struct Channel { std::string id; bool narrow; };
bool isChannel(const json& track);                 // MIDI-only tracks have no audio channel
std::string kindOf(const json& track);             // AUDIO INSTRUMENT BUS FX VCA CUE MAIN
json* slot(json& track, const std::string& fxId);
const json* slot(const json& track, const std::string& fxId);
json* send(json& track, const std::string& sendId);
const json* send(const json& track, const std::string& sendId);

// --- level, pan and switches; active channel groups follow
Ids linked(const json& p, const std::string& id, const char* key);
void setValue(json& p, const json& base, const std::string& id, const char* key, double v, bool link = true);  // base = project at gesture start
void setFlag(json& p, const Ids& ids, const char* key, bool on, bool link = true);
void onlyFlag(json& p, const Ids& ids, const char* key);  // record arm or monitoring for these alone; off when they already are
void soloOnly(json& p, const Ids& ids);
void cyclePanMode(json& p, const std::string& id);

// --- inserts
std::string addInsert(json& p, const std::string& track, const std::string& pluginId, const std::string& name, bool instrument, int index = -1);
std::string instrumentOf(const json& track);  // id of the insert that plays the notes, or ""
bool played(const json& p, const json& track);  // it has parts, takes notes from another track, or somebody plays it
int removeUnusedInstruments(json& p);
void setInstrument(json& p, const std::string& track, const std::string& pluginId, const std::string& name);
void replaceInsert(json& p, const std::string& track, const std::string& fx, const std::string& pluginId, const std::string& name);
void removeInsert(json& p, const std::string& track, const std::string& fx);
void moveInsert(json& p, const std::string& track, const std::string& fx, int index);
std::string copyInsert(json& p, const std::string& from, const std::string& fx, const std::string& to, int index = -1);
void pasteChannel(json& p, const json& from, const Ids& to);  // level, pan, inserts and sends of a copied channel; cue sends stay
void copyChain(json& p, const std::string& from, const Ids& to);

// --- routing. False (and no change) when the connection would feed back.
bool feeds(const json& p, const std::string& from, const std::string& to);  // signal path from -> to exists
std::string addSend(json& p, const std::string& track, const std::string& target, const char* point = "POST_FADER");
std::string copySend(json& p, const std::string& from, const std::string& sendId, const std::string& to);  // with its level, pan and point; empty where it cannot go
std::string moveSend(json& p, const std::string& from, const std::string& sendId, const std::string& to);  // with its automation
std::string moveInsertTo(json& p, const std::string& from, const std::string& fx, const std::string& to, int index = -1);
// The same for the console and the inspector. link: also for the channels of its group.
void onTwins(json& p, const std::string& track, const std::string& id, bool sends, bool link, const std::function<void(json&)>& fn);  // changes an insert or send, and what changed in its like
void removeTwins(json& p, const std::string& track, const std::string& id, bool sends, bool link);
std::string addInserts(json& p, const std::string& track, const std::string& pluginId, const std::string& name, bool instrument, int index, bool link);
std::string addSends(json& p, const std::string& track, const std::string& target, const char* point, bool link);  // the one that is there, if there is one; empty where it would feed back
void sendLevel(json& p, const json& base, const std::string& track, const std::string& sendId, double gain, bool link);  // those of the group keep their distance to it in base
void clearInserts(json& p, const std::string& track);  // all but the instrument
void clearSends(json& p, const std::string& track, bool cue);
Ids wide(const json& p, const Ids& ids, const char* key);  // with the channels grouped to them for that ("inserts", "sends")
std::vector<std::pair<std::string, std::string>> twins(const json& p, const std::string& track, const std::string& id, bool sends);  // {channel, id}: the insert or send and its like in the group, itself first
void removeSend(json& p, const std::string& track, const std::string& sendId);
bool setOutput(json& p, const std::string& track, const std::string& kind, const std::string& target = {}, int hw = 0);
bool setSidechain(json& p, const std::string& track, const std::string& fx, const std::string& source);
Ids feeders(const json& p, const std::string& id);  // channels routed or sent to it
QString outputName(const json& p, const json& track);

// --- channels
std::string addChannel(json& p, const char* kind, const std::string& name);  // AUDIO INSTRUMENT BUS AUX VCA
void removeChannels(json& p, const Ids& ids);
void assignVca(json& p, const Ids& ids, const std::string& vca, bool on);
std::string addCue(json& p, const std::string& name, int hwStart);            // every source gets a pre-fader send to it
void cueFromMain(json& p, const std::string& cue);

bool inLoop(const json& p, const std::string& id);  // the channel hears itself
// --- groups and scenes
std::string addGroup(json& p, const Ids& ids, const std::string& name);
void dropGroup(json& p, const std::string& group);
void ungroup(json& p, const Ids& ids);
enum SceneParts { Levels = 1, Switches = 2, Sends = 4, Inserts = 8, Visibility = 16, Everything = 31 };
std::string storeScene(json& p, const std::string& name, const std::string& id = {});  // id = overwrite
bool recallScene(json& p, const std::string& id, int parts = Everything, const Ids& only = {}, int* dropped = nullptr);  // dropped: sends and keys left out, they would close a loop
void removeScene(json& p, const std::string& id);
}  // namespace tram::mix
