// Editor for any processor the engine reports parameters for. Edits go to the slot's `params` through Doc::edit.
#pragma once
#include <QWidget>
#include <map>
#include "core/app_context.h"
#include "sonora/processor.h"

namespace tram {
QWidget* createPluginEditor(AppContext*, const QString& trackId, const QString& fxId, QWidget* parent, std::function<void(const QString& fxId)> show = {});  // show: another insert of the channel was asked for

namespace ui {
struct Param { int id; QString name, unit; double min, max, def; bool stepped; int steps; };
const std::vector<Param>& pluginParams(const std::string& pluginId);          // empty when the processor is unknown
// The user's presets of a plug-in, one file each: [{name, params}] or [{name, state}] for plug-ins with a state of their own.
json presetLibrary(const std::string& pluginId);
bool storePresetLibrary(const std::string& pluginId, const json& list, QString* error);
// What a new insert of that plug-in starts with, kept with the presets.
void startPreset(json& slot);
bool hasDefaultPreset(const std::string& pluginId);
bool setDefaultPreset(const std::string& pluginId, const json& slot, QString* error);  // null slot: none
// Settings on their way from one insert to another of the same plug-in.
void copySettings(const json& slot);
bool canPasteSettings(const std::string& pluginId);
void pasteSettings(json& slot);
QStringList hiddenPlugins();                                                  // ids left out of the browser and the menus
double fxParam(const json& slot, const Param& p);                             // stored by id or by name, else default
void setFxParam(json& slot, const Param& p, double v);
QStringList paramChoices(const std::string& pluginId, const Param& p);        // names of a stepped parameter, or empty
QString paramText(const std::string& pluginId, const Param& p, double v);
struct PluginInfo { std::string id; QString name, category; bool instrument; };
std::vector<PluginInfo> pluginList(AppContext* ctx);                          // without the hidden ones

// Curves behind the graphs, exposed for tests against the real processors.
double eqResponseDb(const json& slot, double freq, double sampleRate = 48000);  // sonora.eq8
double dynamicsOutDb(const json& slot, double inDb);                            // comp, gate, limiter: static curve
double reverbLevelDb(const json& slot, double seconds, bool low);               // sonora.reverb: tail envelope
bool hasGraph(const std::string& pluginId);
QWidget* createPluginGraph(AppContext*, const std::string& trackId, const std::string& fxId, QWidget* parent);
}  // namespace ui
}  // namespace tram
