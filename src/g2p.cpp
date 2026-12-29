#include "voxcore/g2p.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace vox {

namespace {

bool isVowelLetter(char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
}

bool isConsonantLetter(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) && !isVowelLetter(c);
}

} // namespace

G2P::G2P() {
    loadBuiltinFallback();
}

std::string G2P::normalizeWord(const std::string& word) {
    std::string out;
    out.reserve(word.size());
    for (unsigned char c : word) {
        if (c == 0xE2) { // UTF-8 curly apostrophe U+2019: E2 80 99
            // handled below by skipping continuation bytes; replaced when the
            // sequence is detected by the caller-level loop.
            continue;
        }
        if (c == 0x80 || c == 0x99) continue;
        if (c == '\'' || c == '`' || c == 0xB4) {
            out.push_back('\'');
        } else if (std::isalpha(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    return out;
}

bool G2P::parseCmuPhones(const std::string& rest, Pronunciation& out) {
    out.phones.clear();
    out.stress.clear();
    out.from_dictionary = true;
    out.from_rules = false;
    std::istringstream iss(rest);
    std::string tok;
    while (iss >> tok) {
        Phoneme p;
        int stress = 0;
        if (!parsePhoneme(tok, p, stress)) {
            continue;
        }
        if (p == Phoneme::SIL) continue;
        out.phones.push_back(p);
        out.stress.push_back(stress);
    }
    return !out.phones.empty();
}

size_t G2P::loadDictionary(const std::string& path) {
    std::ifstream in(path);
    if (!in) return 0;
    std::unordered_map<std::string, Pronunciation> loaded;
    loaded.reserve(140000);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        // Both the classic two-space format and the single-space pip package
        // format are accepted: head is the first whitespace token, phones follow.
        std::istringstream iss(line);
        std::string head;
        if (!(iss >> head)) continue;
        // Keep the first/base pronunciation and ignore "(2)" alternates, and
        // skip dotted abbreviations/initialisms ("u.s", "u.s.", ...): otherwise
        // "u.s" normalises to "us" and blocks the real word "us AH1 S" later in
        // the file, making the singer pronounce "us" as "yous".
        if (!head.empty() && head.back() == ')' && head.find('(') != std::string::npos) continue;
        bool plainWord = !head.empty();
        for (unsigned char c : head) {
            if (!(std::isalpha(c) || c == '\'' || c == '`')) { plainWord = false; break; }
        }
        if (!plainWord) continue;
        std::string key = normalizeWord(head);
        if (key.empty() || loaded.find(key) != loaded.end()) continue;
        std::string rest;
        std::getline(iss, rest);
        Pronunciation pron;
        if (!parseCmuPhones(rest, pron)) continue;
        loaded.emplace(std::move(key), std::move(pron));
    }
    if (loaded.empty()) return 0;
    dict_ = std::move(loaded);
    return dict_.size();
}

void G2P::loadBuiltinFallback() {
    builtin_.clear();
    struct Entry { const char* word; const char* phones; };
    // Minimal safety net when no CMUdict file is available. The real system
    // ships data/cmudict.dict; these are only the most common function words
    // and demo vocabulary.
    static const Entry kEntries[] = {
        {"a", "AH0"}, {"an", "AE1 N"}, {"and", "AE1 N D"}, {"are", "AA1 R"},
        {"as", "AE1 Z"}, {"at", "AE1 T"}, {"be", "B IY1"}, {"baby", "B EY1 B IY0"},
        {"beats", "B IY1 T S"}, {"by", "B AY1"}, {"can", "K AE1 N"},
        {"come", "K AH1 M"}, {"dance", "D AE1 N S"}, {"desire", "D IH0 Z AY1 ER0"},
        {"do", "D UW1"}, {"don't", "D OW1 N T"}, {"dream", "D R IY1 M"},
        {"every", "EH1 V ER0 IY0"}, {"fall", "F AO1 L"}, {"fantasia", "F AE0 N T EY1 ZH AH0"},
        {"feel", "F IY1 L"}, {"fire", "F AY1 ER0"}, {"flower", "F L AW1 ER0"},
        {"flowering", "F L AW1 ER0 IH0 NG"}, {"for", "F AO1 R"}, {"forever", "F ER0 EH1 V ER0"},
        {"gas", "G AE1 S"}, {"get", "G EH1 T"}, {"go", "G OW1"}, {"good", "G UH1 D"},
        {"have", "HH AE1 V"}, {"he", "HH IY1"}, {"heart", "HH AA1 R T"}, {"her", "HH ER1"},
        {"here", "HH IH1 R"}, {"higher", "HH AY1 ER0"}, {"him", "HH IH1 M"},
        {"his", "HH IH1 Z"}, {"how", "HH AW1"}, {"i", "AY1"}, {"in", "IH0 N"},
        {"into", "IH1 N T UW0"}, {"is", "IH1 Z"}, {"it", "IH1 T"}, {"just", "JH AH1 S T"},
        {"keep", "K IY1 P"}, {"know", "N OW1"}, {"let", "L EH1 T"}, {"life", "L AY1 F"},
        {"light", "L AY1 T"}, {"like", "L AY1 K"}, {"live", "L IH1 V"}, {"love", "L AH1 V"},
        {"me", "M IY1"}, {"more", "M AO1 R"}, {"my", "M AY1"}, {"night", "N AY1 T"},
        {"no", "N OW1"}, {"not", "N AA1 T"}, {"now", "N AW1"}, {"of", "AH1 V"},
        {"oh", "OW1"}, {"on", "AA1 N"}, {"one", "W AH1 N"}, {"only", "OW1 N L IY0"},
        {"or", "AO1 R"}, {"our", "AW1 ER0"}, {"out", "AW1 T"}, {"preserved", "P R AH0 Z ER1 V D"},
        {"real", "R IY1 L"}, {"running", "R AH1 N IH0 NG"}, {"say", "S EY1"},
        {"see", "S IY1"}, {"she", "SH IY1"}, {"shower", "SH AW1 ER0"}, {"sing", "S IH1 NG"},
        {"so", "S OW1"}, {"some", "S AH1 M"}, {"stop", "S T AA1 P"}, {"take", "T EY1 K"},
        {"that", "DH AE1 T"}, {"the", "DH AH0"}, {"their", "DH EH1 R"}, {"them", "DH EH1 M"},
        {"there", "DH EH1 R"}, {"they", "DH EY1"}, {"this", "DH IH1 S"}, {"through", "TH R UW1"},
        {"time", "T AY1 M"}, {"to", "T UW1"}, {"tonight", "T AH0 N AY1 T"}, {"up", "AH1 P"},
        {"us", "AH1 S"}, {"vampire", "V AE1 M P AY0 R"}, {"want", "W AA1 N T"},
        {"was", "W AA1 Z"}, {"way", "W EY1"}, {"we", "W IY1"}, {"what", "W AH1 T"},
        {"when", "W EH1 N"}, {"where", "W EH1 R"}, {"who", "HH UW1"}, {"will", "W IH1 L"},
        {"with", "W IH1 DH"}, {"would", "W UH1 D"}, {"yeah", "Y AE1"}, {"you", "Y UW1"},
        {"your", "Y AO1 R"}, {"away", "AH0 W EY1"}, {"take", "T EY1 K"},
    };
    for (const Entry& e : kEntries) {
        Pronunciation p;
        parseCmuPhones(e.phones, p);
        builtin_.emplace(e.word, std::move(p));
    }
}

Pronunciation G2P::ruleBased(const std::string& inWord) const {
    Pronunciation out;
    out.from_rules = true;
    const std::string w = normalizeWord(inWord);
    if (w.empty()) return out;

    auto emit = [&](Phoneme p) {
        out.phones.push_back(p);
        out.stress.push_back(0);
    };

    struct Rule { const char* graphemes; Phoneme p; };
    static const Rule kRules[] = {
        {"tch", Phoneme::CH}, {"dge", Phoneme::JH}, {"igh", Phoneme::AY},
        {"eigh", Phoneme::EY}, {"tion", Phoneme::SH}, {"sion", Phoneme::ZH},
        {"ough", Phoneme::AO}, {"augh", Phoneme::AO},
        {"sh", Phoneme::SH}, {"ch", Phoneme::CH}, {"th", Phoneme::TH},
        {"ph", Phoneme::F}, {"wh", Phoneme::W}, {"ck", Phoneme::K},
        {"ng", Phoneme::NG}, {"qu", Phoneme::K}, {"gh", Phoneme::SIL},
        {"kn", Phoneme::N}, {"wr", Phoneme::R},
        {"ee", Phoneme::IY}, {"ea", Phoneme::IY}, {"oo", Phoneme::UW},
        {"ou", Phoneme::AW}, {"ow", Phoneme::OW}, {"oi", Phoneme::OY},
        {"oy", Phoneme::OY}, {"ai", Phoneme::EY}, {"ay", Phoneme::EY},
        {"au", Phoneme::AO}, {"aw", Phoneme::AO}, {"oa", Phoneme::OW},
        {"oe", Phoneme::OW}, {"ie", Phoneme::IY}, {"ei", Phoneme::EY},
        {"ue", Phoneme::UW}, {"ui", Phoneme::UW}, {"ew", Phoneme::UW},
    };

    const int n = static_cast<int>(w.size());
    int i = 0;
    int vowel_count = 0;
    while (i < n) {
        char c = w[static_cast<size_t>(i)];
        if (c == '\'') {
            ++i;
            continue;
        }
        bool matched = false;
        // "tion"/"sion": emit fricative + AH + N.
        if (i + 3 < n && (w.compare(static_cast<size_t>(i), 4, "tion") == 0)) {
            emit(Phoneme::SH); emit(Phoneme::AH); emit(Phoneme::N);
            i += 4; vowel_count++; matched = true;
        } else if (i + 3 < n && (w.compare(static_cast<size_t>(i), 4, "sion") == 0)) {
            emit(Phoneme::ZH); emit(Phoneme::AH); emit(Phoneme::N);
            i += 4; vowel_count++; matched = true;
        }
        if (matched) continue;
        for (const Rule& r : kRules) {
            size_t len = std::char_traits<char>::length(r.graphemes);
            if (static_cast<size_t>(i) + len > w.size()) continue;
            if (w.compare(static_cast<size_t>(i), len, r.graphemes) != 0) continue;
            // "kn"/"wr" at word start only.
            if ((len == 2) && (w.compare(static_cast<size_t>(i), 2, "kn") == 0 ||
                               w.compare(static_cast<size_t>(i), 2, "wr") == 0) && i != 0) {
                continue;
            }
            if (r.p != Phoneme::SIL) {
                emit(r.p);
                if (r.p == Phoneme::IY || r.p == Phoneme::UW || r.p == Phoneme::AW ||
                    r.p == Phoneme::OW || r.p == Phoneme::OY || r.p == Phoneme::EY ||
                    r.p == Phoneme::AO) ++vowel_count;
            }
            i += static_cast<int>(len);
            matched = true;
            break;
        }
        if (matched) continue;

        // Silent final 'e' (make, time, love), but not after a vowel and not in
        // one-letter words.
        if (c == 'e' && i == n - 1 && n > 2 && !isVowelLetter(w[static_cast<size_t>(i - 1)])) {
            ++i;
            continue;
        }
        // Silent 'gh' already handled; silent 'h' after vowel is uncommon here.

        if (isVowelLetter(c)) {
            Phoneme p = Phoneme::AH;
            switch (c) {
                case 'a': p = Phoneme::AE; break;
                case 'e': p = Phoneme::EH; break;
                case 'i': p = Phoneme::IH; break;
                case 'o': p = Phoneme::AA; break;
                case 'u': p = Phoneme::AH; break;
                default: break;
            }
            emit(p);
            ++vowel_count;
            ++i;
            continue;
        }
        if (c == 'y') {
            if (i == 0) emit(Phoneme::Y);
            else if (i == n - 1) { emit(Phoneme::IY); ++vowel_count; }
            else { emit(Phoneme::IH); ++vowel_count; }
            ++i;
            continue;
        }
        // Doubled consonants produce one sound.
        if (isConsonantLetter(c) && i + 1 < n && w[static_cast<size_t>(i + 1)] == c &&
            c != 'c' && c != 'g') {
            ++i; // skip the first copy
        }
        char next = (i + 1 < n) ? w[static_cast<size_t>(i + 1)] : '\0';
        switch (c) {
            case 'b': emit(Phoneme::B); break;
            case 'c': emit((next == 'e' || next == 'i' || next == 'y') ? Phoneme::S : Phoneme::K); break;
            case 'd': emit(Phoneme::D); break;
            case 'f': emit(Phoneme::F); break;
            case 'g': emit((next == 'e' || next == 'i' || next == 'y') ? Phoneme::JH : Phoneme::G); break;
            case 'h': emit(Phoneme::HH); break;
            case 'j': emit(Phoneme::JH); break;
            case 'k': emit(Phoneme::K); break;
            case 'l': emit(Phoneme::L); break;
            case 'm': emit(Phoneme::M); break;
            case 'n': emit(Phoneme::N); break;
            case 'p': emit(Phoneme::P); break;
            case 'q': emit(Phoneme::K); break;
            case 'r': emit(Phoneme::R); break;
            case 's': emit(Phoneme::S); break;
            case 't': emit(Phoneme::T); break;
            case 'v': emit(Phoneme::V); break;
            case 'w': emit(Phoneme::W); break;
            case 'x': emit(Phoneme::K); emit(Phoneme::S); break;
            case 'z': emit(Phoneme::Z); break;
            default: break;
        }
        ++i;
    }

    // CMUdict-style trailing 's' on a rule-generated word is fine as /S/;
    // if the fallback produced no vowel at all, make it pronounceable.
    if (out.phones.empty()) {
        emit(Phoneme::AH);
        vowel_count = 1;
    }
    if (vowel_count == 0) {
        out.phones.insert(out.phones.begin(), Phoneme::AH);
        out.stress.insert(out.stress.begin(), 0);
        vowel_count = 1;
    }
    // Mark the first vowel as primary stress, later vowels unstressed. This is
    // only a fallback; dictionary pronunciations keep CMU stress.
    bool marked = false;
    for (size_t k = 0; k < out.phones.size(); ++k) {
        if (phoneData(out.phones[k]).vowel) {
            if (!marked) { out.stress[k] = 1; marked = true; }
            else out.stress[k] = 0;
        }
    }
    return out;
}

Pronunciation G2P::pronounce(const std::string& word) const {
    std::string key = normalizeWord(word);
    if (key.empty()) return {};
    // Singing-friendly reductions of common words whose CMUdict entry has an
    // extra syllable (e.g. "every" is EH-V-ER-IY in CMUdict = 3 notes, but
    // sung as "ev-ry" = 2 notes). Applied on top of the loaded dictionary.
    struct Override { const char* word; const char* phones; };
    static const Override kOverrides[] = {
        {"every", "EH1 V R IY0"},
        {"everyone", "EH1 V R IY0 W AH2 N"},
        {"everybody", "EH1 V R IY0 B AA2 D IY0"},
        {"everything", "EH1 V R IY0 TH IH2 NG"},
        {"everywhere", "EH1 V R IY0 W EH2 R"},
    };
    for (const Override& o : kOverrides) {
        if (key == o.word) {
            Pronunciation p;
            parseCmuPhones(o.phones, p);
            p.from_dictionary = true;
            p.from_rules = false;
            return p;
        }
    }
    auto it = dict_.find(key);
    if (it != dict_.end()) {
        Pronunciation p = it->second;
        p.from_dictionary = true;
        p.from_rules = false;
        return p;
    }
    it = builtin_.find(key);
    if (it != builtin_.end()) {
        Pronunciation p = it->second;
        p.from_dictionary = true;
        p.from_rules = false;
        return p;
    }
    // Very small suffix fallback so simple inflections of dictionary words
    // remain intelligible when cmudict is absent.
    if (key.size() > 2 && key.compare(key.size() - 2, 2, "'s") == 0) {
        auto stem = dict_.find(key.substr(0, key.size() - 2));
        if (stem == dict_.end()) stem = builtin_.find(key.substr(0, key.size() - 2));
        if (stem != dict_.end()) {
            Pronunciation p = stem->second;
            p.phones.push_back(isVoiced(p.phones.back()) ? Phoneme::Z : Phoneme::S);
            p.stress.push_back(0);
            return p;
        }
    }
    return ruleBased(key);
}

std::vector<TextToken> tokenizeText(const std::string& text) {
    std::vector<TextToken> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= text.size()) break;
        size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        size_t end = i;
        TextToken tok;
        tok.text = text.substr(start, end - start);
        tok.char_begin = start;
        tok.char_end = end;
        if (tok.text == "|" || tok.text == "/") {
            tok.explicit_break = true;
            out.push_back(std::move(tok));
            continue;
        }
        // Build lookup word from ASCII letters and apostrophes.
        std::string w;
        for (size_t k = 0; k < tok.text.size(); ++k) {
            unsigned char c = static_cast<unsigned char>(tok.text[k]);
            if (c == 0xE2 && k + 2 < tok.text.size() && static_cast<unsigned char>(tok.text[k + 1]) == 0x80 &&
                static_cast<unsigned char>(tok.text[k + 2]) == 0x99) {
                w.push_back('\'');
                k += 2;
                continue;
            }
            if (std::isalpha(c)) {
                w.push_back(static_cast<char>(std::tolower(c)));
            } else if (c == '\'' || c == '`') {
                w.push_back('\'');
            }
        }
        tok.word = w;
        char last = tok.text.empty() ? '\0' : tok.text.back();
        tok.sentence_end = (last == '.' || last == '!' || last == '?' || last == ';' || last == ':');
        tok.clause_break = (last == ',' || last == '-'); // ASCII clause break; UTF-8 dashes are handled as word separators
        if (tok.word.empty() && !tok.text.empty()) {
            // Punctuation-only token: attach as a break, not a word.
            if (tok.sentence_end || tok.clause_break) {
                tok.explicit_break = true;
                out.push_back(std::move(tok));
            }
            continue;
        }
        out.push_back(std::move(tok));
    }
    return out;
}

} // namespace vox
