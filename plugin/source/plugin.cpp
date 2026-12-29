#include "plugin.h"
#include "editor.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/vst/vstaudioprocessoralgo.h"
#include "public.sdk/source/vst/vstbus.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

constexpr uint32 kStateMagic = 0x45464C4Du;  // "EFLM"
constexpr int32 kStateVersion = 1;

std::string envString(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string moduleDirectory() {
#if defined(_WIN32)
    HMODULE hm = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&moduleDirectory), &hm)) {
        char path[MAX_PATH] = {};
        DWORD n = GetModuleFileNameA(hm, path, MAX_PATH);
        if (n > 0) return std::filesystem::path(path).parent_path().string();
    }
    return ".";
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&moduleDirectory), &info) && info.dli_fname) {
        return std::filesystem::path(info.dli_fname).parent_path().string();
    }
    return ".";
#endif
}

bool fileExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

bool dirExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::is_directory(p, ec);
}

std::string joinPath(const std::string& a, const std::string& b) {
    return (std::filesystem::path(a) / b).string();
}

std::string userTakeCacheDir() {
#if defined(_WIN32)
    const std::string base = envString("LOCALAPPDATA");
    if (!base.empty()) return joinPath(joinPath(base, "EuroFriend"), "cache/takes");
    const std::string roaming = envString("APPDATA");
    if (!roaming.empty()) return joinPath(joinPath(roaming, "EuroFriend"), "cache/takes");
    return "cache/takes";
#elif defined(__APPLE__)
    const std::string home = envString("HOME");
    return joinPath(home.empty() ? "." : home, "Library/Caches/EuroFriend/takes");
#else
    const std::string xdg = envString("XDG_CACHE_HOME");
    if (!xdg.empty()) return joinPath(joinPath(xdg, "eurofriend"), "takes");
    const std::string home = envString("HOME");
    return joinPath(home.empty() ? "." : home, ".cache/eurofriend/takes");
#endif
}

struct EuroParamSpec {
    ParamID id;
    const TChar* title;
    const TChar* shortTitle;
    const TChar* units;
    double minPlain;
    double maxPlain;
    int32 stepCount;   // passed to VST RangeParameter (0 continuous, 1 bool, >1 integer range)
    double snap;       // plain quantization step
    double defPlain;
    int kind;          // 0 numeric option, 1 bool option
};

const EuroParamSpec kEuroParams[] = {
    {kParamAccent, STR16("Accent"), STR16("Accent"), STR16("%"), 0, 100, 100, 1, 0, 0},
    {kParamGlide, STR16("Glide"), STR16("Glide"), STR16("ms"), 0, 120, 120, 1, 40, 0},
    {kParamVibratoRate, STR16("Vibrato Rate"), STR16("Vib Rate"), STR16("Hz"), 3, 8, 0, 0.1, 5, 0},
    {kParamVibratoDepth, STR16("Vibrato Depth"), STR16("Vib Depth"), STR16("ct"), 0, 60, 60, 1, 30, 0},
    {kParamMicro, STR16("Micro Intonation"), STR16("Micro"), STR16("ct"), 0, 8, 0, 0.5, 3, 0},
    {kParamVocalHit, STR16("Vocal Hit"), STR16("Vocal Hit"), STR16("ms"), -50, 50, 100, 1, 0, 0},
    {kParamConsonantLead, STR16("Consonant Lead"), STR16("Cons Lead"), STR16("ms"), 20, 90, 70, 1, 65, 0},
    {kParamEq, STR16("EQ"), STR16("EQ"), STR16(""), 0, 1, 1, 1, 1, 1},
    {kParamPerf, STR16("Performance"), STR16("Perf"), STR16(""), 0, 1, 1, 1, 1, 1},
    {kParamProtectConsonants, STR16("Protect Consonants"), STR16("Protect"), STR16(""), 0, 1, 1, 1, 0, 1},
};

const EuroParamSpec* findEuroParam(ParamID tag) {
    for (const auto& sp : kEuroParams)
        if (sp.id == tag) return &sp;
    return nullptr;
}

double snapPlain(const EuroParamSpec& sp, double plain) {
    if (plain < sp.minPlain) plain = sp.minPlain;
    if (plain > sp.maxPlain) plain = sp.maxPlain;
    if (sp.kind == 1) return plain >= 0.5 ? 1.0 : 0.0;
    if (sp.snap > 0.0) {
        plain = sp.minPlain + std::round((plain - sp.minPlain) / sp.snap) * sp.snap;
        if (plain < sp.minPlain) plain = sp.minPlain;
        if (plain > sp.maxPlain) plain = sp.maxPlain;
    }
    return plain;
}

double plainFromOptions(const EuroParamSpec& sp, const vox::LemOptions& o) {
    switch (sp.id) {
        case kParamAccent: return o.accent * 100.0;
        case kParamGlide: return o.glideMs;
        case kParamVibratoRate: return o.vibratoRateHz;
        case kParamVibratoDepth: return o.vibratoDepthCents;
        case kParamMicro: return o.microCents;
        case kParamVocalHit: return o.hitOffsetMs;
        case kParamConsonantLead: return o.consonantLeadMs;
        case kParamEq: return o.eq ? 1.0 : 0.0;
        case kParamPerf: return o.perf ? 1.0 : 0.0;
        case kParamProtectConsonants: return o.protectConsonants ? 1.0 : 0.0;
        default: return sp.defPlain;
    }
}

void applyPlainToOptions(const EuroParamSpec& sp, double plain, vox::LemOptions& o) {
    plain = snapPlain(sp, plain);
    switch (sp.id) {
        case kParamAccent: o.accent = plain / 100.0; break;
        case kParamGlide: o.glideMs = plain; break;
        case kParamVibratoRate: o.vibratoRateHz = plain; break;
        case kParamVibratoDepth: o.vibratoDepthCents = plain; break;
        case kParamMicro: o.microCents = plain; break;
        case kParamVocalHit: o.hitOffsetMs = plain; break;
        case kParamConsonantLead: o.consonantLeadMs = plain; break;
        case kParamEq: o.eq = plain >= 0.5; break;
        case kParamPerf: o.perf = plain >= 0.5; break;
        case kParamProtectConsonants: o.protectConsonants = plain >= 0.5; break;
        default: break;
    }
}

double plainToNorm(const EuroParamSpec& sp, double plain) {
    plain = snapPlain(sp, plain);
    return (plain - sp.minPlain) / (sp.maxPlain - sp.minPlain);
}

double normToPlain(const EuroParamSpec& sp, ParamValue norm) {
    if (norm < 0.0) norm = 0.0;
    if (norm > 1.0) norm = 1.0;
    return snapPlain(sp, sp.minPlain + norm * (sp.maxPlain - sp.minPlain));
}

}  // namespace

namespace Steinberg {
namespace Vst {

EuroFriendLem::EuroFriendLem() {
    monoBlock_.resize(4096, 0.0f);
    enginePull_.resize(512, 0.0f);
}

EuroFriendLem::~EuroFriendLem() {
    if (live_) live_->stop();
}

tresult PLUGIN_API EuroFriendLem::initialize(FUnknown* context) {
    tresult r = SingleComponentEffect::initialize(context);
    if (r != kResultOk) return r;
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    addEventInput(STR16("Event In"), 1);
    loadAssets();
    registerParameters();
    return kResultOk;
}

tresult PLUGIN_API EuroFriendLem::terminate() {
    if (live_) live_->stop();
    active_ = false;
    live_.reset();
    engine_.reset();
    return SingleComponentEffect::terminate();
}

void EuroFriendLem::loadAssets() {
    const std::string modDir = moduleDirectory();
    std::string root;
    std::vector<std::string> candidates;
    const std::string envRoot = envString("EUROFRIEND_ASSETS");
    if (!envRoot.empty()) candidates.push_back(envRoot);
    for (const char* rel : {"/assets", "/../assets", "/../../assets", "/../../../assets",
                            "/../Resources/assets", "/../../Resources/assets",
                            "/../../../Resources/assets", "/Resources/assets"}) {
        candidates.push_back(std::filesystem::path(modDir + rel).lexically_normal().string());
    }
    const std::string envVox = envString("VOXCORE_ASSETS");
    if (!envVox.empty()) {
        candidates.push_back(joinPath(envVox, "lem"));
        candidates.push_back(envVox);
    }
    for (const auto& c : candidates) {
        if (fileExists(joinPath(c, "units_phascogale.vxb")) &&
            dirExists(joinPath(c, "phascogale_wavs"))) {
            root = c;
            break;
        }
    }

    std::string bankPath, audioDir, dictPath;
    if (!root.empty()) {
        bankPath = joinPath(root, "units_phascogale.vxb");
        audioDir = joinPath(root, "phascogale_wavs");
    }
    // Dictionary and factory presets may live next to the voice assets (full
    // bundle or EUROFRIEND_ASSETS) or in the bundle's Resources/assets (dev
    // builds that only stage the small files). No compile-time source paths.
    std::string presetDir;
    for (const auto& c : candidates) {
        if (dictPath.empty() && fileExists(joinPath(c, "cmudict.dict")))
            dictPath = joinPath(c, "cmudict.dict");
        if (presetDir.empty() && dirExists(joinPath(c, "presets")))
            presetDir = joinPath(c, "presets");
    }
    factoryPresetDir_ = presetDir;

    engine_ = std::make_unique<vox::LemEngine>();
    {
        std::string cacheDir = envString("EUROFRIEND_CACHE_DIR");
        if (cacheDir.empty()) cacheDir = userTakeCacheDir();
        engine_->cache().setMaxBytes(1024ull * 1024ull * 1024ull);
        engine_->cache().setDiskCacheDir(cacheDir);
    }
    voiceReady_ = false;
    std::string err;
    if (root.empty()) {
        assetStatus_ = "voice assets not found";
    } else if (!engine_->loadVoice(bankPath, audioDir, &err)) {
        assetStatus_ = "voice load failed: " + err;
    } else {
        if (!dictPath.empty()) engine_->loadDictionary(dictPath);
        voiceReady_ = true;
        assetStatus_.clear();
    }
    live_ = std::make_unique<vox::LemLiveEngine>(*engine_);

    bank_.load(factoryPresetDir_, PresetBank::userPresetDir());
    session_ = vox::LemSessionState{};
    session_.version = 1;
    session_.text =
        "Rise up tonight, we are running in the light!\n"
        "We are running in the light tonight!";
    int def = bank_.findById("factory:default");
    if (def < 0 && !bank_.presets().empty()) def = 0;
    if (def >= 0) {
        session_.presetId = bank_.presets()[static_cast<size_t>(def)].id;
        session_.options = bank_.presets()[static_cast<size_t>(def)].options;
    }
    modelRevision_.fetch_add(1, std::memory_order_release);
    syncLive();
}

void EuroFriendLem::syncLive() {
    if (!live_) return;
    std::string text;
    vox::LemOptions opt;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        text = session_.text;
        opt = session_.options;
    }
    live_->setText(text);
    live_->setOptions(opt);
}

void EuroFriendLem::registerParameters() {
    vox::LemOptions initial;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        initial = session_.options;
    }
    for (const auto& sp : kEuroParams) {
        const TChar* units = sp.units[0] ? sp.units : nullptr;
        auto* p = new RangeParameter(sp.title, sp.id, units, sp.minPlain, sp.maxPlain,
                                     sp.defPlain, sp.stepCount, ParameterInfo::kCanAutomate,
                                     kRootUnitId, sp.shortTitle);
        parameters.addParameter(p);
        const double norm = plainToNorm(sp, plainFromOptions(sp, initial));
        EditController::setParamNormalized(sp.id, norm);
    }
}

void EuroFriendLem::syncParamsFromOptions(const vox::LemOptions& oldOptions,
                                          const vox::LemOptions& newOptions, bool notifyHost) {
    for (const auto& sp : kEuroParams) {
        const double oldPlain = snapPlain(sp, plainFromOptions(sp, oldOptions));
        const double newPlain = snapPlain(sp, plainFromOptions(sp, newOptions));
        if (std::fabs(oldPlain - newPlain) < 1e-6) continue;
        const double norm = plainToNorm(sp, newPlain);
        EditController::setParamNormalized(sp.id, norm);
        if (notifyHost && getComponentHandler()) performEdit(sp.id, norm);
    }
}

tresult PLUGIN_API EuroFriendLem::setActive(TBool state) {
    if (state) {
        syncLive();
        resetResampler();
        if (live_) {
            live_->setOfflineMode(offline_);
            live_->start();
        }
        active_ = true;
        transport_.reset();
        playing_.store(false, std::memory_order_release);
        syncMode_ = offline_;
    } else {
        active_ = false;
        playing_.store(false, std::memory_order_release);
        if (live_) live_->stop();
    }
    return kResultOk;
}

tresult PLUGIN_API EuroFriendLem::setState(IBStream* state) {
    if (!state) return kResultFalse;
    IBStreamer streamer(state, kLittleEndian);
    int32 magic = 0, ver = 0, len = 0;
    if (!streamer.readInt32(magic) || !streamer.readInt32(ver) || !streamer.readInt32(len)) return kResultFalse;
    if (magic != static_cast<int32>(kStateMagic) || ver != kStateVersion || len <= 0 || len > 4 * 1024 * 1024)
        return kResultFalse;
    std::vector<char> buf(static_cast<size_t>(len));
    int32 read = 0;
    if (state->read(buf.data(), len, &read) != kResultOk || read != len) return kResultFalse;
    vox::LemSessionState st;
    std::string err;
    if (!vox::deserializeLemSessionState(std::string(buf.data(), buf.size()), st, &err)) return kResultFalse;
    vox::LemOptions oldOpt;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        oldOpt = session_.options;
        session_ = st;
        session_.version = 1;
        modelRevision_.fetch_add(1, std::memory_order_release);
    }
    syncParamsFromOptions(oldOpt, session_.options, false);
    syncLive();
    return kResultOk;
}

tresult PLUGIN_API EuroFriendLem::getState(IBStream* state) {
    if (!state) return kResultFalse;
    std::string s;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        s = vox::serializeLemSessionState(session_);
    }
    IBStreamer streamer(state, kLittleEndian);
    if (!streamer.writeInt32(static_cast<int32>(kStateMagic)) ||
        !streamer.writeInt32(kStateVersion) ||
        !streamer.writeInt32(static_cast<int32>(s.size())))
        return kResultFalse;
    int32 written = 0;
    if (state->write(const_cast<char*>(s.data()), static_cast<int32>(s.size()), &written) != kResultOk ||
        written != static_cast<int32>(s.size()))
        return kResultFalse;
    return kResultOk;
}

tresult PLUGIN_API EuroFriendLem::setParamNormalized(ParamID tag, ParamValue value) {
    const EuroParamSpec* sp = findEuroParam(tag);
    if (!sp) return EditController::setParamNormalized(tag, value);
    if (value < 0.0) value = 0.0;
    if (value > 1.0) value = 1.0;
    const double plain = normToPlain(*sp, value);
    const double snappedNorm = plainToNorm(*sp, plain);
    vox::LemOptions newOpt;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        const vox::LemOptions oldOpt = session_.options;
        newOpt = oldOpt;
        applyPlainToOptions(*sp, plain, newOpt);
        changed = !(std::fabs(snapPlain(*sp, plainFromOptions(*sp, oldOpt)) -
                              snapPlain(*sp, plainFromOptions(*sp, newOpt))) < 1e-6);
        if (changed) {
            session_.options = newOpt;
            modelRevision_.fetch_add(1, std::memory_order_release);
        }
    }
    EditController::setParamNormalized(tag, snappedNorm);
    if (changed && live_) live_->setOptions(newOpt);
    return kResultOk;
}

tresult PLUGIN_API EuroFriendLem::getParamStringByValue(ParamID tag, ParamValue valueNormalized,
                                                         String128 string) {
    const EuroParamSpec* sp = findEuroParam(tag);
    if (!sp) return kResultFalse;
    const double plain = normToPlain(*sp, valueNormalized);
    char buf[64] = {};
    switch (tag) {
        case kParamAccent: std::snprintf(buf, sizeof(buf), "%.0f %%", plain); break;
        case kParamGlide: std::snprintf(buf, sizeof(buf), "%.0f ms", plain); break;
        case kParamVibratoRate: std::snprintf(buf, sizeof(buf), "%.1f Hz", plain); break;
        case kParamVibratoDepth: std::snprintf(buf, sizeof(buf), "%.0f ct", plain); break;
        case kParamMicro: std::snprintf(buf, sizeof(buf), "%.1f ct", plain); break;
        case kParamVocalHit: {
            const int v = static_cast<int>(std::llround(plain));
            if (v > 0) std::snprintf(buf, sizeof(buf), "+%d ms", v);
            else std::snprintf(buf, sizeof(buf), "%d ms", v);
            break;
        }
        case kParamConsonantLead: std::snprintf(buf, sizeof(buf), "%.0f ms", plain); break;
        case kParamEq:
        case kParamPerf:
        case kParamProtectConsonants:
            std::snprintf(buf, sizeof(buf), "%s", plain >= 0.5 ? "on" : "off");
            break;
        default: std::snprintf(buf, sizeof(buf), "%.2f", plain); break;
    }
    UString(string, str16BufferSize(String128)).assign(buf);
    return kResultTrue;
}

tresult PLUGIN_API EuroFriendLem::getParamValueByString(ParamID tag, TChar* string,
                                                         ParamValue& valueNormalized) {
    const EuroParamSpec* sp = findEuroParam(tag);
    if (!sp || !string) return kResultFalse;
    char buf[128] = {};
    UString(const_cast<TChar*>(string), tstrlen(string)).toAscii(buf, sizeof(buf));
    if (sp->kind == 1) {
        std::string t(buf);
        for (char& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (t.find("on") != std::string::npos || t.find("true") != std::string::npos)
            valueNormalized = 1.0;
        else if (t.find("off") != std::string::npos || t.find("false") != std::string::npos || t.find('0') != std::string::npos)
            valueNormalized = 0.0;
        else return kResultFalse;
        return kResultTrue;
    }
    char* end = nullptr;
    double v = std::strtod(buf, &end);
    if (end == buf) return kResultFalse;
    valueNormalized = plainToNorm(*sp, v);
    return kResultTrue;
}

tresult PLUGIN_API EuroFriendLem::setComponentState(IBStream* state) {
    if (!state) return kResultFalse;
    state->seek(0, IBStream::kIBSeekSet, nullptr);
    return setState(state);
}

tresult PLUGIN_API EuroFriendLem::setupProcessing(ProcessSetup& newSetup) {
    hostSampleRate_ = newSetup.sampleRate > 0.0 ? newSetup.sampleRate : 44100.0;
    ratio_ = 44100.0 / hostSampleRate_;
    const bool wantOffline = newSetup.processMode == kOffline;
    if (wantOffline != offline_ || syncMode_ != wantOffline) {
        offline_ = wantOffline;
        if (live_) {
            const bool wasActive = active_;
            if (wasActive) live_->stop();
            live_->setOfflineMode(offline_);
            syncMode_ = offline_;
            transport_.reset();
            playing_.store(false, std::memory_order_release);
            if (wasActive) {
                resetResampler();
                live_->start();
            }
        } else {
            syncMode_ = offline_;
        }
    }
    return SingleComponentEffect::setupProcessing(newSetup);
}

tresult PLUGIN_API EuroFriendLem::setProcessing(TBool) { return kResultOk; }

tresult PLUGIN_API EuroFriendLem::canProcessSampleSize(int32 symbolicSampleSize) {
    return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
}

uint32 PLUGIN_API EuroFriendLem::getLatencySamples() {
    return static_cast<uint32>(std::llround(latencySeconds() * hostSampleRate_));
}

uint32 PLUGIN_API EuroFriendLem::getTailSamples() {
    return static_cast<uint32>(std::llround(2.0 * hostSampleRate_));
}

tresult PLUGIN_API EuroFriendLem::setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                                     SpeakerArrangement* outputs, int32 numOuts) {
    (void)inputs;
    if (numIns != 0 || numOuts != 1) return kResultFalse;
    if (SpeakerArr::getChannelCount(outputs[0]) != 2) return kResultFalse;
    auto* bus = FCast<AudioBus>(audioOutputs.at(0));
    if (bus && bus->getArrangement() != outputs[0]) bus->setArrangement(outputs[0]);
    return kResultOk;
}

void EuroFriendLem::resetResampler() {
    resampleBuf_.clear();
    resamplePhase_ = 0.0;
}

void EuroFriendLem::pullEngineSamples(int count) {
    if (!live_ || count <= 0) return;
    if (static_cast<int>(enginePull_.size()) < count) enginePull_.resize(static_cast<size_t>(count));
    live_->process(enginePull_.data(), count);
    resampleBuf_.insert(resampleBuf_.end(), enginePull_.begin(), enginePull_.begin() + count);
}

tresult PLUGIN_API EuroFriendLem::process(ProcessData& data) {
    void** out = nullptr;
    int32 numChannels = 0;
    if (data.numOutputs > 0) {
        numChannels = data.outputs[0].numChannels;
        out = getChannelBuffersPointer(processSetup, data.outputs[0]);
        for (int32 ch = 0; ch < numChannels; ++ch)
            if (out[ch]) std::memset(out[ch], 0, sizeof(float) * static_cast<size_t>(data.numSamples));
        data.outputs[0].silenceFlags = 0;
    }
    if (!live_ || !active_) return kResultOk;
    const int32 frames = data.numSamples;
    if (frames <= 0) return kResultOk;

    const bool hasContext = data.processContext != nullptr;
    const bool ctxPlaying = hasContext && (data.processContext->state & ProcessContext::kPlaying) != 0;
    playing_.store(ctxPlaying, std::memory_order_release);

    // Offline/bounce mode is driven only by an explicit host signal
    // (setupProcessing normally announces kOffline; some hosts also set it per
    // block). Never guess from wall-clock pacing: DAWs can burst process calls
    // in normal playback, and switching to the synchronous bounce path there
    // would block the audio thread and cause stutter.
    if (!syncMode_ && (offline_ || data.processMode == kOffline)) {
        live_->switchToOffline();
        syncMode_ = true;
    }

    // Host automation playback: apply the latest point of each parameter
    // queue arriving on the audio processor side as well.
    if (data.inputParameterChanges) {
        const int32 nParams = data.inputParameterChanges->getParameterCount();
        for (int32 pi = 0; pi < nParams; ++pi) {
            IParamValueQueue* q = data.inputParameterChanges->getParameterData(pi);
            if (!q) continue;
            const int32 pts = q->getPointCount();
            if (pts <= 0) continue;
            ParamValue last = 0.0;
            bool have = false;
            for (int32 pt = 0; pt < pts; ++pt) {
                int32 sampleOffset = 0;
                ParamValue val = 0.0;
                if (q->getPoint(pt, sampleOffset, val) == kResultOk) {
                    last = val;
                    have = true;
                }
            }
            // Parameters apply at block boundaries; the last point wins.
            if (have) setParamNormalized(q->getParameterId(), last);
        }
    }

    const double clockStart = live_->clockSeconds();
    if (data.processContext) {
        const bool playing = (data.processContext->state & ProcessContext::kPlaying) != 0;
        const auto decision = transport_.update(
            true, playing, data.processContext->projectTimeSamples,
            static_cast<int>(data.processContext->sampleRate), frames);
        if (decision.cutSound) live_->allNotesOff(clockStart);
        if (decision.restartLyric) live_->rewind(clockStart);
    }
    if (data.inputEvents) {
        const int32 n = data.inputEvents->getEventCount();
        for (int32 i = 0; i < n; ++i) {
            Event e{};
            if (data.inputEvents->getEvent(i, e) != kResultOk) continue;
            int32 off = std::max<int32>(0, std::min<int32>(e.sampleOffset, frames));
            const double t = clockStart + static_cast<double>(off) / hostSampleRate_;
            if (e.type == Event::kNoteOnEvent) {
                if (e.noteOn.velocity > 0.0f)
                    live_->noteOn(t, e.noteOn.pitch, e.noteOn.velocity);
                else
                    live_->noteOff(t, e.noteOn.pitch);
            } else if (e.type == Event::kNoteOffEvent) {
                live_->noteOff(t, e.noteOff.pitch);
            }
        }
    }

    if (static_cast<int32>(monoBlock_.size()) < frames) monoBlock_.resize(static_cast<size_t>(frames));
    const double needAhead = 3.0;
    for (int32 n = 0; n < frames; ++n) {
        while (resamplePhase_ + needAhead >= static_cast<double>(resampleBuf_.size()))
            pullEngineSamples(512);
        const int i = static_cast<int>(std::floor(resamplePhase_));
        const float f = static_cast<float>(resamplePhase_ - static_cast<double>(i));
        auto at = [&](int idx) -> float {
            if (idx < 0) idx = 0;
            if (idx >= static_cast<int>(resampleBuf_.size())) idx = static_cast<int>(resampleBuf_.size()) - 1;
            return resampleBuf_[static_cast<size_t>(idx)];
        };
        const float y0 = at(i - 1), y1 = at(i), y2 = at(i + 1), y3 = at(i + 2);
        const float a0 = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
        const float a1 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float a2 = -0.5f * y0 + 0.5f * y2;
        const float a3 = y1;
        monoBlock_[static_cast<size_t>(n)] = ((a0 * f + a1) * f + a2) * f + a3;
        resamplePhase_ += ratio_;
    }
    int consumed = static_cast<int>(std::floor(resamplePhase_)) - 2;
    if (consumed > 0 && consumed <= static_cast<int>(resampleBuf_.size())) {
        resampleBuf_.erase(resampleBuf_.begin(), resampleBuf_.begin() + consumed);
        resamplePhase_ -= consumed;
    }
    if (out) {
        for (int32 ch = 0; ch < numChannels; ++ch) {
            if (!out[ch]) continue;
            auto* dst = static_cast<float*>(out[ch]);
            for (int32 n = 0; n < frames; ++n) dst[n] = monoBlock_[static_cast<size_t>(n)];
        }
    }
    return kResultOk;
}

IPlugView* PLUGIN_API EuroFriendLem::createView(const char* name) {
    if (name && std::strcmp(name, ViewType::kEditor) == 0) {
        return new EuroFriendEditor(this);
    }
    return nullptr;
}

std::string EuroFriendLem::modelText() const {
    std::lock_guard<std::mutex> lock(modelMu_);
    return session_.text;
}
vox::LemOptions EuroFriendLem::modelOptions() const {
    std::lock_guard<std::mutex> lock(modelMu_);
    return session_.options;
}
std::string EuroFriendLem::modelPresetId() const {
    std::lock_guard<std::mutex> lock(modelMu_);
    return session_.presetId;
}
std::vector<Preset> EuroFriendLem::presetList() const {
    std::lock_guard<std::mutex> lock(modelMu_);
    return bank_.presets();
}
int EuroFriendLem::presetIndex() const {
    std::lock_guard<std::mutex> lock(modelMu_);
    return bank_.findById(session_.presetId);
}
std::string EuroFriendLem::assetStatus() const {
    std::lock_guard<std::mutex> lock(modelMu_);
    return assetStatus_;
}

void EuroFriendLem::uiSetText(const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        session_.text = text;
        modelRevision_.fetch_add(1, std::memory_order_release);
    }
    if (live_) live_->setText(text);
}

void EuroFriendLem::uiSetOptions(const vox::LemOptions& options) {
    vox::LemOptions oldOpt;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        oldOpt = session_.options;
        session_.options = options;
        modelRevision_.fetch_add(1, std::memory_order_release);
    }
    syncParamsFromOptions(oldOpt, options, true);
    if (live_) live_->setOptions(options);
}

void EuroFriendLem::uiBeginEdit(ParamID tag) {
    if (findEuroParam(tag)) beginEdit(tag);
}

void EuroFriendLem::uiEndEdit(ParamID tag) {
    if (findEuroParam(tag)) endEdit(tag);
}

void EuroFriendLem::uiApplyPreset(int presetIndex, bool keepText) {
    std::string text;
    vox::LemOptions opt;
    vox::LemOptions oldOpt;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        const auto& ps = bank_.presets();
        if (presetIndex < 0 || presetIndex >= static_cast<int>(ps.size())) return;
        oldOpt = session_.options;
        session_.presetId = ps[static_cast<size_t>(presetIndex)].id;
        session_.options = ps[static_cast<size_t>(presetIndex)].options;
        if (!keepText) session_.text.clear();
        text = session_.text;
        opt = session_.options;
        modelRevision_.fetch_add(1, std::memory_order_release);
    }
    syncParamsFromOptions(oldOpt, opt, true);
    if (live_) {
        if (!keepText) live_->setText(text);
        live_->setOptions(opt);
    }
}

void EuroFriendLem::uiSetSession(const std::string& presetId, const vox::LemOptions& options) {
    vox::LemOptions oldOpt;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        oldOpt = session_.options;
        session_.presetId = presetId;
        session_.options = options;
        modelRevision_.fetch_add(1, std::memory_order_release);
    }
    syncParamsFromOptions(oldOpt, options, true);
    if (live_) live_->setOptions(options);
}

bool EuroFriendLem::uiSavePreset(const std::string& name, std::string* error) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        Preset out;
        ok = bank_.saveUser(name, session_.options, out, error);
        if (ok) {
            session_.presetId = out.id;
            modelRevision_.fetch_add(1, std::memory_order_release);
        }
    }
    return ok;
}

bool EuroFriendLem::uiDeletePreset(int presetIndex, std::string* error) {
    bool ok = false;
    bool currentDeleted = false;
    vox::LemOptions newOpt;
    bool haveNew = false;
    vox::LemOptions oldOpt;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        const auto& ps = bank_.presets();
        if (presetIndex < 0 || presetIndex >= static_cast<int>(ps.size())) return false;
        oldOpt = session_.options;
        const std::string id = ps[static_cast<size_t>(presetIndex)].id;
        currentDeleted = (id == session_.presetId);
        ok = bank_.deleteUser(id, error);
        if (ok && currentDeleted) {
            int def = bank_.findById("factory:default");
            if (def < 0 && !bank_.presets().empty()) def = 0;
            if (def >= 0) {
                session_.presetId = bank_.presets()[static_cast<size_t>(def)].id;
                session_.options = bank_.presets()[static_cast<size_t>(def)].options;
                newOpt = session_.options;
                haveNew = true;
            }
        }
        if (ok) modelRevision_.fetch_add(1, std::memory_order_release);
    }
    if (haveNew) {
        syncParamsFromOptions(oldOpt, newOpt, true);
        if (live_) live_->setOptions(newOpt);
    }
    return ok;
}

bool EuroFriendLem::uiRenamePreset(int presetIndex, const std::string& name, std::string* error) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        const auto& ps = bank_.presets();
        if (presetIndex < 0 || presetIndex >= static_cast<int>(ps.size())) {
            if (error) *error = "preset not found";
            return false;
        }
        const std::string oldId = ps[static_cast<size_t>(presetIndex)].id;
        Preset out;
        ok = bank_.renameUser(oldId, name, out, error);
        if (ok) {
            if (session_.presetId == oldId) session_.presetId = out.id;
            modelRevision_.fetch_add(1, std::memory_order_release);
        }
    }
    return ok;
}

void EuroFriendLem::refreshBank() {
    vox::LemOptions oldOpt;
    vox::LemOptions newOpt;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(modelMu_);
        bank_.refresh();
        oldOpt = session_.options;
        if (bank_.findById(session_.presetId) < 0 && !bank_.presets().empty()) {
            int def = bank_.findById("factory:default");
            if (def < 0) def = 0;
            session_.presetId = bank_.presets()[static_cast<size_t>(def)].id;
            session_.options = bank_.presets()[static_cast<size_t>(def)].options;
            newOpt = session_.options;
            changed = true;
        }
        modelRevision_.fetch_add(1, std::memory_order_release);
    }
    if (changed) {
        syncParamsFromOptions(oldOpt, newOpt, true);
        if (live_) live_->setOptions(newOpt);
    }
}

bool EuroFriendLem::currentWord(int& charBegin, int& charEnd) const {
    if (!live_) return false;
    return live_->currentWord(charBegin, charEnd);
}

}  // namespace Vst
}  // namespace Steinberg
