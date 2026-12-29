// VoxCore — singing voice synthesis core.
// Score, timeline and public parameter types.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vox {

// MIDI note in the usual sense: 69 = A4 = 440 Hz.
struct Note {
    double start = 0.0;      // seconds from start of score
    double duration = 0.5;   // seconds
    int midi = 60;           // 60 = middle C
    float velocity = 0.85f;  // 0..1
    bool tie = false;        // tie/slur from previous note (melisma continuation)
};

struct Score {
    std::string text;
    std::vector<Note> notes;
};

// A note after lyric alignment. Repeated notes made by auto-splitting carry
// repeated == true and are rendered with a re-articulation instead of a tie.
struct PerformanceNote {
    double start = 0.0;
    double end = 0.0;
    int midi = 60;
    float velocity = 0.85f;
    int source_note = -1;      // index in Score::notes (after sorting)
    int syllable = -1;         // index into CompiledPhrase::syllables
    bool repeated = false;     // created by auto-splitting a longer note
    bool melisma = false;      // extra note sung on the previous syllable
    double vowel_onset = 0.0;  // absolute time of first vowel in this note
};

// One phoneme occurrence on the absolute timeline.
struct PhoneEvent {
    int phoneme = 0;           // vox::Phoneme as int
    double start = 0.0;
    double end = 0.0;
    int syllable = -1;
    int word = -1;
    int note = -1;             // index into CompiledPhrase::notes
    bool stressed = false;
    bool melisma_hold = false; // held vowel without onset/coda
};

struct SyllableTiming {
    int index = 0;
    int word = -1;
    std::string text;          // orthographic word (for UI highlighting)
    std::string phonemes;      // space-separated ARPAbet, with stress digits when present
    std::vector<int> phones;   // indices into CompiledPhrase::phones
    std::vector<int> notes;    // indices into CompiledPhrase::notes
    double start = 0.0;
    double end = 0.0;
    bool assigned = false;
};

struct WordTiming {
    int index = 0;
    std::string text;
    std::vector<int> syllables;
    size_t char_begin = 0;     // byte offsets into CompiledPhrase::text
    size_t char_end = 0;
    double start = 0.0;
    double end = 0.0;
};

struct PhraseSpan {
    int index = 0;
    int first_note = -1;
    int last_note = -1;
    int first_syllable = -1;
    int last_syllable = -1;
    double start = 0.0;
    double end = 0.0;
    bool ends_sentence = false;
};

struct CompileOptions {
    bool auto_split = true;          // split long notes when there are more syllables than notes
    double phrase_gap_s = 0.35;      // a rest at least this long starts a new phrase
    double consonant_timing = 1.0;   // scales nominal consonant durations (0.5..1.5)
    double min_vowel_s = 0.05;       // never compress a vowel below this if at all possible
    bool allow_extra_notes_as_melisma = true;
    // Vowel-anchored timing (Lem unit-selection branch). The vowel of every
    // note starts on the note's beat; onset consonants are anticipated before
    // the beat (into the previous note's tail or the preceding rest, at most
    // consonant_lead_ms), coda consonants are capped by class so the vowel
    // holds the note. Off by default: the v0.3 legacy timeline is unchanged.
    bool vowel_anchored_timing = false;
    double consonant_lead_ms = 65.0;
    // Whole-phrase timing offset for the "Vocal Hit" control: shifts every
    // note, phone and span together relative to the beat grid. Positive =
    // later/laid back, negative = earlier/pushed. 0 = on the grid. A negative
    // offset is clamped so the phrase never starts before t=0 (the host
    // supplies pre-roll when the phrase itself starts after 0). In a
    // tempo-synced VST, convert beats to ms as hit_beats * 60000 / bpm.
    // Independent of consonant_lead_ms, which only moves onset consonants
    // relative to their vowel.
    double hit_offset_ms = 0.0;
};

struct CompiledPhrase {
    std::string text;
    std::vector<PerformanceNote> notes;
    std::vector<PhoneEvent> phones;
    std::vector<SyllableTiming> syllables;
    std::vector<WordTiming> words;
    std::vector<PhraseSpan> phrases;
    std::vector<std::string> warnings;
    int original_note_count = 0;
    double duration = 0.0;           // end of the last note / phone
    int unassigned_syllables = 0;
    bool empty() const { return notes.empty() || phones.empty(); }
};

} // namespace vox
