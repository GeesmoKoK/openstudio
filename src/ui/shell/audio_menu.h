// The Audio menu: which sound card, how big its buffer is, and with PipeWire where each output goes.
#pragma once
#include <QMenu>
#include <functional>
#include "core/app_context.h"

namespace tram::shell {
QString audioSystem(const QString& deviceId);          // "PipeWire", "ASIO"...; what comes before ":" in an id, for people
json audioDevices(AppContext* ctx);                    // of the engine, the best system for sound cards first
void chooseAudio(const json& device, bool input);      // stores it, with as many channels as it has; null: the system's default
void restoreAudioLinks();                              // after a start: the connections made by hand with PipeWire
QMenu* createAudioMenu(AppContext* ctx, QWidget* parent, std::function<void()> restart);
}  // namespace tram::shell
