// Test-only VST3 plugin used by tests/audio_test.cpp: out = gain * in + sidechain, 64 samples of reported latency
// (not actually delayed), and with TRAM_TEST_CRASH a module that aborts when its factory is asked for.
#include <cstdlib>
#include "base/source/fstreamer.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

class TestGain : public SingleComponentEffect
{
public:
    static FUnknown* create (void*)
    {
#ifdef TRAM_TEST_CRASH
        std::abort();
#endif
        return (IAudioProcessor*) new TestGain;
    }
    tresult PLUGIN_API initialize (FUnknown* ctx) override
    {
        tresult r = SingleComponentEffect::initialize (ctx);
        if (r != kResultOk) return r;
        addAudioInput (STR16 ("In"), SpeakerArr::kStereo);
        addAudioInput (STR16 ("Sidechain"), SpeakerArr::kMono, kAux, 0);
        addAudioOutput (STR16 ("Out"), SpeakerArr::kStereo);
        parameters.addParameter (STR16 ("Gain"), STR16 ("x"), 0, 1.0, ParameterInfo::kCanAutomate, 7);
        return kResultOk;
    }
    uint32 PLUGIN_API getLatencySamples() override { return 64; }
    tresult PLUGIN_API process (ProcessData& d) override
    {
        if (auto* pc = d.inputParameterChanges)
            for (int32 i = 0; i < pc->getParameterCount(); ++i)
                if (auto* q = pc->getParameterData (i); q && q->getParameterId() == 7 && q->getPointCount() > 0)
                { int32 o; ParamValue v; q->getPoint (q->getPointCount() - 1, o, v); gain = v; }
        if (d.numSamples <= 0 || d.numOutputs < 1 || d.numInputs < 2) return kResultOk;
        for (int c = 0; c < 2; ++c)
            for (int32 i = 0; i < d.numSamples; ++i)
                d.outputs[0].channelBuffers32[c][i] = (float) gain * d.inputs[0].channelBuffers32[c][i] + d.inputs[1].channelBuffers32[0][i];
        return kResultOk;
    }
    tresult PLUGIN_API getState (IBStream* s) override { IBStreamer st (s, kLittleEndian); return st.writeDouble (gain) ? kResultOk : kResultFalse; }
    tresult PLUGIN_API setState (IBStream* s) override
    {
        IBStreamer st (s, kLittleEndian);
        if (! st.readDouble (gain)) return kResultFalse;
        setParamNormalized (7, gain);
        return kResultOk;
    }

private:
    double gain = 1.0;
};

#ifdef TRAM_TEST_CRASH
#define TEST_NAME "Tram Test Crash"
static const FUID kUid (0x7A7A0001, 0x11112222, 0x33334444, 0x55556667);
#else
#define TEST_NAME "Tram Test Gain"
static const FUID kUid (0x7A7A0001, 0x11112222, 0x33334444, 0x55556666);
#endif

BEGIN_FACTORY_DEF ("OpenStudio tests", "", "")
DEF_CLASS2 (INLINE_UID_FROM_FUID (kUid), PClassInfo::kManyInstances, kVstAudioEffectClass, TEST_NAME, 0, "Fx|Dynamics", "1.0", kVstVersionString, TestGain::create)
END_FACTORY
