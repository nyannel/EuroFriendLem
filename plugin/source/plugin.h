// EuroFriend Lem — VST3 instrument (single combined component).
#pragma once

#include "public.sdk/source/vst/vstsinglecomponenteffect.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include "presets.h"
#include "voxcore/lem_engine.h"
#include "voxcore/lem_live.h"
#include "voxcore/transport.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace Steinberg {
namespace Vst {

class EuroFriendEditor;

// Host-visible synth parameters (the controls on the synth tab).
enum EuroParamID : ParamID {
    kParamAccent = 1001,
    kParamGlide = 1002,
    kParamVibratoRate = 1003,
    kParamVibratoDepth = 1004,
    kParamMicro = 1005,
    kParamVocalHit = 1006,
    kParamConsonantLead = 1007,
    kParamEq = 1008,
    kParamPerf = 1009,
    kParamProtectConsonants = 1010,
    kParamFirst = kParamAccent,
    kParamLast = kParamProtectConsonants
};

class EuroFriendLem : public SingleComponentEffect {
public:
    EuroFriendLem();
    ~EuroFriendLem() override;

    static FUnknown* createInstance(void* /*context*/) {
        return static_cast<IAudioProcessor*>(new EuroFriendLem());
    }

    // IPluginBase
    tresult PLUGIN_API initialize(FUnknown* context) SMTG_OVERRIDE;
    tresult PLUGIN_API terminate() SMTG_OVERRIDE;

    // IComponent
    tresult PLUGIN_API setActive(TBool state) SMTG_OVERRIDE;
    tresult PLUGIN_API setState(IBStream* state) SMTG_OVERRIDE;
    tresult PLUGIN_API getState(IBStream* state) SMTG_OVERRIDE;

    // IAudioProcessor
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) SMTG_OVERRIDE;
    tresult PLUGIN_API setProcessing(TBool state) SMTG_OVERRIDE;
    tresult PLUGIN_API process(ProcessData& data) SMTG_OVERRIDE;
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                          SpeakerArrangement* outputs, int32 numOuts) SMTG_OVERRIDE;
    tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) SMTG_OVERRIDE;
    uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE;
    uint32 PLUGIN_API getTailSamples() SMTG_OVERRIDE;

    // IEditController
    IPlugView* PLUGIN_API createView(const char* name) SMTG_OVERRIDE;
    tresult PLUGIN_API setComponentState(IBStream* state) SMTG_OVERRIDE;
    tresult PLUGIN_API setParamNormalized(ParamID tag, ParamValue value) SMTG_OVERRIDE;
    tresult PLUGIN_API getParamStringByValue(ParamID tag, ParamValue valueNormalized,
                                             String128 string) SMTG_OVERRIDE;
    tresult PLUGIN_API getParamValueByString(ParamID tag, TChar* string,
                                             ParamValue& valueNormalized) SMTG_OVERRIDE;

    // UI/model API (called from the editor on the main thread).
    std::string modelText() const;
    vox::LemOptions modelOptions() const;
    std::string modelPresetId() const;
    uint64_t modelRevision() const { return modelRevision_.load(std::memory_order_acquire); }
    void uiSetText(const std::string& text);
    void uiSetOptions(const vox::LemOptions& options);
    // Wrap a UI knob/slider drag so the host records one automation gesture.
    void uiBeginEdit(ParamID tag);
    void uiEndEdit(ParamID tag);
    void uiApplyPreset(int presetIndex, bool keepText);
    void uiSetSession(const std::string& presetId, const vox::LemOptions& options);
    bool uiSavePreset(const std::string& name, std::string* error);
    bool uiDeletePreset(int presetIndex, std::string* error);
    bool uiRenamePreset(int presetIndex, const std::string& name, std::string* error);
    void refreshBank();

    // Preset bank is guarded by modelMu; return a copy for UI listings.
    std::vector<Preset> presetList() const;
    int presetIndex() const;
    std::string assetStatus() const;
    bool voiceReady() const { return voiceReady_; }

    bool currentWord(int& charBegin, int& charEnd) const;
    // True while the host transport is playing (used to lock editing controls
    // in the editor without blocking tab switches or saving a preset).
    bool isPlaying() const { return playing_.load(std::memory_order_acquire); }
    double latencySeconds() const { return vox::LemLiveEngine::kLatencySeconds; }

private:
    void loadAssets();
    void registerParameters();
    void syncParamsFromOptions(const vox::LemOptions& oldOptions,
                               const vox::LemOptions& newOptions, bool notifyHost);
    void syncLive();
    void resetResampler();
    void pullEngineSamples(int count);

    std::unique_ptr<vox::LemEngine> engine_;
    std::unique_ptr<vox::LemLiveEngine> live_;
    PresetBank bank_;
    std::string factoryPresetDir_;
    std::string assetStatus_;
    bool voiceReady_ = false;
    bool active_ = false;

    mutable std::mutex modelMu_;
    vox::LemSessionState session_;
    std::atomic<uint64_t> modelRevision_{0};

    // Audio thread state.
    double hostSampleRate_ = 44100.0;
    double ratio_ = 1.0;
    std::vector<float> resampleBuf_;
    double resamplePhase_ = 0.0;
    std::vector<float> monoBlock_;
    std::vector<float> enginePull_;
    vox::TransportTracker transport_;
    std::atomic<bool> playing_{false};
    bool offline_ = false;       // setupProcessing asked for offline rendering
    bool syncMode_ = false;      // live engine is running the synchronous path
};

}  // namespace Vst
}  // namespace Steinberg
