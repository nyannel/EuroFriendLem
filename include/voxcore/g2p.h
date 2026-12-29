// English grapheme-to-phoneme front end: CMUdict lookup plus a rule fallback.
#pragma once

#include "voxcore/phonemes.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

struct Pronunciation {
    std::vector<Phoneme> phones;
    std::vector<int> stress; // 0 = unstressed, 1 = primary, 2 = secondary
    bool from_dictionary = false;
    bool from_rules = false;
};

class G2P {
public:
    G2P();

    // Loads the CMUdict text format ("WORD  P HH OW1 N"). Returns number of
    // headwords loaded, or 0 on failure. Can be called more than once.
    size_t loadDictionary(const std::string& path);

    // Built-in tiny lexicon, always available as a last resort.
    void loadBuiltinFallback();

    // Looks up a normalized word; falls back to rules if missing.
    Pronunciation pronounce(const std::string& word) const;

    bool hasDictionary() const { return !dict_.empty(); }
    size_t dictionarySize() const { return dict_.size(); }

    // Exposed for tests.
    Pronunciation ruleBased(const std::string& word) const;

private:
    std::unordered_map<std::string, Pronunciation> dict_;
    std::unordered_map<std::string, Pronunciation> builtin_;

    static std::string normalizeWord(const std::string& word);
    static bool parseCmuPhones(const std::string& rest, Pronunciation& out);
};

// Split a whitespace-delimited text into word tokens, keeping byte offsets.
struct TextToken {
    std::string text;        // original token including trailing punctuation
    std::string word;        // letters/apostrophes only, for G2P
    size_t char_begin = 0;
    size_t char_end = 0;
    bool sentence_end = false; // token ends with . ! ? ; :
    bool clause_break = false; // token ends with , or similar
    bool explicit_break = false; // token is "|" or "/"
};

std::vector<TextToken> tokenizeText(const std::string& text);

} // namespace vox
