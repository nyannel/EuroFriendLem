#include "voxcore/lem_engine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>

namespace vox {

namespace {

std::string escapeStateString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

bool unescapeStateString(const std::string& s, std::string& out) {
    out.clear();
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (++i >= s.size()) return false;
        switch (s[i]) {
            case '\\': out.push_back('\\'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            default: out.push_back(s[i]); break;
        }
    }
    return true;
}

bool parseDouble(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double x = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0') return false;
    v = x;
    return true;
}

bool parseInt(const std::string& s, int& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long x = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != '\0') return false;
    v = static_cast<int>(x);
    return true;
}

bool parseBool(const std::string& s, bool& v) {
    int x = 0;
    if (!parseInt(s, x)) return false;
    v = x != 0;
    return true;
}

void writeOptions(std::ostringstream& os, const LemOptions& o) {
    os << std::setprecision(17);
    os << "accent " << o.accent << '\n';
    os << "auto_transpose " << (o.autoTranspose ? 1 : 0) << '\n';
    os << "transpose " << o.transpose << '\n';
    os << "max_len " << o.maxLen << '\n';
    os << "top_k " << o.topK << '\n';
    os << "prune " << o.prune << '\n';
    os << "ref_weight " << o.refWeight << '\n';
    os << "ref_midi " << o.refMidi << '\n';
    os << "perf " << (o.perf ? 1 : 0) << '\n';
    os << "eq " << (o.eq ? 1 : 0) << '\n';
    os << "protect_consonants " << (o.protectConsonants ? 1 : 0) << '\n';
    os << "xfade_frames " << o.xfadeFrames << '\n';
    os << "hf_ratio " << o.hfRatio << '\n';
    os << "hit_offset_ms " << o.hitOffsetMs << '\n';
    os << "consonant_lead_ms " << o.consonantLeadMs << '\n';
    os << "vowel_anchored_timing " << (o.vowelAnchoredTiming ? 1 : 0) << '\n';
    os << "glide_ms " << o.glideMs << '\n';
    os << "vibrato_rate_hz " << o.vibratoRateHz << '\n';
    os << "vibrato_depth_cents " << o.vibratoDepthCents << '\n';
    os << "vibrato_delay_s " << o.vibratoDelayS << '\n';
    os << "vibrato_ramp_s " << o.vibratoRampS << '\n';
    os << "vibrato_fade_s " << o.vibratoFadeS << '\n';
    os << "vibrato_min_note_s " << o.vibratoMinNoteS << '\n';
    os << "micro_cents " << o.microCents << '\n';
    os << "dynamics " << o.dynamics << '\n';
}

bool setOption(const std::string& key, const std::string& val, LemOptions& o, bool& matched) {
    matched = true;
    if (key == "accent") return parseDouble(val, o.accent);
    if (key == "auto_transpose") return parseBool(val, o.autoTranspose);
    if (key == "transpose") return parseInt(val, o.transpose);
    if (key == "max_len") return parseInt(val, o.maxLen);
    if (key == "top_k") return parseInt(val, o.topK);
    if (key == "prune") return parseInt(val, o.prune);
    if (key == "ref_weight") return parseDouble(val, o.refWeight);
    if (key == "ref_midi") return parseDouble(val, o.refMidi);
    if (key == "perf") return parseBool(val, o.perf);
    if (key == "eq") return parseBool(val, o.eq);
    if (key == "protect_consonants") return parseBool(val, o.protectConsonants);
    if (key == "xfade_frames") return parseDouble(val, o.xfadeFrames);
    if (key == "hf_ratio") return parseDouble(val, o.hfRatio);
    if (key == "hit_offset_ms") return parseDouble(val, o.hitOffsetMs);
    if (key == "consonant_lead_ms") return parseDouble(val, o.consonantLeadMs);
    if (key == "vowel_anchored_timing") return parseBool(val, o.vowelAnchoredTiming);
    if (key == "glide_ms") return parseDouble(val, o.glideMs);
    if (key == "vibrato_rate_hz") return parseDouble(val, o.vibratoRateHz);
    if (key == "vibrato_depth_cents") return parseDouble(val, o.vibratoDepthCents);
    if (key == "vibrato_delay_s") return parseDouble(val, o.vibratoDelayS);
    if (key == "vibrato_ramp_s") return parseDouble(val, o.vibratoRampS);
    if (key == "vibrato_fade_s") return parseDouble(val, o.vibratoFadeS);
    if (key == "vibrato_min_note_s") return parseDouble(val, o.vibratoMinNoteS);
    if (key == "micro_cents") return parseDouble(val, o.microCents);
    if (key == "dynamics") return parseDouble(val, o.dynamics);
    matched = false;
    return true;  // unknown keys are ignored (forward compatibility)
}

}  // namespace

bool compileLemTarget(const CompiledPhrase& phrase, LemTarget& out, std::string* error) {
    out = LemTarget{};
    out.notes.reserve(phrase.notes.size());
    for (const auto& n : phrase.notes) {
        LemNote ln;
        ln.start = n.start;
        ln.end = n.end;
        ln.midi = n.midi;
        ln.vowel = n.vowel_onset;
        ln.velocity = n.velocity;
        out.notes.push_back(ln);
    }
    out.phones.reserve(phrase.phones.size());
    for (const auto& p : phrase.phones) {
        LemPhone lp;
        lp.start = p.start;
        lp.end = p.end;
        std::string lab = phonemeName(static_cast<Phoneme>(p.phoneme));
        for (char& c : lab) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        lp.label = lab;
        lp.note = p.note;
        lp.word = p.word;
        lp.syllable = p.syllable;
        out.phones.push_back(lp);
    }
    out.words.reserve(phrase.words.size());
    for (const auto& w : phrase.words) {
        LemWord lw;
        lw.index = w.index;
        lw.start = w.start;
        lw.end = w.end;
        lw.text = w.text;
        lw.char_begin = static_cast<int>(w.char_begin);
        lw.char_end = static_cast<int>(w.char_end);
        out.words.push_back(lw);
    }
    if (out.phones.empty()) {
        if (error) *error = "compiled phrase has no phones";
        return false;
    }
    return true;
}

bool compileLemProgram(TextCompiler& compiler, const std::string& text,
                       const std::vector<Note>& notes, const LemOptions& options,
                       LemProgram& out, std::string* error) {
    out = LemProgram{};
    CompileOptions copt;
    copt.vowel_anchored_timing = options.vowelAnchoredTiming;
    copt.consonant_lead_ms = options.consonantLeadMs;
    copt.hit_offset_ms = options.hitOffsetMs;
    const CompiledPhrase phrase = compiler.compile(text, notes, copt);
    if (phrase.empty()) {
        if (error) *error = "text did not produce any singable phones";
        return false;
    }
    if (!compileLemTarget(phrase, out.target, error)) return false;
    out.text = text;
    out.duration = 0.0;
    for (const auto& n : out.target.notes) out.duration = std::max(out.duration, n.end);
    for (const auto& p : out.target.phones) out.duration = std::max(out.duration, p.end);
    return true;
}

void shiftLemTarget(LemTarget& target, double offsetMs) {
    double shift = offsetMs / 1000.0;
    if (std::abs(shift) < 1e-12) return;
    double minStart = std::numeric_limits<double>::infinity();
    for (const auto& n : target.notes) minStart = std::min(minStart, n.start);
    for (const auto& p : target.phones) minStart = std::min(minStart, p.start);
    if (shift < 0.0 && std::isfinite(minStart)) shift = std::max(shift, -std::max(0.0, minStart));
    if (std::abs(shift) < 1e-12) return;
    auto move = [shift](double& t) { t += shift; };
    for (auto& n : target.notes) {
        move(n.start);
        move(n.end);
        move(n.vowel);
    }
    for (auto& p : target.phones) {
        move(p.start);
        move(p.end);
    }
    for (auto& w : target.words) {
        move(w.start);
        move(w.end);
    }
}

int lemWordAtTime(const LemTarget& target, double time) {
    for (size_t i = 0; i < target.words.size(); ++i) {
        const LemWord& w = target.words[i];
        if (w.end <= w.start) continue;
        if (time >= w.start - 1e-9 && time < w.end - 1e-9) return static_cast<int>(i);
    }
    return -1;
}

std::string serializeLemSessionState(const LemSessionState& state) {
    std::ostringstream os;
    os << "voxcore-lem-state " << state.version << '\n';
    os << "preset_id " << escapeStateString(state.presetId) << '\n';
    os << "text " << escapeStateString(state.text) << '\n';
    writeOptions(os, state.options);
    return os.str();
}

bool deserializeLemSessionState(const std::string& data, LemSessionState& out,
                                std::string* error) {
    out = LemSessionState{};
    std::istringstream is(data);
    std::string line;
    if (!std::getline(is, line)) {
        if (error) *error = "empty session state";
        return false;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != "voxcore-lem-state 1") {
        if (error) *error = "unsupported session state header";
        return false;
    }
    int lineNo = 1;
    while (std::getline(is, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const size_t sp = line.find(' ');
        const std::string key = sp == std::string::npos ? line : line.substr(0, sp);
        const std::string val = sp == std::string::npos ? std::string() : line.substr(sp + 1);
        if (key == "preset_id") {
            if (!unescapeStateString(val, out.presetId)) {
                if (error) *error = "bad preset_id escape at line " + std::to_string(lineNo);
                return false;
            }
        } else if (key == "text") {
            if (!unescapeStateString(val, out.text)) {
                if (error) *error = "bad text escape at line " + std::to_string(lineNo);
                return false;
            }
        } else {
            bool matched = false;
            if (!setOption(key, val, out.options, matched)) {
                if (error) *error = "bad value for " + key + " at line " + std::to_string(lineNo);
                return false;
            }
        }
    }
    return true;
}

struct LemEngine::Impl {
    UnitBank bank;
    TakeAnalysisCache cache;
    TextCompiler compiler;
    std::string audioDir;
    bool voiceLoaded = false;
};

LemEngine::LemEngine() : impl_(std::make_unique<Impl>()) {}
LemEngine::~LemEngine() = default;
LemEngine::LemEngine(LemEngine&&) noexcept = default;
LemEngine& LemEngine::operator=(LemEngine&&) noexcept = default;

bool LemEngine::loadVoice(const std::string& bankPath, const std::string& audioDir,
                          std::string* error) {
    if (!impl_->bank.load(bankPath, error)) {
        impl_->voiceLoaded = false;
        return false;
    }
    impl_->audioDir = audioDir;
    impl_->cache.clear();
    impl_->voiceLoaded = true;
    return true;
}

bool LemEngine::loadDictionary(const std::string& path) {
    return impl_->compiler.loadDictionary(path) > 0;
}

bool LemEngine::voiceLoaded() const {
    return impl_->voiceLoaded;
}

bool LemEngine::compile(const std::string& text, const std::vector<Note>& notes,
                        const LemOptions& options, LemProgram& out, std::string* error) const {
    return compileLemProgram(impl_->compiler, text, notes, options, out, error);
}

bool LemEngine::prepare(const LemProgram& program, const LemOptions& options, std::string* error) {
    if (!impl_->voiceLoaded) {
        if (error) *error = "no voice loaded";
        return false;
    }
    return prepareLem(impl_->bank, impl_->audioDir, program.target, options, impl_->cache, error);
}

bool LemEngine::render(const LemProgram& program, const LemOptions& options, std::vector<float>& out,
                       int* sampleRate, std::string* error) {
    if (!impl_->voiceLoaded) {
        if (error) *error = "no voice loaded";
        return false;
    }
    return renderLem(impl_->bank, impl_->audioDir, program.target, options, out, sampleRate, error,
                     &impl_->cache, /*requirePrepared=*/false);
}

bool LemEngine::renderPrepared(const LemProgram& program, const LemOptions& options,
                               std::vector<float>& out, int* sampleRate, std::string* error) {
    if (!impl_->voiceLoaded) {
        if (error) *error = "no voice loaded";
        return false;
    }
    return renderLem(impl_->bank, impl_->audioDir, program.target, options, out, sampleRate, error,
                     &impl_->cache, /*requirePrepared=*/true);
}

bool LemEngine::prepareTarget(const LemTarget& target, const LemOptions& options,
                              std::string* error) {
    if (!impl_->voiceLoaded) {
        if (error) *error = "no voice loaded";
        return false;
    }
    return prepareLem(impl_->bank, impl_->audioDir, target, options, impl_->cache, error);
}

bool LemEngine::prepareTargets(const std::vector<LemTarget>& targets, const LemOptions& options,
                               std::string* error, const std::function<bool()>* pause, bool* complete,
                               unsigned maxThreads) {
    if (!impl_->voiceLoaded) {
        if (error) *error = "no voice loaded";
        return false;
    }
    return prepareLemTargets(impl_->bank, impl_->audioDir, targets, options, impl_->cache, error,
                             pause, complete, maxThreads);
}

bool LemEngine::renderTarget(const LemTarget& target, const LemOptions& options,
                             std::vector<float>& out, int* sampleRate, bool requirePrepared,
                             std::string* error) {
    if (!impl_->voiceLoaded) {
        if (error) *error = "no voice loaded";
        return false;
    }
    return renderLem(impl_->bank, impl_->audioDir, target, options, out, sampleRate, error,
                     &impl_->cache, requirePrepared);
}

std::vector<ScoreSyllable> LemEngine::syllables(const std::string& text) const {
    return impl_->compiler.syllables(text);
}

TakeAnalysisCache& LemEngine::cache() { return impl_->cache; }
const TakeAnalysisCache& LemEngine::cache() const { return impl_->cache; }

}  // namespace vox
