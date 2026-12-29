// Reference-rails Lem unit-selection singing synth.
#pragma once

#include "voxcore/unitbank.h"

#include <array>
#include <atomic>
#include <functional>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vox {

class TakeAnalysisCache;

struct LemNote {
    double start = 0.0, end = 0.0;
    int midi = 60;
    double vowel = 0.0;     // vowel onset (s) from the compiler, informational
    double velocity = 0.85;
};

struct LemPhone {
    double start = 0.0, end = 0.0;
    std::string label;      // lower-case ARPAbet or Japanese label
    int note = 0, word = 0, syllable = 0;
};

struct LemWord {
    int index = 0;
    double start = 0.0, end = 0.0;
    std::string text;
    int char_begin = 0;     // byte offsets into the original score text (VST highlight)
    int char_end = 0;
};

struct LemTarget {
    std::vector<LemNote> notes;
    std::vector<LemPhone> phones;
    std::vector<LemWord> words;
    // True when the first phone begins a word. A live target is one syllable,
    // so this tells the selector whether the phrase-initial clean-onset rule
    // applies (only word-initial syllables; "ken" inside "broken" is not a
    // phrase onset and should stay a whole k+ah+n unit).
    bool wordStart = true;
};

// Target timeline as dumped by dump_target (NOTE / PHONE / WORD lines).
bool parseLemTarget(const std::string& path, LemTarget& out, std::string* error = nullptr);
bool parseLemTargetText(const std::string& text, LemTarget& out);

// "tonight" is sung /t uw n ayt/ instead of reduced /t ah n ayt/.
void applyLemPronOverrides(LemTarget& t);

// 0 = native English, 1 = Japanese-accented English, in-between = deterministic
// word-level mix (same hash as the Python prototype).
void accentTransform(const LemTarget& in, double accent, LemTarget& out);

// Reference register rails: shift the phrase so the duration-weighted mean note
// lands on ~366 Hz (midi 65.8, median of the 7 reference tracks).
int defaultTranspose(const std::vector<LemNote>& notes, double refMidi = 65.8);

bool lemPhoneIsVowel(const std::string& s);
bool lemPhoneIsVoiced(int lang, const std::string& s);

struct LemSelection {
    int i = 0, j = 0;
    uint32_t unit = 0;
    int lang = 0;
    std::array<std::pair<double, double>, 8> spans{};  // source phone spans (s)
};

struct LemOptions {
    double accent = 0.0;
    // Register: auto centres the phrase on the reference median (~365 Hz);
    // manual transpose uses `transpose` semitones as-is.
    bool autoTranspose = true;
    int transpose = 0;
    int maxLen = 8;
    int topK = 25;
    int prune = 80;
    double refWeight = 0.08;
    double refMidi = 65.8;
    bool perf = true;
    bool eq = true;
    bool protectConsonants = false;
    double xfadeFrames = 2.0;
    double hfRatio = 0.18;        // cap on >4 kHz share of each envelope frame (de-esser)
    // Timing feel (used when the target is compiled from text+MIDI; for a
    // pre-dumped target file hitOffsetMs can also be applied as a whole-phrase
    // shift before rendering, while consonantLeadMs needs a recompile).
    double hitOffsetMs = 0.0;     // whole phrase: + later / - earlier
    double consonantLeadMs = 65.0;
    bool vowelAnchoredTiming = true;
    // F0 / performance layer.
    double glideMs = 40.0;        // note-to-note glide inside a legato run
    double vibratoRateHz = 5.0;
    double vibratoDepthCents = 30.0;
    double vibratoDelayS = 0.18;
    double vibratoRampS = 0.12;
    double vibratoFadeS = 0.04;
    double vibratoMinNoteS = 0.45; // vibrato only on notes longer than this
    double microCents = 3.0;      // scale of the slow micro-intonation (3 + 1.5 c)
    double dynamics = 1.0;        // 0 = flat, 1 = velocity accents + phrase arc
    // Live-only startup optimisation: add this cost to units whose WORLD take
    // is not yet in the analysis cache, so a cold 0.4 s analysis can be avoided
    // by reusing a prepared unit from a nearby register. Keep it small (live
    // uses 2.0 = about two semitones): WORLD repitches F0 exactly, but a unit
    // from a distant register keeps its source formants and sounds robotic.
    // 0 disables the preference (offline rendering stays deterministic).
    double cachedTakeBonus = 0.0;
};

// Note-grid F0 for a Lem target. Exposed for tests and analysis; renderLem
// calls it with the same options. Uses opt.perf and the vibrato / glide /
// micro-intonation fields.
std::vector<double> buildLemF0(const LemTarget& t, int transpose, int voicedLang, int nFrames,
                               const LemOptions& opt);

// bankSel: 0 = EN, 1 = JA, 2 = both (word-level accent mix).
bool selectLemUnits(const UnitBank& bank, const LemTarget& target, int transpose,
                    const LemOptions& opt, int bankSel, std::vector<LemSelection>& path,
                    std::string* error = nullptr, const TakeAnalysisCache* cache = nullptr);

// Full pipeline: accent transform -> transpose -> Viterbi selection -> WORLD
// envelope concatenation -> performance layer -> dry reference EQ -> RMS level.
// If cache is null, a temporary cache is used. requirePrepared=true makes
// renderLem fail instead of analyzing missing takes (audio-thread safety after
// prepareLem warmed the cache).
bool renderLem(const UnitBank& bank, const std::string& audioDir, const LemTarget& target,
               const LemOptions& opt, std::vector<float>& out, int* outSampleRate = nullptr,
               std::string* error = nullptr, TakeAnalysisCache* cache = nullptr,
               bool requirePrepared = false);

// Prepare the takes selected for `target`: runs accent transform, transpose,
// Viterbi selection and warms the WORLD-analysis cache. Call off the audio
// thread; a following renderLem(..., &cache, true) then performs no I/O or
// WORLD analysis.
bool prepareLem(const UnitBank& bank, const std::string& audioDir, const LemTarget& target,
                const LemOptions& opt, TakeAnalysisCache& cache, std::string* error = nullptr);

// Batch variant: selects units for all targets and warms the union of their
// takes in one parallel pass. Used by the live prewarm to cover the current
// text across several pitches without spawning a separate pool per syllable.
bool prepareLemTargets(const UnitBank& bank, const std::string& audioDir,
                       const std::vector<LemTarget>& targets, const LemOptions& opt,
                       TakeAnalysisCache& cache, std::string* error = nullptr,
                       const std::function<bool()>* pause = nullptr, bool* complete = nullptr,
                       unsigned maxThreads = 8);

// Exposed helpers (used by tests and tools).
double lemTargetCost(const UnitBank& bank, int lang, const UnitRec& u, const LemTarget& t,
                     int i, int j, const std::vector<int>& targetMidi,
                     const std::array<std::pair<double, double>, 8>& spans, const LemOptions& opt);
double lemConcatCost(const UnitBank& bank, int langA, const UnitRec& a, int langB, const UnitRec& b);
void lemApplyRefEQ(std::vector<double>& y, int sr);

// WAV I/O (PCM16 / float32, mono or stereo downmix) for the unit audio takes.
bool readWavMono(const std::string& path, std::vector<double>& out, int* sampleRate);
bool writeWavFloat32(const std::string& path, const std::vector<float>& data, int sampleRate);

}  // namespace vox
