// .song sessions <-> project JSON. Everything throws tram::fmt::FormatError on failure and leaves existing files alone.
#pragma once
#include <QByteArray>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace tram {
struct SongImport {
  nlohmann::json project;  // project.extra.song = {path, sha256, generator, startQn, endQn, scratch{...}}
  QStringList warnings;    // everything not understood; such data stays in the file and survives saveSong()
};
SongImport readSong(const QString& path);
// path: where the archive lives, used to find media; may be empty.
SongImport parseSong(const QByteArray& archive, const QString& path);

struct SongExport {
  QByteArray archive;
  QStringList warnings;    // everything the format or this writer cannot carry
};
// original: the archive this project was read from (or last saved to). Empty = build a complete archive.
SongExport writeSong(const nlohmann::json& project, const QByteArray& original = {});

struct SongSaved {
  nlohmann::json link;     // store as project.extra.song, or the next save cannot patch
  QStringList warnings;
};
// Patches the archive named by project.extra.song when it is still the one that was read; otherwise builds a complete
// one and says so. Refuses to overwrite a file that another program changed since. The first time it replaces a session
// written by another program it keeps "<name>.before-openstudio.song" next to it.
SongSaved saveSong(const nlohmann::json& project, const QString& path);
}  // namespace tram
