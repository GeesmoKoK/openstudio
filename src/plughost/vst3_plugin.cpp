#include "vst3_plugin.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/vst/utility/stringconvert.h"
#include "public.sdk/source/vst/vstpresetfile.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace pro {

namespace {

constexpr uint32_t kNoParam = 0xFFFFFFFFu;

std::filesystem::path pathFromUtf8 (const std::string& s) { return std::filesystem::path (std::u8string (s.begin(), s.end())); }
std::string pathToUtf8 (const std::filesystem::path& p) { auto u = p.u8string(); return std::string (u.begin(), u.end()); }

// ---- Process-wide host application context + module cache -------------------------------------
FUnknown* gRunLoop = nullptr;

struct HostContext final : HostApplication
{
    tresult PLUGIN_API getName (String128 name) override
    {
        static const char16_t n[] = u"OpenStudio";
        std::memcpy (name, n, sizeof (n));
        return kResultTrue;
    }
    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
#if SMTG_OS_LINUX
        if (gRunLoop && FUnknownPrivate::iidEqual (iid, Linux::IRunLoop::iid)) { *obj = gRunLoop; return kResultOk; }
#endif
        return HostApplication::queryInterface (iid, obj);
    }
};

HostApplication& hostApp()
{
    static HostApplication* app = [] { auto* a = new HostContext(); PluginContextFactory::instance().setPluginContext (a); return a; }();
    return *app;
}

std::mutex gModMutex;
// Leaked on purpose: unloading plugin libraries during static destruction is a classic crash at exit.
auto& gModules = *new std::map<std::string, VST3::Hosting::Module::Ptr>;

VST3::Hosting::Module::Ptr getModule (const std::string& path, std::string& err)
{
    std::lock_guard<std::mutex> l (gModMutex);
    hostApp();
    auto it = gModules.find (path);
    if (it != gModules.end()) return it->second;
    auto m = VST3::Hosting::Module::create (path, err);
    if (m) { m->getFactory().setHostContext (&hostApp()); gModules[path] = m; }
    return m;
}

// ---- Realtime-safe IParameterChanges / IParamValueQueue (fixed capacity, no allocation) ---------
struct RtQueue final : IParamValueQueue
{
    static constexpr int kPts = 32;
    ParamID id = 0; int32 n = 0; int32 off[kPts] {}; ParamValue val[kPts] {};
    tresult PLUGIN_API queryInterface (const TUID, void** obj) override { *obj = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return n; }
    tresult PLUGIN_API getPoint (int32 i, int32& o, ParamValue& v) override
    { if (i < 0 || i >= n) return kResultFalse; o = off[i]; v = val[i]; return kResultTrue; }
    tresult PLUGIN_API addPoint (int32 o, ParamValue v, int32& index) override
    {
        if (n >= kPts) { val[kPts - 1] = v; index = kPts - 1; return kResultTrue; }
        off[n] = o; val[n] = v; index = n++; return kResultTrue;
    }
};

struct RtParams final : IParameterChanges
{
    static constexpr int kQ = 192;
    RtQueue q[kQ]; int32 count = 0;
    void clear() { count = 0; }
    tresult PLUGIN_API queryInterface (const TUID, void** obj) override { *obj = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API getParameterCount() override { return count; }
    IParamValueQueue* PLUGIN_API getParameterData (int32 i) override { return (i >= 0 && i < count) ? &q[i] : nullptr; }
    IParamValueQueue* PLUGIN_API addParameterData (const ParamID& pid, int32& index) override
    {
        for (int32 i = 0; i < count; ++i) if (q[i].id == pid) { index = i; return &q[i]; }
        if (count >= kQ) return nullptr;
        q[count].id = pid; q[count].n = 0; index = count; return &q[count++];
    }
    void add (ParamID pid, int32 offset, double v)
    {
        int32 idx = 0, pi = 0;
        if (auto* qq = addParameterData (pid, idx)) qq->addPoint (offset, v, pi);
    }
};

} // namespace

// ---------------------------------------------------------------------------------------------
struct Vst3Plugin::Impl final : IComponentHandler
{
    VST3::Hosting::Module::Ptr module;
    IPtr<PlugProvider> provider;
    IPtr<IComponent> comp;
    IPtr<IAudioProcessor> proc;
    IPtr<IEditController> ctrl;
    Vst3Plugin* owner = nullptr;

    // Held by process() with try_lock and by the control thread around (de)activation: the audio thread never waits.
    std::mutex procMx;
    bool active = false;
    double sr = 48000; int maxBlock = 512;
    int inCh = 0, outCh = 0, scBus = -1;
    std::string layoutNote;
    HostProcessData data;
    EventList events { 2048 }, outEvents { 256 };
    RtParams rtParams, outParams;
    uint32_t ccParam[16][130];
    uint64_t held[16][2] {};
    ProcessContext ctx {};

    // Fixed after load, so the audio thread can look parameters up without locks.
    std::vector<PluginParam> params;
    std::vector<std::pair<uint32_t, int>> index;           // id -> position in params, sorted
    std::vector<std::atomic<double>> value;
    std::vector<std::atomic<uint64_t>> toProc, toCtrl;     // dirty bits
    uint32_t progParam = kNoParam; int progCount = 0;

    int find (uint32_t id) const
    {
        auto it = std::lower_bound (index.begin(), index.end(), std::pair<uint32_t, int> (id, 0));
        return it != index.end() && it->first == id ? it->second : -1;
    }
    static void mark (std::vector<std::atomic<uint64_t>>& bits, int i) { bits[(size_t) i >> 6].fetch_or (1ull << (i & 63), std::memory_order_release); }
    void fromAudio (ParamID id, double v)                  // audio thread: the controller must follow
    {
        int i = find (id);
        if (i >= 0) { value[(size_t) i].store (v, std::memory_order_relaxed); mark (toCtrl, i); }
    }

    // ---- IComponentHandler (GUI -> processor parameter forwarding) ----
    tresult PLUGIN_API beginEdit (ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit (ParamID id, ParamValue v) override
    {
        int i = find (id);
        if (i < 0) return kInvalidArgument;
        value[(size_t) i].store (v, std::memory_order_relaxed);
        mark (toProc, i);
        owner->edited_.store (true);
        return kResultOk;
    }
    tresult PLUGIN_API endEdit (ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent (int32 flags) override { owner->restart_.fetch_or (flags); return kResultOk; }
    tresult PLUGIN_API queryInterface (const TUID iid, void** obj) override
    {
        QUERY_INTERFACE (iid, obj, FUnknown::iid, IComponentHandler)
        QUERY_INTERFACE (iid, obj, IComponentHandler::iid, IComponentHandler)
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }

    bool activate (std::string& err)
    {
        const int nIn = comp->getBusCount (kAudio, kInput), nOut = comp->getBusCount (kAudio, kOutput);
        std::vector<SpeakerArrangement> ins ((size_t) nIn), outs ((size_t) nOut);
        for (int b = 0; b < nIn; ++b) { ins[(size_t) b] = SpeakerArr::kStereo; proc->getBusArrangement (kInput, b, ins[(size_t) b]); }
        for (int b = 0; b < nOut; ++b) { outs[(size_t) b] = SpeakerArr::kStereo; proc->getBusArrangement (kOutput, b, outs[(size_t) b]); }
        if (nIn > 0)  ins[0]  = SpeakerArr::kStereo;
        if (nOut > 0) outs[0] = SpeakerArr::kStereo;
        proc->setBusArrangements (ins.data(), nIn, outs.data(), nOut);   // plugin may refuse: channel counts are read back below

        scBus = -1;
        for (int b = 1; b < nIn && scBus < 0; ++b)
        {
            BusInfo bi {};
            if (comp->getBusInfo (kAudio, kInput, b, bi) == kResultTrue && bi.busType == kAux) scBus = b;
        }
        for (int b = 0; b < nIn; ++b)  comp->activateBus (kAudio, kInput, b, b == 0 || b == scBus);
        for (int b = 0; b < nOut; ++b) comp->activateBus (kAudio, kOutput, b, b == 0);
        for (int b = 0; b < comp->getBusCount (kEvent, kInput); ++b)  comp->activateBus (kEvent, kInput, b, b == 0);
        for (int b = 0; b < comp->getBusCount (kEvent, kOutput); ++b) comp->activateBus (kEvent, kOutput, b, b == 0);

        if (proc->canProcessSampleSize (kSample32) != kResultTrue) { err = "plugin does not support 32-bit float"; return false; }
        ProcessSetup setup { kRealtime, kSample32, maxBlock, sr };
        if (proc->setupProcessing (setup) != kResultOk) { err = "setupProcessing failed"; return false; }

        data.unprepare();                                  // every bus gets real buffers, active or not
        data.prepare (*comp, maxBlock, kSample32);
        for (int b = 0; b < data.numInputs; ++b)
            for (int c = 0; c < data.inputs[b].numChannels; ++c) std::memset (data.inputs[b].channelBuffers32[c], 0, sizeof (float) * (size_t) maxBlock);
        inCh = data.numInputs > 0 ? data.inputs[0].numChannels : 0;
        outCh = data.numOutputs > 0 ? data.outputs[0].numChannels : 0;
        if (outCh == 0 && comp->getBusCount (kEvent, kOutput) == 0) { err = "plugin has no output"; return false; }
        layoutNote.clear();
        if (nOut > 1) layoutNote = std::to_string (nOut - 1) + " extra output bus(es) are not routed";

        if (comp->setActive (true) != kResultOk) { err = "setActive failed"; return false; }
        proc->setProcessing (true);
        return active = true;
    }

    void deactivate()
    {
        if (! active) return;
        active = false;
        proc->setProcessing (false);
        comp->setActive (false);
    }

    void takeDirtyParams()
    {
        rtParams.clear();
        for (size_t w = 0; w < toProc.size(); ++w)
            for (uint64_t bits = toProc[w].exchange (0, std::memory_order_acquire), b = 0; bits; bits >>= 1, ++b)
            {
                if (! (bits & 1)) continue;
                size_t i = w * 64 + b;
                if (rtParams.count < RtParams::kQ / 2) rtParams.add (params[i].id, 0, value[i].load (std::memory_order_relaxed));
                else mark (toProc, (int) i);               // too many at once: the rest goes with the next block
            }
    }

    // Control thread: hands pending parameters to the processor when no audio is running (state save with a stopped engine).
    void flushParams()
    {
        auto pending = [&] { return std::any_of (toProc.begin(), toProc.end(), [] (auto& w) { return w.load() != 0; }); };
        while (pending())
        {
            std::lock_guard<std::mutex> l (procMx);
            if (! active) return;
            takeDirtyParams(); events.clear(); outEvents.clear(); outParams.clear();
            ProcessData pd {};
            pd.processMode = kRealtime; pd.symbolicSampleSize = kSample32;
            pd.inputParameterChanges = &rtParams; pd.outputParameterChanges = &outParams;
            pd.inputEvents = &events; pd.outputEvents = &outEvents;
            proc->process (pd);
        }
    }

    void readValues()
    {
        if (ctrl) for (size_t i = 0; i < params.size(); ++i) value[i].store (ctrl->getParamNormalized (params[i].id), std::memory_order_relaxed);
    }

    void buildMidiMap()
    {
        for (auto& r : ccParam) for (auto& v : r) v = kNoParam;
        FUnknownPtr<IMidiMapping> mm (ctrl);
        if (! mm) return;
        for (int ch = 0; ch < 16; ++ch)
            for (int cc = 0; cc < 130; ++cc)
            {
                ParamID id = 0;
                if (mm->getMidiControllerAssignment (0, (int16) ch, (CtrlNumber) cc, id) == kResultTrue) ccParam[ch][cc] = id;
            }
    }

    void buildParams()
    {
        if (! ctrl) return;
        for (int32 i = 0, n = ctrl->getParameterCount(); i < n; ++i)
        {
            ParameterInfo pi {};
            if (ctrl->getParameterInfo (i, pi) != kResultOk) continue;
            if ((pi.flags & ParameterInfo::kIsProgramChange) && progParam == kNoParam) { progParam = pi.id; progCount = pi.stepCount + 1; }
            index.emplace_back (pi.id, (int) params.size());
            params.push_back ({ pi.id, VST3::StringConvert::convert (pi.title), VST3::StringConvert::convert (pi.units),
                                pi.defaultNormalizedValue, pi.stepCount, (pi.flags & ParameterInfo::kIsHidden) != 0 });
        }
        std::sort (index.begin(), index.end());
        value = std::vector<std::atomic<double>> (params.size());
        toProc = std::vector<std::atomic<uint64_t>> (params.size() / 64 + 1);
        toCtrl = std::vector<std::atomic<uint64_t>> (params.size() / 64 + 1);
        readValues();
    }
};

// ---------------------------------------------------------------------------------------------
Vst3Plugin::Vst3Plugin() : d (std::make_unique<Impl>()) { d->owner = this; }

Vst3Plugin::~Vst3Plugin()
{
    if (d->ctrl) d->ctrl->setComponentHandler (nullptr);
    d->deactivate();
    d->ctrl = nullptr; d->proc = nullptr; d->comp = nullptr; d->provider = nullptr;   // PlugProvider terminates + disconnects
}

std::unique_ptr<Vst3Plugin> Vst3Plugin::load (const PluginInfo& info, double sr, int maxBlock, std::string& err)
{
    auto mod = getModule (info.path, err);
    if (! mod) return nullptr;
    std::unique_ptr<Vst3Plugin> p (new Vst3Plugin());
    auto& s = *p->d;
    s.module = mod; s.sr = sr; s.maxBlock = maxBlock; p->info_ = info;

    bool found = false;
    for (auto& ci : mod->getFactory().classInfos())
    {
        if (ci.category() != kVstAudioEffectClass || ci.ID().toString() != info.uid) continue;
        s.provider = owned (new PlugProvider (mod->getFactory(), ci, true));
        found = true; break;
    }
    if (! found) { err = "class not found in module"; return nullptr; }
    if (! s.provider->initialize()) { err = "plugin failed to initialise"; return nullptr; }

    s.comp = s.provider->getComponentPtr();
    s.ctrl = s.provider->getControllerPtr();
    s.proc = FUnknownPtr<IAudioProcessor> (s.comp);
    if (! s.comp || ! s.proc) { err = "plugin has no audio processor"; return nullptr; }
    s.buildParams();                                       // first: the plugin may call performEdit as soon as it has a handler
    if (s.ctrl) s.ctrl->setComponentHandler (&s);
    s.buildMidiMap();
    if (! s.activate (err)) return nullptr;
    p->restart_ = 0;                                       // whatever it announced while loading is already taken into account
    p->edited_ = false;
    return p;
}

std::string Vst3Plugin::layoutNote() const { return d->layoutNote; }

int Vst3Plugin::latencySamples() const { return d->proc ? (int) d->proc->getLatencySamples() : 0; }
int Vst3Plugin::maxBlock() const { return d->maxBlock; }
bool Vst3Plugin::hasSidechain() const { return d->scBus >= 0; }
const std::vector<PluginParam>& Vst3Plugin::params() const { return d->params; }

bool Vst3Plugin::reconfigure (double sr, int maxBlock)
{
    std::lock_guard<std::mutex> l (d->procMx);
    d->deactivate();
    d->sr = sr; d->maxBlock = maxBlock;
    std::string e;
    return d->activate (e);
}

void Vst3Plugin::applyRestart (int flags)
{
    if (flags & (kReloadComponent | kIoChanged | kLatencyChanged)) reconfigure (d->sr, d->maxBlock);
    if (flags & kMidiCCAssignmentChanged) { std::lock_guard<std::mutex> l (d->procMx); d->buildMidiMap(); }
    if (flags & (kReloadComponent | kParamValuesChanged)) d->readValues();
}

void Vst3Plugin::setParam (uint32_t id, double v)
{
    int i = d->find (id);
    if (i < 0) return;
    v = std::clamp (v, 0.0, 1.0);
    // float round trips through the engine must not count as changes
    if (std::fabs (d->value[(size_t) i].load (std::memory_order_relaxed) - v) < 1e-7) return;
    d->value[(size_t) i].store (v, std::memory_order_relaxed);
    Impl::mark (d->toProc, i); Impl::mark (d->toCtrl, i);
}

double Vst3Plugin::getParam (uint32_t id) const
{
    int i = d->find (id);
    return i < 0 ? 0.0 : d->value[(size_t) i].load (std::memory_order_relaxed);
}

void Vst3Plugin::syncController()
{
    if (! d->ctrl) return;
    for (size_t w = 0; w < d->toCtrl.size(); ++w)
        for (uint64_t bits = d->toCtrl[w].exchange (0, std::memory_order_acquire), b = 0; bits; bits >>= 1, ++b)
            if (bits & 1) d->ctrl->setParamNormalized (d->params[w * 64 + b].id, d->value[w * 64 + b].load (std::memory_order_relaxed));
}

// ---- state ------------------------------------------------------------------------------------
static void put32 (Blob& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back ((uint8_t) (v >> (8 * i))); }
static uint32_t get32 (const uint8_t* p) { return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }

bool Vst3Plugin::getState (Blob& out)
{
    syncController();
    d->flushParams();
    MemoryStream cs;
    if (d->comp->getState (&cs) != kResultOk) return false;
    MemoryStream ks;
    if (d->ctrl) d->ctrl->getState (&ks);
    out.clear();
    out.insert (out.end(), { 'P', 'S', 'T', '1' });
    put32 (out, (uint32_t) cs.getSize());
    out.insert (out.end(), (uint8_t*) cs.getData(), (uint8_t*) cs.getData() + cs.getSize());
    put32 (out, (uint32_t) ks.getSize());
    out.insert (out.end(), (uint8_t*) ks.getData(), (uint8_t*) ks.getData() + ks.getSize());
    return true;
}

bool Vst3Plugin::setState (const Blob& in)
{
    if (in.size() >= 4 && std::memcmp (in.data(), "VST3", 4) == 0)     // .vstpreset
    {
        MemoryStream ms ((void*) in.data(), (TSize) in.size());
        auto uid = VST3::UID::fromString (info_.uid);
        if (! uid || ! PresetFile::loadPreset (&ms, FUID::fromTUID (uid->data()), d->comp, d->ctrl)) return false;
        d->readValues();
        return true;
    }
    if (in.size() < 12 || std::memcmp (in.data(), "PST1", 4) != 0) return false;
    uint32_t cl = get32 (in.data() + 4);
    if (8 + (size_t) cl + 4 > in.size()) return false;
    uint32_t kl = get32 (in.data() + 8 + cl);
    if (12 + (size_t) cl + (size_t) kl > in.size()) return false;
    {
        MemoryStream cs ((void*) (in.data() + 8), (TSize) cl);
        if (d->comp->setState (&cs) != kResultOk) return false;
        if (d->ctrl) { int64 r; cs.seek (0, IBStream::kIBSeekSet, &r); d->ctrl->setComponentState (&cs); }
    }
    if (d->ctrl && kl > 0)
    {
        MemoryStream ks ((void*) (in.data() + 12 + cl), (TSize) kl);
        d->ctrl->setState (&ks);
    }
    d->readValues();
    return true;
}

IPlugView* Vst3Plugin::createEditorView()
{
    syncController();
    return d->ctrl ? d->ctrl->createView (ViewType::kEditor) : nullptr;
}

// ---- realtime ---------------------------------------------------------------------------------
bool Vst3Plugin::process (float* const* io, int nIo, int n, const float* const* sc, int nSc,
                          const MidiMsg* midi, int nMidi, MidiMsg* midiOut, int midiOutCap, int& nMidiOut, const Transport& t)
{
    auto& s = *d;
    nMidiOut = 0;
    std::unique_lock<std::mutex> lock (s.procMx, std::try_to_lock);
    if (! lock || ! s.active || n <= 0 || n > s.maxBlock) return false;

    s.takeDirtyParams();
    s.events.clear(); s.outParams.clear(); s.outEvents.clear();

    auto noteOff = [&] (int ch, int pitch)
    {
        Event e {}; e.type = Event::kNoteOffEvent; e.noteOff.channel = (int16) ch; e.noteOff.pitch = (int16) pitch;
        e.noteOff.noteId = -1; e.noteOff.velocity = 0.f; s.events.addEvent (e);
    };

    if (allNotesOff_.exchange (false, std::memory_order_acq_rel))
    {
        for (int ch = 0; ch < 16; ++ch)
        {
            for (int k = 0; k < 128; ++k)
                if (s.held[ch][k >> 6] & (1ull << (k & 63))) noteOff (ch, k);
            s.held[ch][0] = s.held[ch][1] = 0;
            if (s.ccParam[ch][64]  != kNoParam) s.rtParams.add (s.ccParam[ch][64], 0, 0.0);    // sustain off
            if (s.ccParam[ch][123] != kNoParam) s.rtParams.add (s.ccParam[ch][123], 0, 1.0);   // all notes off (not reset to 0: Dexed goes silent when the param returns to 0, see selftest "no click at swap")
        }
    }

    auto control = [&] (uint32_t id, int off, double v)
    {
        if (id != kNoParam) { s.rtParams.add (id, off, v); s.fromAudio (id, v); }
    };

    for (int i = 0; i < nMidi; ++i)
    {
        const auto& m = midi[i];
        int ch = m.status & 15; int off = std::min<int> (m.offset, n - 1);
        switch (m.status & 0xF0)
        {
            case 0x90:
                if (m.d2 == 0) goto off_;
                { Event e {}; e.type = Event::kNoteOnEvent; e.sampleOffset = off; e.noteOn.channel = (int16) ch; e.noteOn.pitch = m.d1;
                  e.noteOn.velocity = m.d2 / 127.f; e.noteOn.noteId = -1; s.events.addEvent (e);
                  s.held[ch][m.d1 >> 6] |= 1ull << (m.d1 & 63); }
                break;
            case 0x80:
            off_:
                { Event e {}; e.type = Event::kNoteOffEvent; e.sampleOffset = off; e.noteOff.channel = (int16) ch; e.noteOff.pitch = m.d1;
                  e.noteOff.velocity = m.d2 / 127.f; e.noteOff.noteId = -1; s.events.addEvent (e);
                  s.held[ch][m.d1 >> 6] &= ~(1ull << (m.d1 & 63)); }
                break;
            case 0xA0:
                { Event e {}; e.type = Event::kPolyPressureEvent; e.sampleOffset = off; e.polyPressure.channel = (int16) ch;
                  e.polyPressure.pitch = m.d1; e.polyPressure.pressure = m.d2 / 127.f; e.polyPressure.noteId = -1; s.events.addEvent (e); }
                break;
            case 0xB0:
                if (m.d1 == 120 || m.d1 == 123)            // all sound / all notes off: VST3 has no such event
                {
                    for (int k = 0; k < 128; ++k) if (s.held[ch][k >> 6] & (1ull << (k & 63))) noteOff (ch, k);
                    s.held[ch][0] = s.held[ch][1] = 0;
                }
                control (s.ccParam[ch][m.d1 & 127], off, m.d2 / 127.0); break;
            case 0xC0: if (s.progCount > 1) control (s.progParam, off, std::min (1.0, (double) m.d1 / (s.progCount - 1))); break;
            case 0xD0: control (s.ccParam[ch][128], off, m.d1 / 127.0); break;
            case 0xE0: control (s.ccParam[ch][129], off, ((m.d1 & 127) | ((m.d2 & 127) << 7)) / 16383.0); break;
            default: break;
        }
    }

    // inputs
    const size_t bytes = sizeof (float) * (size_t) n;
    auto feed = [&] (int bus, const float* const* src, int nSrc)
    {
        auto& bb = s.data.inputs[bus];
        bb.silenceFlags = 0;
        for (int c = 0; c < bb.numChannels; ++c)
        {
            float* dst = bb.channelBuffers32[c];
            if (nSrc <= 0 || c >= std::max (nSrc, 2)) { std::memset (dst, 0, bytes); bb.silenceFlags |= c < 64 ? 1ull << c : 0; }
            else if (bb.numChannels == 1 && nSrc >= 2) for (int i = 0; i < n; ++i) dst[i] = 0.5f * (src[0][i] + src[1][i]);
            else std::memcpy (dst, src[std::min (c, nSrc - 1)], bytes);
        }
    };
    if (s.data.numInputs > 0) feed (0, io, nIo);
    if (s.scBus >= 0) feed (s.scBus, sc, sc ? nSc : 0);
    for (int b = 0; b < s.data.numOutputs; ++b) s.data.outputs[b].silenceFlags = 0;

    s.ctx = ProcessContext {};
    s.ctx.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid | ProcessContext::kProjectTimeMusicValid
                | (t.playing ? ProcessContext::kPlaying : 0) | (t.recording ? ProcessContext::kRecording : 0)
                | (t.looping ? ProcessContext::kCycleActive : 0);
    s.ctx.sampleRate = s.sr; s.ctx.tempo = t.tempo;
    s.ctx.timeSigNumerator = t.sigNum; s.ctx.timeSigDenominator = t.sigDen;
    s.ctx.projectTimeSamples = t.samplePos;
    s.ctx.projectTimeMusic = t.ppq;

    s.data.processMode = kRealtime; s.data.numSamples = n;
    s.data.inputEvents = &s.events; s.data.outputEvents = &s.outEvents;
    s.data.inputParameterChanges = &s.rtParams; s.data.outputParameterChanges = &s.outParams;
    s.data.processContext = &s.ctx;

    if (s.proc->process (s.data) != kResultOk) return false;

    if (s.outCh > 0)
    {
        float** o = s.data.outputs[0].channelBuffers32;
        if (nIo == 1 && s.outCh >= 2) for (int i = 0; i < n; ++i) io[0][i] = 0.5f * (o[0][i] + o[1][i]);
        else
            for (int c = 0; c < nIo; ++c)                  // track channels beyond the plugin's output stay dry
                if (c < s.outCh || (s.outCh == 1 && c == 1)) std::memcpy (io[c], o[std::min (c, s.outCh - 1)], bytes);
    }
    for (int32 i = 0; i < s.outParams.count; ++i)
        if (auto& q = s.outParams.q[i]; q.n > 0) s.fromAudio (q.id, q.val[q.n - 1]);
    for (int32 i = 0; i < s.outEvents.getEventCount() && nMidiOut < midiOutCap; ++i)
    {
        const Event* e = s.outEvents.getEventByIndex (i);
        const auto off = (uint16_t) std::clamp<int32> (e->sampleOffset, 0, n - 1);
        auto vel = [] (float v) { return (uint8_t) std::clamp ((int) std::lround (v * 127.f), 0, 127); };
        if (e->type == Event::kNoteOnEvent)
            midiOut[nMidiOut++] = { (uint8_t) (0x90 | (e->noteOn.channel & 15)), (uint8_t) (e->noteOn.pitch & 127), std::max<uint8_t> (1, vel (e->noteOn.velocity)), off };
        else if (e->type == Event::kNoteOffEvent)
            midiOut[nMidiOut++] = { (uint8_t) (0x80 | (e->noteOff.channel & 15)), (uint8_t) (e->noteOff.pitch & 127), vel (e->noteOff.velocity), off };
    }
    return true;
}

// ---- discovery --------------------------------------------------------------------------------
std::vector<std::string> defaultVst3Dirs()
{
    std::vector<std::string> d;
#ifdef _WIN32
    auto env = [&] (const wchar_t* v, const char* sub)
    { if (const wchar_t* e = _wgetenv (v)) d.push_back (pathToUtf8 (std::filesystem::path (e)) + sub); };
    env (L"COMMONPROGRAMFILES", "\\VST3");
    env (L"LOCALAPPDATA", "\\Programs\\Common\\VST3");
#else
    const char* h = std::getenv ("HOME");
#ifdef __APPLE__
    if (h) d.push_back (std::string (h) + "/Library/Audio/Plug-Ins/VST3");
    d.push_back ("/Library/Audio/Plug-Ins/VST3");
#else
    if (h) d.push_back (std::string (h) + "/.vst3");
    d.insert (d.end(), { "/usr/lib/vst3", "/usr/lib64/vst3", "/usr/local/lib/vst3" });
#endif
#endif
    return d;
}

std::vector<std::string> findVst3Files (const std::vector<std::string>& dirs)
{
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    for (auto& dir : dirs)
    {
        std::error_code ec;
        if (! fs::is_directory (pathFromUtf8 (dir), ec)) continue;
        for (fs::recursive_directory_iterator it (pathFromUtf8 (dir), fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment (ec))
        {
            if (ec) break;
            if (it->path().extension() == ".vst3") { out.push_back (pathToUtf8 (it->path())); it.disable_recursion_pending(); }
        }
    }
    std::sort (out.begin(), out.end());
    out.erase (std::unique (out.begin(), out.end()), out.end());
    return out;
}

void setHostRunLoop (FUnknown* r) { gRunLoop = r; }

std::vector<PluginInfo> probeModule (const std::string& path, std::string* error)
{
    std::vector<PluginInfo> res;
    std::string err;
    auto mod = getModule (path, err);
    if (! mod) { if (error) *error = err; return res; }
    auto fi = mod->getFactory().info();
    for (auto& ci : mod->getFactory().classInfos())
    {
        if (ci.category() != kVstAudioEffectClass) continue;
        PluginInfo p; p.path = path; p.name = ci.name(); p.vendor = ci.vendor().empty() ? fi.vendor() : ci.vendor();
        p.uid = ci.ID().toString();
        for (auto& sc : ci.subCategories()) { if (sc == "Instrument") p.instrument = true; p.category += (p.category.empty() ? "" : "|") + sc; }
        res.push_back (std::move (p));
    }
    return res;
}

} // namespace pro
