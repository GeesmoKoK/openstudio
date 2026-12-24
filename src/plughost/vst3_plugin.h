// VST3 plugin hosting on top of the Steinberg SDK hosting classes (no JUCE, no Qt).
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Steinberg { class IPlugView; class FUnknown; }

namespace pro {

using Blob = std::vector<uint8_t>;

// Channel-voice MIDI message with a sample offset inside the current block.
struct MidiMsg { uint8_t status = 0, d1 = 0, d2 = 0; uint16_t offset = 0; };

struct Transport
{
    double tempo = 120.0;
    int sigNum = 4, sigDen = 4;
    bool playing = false, recording = false, looping = false;
    int64_t samplePos = 0;
    double ppq = 0;
};

struct PluginInfo
{
    std::string path;      // .vst3 file or bundle, UTF-8
    std::string name, vendor, category;
    std::string uid;       // 32 hex chars, canonical class id (the same on every platform)
    bool instrument = false;
};

struct PluginParam
{
    uint32_t id = 0;
    std::string name, unit;
    double def = 0;        // normalized
    int steps = 0;         // 0 = continuous
    bool hidden = false;
};

std::vector<std::string> defaultVst3Dirs();
std::vector<std::string> findVst3Files (const std::vector<std::string>& dirs);
// Loads one module in-process and lists its audio classes. Callers that care about crashes run this in a child process.
std::vector<PluginInfo> probeModule (const std::string& path, std::string* error = nullptr);
// Linux: Steinberg::Linux::IRunLoop offered to plugins through the host context. Set once, before the first load.
void setHostRunLoop (Steinberg::FUnknown*);

class Vst3Plugin
{
public:
    static std::unique_ptr<Vst3Plugin> load (const PluginInfo&, double sampleRate, int maxBlock, std::string& error);
    ~Vst3Plugin();
    Vst3Plugin (const Vst3Plugin&) = delete;
    Vst3Plugin& operator= (const Vst3Plugin&) = delete;

    const PluginInfo& info() const { return info_; }
    int latencySamples() const;
    int maxBlock() const;
    bool hasSidechain() const;
    std::string layoutNote() const;   // "" when the bus layout is plain stereo; else what is not routed

    // ---- control thread. Safe while process() runs on the audio thread (it lets the block pass through when needed) ----
    bool getState (Blob& out);
    bool setState (const Blob& in);           // getState() blob or the contents of a .vstpreset file
    bool reconfigure (double sampleRate, int maxBlock);
    int takeRestart() { return restart_.exchange (0); }   // pending Steinberg::Vst::RestartFlags from the plugin
    void applyRestart (int flags);

    // ---- parameters (normalized) ----
    const std::vector<PluginParam>& params() const;
    void setParam (uint32_t id, double normalized);       // any thread, RT-safe; applied at the next process()
    double getParam (uint32_t id) const;                  // any thread, RT-safe
    void syncController();                                // UI thread: shows processor/automation changes in the editor
    bool takeEdited() { return edited_.exchange (false); } // the user changed something in the plugin's own editor

    Steinberg::IPlugView* createEditorView();             // UI thread; caller owns (release())

    // ---- realtime: no allocation, no blocking lock ----
    // Processes io in place. Returns false and leaves io untouched when the plugin could not run.
    // sc (may be null) feeds the first aux input bus. n must be <= maxBlock().
    bool process (float* const* io, int nIo, int n, const float* const* sc, int nSc,
                  const MidiMsg* midi, int nMidi, MidiMsg* midiOut, int midiOutCap, int& nMidiOut, const Transport& t);
    void requestAllNotesOff() { allNotesOff_.store (true, std::memory_order_release); }

private:
    Vst3Plugin();
    struct Impl;
    std::unique_ptr<Impl> d;
    PluginInfo info_;
    std::atomic<bool> allNotesOff_ { false }, edited_ { false };
    std::atomic<int> restart_ { 0 };
};

} // namespace pro
