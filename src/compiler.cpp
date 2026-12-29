#include "voxcore/compiler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <sstream>

namespace vox {

namespace {

std::string joinPhones(const std::vector<Phoneme>& phones, const std::vector<int>& stress, int begin, int end) {
    std::ostringstream oss;
    for (int i = begin; i < end; ++i) {
        if (i > begin) oss << ' ';
        oss << phoneData(phones[static_cast<size_t>(i)]).name;
        if (phoneData(phones[static_cast<size_t>(i)]).vowel) oss << stress[static_cast<size_t>(i)];
    }
    return oss.str();
}

bool validOnset(const std::vector<Phoneme>& c) {
    if (c.empty()) return true;
    if (c.size() == 1) return c[0] != Phoneme::NG;
    if (c.size() > 3) return false;
    std::string s;
    for (Phoneme p : c) s += phoneData(p).name;
    static const std::set<std::string> kOnsets = {
        "PL", "PR", "BL", "BR", "TR", "DR", "KL", "KR", "GL", "GR", "FL", "FR",
        "THR", "SL", "SM", "SN", "SW", "SP", "ST", "SK", "SF", "SH", "SHR",
        "SPL", "SPR", "STR", "SKR", "SKW", "TW", "DW", "KW", "KWR", "THW"
    };
    return kOnsets.count(s) != 0;
}


// ---------------------------------------------------------------------------
// Vowel-anchored phone timing (Lem unit-selection branch)
// ---------------------------------------------------------------------------
double onsetClassCap(PhoneClass cls) {
    switch (cls) {
        case PhoneClass::Stop: return 0.045;
        case PhoneClass::Affricate: return 0.060;
        case PhoneClass::Fricative: return 0.065;
        case PhoneClass::Nasal: return 0.040;
        case PhoneClass::Liquid:
        case PhoneClass::Glide: return 0.055;
        default: return 0.030;
    }
}

double codaClassCap(PhoneClass cls, const char* name) {
    switch (cls) {
        case PhoneClass::Stop: return 0.045;
        case PhoneClass::Affricate: return 0.055;
        case PhoneClass::Fricative: return 0.045;
        case PhoneClass::Nasal: return 0.045;
        case PhoneClass::Liquid:
            // Coda /l/ can ring ("feel", "all"); coda /r/ is short and leaves
            // room for the next onset /r/ or the vowel before it.
            return (name && name[0] == 'L' && name[1] == 0) ? 0.080 : 0.045;
        case PhoneClass::Glide: return 0.060;
        default: return 0.025;
    }
}

double vowelFloorFor(double window, bool diphthong) {
    double f = window * (diphthong ? 0.50 : 0.45);
    if (f < 0.015) f = 0.015;
    const double hi = diphthong ? 0.070 : 0.060;
    if (f > hi) f = hi;
    return f;
}

// Post-pass over the legacy allocation. Runs of contiguous notes are rebuilt
// sequentially: vowel_k sits on note_k.start (only the very first note of a
// run that starts at t=0 keeps its onset inside the note), onset consonants of
// note k+1 and coda consonants of note k share the pre-beat window before
// note k+1, so the vowel is never delayed on interior notes and the phones
// stay sequential without overlaps.
void applyVowelAnchoredTiming(CompiledPhrase& out, const CompileOptions& options) {
    const int N = static_cast<int>(out.notes.size());
    const int P = static_cast<int>(out.phones.size());
    if (N == 0 || P == 0) return;
    const double ctiming = std::max(0.1, options.consonant_timing);
    const double leadCap = std::max(0.0, options.consonant_lead_ms) / 1000.0;
    const double kRestKeep = 0.020;
    const double kLegatoEps = 0.020;

    std::vector<std::vector<int>> notePhones(static_cast<size_t>(N));
    for (int i = 0; i < P; ++i) {
        const int ni = out.phones[static_cast<size_t>(i)].note;
        if (ni >= 0 && ni < N) notePhones[static_cast<size_t>(ni)].push_back(i);
    }

    int runFirst = 0;
    while (runFirst < N) {
        int runLast = runFirst;
        while (runLast + 1 < N) {
            const PerformanceNote& a = out.notes[static_cast<size_t>(runLast)];
            const PerformanceNote& b = out.notes[static_cast<size_t>(runLast + 1)];
            if (b.start - a.end > kLegatoEps) break;
            ++runLast;
        }
        const int R = runLast - runFirst + 1;
        bool ok = true;
        std::vector<int> vi(static_cast<size_t>(R), -1);
        for (int r = 0; r < R && ok; ++r) {
            const int k = runFirst + r;
            const auto& ph = notePhones[static_cast<size_t>(k)];
            const PerformanceNote& n = out.notes[static_cast<size_t>(k)];
            if (ph.empty() || n.end - n.start <= 1e-9) {
                ok = false;
                break;
            }
            if (r > 0) {
                const PerformanceNote& prev = out.notes[static_cast<size_t>(k - 1)];
                if (n.start - prev.start <= 1e-9) { ok = false; break; }
            }
            int found = -1, count = 0;
            for (size_t j = 0; j < ph.size(); ++j) {
                const PhoneData& d = phoneData(static_cast<Phoneme>(out.phones[static_cast<size_t>(ph[j])].phoneme));
                if (d.vowel) { found = static_cast<int>(j); ++count; }
            }
            if (count != 1) { ok = false; break; }
            vi[static_cast<size_t>(r)] = found;
        }
        if (ok) {
            std::vector<double> anchor(static_cast<size_t>(R), 0.0);
            std::vector<std::vector<double>> onset(static_cast<size_t>(R)), coda(static_cast<size_t>(R));
            for (int r = 0; r < R; ++r) {
                const int k = runFirst + r;
                const auto& ph = notePhones[static_cast<size_t>(k)];
                const int v = vi[static_cast<size_t>(r)];
                double sum = 0.0;
                std::vector<double> prefs;
                for (int j = 0; j < v; ++j) {
                    const PhoneData& d = phoneData(static_cast<Phoneme>(out.phones[static_cast<size_t>(ph[static_cast<size_t>(j)])].phoneme));
                    const double pref = std::min(static_cast<double>(d.nominal_dur) * ctiming, onsetClassCap(d.cls));
                    prefs.push_back(pref);
                    sum += pref;
                }
                if (sum > leadCap && sum > 1e-12) {
                    const double s = leadCap / sum;
                    for (double& x : prefs) x *= s;
                    sum = leadCap;
                }
                if (r == 0 && k == 0) {
                    // The very first note of a score has no pre-roll: its
                    // onset sits inside the note, so keep it from eating the
                    // vowel on short notes (e.g. a 16th at 180 BPM).
                    const double Dfirst = out.notes[static_cast<size_t>(k)].end -
                                          out.notes[static_cast<size_t>(k)].start;
                    const double cap = 0.35 * Dfirst;
                    if (sum > cap && sum > 1e-12) {
                        const double s = std::max(0.0, cap) / sum;
                        for (double& x : prefs) x *= s;
                        sum = std::max(0.0, cap);
                    }
                }
                onset[static_cast<size_t>(r)] = prefs;
                std::vector<double> cprefs;
                for (size_t j = static_cast<size_t>(v) + 1; j < ph.size(); ++j) {
                    const PhoneData& d = phoneData(static_cast<Phoneme>(out.phones[static_cast<size_t>(ph[j])].phoneme));
                    cprefs.push_back(std::min(static_cast<double>(d.nominal_dur) * ctiming, codaClassCap(d.cls, d.name)));
                }
                coda[static_cast<size_t>(r)] = cprefs;
                if (r == 0) {
                    const PerformanceNote& n = out.notes[static_cast<size_t>(k)];
                    const double D = n.end - n.start;
                    const PhoneData& vd = phoneData(static_cast<Phoneme>(out.phones[static_cast<size_t>(ph[static_cast<size_t>(v)])].phoneme));
                    const double vmin0 = std::min(0.45 * D, vowelFloorFor(D, vd.diphthong));
                    double prevEnd = 0.0;
                    if (k > 0) prevEnd = out.notes[static_cast<size_t>(k - 1)].end;
                    const double gap = std::max(0.0, n.start - prevEnd);
                    const double keep = (k > 0) ? std::min(kRestKeep, 0.25 * gap) : 0.0;
                    const double earliest = (k > 0) ? (prevEnd + keep) : 0.0;
                    double A = std::max(n.start, earliest + sum);
                    const double maxA = std::max(n.start, n.end - vmin0);
                    if (A > maxA) {
                        A = maxA;
                        const double room = std::max(0.0, A - earliest);
                        if (sum > room && sum > 1e-12) {
                            const double s = room / sum;
                            for (double& x : onset[static_cast<size_t>(0)]) x *= s;
                            sum = room;
                        }
                    }
                    anchor[0] = A;
                } else {
                    anchor[static_cast<size_t>(r)] = out.notes[static_cast<size_t>(k)].start;
                }
            }
            // Adjacent-note boundaries: coda_k + onset_{k+1} share the window
            // [anchor_k, anchor_{k+1}] with the vowel of note k, scaled to fit
            // while keeping the vowel at least its floor.
            for (int r = 0; r + 1 < R; ++r) {
                const int k = runFirst + r;
                const double W = anchor[static_cast<size_t>(r + 1)] - anchor[static_cast<size_t>(r)];
                if (W <= 1e-9) continue;
                auto& cprefs = coda[static_cast<size_t>(r)];
                auto& oprefs = onset[static_cast<size_t>(r + 1)];
                double csum = 0.0, osum = 0.0;
                for (double x : cprefs) csum += x;
                for (double x : oprefs) osum += x;
                const double pref = csum + osum;
                if (pref <= 1e-12) continue;
                const int vphone = notePhones[static_cast<size_t>(k)][static_cast<size_t>(vi[static_cast<size_t>(r)])];
                const PhoneData& vd = phoneData(static_cast<Phoneme>(out.phones[static_cast<size_t>(vphone)].phoneme));
                // The first note of a run may have its vowel anchor after an
                // in-note onset; its vowel floor is relative to the whole note,
                // not to the shortened remainder of the window.
                const double Dk = out.notes[static_cast<size_t>(k)].end -
                                  out.notes[static_cast<size_t>(k)].start;
                const double vwin = (r == 0) ? Dk : W;
                const double vmin = std::min(0.45 * vwin, vowelFloorFor(vwin, vd.diphthong));
                const double budget = std::max(0.0, W - vmin);
                const double total = std::min(pref, budget);
                const double s = total / pref;
                for (double& x : cprefs) x *= s;
                for (double& x : oprefs) x *= s;
            }
            // Last note of the run: coda ends at the note end, capped so the
            // vowel holds the note (no 80-130 ms final stops eating the tail).
            {
                const int r = R - 1;
                const int k = runFirst + r;
                const int vphone = notePhones[static_cast<size_t>(k)][static_cast<size_t>(vi[static_cast<size_t>(r)])];
                const PhoneData& vd = phoneData(static_cast<Phoneme>(out.phones[static_cast<size_t>(vphone)].phoneme));
                const double available = out.notes[static_cast<size_t>(k)].end - anchor[static_cast<size_t>(r)];
                auto& cprefs = coda[static_cast<size_t>(r)];
                double csum = 0.0;
                for (double x : cprefs) csum += x;
                if (csum > 1e-12 && available > 1e-9) {
                    const double Dk = out.notes[static_cast<size_t>(k)].end -
                                      out.notes[static_cast<size_t>(k)].start;
                    const double vwin = (r == 0) ? Dk : available;
                    const double vmin = std::min(0.45 * vwin, vowelFloorFor(vwin, vd.diphthong));
                    const double budget = std::max(0.0, available - vmin);
                    if (csum > budget) {
                        const double s = budget / csum;
                        for (double& x : cprefs) x *= s;
                    }
                }
            }
            // Write the new absolute times.
            for (int r = 0; r < R; ++r) {
                const int k = runFirst + r;
                const auto& ph = notePhones[static_cast<size_t>(k)];
                const int v = vi[static_cast<size_t>(r)];
                double onsetSum = 0.0;
                for (double x : onset[static_cast<size_t>(r)]) onsetSum += x;
                double t = anchor[static_cast<size_t>(r)] - onsetSum;
                for (int j = 0; j < v; ++j) {
                    PhoneEvent& ev = out.phones[static_cast<size_t>(ph[static_cast<size_t>(j)])];
                    ev.start = t;
                    ev.end = t + onset[static_cast<size_t>(r)][static_cast<size_t>(j)];
                    t = ev.end;
                }
                double codaSum = 0.0;
                for (double x : coda[static_cast<size_t>(r)]) codaSum += x;
                double nextOnset = 0.0;
                double span = out.notes[static_cast<size_t>(k)].end - anchor[static_cast<size_t>(r)];
                if (r + 1 < R && anchor[static_cast<size_t>(r + 1)] - anchor[static_cast<size_t>(r)] > 1e-9) {
                    span = anchor[static_cast<size_t>(r + 1)] - anchor[static_cast<size_t>(r)];
                    for (double x : onset[static_cast<size_t>(r + 1)]) nextOnset += x;
                }
                double vowelEnd = anchor[static_cast<size_t>(r)] + span - nextOnset - codaSum;
                if (!(vowelEnd > anchor[static_cast<size_t>(r)])) vowelEnd = anchor[static_cast<size_t>(r)] + 1e-4;
                PhoneEvent& vev = out.phones[static_cast<size_t>(ph[static_cast<size_t>(v)])];
                vev.start = anchor[static_cast<size_t>(r)];
                vev.end = vowelEnd;
                out.notes[static_cast<size_t>(k)].vowel_onset = anchor[static_cast<size_t>(r)];
                t = vowelEnd;
                for (size_t j = 0; j < coda[static_cast<size_t>(r)].size(); ++j) {
                    PhoneEvent& ev = out.phones[static_cast<size_t>(ph[static_cast<size_t>(v) + 1 + j])];
                    ev.start = t;
                    ev.end = t + coda[static_cast<size_t>(r)][j];
                    t = ev.end;
                }
            }
        }
        runFirst = runLast + 1;
    }
}

// Whole-phrase "Vocal Hit" shift: moves every event together so the internal
// timing (and consonant lead) is unchanged. Negative offsets stop at t=0.
void applyPhraseTimeShift(CompiledPhrase& out, double shiftSeconds) {
    if (std::abs(shiftSeconds) < 1e-12) return;
    double minStart = std::numeric_limits<double>::infinity();
    for (const auto& n : out.notes) minStart = std::min(minStart, n.start);
    for (const auto& p : out.phones) minStart = std::min(minStart, p.start);
    double shift = shiftSeconds;
    if (shift < 0.0 && std::isfinite(minStart)) shift = std::max(shift, -std::max(0.0, minStart));
    if (std::abs(shift) < 1e-12) return;
    auto move = [shift](double& t) { t += shift; };
    for (auto& n : out.notes) {
        move(n.start);
        move(n.end);
        move(n.vowel_onset);
    }
    for (auto& p : out.phones) {
        move(p.start);
        move(p.end);
    }
    for (auto& st : out.syllables)
        if (st.assigned) {
            move(st.start);
            move(st.end);
        }
    for (auto& wt : out.words)
        if (wt.end > wt.start) {  // unassigned words keep their 0/0 placeholder
            move(wt.start);
            move(wt.end);
        }
    for (auto& ps : out.phrases) {
        move(ps.start);
        move(ps.end);
    }
    out.duration = 0.0;
    for (const auto& n : out.notes) out.duration = std::max(out.duration, n.end);
    for (const auto& p : out.phones) out.duration = std::max(out.duration, p.end);
}

} // namespace

std::vector<SyllableBuild> syllabifyWord(const std::vector<Phoneme>& phones,
                                         const std::vector<int>& stress,
                                         const std::string& text) {
    std::vector<SyllableBuild> out;
    const int n = static_cast<int>(phones.size());
    if (n == 0) return out;

    std::vector<int> vowels;
    for (int i = 0; i < n; ++i) {
        if (phoneData(phones[static_cast<size_t>(i)]).vowel) vowels.push_back(i);
    }
    if (vowels.empty()) {
        SyllableBuild sb;
        sb.text = text;
        sb.phones = phones;
        sb.stress = stress;
        sb.phonemes = joinPhones(phones, stress, 0, n);
        sb.vowel_pos = -1;
        out.push_back(std::move(sb));
        return out;
    }

    const int k = static_cast<int>(vowels.size());
    std::vector<std::vector<Phoneme>> onsets(static_cast<size_t>(k));
    std::vector<std::vector<Phoneme>> codas(static_cast<size_t>(k));
    std::vector<std::vector<int>> onsetStress(static_cast<size_t>(k));
    std::vector<std::vector<int>> codaStress(static_cast<size_t>(k));

    // Before the first vowel: all consonants are the first onset.
    for (int i = 0; i < vowels[0]; ++i) {
        onsets[0].push_back(phones[static_cast<size_t>(i)]);
        onsetStress[0].push_back(stress[static_cast<size_t>(i)]);
    }
    // Between vowels: maximal legal onset goes to the next syllable.
    for (int j = 0; j + 1 < k; ++j) {
        const int a = vowels[static_cast<size_t>(j)] + 1;
        const int b = vowels[static_cast<size_t>(j + 1)];
        std::vector<Phoneme> cluster(phones.begin() + a, phones.begin() + b);
        std::vector<int> cstress(stress.begin() + a, stress.begin() + b);
        const int len = static_cast<int>(cluster.size());
        int take = 0;
        for (int t = std::min(3, len); t >= 1; --t) {
            std::vector<Phoneme> suffix(cluster.end() - t, cluster.end());
            if (validOnset(suffix)) { take = t; break; }
        }
        const int codaCount = len - take;
        for (int i = 0; i < codaCount; ++i) {
            codas[static_cast<size_t>(j)].push_back(cluster[static_cast<size_t>(i)]);
            codaStress[static_cast<size_t>(j)].push_back(cstress[static_cast<size_t>(i)]);
        }
        for (int i = codaCount; i < len; ++i) {
            onsets[static_cast<size_t>(j + 1)].push_back(cluster[static_cast<size_t>(i)]);
            onsetStress[static_cast<size_t>(j + 1)].push_back(cstress[static_cast<size_t>(i)]);
        }
    }
    // After the last vowel: all consonants are coda.
    for (int i = vowels.back() + 1; i < n; ++i) {
        codas[static_cast<size_t>(k - 1)].push_back(phones[static_cast<size_t>(i)]);
        codaStress[static_cast<size_t>(k - 1)].push_back(stress[static_cast<size_t>(i)]);
    }

    for (int s = 0; s < k; ++s) {
        SyllableBuild sb;
        sb.text = text;
        for (Phoneme p : onsets[static_cast<size_t>(s)]) {
            sb.phones.push_back(p);
            sb.stress.push_back(0);
        }
        sb.vowel_pos = static_cast<int>(sb.phones.size());
        sb.phones.push_back(phones[static_cast<size_t>(vowels[static_cast<size_t>(s)])]);
        sb.stress.push_back(stress[static_cast<size_t>(vowels[static_cast<size_t>(s)])]);
        sb.stressed = stress[static_cast<size_t>(vowels[static_cast<size_t>(s)])] > 0;
        for (Phoneme p : codas[static_cast<size_t>(s)]) {
            sb.phones.push_back(p);
            sb.stress.push_back(0);
        }
        sb.phonemes = joinPhones(sb.phones, sb.stress, 0, static_cast<int>(sb.phones.size()));
        out.push_back(std::move(sb));
    }
    return out;
}

size_t TextCompiler::loadDictionary(const std::string& path) {
    return g2p().loadDictionary(path);
}

std::vector<ScoreSyllable> TextCompiler::syllables(const std::string& text) const {
    std::vector<ScoreSyllable> out;
    int wordIndex = 0;
    const auto tokens = tokenizeText(text);
    for (const auto& tok : tokens) {
        if (tok.explicit_break || tok.word.empty()) continue;
        Pronunciation pron = g2p().pronounce(tok.word);
        std::vector<SyllableBuild> sylls = syllabifyWord(pron.phones, pron.stress, tok.word);
        if (sylls.empty()) continue;
        for (size_t si = 0; si < sylls.size(); ++si) {
            const auto& sb = sylls[si];
            const bool last = (si + 1 == sylls.size());
            ScoreSyllable ss;
            ss.index = static_cast<int>(out.size());
            ss.word = wordIndex;
            ss.wordText = tok.text;  // original spelling including punctuation (for highlight text)
            ss.char_begin = tok.char_begin;
            ss.char_end = tok.char_end;
            ss.phones = sb.phones;
            ss.stress = sb.stress;
            ss.vowel_pos = sb.vowel_pos;
            ss.stressed = sb.stressed;
            ss.wordStart = (si == 0);
            ss.sentence_end = last && tok.sentence_end;
            ss.clause_break = last && tok.clause_break;
            ss.explicit_break = last && tok.explicit_break;
            out.push_back(std::move(ss));
        }
        ++wordIndex;
    }
    return out;
}

CompiledPhrase TextCompiler::compile(const std::string& text,
                                     const std::vector<Note>& notesIn,
                                     const CompileOptions& options) const {
    CompiledPhrase out;
    out.text = text;

    struct WordSource {
        std::string text;
        size_t char_begin = 0;
        size_t char_end = 0;
        int word_index = -1;
        std::vector<int> flat_syllables;
    };

    std::vector<WordSource> wordSources;
    std::vector<SyllableBuild> syllBuilds;
    std::vector<int> syllWord; // flat syllable -> word index

    const auto tokens = tokenizeText(text);
    for (const auto& tok : tokens) {
        if (tok.explicit_break || tok.word.empty()) continue;
        Pronunciation pron = g2p().pronounce(tok.word);
        std::vector<SyllableBuild> sylls = syllabifyWord(pron.phones, pron.stress, tok.word);
        if (sylls.empty()) continue;

        WordSource ws;
        ws.text = tok.word;
        ws.char_begin = tok.char_begin;
        ws.char_end = tok.char_end;
        ws.word_index = static_cast<int>(wordSources.size());

        WordTiming wt;
        wt.index = ws.word_index;
        wt.text = tok.text; // original spelling for UI highlighting; dictionary key is lowercase tok.word
        wt.char_begin = ws.char_begin;
        wt.char_end = ws.char_end;

        for (size_t si = 0; si < sylls.size(); ++si) {
            auto& sb = sylls[si];
            // Punctuation belongs to the word's final syllable only; marking
            // every syllable of a multi-syllable word would split phrases in
            // the middle of the word.
            const bool lastSyllable = (si + 1 == sylls.size());
            sb.sentence_end = lastSyllable && tok.sentence_end;
            sb.clause_break = lastSyllable && tok.clause_break;
            sb.explicit_break = lastSyllable && tok.explicit_break;
            const int flat = static_cast<int>(syllBuilds.size());
            SyllableTiming st;
            st.index = flat;
            st.word = ws.word_index;
            st.text = tok.text;
            st.phonemes = sb.phonemes;
            out.syllables.push_back(std::move(st));
            wt.syllables.push_back(flat);
            ws.flat_syllables.push_back(flat);
            syllBuilds.push_back(std::move(sb));
            syllWord.push_back(ws.word_index);
        }
        out.words.push_back(std::move(wt));
        wordSources.push_back(std::move(ws));
    }

    // Sort and filter notes.
    std::vector<Note> sorted;
    sorted.reserve(notesIn.size());
    for (const Note& n : notesIn) {
        if (n.duration <= 1e-6) {
            out.warnings.push_back("skipped a note with non-positive duration");
            continue;
        }
        Note c = n;
        c.velocity = std::min(1.0f, std::max(0.0f, c.velocity));
        sorted.push_back(c);
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const Note& a, const Note& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.midi < b.midi;
    });
    out.original_note_count = static_cast<int>(sorted.size());

    const int S = static_cast<int>(out.syllables.size());
    const int N = static_cast<int>(sorted.size());

    auto finalize_unassigned = [&]() {
        out.unassigned_syllables = S;
        for (auto& st : out.syllables) {
            st.assigned = false;
            st.start = st.end = 0.0;
        }
        for (auto& wt : out.words) {
            wt.start = wt.end = 0.0;
        }
        if (N > 0) {
            double last = 0.0;
            for (const auto& n : sorted) last = std::max(last, n.start + n.duration);
            out.duration = last;
        }
    };

    if (S == 0 || N == 0) {
        if (S == 0) out.warnings.push_back("text contains no singable words");
        if (N == 0) out.warnings.push_back("no notes supplied");
        finalize_unassigned();
        return out;
    }

    // Decide how many consecutive syllables each source note must carry.
    std::vector<int> parts(static_cast<size_t>(N), 1);
    int totalParts = N;
    if (S > N) {
        if (options.auto_split) {
            while (totalParts < S) {
                int best = 0;
                double bestScore = -1.0;
                for (int i = 0; i < N; ++i) {
                    const double score = sorted[static_cast<size_t>(i)].duration / static_cast<double>(parts[static_cast<size_t>(i)]);
                    if (score > bestScore + 1e-12) {
                        bestScore = score;
                        best = i;
                    }
                }
                ++parts[static_cast<size_t>(best)];
                ++totalParts;
            }
        } else {
            out.warnings.push_back("text has more syllables than notes; Auto-split is off, extra syllables are unassigned");
        }
    }

    // Expand source notes into performance notes.
    std::vector<PerformanceNote> perf;
    perf.reserve(static_cast<size_t>(std::max(N, totalParts)));
    std::vector<int> perfSource;
    for (int i = 0; i < N; ++i) {
        const Note& src = sorted[static_cast<size_t>(i)];
        const int k = parts[static_cast<size_t>(i)];
        for (int p = 0; p < k; ++p) {
            const double d = src.duration / static_cast<double>(k);
            PerformanceNote pn;
            pn.start = src.start + d * static_cast<double>(p);
            pn.end = (p + 1 == k) ? (src.start + src.duration) : (pn.start + d);
            pn.midi = src.midi;
            pn.velocity = src.velocity;
            pn.source_note = i;
            pn.repeated = (k > 1);
            perf.push_back(pn);
            perfSource.push_back(i);
        }
    }

    // Assign syllables left-to-right. Extra notes become melisma on the last
    // syllable (or are dropped with a warning if explicitly disallowed).
    std::vector<int> keptPerf;
    keptPerf.reserve(perf.size());
    for (int i = 0; i < static_cast<int>(perf.size()); ++i) {
        if (i < S) {
            perf[static_cast<size_t>(i)].syllable = i;
            perf[static_cast<size_t>(i)].melisma = false;
        } else {
            if (!options.allow_extra_notes_as_melisma) {
                out.warnings.push_back("extra note without a syllable omitted (melisma disabled)");
                continue;
            }
            perf[static_cast<size_t>(i)].syllable = S - 1;
            perf[static_cast<size_t>(i)].melisma = true;
        }
        keptPerf.push_back(i);
    }

    // Copy kept notes and mark syllable assignment.
    for (int pidx : keptPerf) {
        PerformanceNote pn = perf[static_cast<size_t>(pidx)];
        const int newIndex = static_cast<int>(out.notes.size());
        out.notes.push_back(pn);
        SyllableTiming& st = out.syllables[static_cast<size_t>(pn.syllable)];
        st.notes.push_back(newIndex);
        st.assigned = true;
    }
    out.unassigned_syllables = 0;
    for (const auto& st : out.syllables) {
        if (!st.assigned) ++out.unassigned_syllables;
    }
    if (out.unassigned_syllables > 0) {
        out.warnings.push_back("some syllables have no note and will not be sung");
    }

    // Allocate phones within each note.
    for (int ni = 0; ni < static_cast<int>(out.notes.size()); ++ni) {
        PerformanceNote& pn = out.notes[static_cast<size_t>(ni)];
        const int syl = pn.syllable;
        const SyllableBuild& sb = syllBuilds[static_cast<size_t>(syl)];
        const double D = pn.end - pn.start;
        if (D <= 1e-9) continue;

        if (pn.melisma) {
            if (sb.vowel_pos >= 0) {
                PhoneEvent ev;
                ev.phoneme = static_cast<int>(sb.phones[static_cast<size_t>(sb.vowel_pos)]);
                ev.start = pn.start;
                ev.end = pn.end;
                ev.syllable = syl;
                ev.word = syllWord[static_cast<size_t>(syl)];
                ev.note = ni;
                ev.stressed = false;
                ev.melisma_hold = true;
                out.phones.push_back(ev);
                out.syllables[static_cast<size_t>(syl)].phones.push_back(static_cast<int>(out.phones.size()) - 1);
                pn.vowel_onset = pn.start;
            }
            continue;
        }

        const int vpos = sb.vowel_pos;
        const int nph = static_cast<int>(sb.phones.size());
        const double ctiming = std::max(0.1, options.consonant_timing);

        // Natural-duration allocation with per-class floors. The old "vowel
        // keeps min_vowel_s, consonants split the rest" rule starved consonants
        // in 16th-note runs (a 180 BPM "stop" got S/T/P of 10-14 ms each, which
        // is audible only as fragments). Now every phone has a floor that
        // scales with the note, floors are satisfied first, and the remaining
        // time is split by natural ratios (vowels absorb it on long notes).
        std::vector<double> nat(static_cast<size_t>(nph), 0.0);
        std::vector<double> flr(static_cast<size_t>(nph), 0.0);
        double natSum = 0.0;
        double flrSum = 0.0;
        for (int i = 0; i < nph; ++i) {
            const PhoneData& pd = phoneData(sb.phones[static_cast<size_t>(i)]);
            const bool isVowel = (i == vpos) || (vpos < 0 && pd.vowel);
            nat[static_cast<size_t>(i)] = pd.nominal_dur * (isVowel ? 1.0 : ctiming);
            double f = 0.0;
            if (isVowel) {
                // Diphthongs keep a little more room for the off-glide; the
                // min_vowel_s option acts as an upper cap on this floor so it
                // can never crowd out all consonants of a very short note.
                const double share = pd.diphthong ? 0.52 : 0.45;
                f = std::min(D * share, std::min(0.060, std::max(0.030, options.min_vowel_s)));
            } else {
                double cap = 0.030;
                switch (pd.cls) {
                    case PhoneClass::Stop: cap = 0.034; break;
                    case PhoneClass::Affricate: cap = 0.046; break;
                    case PhoneClass::Fricative: cap = 0.040; break;
                    case PhoneClass::Nasal:
                    case PhoneClass::Liquid:
                    case PhoneClass::Glide: cap = 0.032; break;
                    default: cap = 0.026; break;
                }
                f = std::min(cap, D * 0.26);
            }
            flr[static_cast<size_t>(i)] = f;
            natSum += nat[static_cast<size_t>(i)];
            flrSum += f;
        }

        std::vector<double> dur(static_cast<size_t>(nph), 0.0);
        if (nph > 0) {
            if (flrSum >= D) {
                const double s = (flrSum > 1e-12) ? D / flrSum : 0.0;
                for (int i = 0; i < nph; ++i) dur[static_cast<size_t>(i)] = flr[static_cast<size_t>(i)] * s;
                if (flrSum <= 1e-12) {
                    for (int i = 0; i < nph; ++i) dur[static_cast<size_t>(i)] = D / nph;
                }
            } else {
                for (int i = 0; i < nph; ++i) {
                    dur[static_cast<size_t>(i)] = nat[static_cast<size_t>(i)] * (D / std::max(natSum, 1e-12));
                }
                std::vector<bool> fixed(static_cast<size_t>(nph), false);
                for (int iter = 0; iter < nph; ++iter) {
                    int worst = -1;
                    double worstDef = 1e-12;
                    for (int i = 0; i < nph; ++i) {
                        if (fixed[static_cast<size_t>(i)]) continue;
                        const double def = flr[static_cast<size_t>(i)] - dur[static_cast<size_t>(i)];
                        if (def > worstDef) { worstDef = def; worst = i; }
                    }
                    if (worst < 0) break;
                    fixed[static_cast<size_t>(worst)] = true;
                    double fixedSum = 0.0, natRemain = 0.0;
                    int freeCount = 0;
                    for (int i = 0; i < nph; ++i) {
                        if (fixed[static_cast<size_t>(i)]) fixedSum += flr[static_cast<size_t>(i)];
                        else { natRemain += nat[static_cast<size_t>(i)]; ++freeCount; }
                    }
                    const double room = std::max(0.0, D - fixedSum);
                    for (int i = 0; i < nph; ++i) {
                        if (fixed[static_cast<size_t>(i)]) dur[static_cast<size_t>(i)] = flr[static_cast<size_t>(i)];
                        else if (natRemain > 1e-12) dur[static_cast<size_t>(i)] = nat[static_cast<size_t>(i)] * (room / natRemain);
                        else dur[static_cast<size_t>(i)] = room / std::max(1, freeCount);
                    }
                }
                double used = 0.0;
                for (int i = 0; i < nph; ++i) used += dur[static_cast<size_t>(i)];
                if (used < D - 1e-9) {
                    const double extra = D - used;
                    for (int i = 0; i < nph; ++i) dur[static_cast<size_t>(i)] += extra * (nat[static_cast<size_t>(i)] / std::max(natSum, 1e-12));
                }
            }
        }

        double cursor = pn.start;
        auto pushPhone = [&](int sbIndex, double d, bool stressed, bool melismaHold) {
            PhoneEvent ev;
            ev.phoneme = static_cast<int>(sb.phones[static_cast<size_t>(sbIndex)]);
            ev.start = cursor;
            ev.end = cursor + d;
            ev.syllable = syl;
            ev.word = syllWord[static_cast<size_t>(syl)];
            ev.note = ni;
            ev.stressed = stressed;
            ev.melisma_hold = melismaHold;
            out.phones.push_back(ev);
            out.syllables[static_cast<size_t>(syl)].phones.push_back(static_cast<int>(out.phones.size()) - 1);
            cursor += d;
        };

        // Onset consonants, vowel, coda consonants (in pronunciation order).
        for (int i = 0; i < nph; ++i) {
            if (i == vpos) pn.vowel_onset = cursor;
            pushPhone(i, dur[static_cast<size_t>(i)], i == vpos && sb.stressed, false);
        }
        if (vpos < 0) pn.vowel_onset = pn.start;
        // Guard against accumulated floating-point drift at the note end.
        if (!out.phones.empty()) {
            out.phones.back().end = std::max(out.phones.back().start, pn.end);
        }
    }

    if (options.vowel_anchored_timing) applyVowelAnchoredTiming(out, options);

    // Syllable and word spans are the note spans they occupy.
    for (auto& st : out.syllables) {
        if (!st.assigned || st.notes.empty()) {
            st.start = st.end = 0.0;
            continue;
        }
        double a = std::numeric_limits<double>::infinity();
        double b = -std::numeric_limits<double>::infinity();
        for (int ni : st.notes) {
            a = std::min(a, out.notes[static_cast<size_t>(ni)].start);
            b = std::max(b, out.notes[static_cast<size_t>(ni)].end);
        }
        st.start = a;
        st.end = b;
    }
    for (auto& wt : out.words) {
        bool any = false;
        double a = std::numeric_limits<double>::infinity();
        double b = -std::numeric_limits<double>::infinity();
        for (int si : wt.syllables) {
            const auto& st = out.syllables[static_cast<size_t>(si)];
            if (!st.assigned) continue;
            any = true;
            a = std::min(a, st.start);
            b = std::max(b, st.end);
        }
        if (any) { wt.start = a; wt.end = b; }
        else { wt.start = wt.end = 0.0; }
    }

    // Phrase segmentation: rests, punctuation, or explicit breaks.
    int curFirst = 0;
    auto closePhrase = [&](int lastNote, bool final) {
        if (curFirst > lastNote) return;
        PhraseSpan ps;
        ps.index = static_cast<int>(out.phrases.size());
        ps.first_note = curFirst;
        ps.last_note = lastNote;
        ps.first_syllable = out.notes[static_cast<size_t>(curFirst)].syllable;
        ps.last_syllable = out.notes[static_cast<size_t>(lastNote)].syllable;
        ps.start = out.notes[static_cast<size_t>(curFirst)].start;
        ps.end = out.notes[static_cast<size_t>(lastNote)].end;
        const SyllableBuild& lastSb = syllBuilds[static_cast<size_t>(ps.last_syllable)];
        ps.ends_sentence = final || lastSb.sentence_end || lastSb.explicit_break;
        out.phrases.push_back(ps);
    };
    for (int i = 1; i < static_cast<int>(out.notes.size()); ++i) {
        const PerformanceNote& prev = out.notes[static_cast<size_t>(i - 1)];
        const PerformanceNote& cur = out.notes[static_cast<size_t>(i)];
        bool newPhrase = false;
        if (cur.start - prev.end >= options.phrase_gap_s - 1e-9) newPhrase = true;
        if (cur.syllable != prev.syllable) {
            const SyllableBuild& prevSb = syllBuilds[static_cast<size_t>(prev.syllable)];
            if (prevSb.sentence_end || prevSb.clause_break || prevSb.explicit_break) newPhrase = true;
        }
        if (newPhrase) {
            closePhrase(i - 1, false);
            curFirst = i;
        }
    }
    closePhrase(static_cast<int>(out.notes.size()) - 1, true);

    out.duration = 0.0;
    for (const auto& n : out.notes) out.duration = std::max(out.duration, n.end);
    for (const auto& p : out.phones) out.duration = std::max(out.duration, p.end);

    // Whole-phrase timing feel ("Vocal Hit"): applied last so it moves the
    // finished phrase as one block, independently of consonant lead.
    applyPhraseTimeShift(out, options.hit_offset_ms / 1000.0);
    return out;
}

} // namespace vox
