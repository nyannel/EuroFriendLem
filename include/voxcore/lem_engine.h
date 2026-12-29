// High-level instrument core for the Lem unit-selection singing synth.
//
// This is the facade a VST3 wrapper (or a CLI/test harness) is meant to use:
//   loadVoice() + loadDictionary()
//   compile(text, midiNotes, options)  -> LemProgram (timeline + word spans)
//   prepare(program, options)          -> warms the WORLD analysis cache
//   render(program, options)           -> dry mono float audio
//   renderPrepared(program, options)   -> same, but never analyzes/I/O on miss
//
// The core does not ship built-in musical presets: a preset bank is plugin /
// data-layer content that fills LemOptions. Session state only carries the
// selected preset id, all LemOptions and the text; the VST state chunk can
// store serializeLemSessionState(). Text and synthesis parameters are separate
// fields, so switching a preset never touches the text.
#pragma once

#include "voxcore/compiler.h"
#include "voxcore/lem_synth.h"
#include "voxcore/take_cache.h"
#include "voxcore/unitbank.h"

#include <memory>
#include <string>
#include <vector>

namespace vox {

// A compiled text+MIDI program ready for prepare/render.
struct LemProgram {
    LemTarget target;       // raw target timeline (pronunciation overrides applied at render)
    std::string text;       // original score text (for word highlight / state)
    double duration = 0.0;  // last phone/note end in seconds
};

// Convert a compiled phrase (vowel-anchored C++ compiler timeline) into a Lem
// target: lowercase phone labels, note/word/syllable indices, word char spans.
bool compileLemTarget(const CompiledPhrase& phrase, LemTarget& out, std::string* error = nullptr);

// Compile text + MIDI notes through TextCompiler using the timing options from
// LemOptions (vowelAnchoredTiming, consonantLeadMs, hitOffsetMs).
bool compileLemProgram(TextCompiler& compiler, const std::string& text,
                       const std::vector<Note>& notes, const LemOptions& options,
                       LemProgram& out, std::string* error = nullptr);

// Whole-phrase shift for pre-dumped targets (same semantics as
// CompileOptions.hit_offset_ms): negative offsets clamp at t=0.
void shiftLemTarget(LemTarget& target, double offsetMs);

// TalkIt-style word highlight: index into target.words active at `time` (s),
// or -1 between words / before the first word.
int lemWordAtTime(const LemTarget& target, double time);

// Versioned session state: what the VST state chunk has to persist.
// `presetId` is an opaque application-level identifier; the core neither
// defines nor overwrites presets.
struct LemSessionState {
    int version = 1;
    std::string presetId;
    std::string text;
    LemOptions options;
};
std::string serializeLemSessionState(const LemSessionState& state);
bool deserializeLemSessionState(const std::string& data, LemSessionState& out,
                                std::string* error = nullptr);

class LemEngine {
public:
    LemEngine();
    ~LemEngine();
    LemEngine(LemEngine&&) noexcept;
    LemEngine& operator=(LemEngine&&) noexcept;
    LemEngine(const LemEngine&) = delete;
    LemEngine& operator=(const LemEngine&) = delete;

    // Voice pack: binary VXB1 bank + directory with its source take WAVs.
    bool loadVoice(const std::string& bankPath, const std::string& audioDir,
                   std::string* error = nullptr);
    bool loadDictionary(const std::string& path);
    bool voiceLoaded() const;

    // Compile text + MIDI notes. Uses the timing fields of `options`.
    bool compile(const std::string& text, const std::vector<Note>& notes,
                 const LemOptions& options, LemProgram& out, std::string* error = nullptr) const;

    // Off-audio-thread preparation: accent transform + Viterbi + warm all takes.
    bool prepare(const LemProgram& program, const LemOptions& options,
                 std::string* error = nullptr);

    // Convenience render: uses the cache, analyzes missing takes if needed.
    bool render(const LemProgram& program, const LemOptions& options, std::vector<float>& out,
                int* sampleRate = nullptr, std::string* error = nullptr);

    // Real-time-safe render after prepare(): fails instead of reading WAVs or
    // running WORLD analysis if a selected take is not in the cache.
    bool renderPrepared(const LemProgram& program, const LemOptions& options,
                        std::vector<float>& out, int* sampleRate = nullptr,
                        std::string* error = nullptr);

    // Target-level entry points used by the live (note-by-note) engine.
    bool prepareTarget(const LemTarget& target, const LemOptions& options,
                       std::string* error = nullptr);
    // Batch preparation: warms all takes needed by any of the targets in one
    // parallel pass (live prewarm across the current text and pitch anchors).
    bool prepareTargets(const std::vector<LemTarget>& targets, const LemOptions& options,
                        std::string* error = nullptr,
                        const std::function<bool()>* pause = nullptr, bool* complete = nullptr,
                        unsigned maxThreads = 8);
    bool renderTarget(const LemTarget& target, const LemOptions& options,
                      std::vector<float>& out, int* sampleRate = nullptr,
                      bool requirePrepared = false, std::string* error = nullptr);

    // Flat syllable list of the score text (for the live VST path).
    std::vector<ScoreSyllable> syllables(const std::string& text) const;

    TakeAnalysisCache& cache();
    const TakeAnalysisCache& cache() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vox
