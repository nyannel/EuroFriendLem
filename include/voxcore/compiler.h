// Text + MIDI -> deterministic singing timeline.
#pragma once

#include "voxcore/g2p.h"
#include "voxcore/types.h"

#include <string>
#include <vector>

namespace vox {

struct ScoreSyllable;

class TextCompiler {
public:
    TextCompiler() = default;
    explicit TextCompiler(const G2P* sharedG2P) : externalG2P_(sharedG2P) {}

    // Optional CMUdict path. If it has already been loaded through g2p(), this
    // is a no-op returning the current dictionary size.
    size_t loadDictionary(const std::string& path);

    CompiledPhrase compile(const std::string& text,
                           const std::vector<Note>& notes,
                           const CompileOptions& options = {}) const;

    // Flat list of syllables with word/character spans, in text order.
    std::vector<ScoreSyllable> syllables(const std::string& text) const;

    const G2P& g2p() const { return externalG2P_ ? *externalG2P_ : ownedG2P_; }
    G2P& g2p() { return externalG2P_ ? *const_cast<G2P*>(externalG2P_) : ownedG2P_; }

private:
    G2P ownedG2P_;
    const G2P* externalG2P_ = nullptr;
};

// One syllable of the score text, without any note timing. Used by the live
// (note-by-note) VST path, where notes arrive one at a time and the full
// text-to-note alignment is not known in advance.
struct ScoreSyllable {
    int index = 0;             // flat syllable index in the text
    int word = -1;             // sequential word index of singable words
    std::string wordText;      // original spelling (for highlight / accent hash)
    size_t char_begin = 0;     // byte offsets into the original text
    size_t char_end = 0;
    std::vector<Phoneme> phones;
    std::vector<int> stress;
    int vowel_pos = -1;
    bool stressed = false;
    bool wordStart = true;     // first syllable of its word
    bool sentence_end = false;
    bool clause_break = false;
    bool explicit_break = false;
};

// Exposed for tests and for callers that want to inspect the syllable split.
struct SyllableBuild {
    std::string text;
    std::vector<Phoneme> phones;
    std::vector<int> stress;
    std::string phonemes;
    bool stressed = false;
    int vowel_pos = -1;
    // The word-level flags are copied here for phrase segmentation.
    bool sentence_end = false;
    bool clause_break = false;
    bool explicit_break = false;
};

std::vector<SyllableBuild> syllabifyWord(const std::vector<Phoneme>& phones,
                                         const std::vector<int>& stress,
                                         const std::string& text);

} // namespace vox
