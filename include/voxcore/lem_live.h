// Live (note-by-note) Lem singing synth used by the VST3 instrument.
//
// The offline LemProgram pipeline aligns the whole text to the whole note list.
// In a DAW the notes arrive one at a time, so the live engine:
//   - walks the text syllable by syllable (one syllable per MIDI note, extra
//     notes hold the last vowel as a melisma);
//   - renders a short body (onset + vowel) on note-on, a sustain extension for
//     long held notes and a coda tail on note-off (or the whole exact note for
//     very short notes);
//   - mixes rendered segments with a fixed look-ahead latency so note-on
//     timing, consonant anticipation and note-off codas stay on the beat after
//     the host's delay compensation.
//
// Threading: noteOn/noteOff/allNotesOff/process are for the audio thread;
// setText/setOptions may be called from the UI thread; the worker thread does
// all unit selection, WORLD analysis and synthesis.
#pragma once

#include "voxcore/compiler.h"
#include "voxcore/lem_engine.h"
#include "voxcore/lem_synth.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vox {

// Build one note of a syllable as a Lem target.
//   preRoll: local time of the vowel anchor; onset consonants are placed in
//            [preRoll - lead, preRoll]. Use consonantLeadMs for full/body and
//            0 for vowel-only continuation/tail targets.
//   prevMidi: >= 0 starts the note as a legato continuation of that pitch
//            (glide + previous-pitch onset), -1 starts a new phrase.
struct LemStreamNoteSpec {
    double duration = 0.5;
    int midi = 60;
    double velocity = 0.85;
    bool includeOnset = true;
    bool includeCoda = true;
    bool vowelOnly = false;
    int prevMidi = -1;
    double preRoll = 0.065;
    // >= 0: tail mode; vowel lasts this long (bridge from the held vowel),
    // then the coda consonants keep their natural capped durations.
    double vowelBridge = -1.0;
};

bool buildLemStreamTarget(const ScoreSyllable& syl, const LemOptions& opt,
                          const LemStreamNoteSpec& spec, LemTarget& out,
                          std::string* error = nullptr);

class LemLiveEngine {
public:
    // Look-ahead latency. The engine renders segments that far ahead of the
    // audio cursor; the host has to compensate this delay (VST3 latency).
    static constexpr double kLatencySeconds = 0.30;
    static constexpr double kBodyHoldSeconds = 0.42;
    static constexpr double kExtensionSeconds = 1.50;

    explicit LemLiveEngine(LemEngine& engine);
    ~LemLiveEngine();
    LemLiveEngine(const LemLiveEngine&) = delete;
    LemLiveEngine& operator=(const LemLiveEngine&) = delete;

    bool start(int sampleRate = 44100);
    void stop();

    // Processing mode. Realtime playback renders notes asynchronously in the
    // worker pool with a 0.30 s lookahead. Offline/bounce rendering is driven
    // synchronously from process() instead, so a host that consumes audio much
    // faster than realtime never outruns the renderer and no note is skipped.
    // setOfflineMode() may be called while stopped (setupProcessing);
    // switchToOffline() can switch a running engine without resetting its
    // transport/lyric state (fast-host fallback).
    void setOfflineMode(bool offline);
    void switchToOffline();

    // UI thread: text and parameters for subsequent notes. Both are copied
    // into the worker; the text cursor restarts at the first syllable.
    void setText(const std::string& text);
    void setOptions(const LemOptions& options);
    std::string text() const;
    LemOptions options() const;

    // Audio thread. Time is in seconds on the engine output clock (the clock
    // that process() advances); events normally sit at or after that clock.
    void noteOn(double timeSec, int midi, double velocity);
    void noteOff(double timeSec, int midi);
    void allNotesOff(double timeSec);
    // Rewind the lyric cursor to the first syllable and clear the legato
    // state. Call from the audio thread (e.g. when the transport stops or
    // seeks) after allNotesOff; the next note starts the text from the top.
    void rewind(double timeSec);
    void reset();

    // Render mono 44.1 kHz samples. Real-time safe after start().
    void process(float* out, int frames);
    double clockSeconds() const;

    // UI query: word sounding in the output at output-clock time `timeSec`.
    bool wordAt(double timeSec, int& charBegin, int& charEnd) const;
    // The word currently being sung (playhead minus latency).
    bool currentWord(int& charBegin, int& charEnd) const;
    int sampleRate() const { return 44100; }
    double latencySeconds() const { return kLatencySeconds; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vox
