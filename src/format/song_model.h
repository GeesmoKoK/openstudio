// Parsed .song plus the link between model ids and the XML nodes they came from. Internal to song_reader/song_writer.
//
// Format facts used here and where they come from (docs in the reader):
//  - gain linear; pan stored 1 = left, 0 = right; colour stored AABBGGRR; tempo in seconds per beat
//  - fader automation: value = gain * kEnvPerGain, positions in beats
#pragma once
#include <map>
#include <unordered_map>
#include "common.h"
#include "ubjson.h"

namespace tram::fmt {
constexpr double kScratchQn = 1'000'000;             // timeline positions from here on are scratch pads
constexpr double kEnvPerGain = 0.3162355422973633;   // fader automation value of unity gain
inline const QString kSong = "Song/song.xml", kPool = "Song/mediapool.xml", kMixer = "Devices/audiomixer.xml",
                     kMusicDev = "Devices/musictrackdevice.xml", kSynths = "Devices/audiosynthfolder.xml",
                     kTransport = "Devices/transportdevice.xml", kMeta = "metainfo.xml", kNotes = "notes.txt",
                     kOwn = "OpenStudio/tempo.json", // our own entry: what the format has no place for
                     kIds = "OpenStudio/ids.json";   // our own entry: {derived id: project id} for elements without a stable id

struct SongModel {
  Zip zip;
  QString dir;                          // folder of the .song, "" if unknown
  std::map<QString, Xml> docs;
  json project;
  Warnings warn;
  std::map<std::string, std::string> ids;               // kIds of the file being read
  std::unordered_map<const Xml*, std::string> assigned; // writer: node -> project id to record in kIds
  std::map<std::string, std::string> renamed;           // result: derived id -> project id

  // model id -> node. Prefixes: "ch:" mixer channel, "mc:" music track channel, "env:<track>:<target>" automation region,
  // "syn:<track>" instrument device; plain id for tracks, clips, markers, regions, chords, sends, inserts, pool clips.
  std::map<std::string, Xml*> node;

  void open(const QByteArray& archive);  // fills zip, docs and ids
  void build(const QString& fallbackName);
  Xml* doc(const QString& name) { const auto it = docs.find(name); return it == docs.end() ? nullptr : &it->second; }
  Xml* at(const std::string& id) const { const auto it = node.find(id); return it == node.end() ? nullptr : it->second; }
  Xml* tracksList();
  std::string id(Xml& n, const std::string& derived);    // applies ids/assigned and registers the node
};

QString mediaEntry(const Zip& z, const QString& url);     // "media:///x" -> existing entry name or ""
QString uidOf(const Xml* n);                              // uid attribute, "" if none
std::string hexId(const QString& uid);                    // "{AB-CD}" -> "abcd"
QString objectUid(const Xml* connection);                 // "{uid}/Input" -> "{uid}"
}  // namespace tram::fmt
