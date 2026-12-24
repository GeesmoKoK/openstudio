// Standard MIDI files and DAWproject (https://github.com/bitwig/dawproject). Failures throw tram::fmt::FormatError.
#pragma once
#include <QByteArray>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace tram {
struct Imported { nlohmann::json project; QStringList warnings; };
struct Exported { QByteArray data; QStringList warnings; };

Imported parseMidi(const QByteArray& smf, const QString& name);   // formats 0, 1 and 2
Exported writeMidi(const nlohmann::json& project);                // format 1, 960 ticks per quarter note

// Embedded audio is unpacked into mediaDir; existing files are never overwritten.
Imported parseDawproject(const QByteArray& archive, const QString& path, const QString& mediaDir);
Exported writeDawproject(const nlohmann::json& project);          // audio and VST3 states are embedded
}  // namespace tram
