// A session for playing live, made from prepared songs: one after another on the time line, all through the same buses.
// The songs are only read. No widgets and no engine.
#pragma once
#include <QStringList>
#include <functional>
#include "ui/arrange/timemap.h"

namespace tram::live {
// The list, in the order it is played, is extra.setlist.songs: {id, file, title, transpose, skip, loop, atEnd, sections}.
//   atEnd: "stop", "next" (goes straight on) or "cue" (stops, ready at the next one)
//   sections: {<id of the region>: {skip, loop}}
// Each song is a region of the kind SONG with that id; its sections are the SECTION regions inside it.
json entry(const QString& file, const QString& title);
QString shown(const QString& file, const QString& library);  // as it is kept in the list: relative inside the library
QString found(const QString& file, const QString& library);

using Reader = std::function<json(const QString& file, QString* error)>;  // the session of a song with its `root`; null when it cannot be read
// `base` is an empty session, or an earlier list: what did not come from a song stays (buses with their levels and
// effects, outputs, live inputs), and so do the changes made to the tracks of the songs that are still there.
json build(json base, const json& songs, const Reader& read, QStringList* problems);

struct Part { QString id, name; double a = 0, b = 0; quint32 color = 0; };  // quarter notes
struct Song : Part { std::vector<Part> sections; };
std::vector<Song> songsOf(const json& p);                                 // in the order they are played
}  // namespace tram::live
