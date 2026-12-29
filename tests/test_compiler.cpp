#include "voxcore/compiler.h"
#include "voxcore/phonemes.h"
#include "test_common.h"

#include <string>
#include <vector>

using namespace vox;

namespace {

std::vector<Note> makeNotes(const std::vector<double>& starts, const std::vector<double>& durs,
                            const std::vector<int>& midis) {
    std::vector<Note> notes;
    for (size_t i = 0; i < starts.size(); ++i) {
        Note n;
        n.start = starts[i];
        n.duration = durs[i];
        n.midi = midis[i % midis.size()];
        n.velocity = 0.85f;
        notes.push_back(n);
    }
    return notes;
}

void checkContiguous(const CompiledPhrase& p, const std::string& label) {
    CHECK_MSG(!p.phones.empty(), label + ": no phones");
    for (const auto& ph : p.phones) {
        CHECK_MSG(ph.end > ph.start, label + ": non-positive phone");
    }
    // Phones fill each performed note; rests between notes are represented by
    // the gap between note spans, not by holes inside a note.
    for (size_t ni = 0; ni < p.notes.size(); ++ni) {
        const auto& n = p.notes[static_cast<size_t>(ni)];
        CHECK_MSG(n.end > n.start, label + ": non-positive note");
        int first = -1, last = -1, count = 0;
        for (size_t pi = 0; pi < p.phones.size(); ++pi) {
            if (p.phones[pi].note != static_cast<int>(ni)) continue;
            if (first < 0) first = static_cast<int>(pi);
            last = static_cast<int>(pi);
            ++count;
        }
        CHECK_MSG(first >= 0, label + ": note without phones");
        if (first < 0) continue;
        CHECK_MSG(std::fabs(p.phones[static_cast<size_t>(first)].start - n.start) < 1e-7, label + ": note start mismatch");
        CHECK_MSG(std::fabs(p.phones[static_cast<size_t>(last)].end - n.end) < 1e-7, label + ": note end mismatch");
        for (int pi = first + 1; pi <= last; ++pi) {
            const auto& prev = p.phones[static_cast<size_t>(pi - 1)];
            const auto& cur = p.phones[static_cast<size_t>(pi)];
            CHECK_MSG(cur.note == static_cast<int>(ni) && prev.note == static_cast<int>(ni), label + ": phone order mixed across notes");
            CHECK_MSG(std::fabs(cur.start - prev.end) < 1e-7, label + ": phone gap inside note at " + std::to_string(pi));
        }
    }
}

std::string phonesOf(const std::vector<Phoneme>& ph) {
    std::string s;
    for (Phoneme p : ph) { if (!s.empty()) s += " "; s += phonemeName(p); }
    return s;
}

void runTests() {
    TextCompiler compiler;
    const size_t dictSize = compiler.loadDictionary(std::string(VOXCORE_DATA_DIR) + "/cmudict.dict");
    CHECK_MSG(dictSize > 100000, "CMUdict should be loaded for compiler tests");

    // --- G2P ---
    {
        auto p = compiler.g2p().pronounce("light");
        CHECK(p.from_dictionary);
        CHECK(phonesOf(p.phones) == "L AY T");
    }
    {
        auto p = compiler.g2p().pronounce("through");
        CHECK(phonesOf(p.phones) == "TH R UW");
    }
    {
        auto p = compiler.g2p().pronounce("don't");
        CHECK(!p.phones.empty());
        CHECK(p.phones.front() == Phoneme::D);
    }
    {
        // Rule fallback must always produce a pronounceable sequence.
        auto p = compiler.g2p().pronounce("blorptastic");
        CHECK(p.from_rules);
        CHECK(!p.phones.empty());
        bool hasVowel = false;
        for (Phoneme ph : p.phones) hasVowel = hasVowel || phoneData(ph).vowel;
        CHECK(hasVowel);
    }

    // --- syllabification ---
    {
        Pronunciation pr = compiler.g2p().pronounce("hello");
        auto s = syllabifyWord(pr.phones, pr.stress, "hello");
        CHECK(s.size() == 2);
        if (s.size() == 2) {
            CHECK(phonesOf(s[0].phones) == "HH AH");
            CHECK(phonesOf(s[1].phones) == "L OW");
            CHECK(s[0].vowel_pos == 1);
            CHECK(s[1].vowel_pos == 1);
        }
    }
    {
        Pronunciation pr = compiler.g2p().pronounce("running");
        auto s = syllabifyWord(pr.phones, pr.stress, "running");
        CHECK(s.size() == 2);
        if (s.size() == 2) {
            CHECK(phonesOf(s[0].phones) == "R AH");
            CHECK(phonesOf(s[1].phones) == "N IH NG");
        }
    }
    {
        Pronunciation pr = compiler.g2p().pronounce("stop");
        auto s = syllabifyWord(pr.phones, pr.stress, "stop");
        CHECK(s.size() == 1);
        if (s.size() == 1) CHECK(phonesOf(s[0].phones) == "S T AA P");
    }

    // --- four words, five syllables: simple one-to-one case ---
    {
        Score sc;
        sc.text = "Stop me baby now";
        sc.notes = makeNotes({0.0, 0.25, 0.50, 0.75, 1.0}, {0.25, 0.25, 0.25, 0.25, 0.5},
                             {48, 50, 52, 53, 55});
        auto p = compiler.compile(sc.text, sc.notes);
        CHECK(p.syllables.size() == 5);
        CHECK(p.notes.size() == 5);
        CHECK(p.phones.size() > 10);
        CHECK(p.unassigned_syllables == 0);
        CHECK(p.phrases.size() == 1);
        CHECK_NEAR(p.notes.front().start, 0.0, 1e-9);
        CHECK_NEAR(p.notes.back().end, 1.5, 1e-9);
        CHECK_NEAR(p.duration, 1.5, 1e-9);
        checkContiguous(p, "basic");
        for (const auto& st : p.syllables) {
            CHECK(st.assigned);
            CHECK(st.notes.size() == 1);
            CHECK(st.end > st.start);
        }
        CHECK(p.words.size() == 4);
        CHECK(p.words[0].text == "Stop");
        CHECK_NEAR(p.words[0].start, 0.0, 1e-9);
        CHECK_NEAR(p.words[0].end, 0.25, 1e-9);
        CHECK_NEAR(p.words[2].start, 0.50, 1e-9);
        CHECK_NEAR(p.words[2].end, 1.0, 1e-9);
        CHECK(p.words[2].syllables.size() == 2);
        CHECK_NEAR(p.words[3].start, 1.0, 1e-9);
        CHECK_NEAR(p.words[3].end, 1.5, 1e-9);
        // Timeline lookup for highlighting at t = 0.1, 0.6, 1.2.
        auto wordAt = [&](double t) {
            for (const auto& w : p.words) if (t >= w.start && t < w.end) return w.index;
            return -1;
        };
        CHECK(wordAt(0.1) == 0);
        CHECK(wordAt(0.6) == 2);
        CHECK(wordAt(1.2) == 3);
    }

    // --- more syllables than notes -> auto-split long notes, nothing dropped ---
    {
        Note a; a.start = 0.0; a.duration = 0.8; a.midi = 57;
        Note b; b.start = 1.0; b.duration = 1.2; b.midi = 60;
        auto p = compiler.compile("Stop me baby now", {a, b});
        CHECK(p.syllables.size() == 5);
        CHECK(p.notes.size() == 5);
        CHECK(p.unassigned_syllables == 0);
        CHECK(p.original_note_count == 2);
        CHECK(p.syllables[0].assigned && p.syllables[4].assigned);
        CHECK(p.warnings.empty());
        checkContiguous(p, "autosplit");
        // Syllables must stay in text order and notes must remain sorted.
        for (size_t i = 0; i < p.syllables.size(); ++i) {
            CHECK(p.syllables[i].index == static_cast<int>(i));
            if (i > 0) CHECK(p.syllables[i].start >= p.syllables[i - 1].end - 1e-9);
        }
        // First source note contributes floor/ceil of its duration; both
        // source notes' total spans are preserved.
        double endNoteA = 0.0, startNoteB = 10.0;
        for (const auto& n : p.notes) {
            if (n.source_note == 0) endNoteA = std::max(endNoteA, n.end);
            if (n.source_note == 1) startNoteB = std::min(startNoteB, n.start);
        }
        CHECK_NEAR(endNoteA, 0.8, 1e-9);
        CHECK_NEAR(startNoteB, 1.0, 1e-9);
        CHECK_NEAR(p.notes.back().end, 2.2, 1e-9);
        int repeatedCount = 0;
        for (const auto& n : p.notes) if (n.repeated) ++repeatedCount;
        CHECK(repeatedCount >= 3);
        // Each split part carries a different syllable; the last syllable has 2 notes because 1.2 s was split into three? No: greedy picks both.
        CHECK(p.syllables[0].end <= p.notes[0].end + 1e-9);
    }

    // --- auto-split disabled: extra syllables stay unassigned but do not disappear ---
    {
        Note a; a.start = 0.0; a.duration = 0.8; a.midi = 57;
        Note b; b.start = 1.0; b.duration = 1.2; b.midi = 60;
        CompileOptions opt;
        opt.auto_split = false;
        auto p = compiler.compile("Stop me baby now", {a, b}, opt);
        CHECK(p.notes.size() == 2);
        CHECK(p.unassigned_syllables == 3);
        CHECK(p.syllables[0].assigned && p.syllables[1].assigned);
        CHECK(!p.syllables[2].assigned && !p.syllables[4].assigned);
        CHECK(!p.warnings.empty());
        checkContiguous(p, "nosplit");
    }

    // --- more notes than syllables: extra notes become melisma on the last syllable ---
    {
        auto p = compiler.compile("Hello world", makeNotes(
            {0, 0.4, 0.8, 1.2, 1.6, 2.0}, {0.4, 0.4, 0.4, 0.4, 0.4, 0.6}, {60, 62, 64, 65, 64, 62}));
        CHECK(p.syllables.size() == 3);
        CHECK(p.notes.size() == 6);
        CHECK(p.unassigned_syllables == 0);
        CHECK(p.notes[0].syllable == 0);
        CHECK(p.notes[1].syllable == 1);
        CHECK(p.notes[2].syllable == 2);
        for (int i = 3; i < 6; ++i) {
            CHECK(p.notes[static_cast<size_t>(i)].syllable == 2);
            CHECK(p.notes[static_cast<size_t>(i)].melisma);
        }
        CHECK(p.syllables[2].notes.size() == 4);
        CHECK(p.syllables[2].assigned);
        checkContiguous(p, "melisma");
        CHECK_NEAR(p.syllables[2].start, 0.8, 1e-9);
        CHECK_NEAR(p.syllables[2].end, 2.6, 1e-9);
        // Melisma notes must be a single held vowel event, not a repeated word.
        int melismaHolds = 0;
        for (const auto& ph : p.phones) if (ph.melisma_hold) ++melismaHolds;
        CHECK(melismaHolds == 3);
    }

    // --- phrase segmentation by rest and punctuation ---
    {
        Score sc;
        sc.text = "Stop me baby. Now, run tonight | again";
        sc.notes = makeNotes({0.0, 0.3, 0.6, 0.9, 1.8, 2.1, 2.4, 2.9, 3.2, 4.0, 4.3},
                             {0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.5, 0.3, 0.3, 0.3, 0.4},
                             {60, 60, 60, 62, 64, 64, 62});
        auto p = compiler.compile(sc.text, sc.notes);
        CHECK(p.notes.size() == 11);
        CHECK(p.phrases.size() >= 3);
        CHECK(p.phrases.front().index == 0);
        CHECK(p.phrases.back().ends_sentence);
        // Phrase 1 ends on the sentence end of "baby."
        CHECK(p.phrases[0].ends_sentence);
        // No phrase overlaps in time.
        for (size_t i = 1; i < p.phrases.size(); ++i) {
            CHECK(p.phrases[i].start >= p.phrases[i - 1].end - 1e-9);
        }
    }

    // --- unknown word: fallback pronunciation is sung, not skipped ---
    {
        auto p = compiler.compile("blorx", makeNotes({0.0}, {0.4}, {60}));
        CHECK(p.syllables.size() == 1);
        CHECK(p.syllables[0].assigned);
        CHECK(p.notes.size() == 1);
        CHECK(!p.phones.empty());
        bool hasVowel = false;
        for (const auto& ph : p.phones) hasVowel = hasVowel || phoneData(static_cast<Phoneme>(ph.phoneme)).vowel;
        CHECK(hasVowel);
    }

    // --- degenerate inputs never crash or silently invent audio ---
    {
        auto p = compiler.compile("", {});
        CHECK(p.empty());
        CHECK(!p.warnings.empty());
        auto p2 = compiler.compile("Hello", {});
        CHECK(p2.empty());
        CHECK(p2.unassigned_syllables == 2); // hel-lo
        auto p3 = compiler.compile("", makeNotes({0.0}, {0.5}, {60}));
        CHECK(p3.empty());
        CHECK(p3.notes.empty());
    }

    // --- consonant timing knob changes consonant durations but keeps the grid ---
    {
        Note n; n.start = 0.0; n.duration = 0.6; n.midi = 62;
        CompileOptions slow; slow.consonant_timing = 1.4;
        CompileOptions fast; fast.consonant_timing = 0.6;
        auto ps = compiler.compile("Stop", {n}, slow);
        auto pf = compiler.compile("Stop", {n}, fast);
        CHECK_NEAR(ps.notes[0].end, 0.6, 1e-9);
        CHECK_NEAR(pf.notes[0].end, 0.6, 1e-9);
        // Vowel starts later when consonants are longer.
        CHECK(ps.notes[0].vowel_onset > pf.notes[0].vowel_onset);
        CHECK_NEAR(pf.notes[0].start, 0.0, 1e-9);
    }

    // --- vowel-anchored timing (Lem unit-selection branch option) ---
    {
        Score sc;
        sc.text = "Rise up tonight, we are running in the light!";
        // 150 BPM demo grid: notes in seconds
        sc.notes = makeNotes(
            {0.0, 0.2, 0.4, 0.5, 0.8, 1.0, 1.2, 1.4, 1.5, 1.6, 1.8},
            {0.2, 0.2, 0.1, 0.3, 0.2, 0.2, 0.2, 0.1, 0.1, 0.2, 0.6},
            {64, 67, 69, 71, 69, 67, 66, 64, 66, 67, 69});
        CompileOptions opts;
        opts.vowel_anchored_timing = true;
        opts.consonant_lead_ms = 65.0;
        auto p = compiler.compile(sc.text, sc.notes, opts);
        CHECK(p.notes.size() == 11);
        CHECK(p.unassigned_syllables == 0);
        // Run of contiguous notes: phones are sequential, no holes, no overlaps.
        for (size_t pi = 0; pi < p.phones.size(); ++pi) {
            CHECK(p.phones[pi].end > p.phones[pi].start + 1e-9);
            if (pi > 0) CHECK_MSG(std::fabs(p.phones[pi].start - p.phones[pi - 1].end) < 1e-7,
                                  "anchored phones must stay sequential inside a phrase");
        }
        CHECK(p.phones.front().start >= -1e-9);
        // The very first note has no pre-roll, so its onset stays inside the note.
        CHECK(p.notes[0].vowel_onset > p.notes[0].start + 1e-6);
        // Every interior note: the vowel starts exactly on the beat, onset
        // consonants are anticipated (not later than 65 ms before the beat),
        // all phones stay inside [start - lead, end].
        for (size_t ni = 0; ni < p.notes.size(); ++ni) {
            const auto& n = p.notes[ni];
            double firstStart = 1e9, lastEnd = -1e9;
            bool vowelOnBeat = false;
            for (const auto& ph : p.phones) {
                if (ph.note != static_cast<int>(ni)) continue;
                firstStart = std::min(firstStart, ph.start);
                lastEnd = std::max(lastEnd, ph.end);
                const bool isVowel = phoneData(static_cast<Phoneme>(ph.phoneme)).vowel;
                if (isVowel) {
                    CHECK_MSG(std::fabs(ph.start - n.vowel_onset) < 1e-7, "vowel_onset must match the vowel phone");
                    if (ni > 0) CHECK_MSG(std::fabs(ph.start - n.start) < 1e-7,
                                          "interior vowel must start on the beat");
                    else CHECK_MSG(std::fabs(ph.start - n.start) < 0.06, "first vowel delayed too much");
                    vowelOnBeat = true;
                }
            }
            CHECK(vowelOnBeat);
            for (const auto& ph : p.phones) {
                if (ph.note != static_cast<int>(ni)) continue;
                CHECK_MSG(ph.start >= n.start - 0.065 - 1e-7, "onset lead exceeds consonant_lead_ms");
                CHECK_MSG(ph.end <= n.end + 0.065 + 1e-7, "phone spills more than one lead past the note");
            }
            (void)firstStart;
            (void)lastEnd;
        }
        // final stop of "light!" is capped (used to be 129 ms), the vowel holds the note
        const auto& last = p.phones.back();
        CHECK(static_cast<Phoneme>(last.phoneme) == Phoneme::T);
        CHECK(last.end - last.start <= 0.050 + 1e-6);
        CHECK_NEAR(last.end, p.notes.back().end, 1e-9);
        // coda + next onset sit before the next beat: "the" vowel starts at 1.6
        CHECK_NEAR(p.notes[9].vowel_onset, 1.6, 1e-9);
        // "light" starts on the beat 1.8: its /l/ is anticipated before 1.8
        CHECK_NEAR(p.notes[10].vowel_onset, 1.8, 1e-9);
        bool lightOnsetAnticipated = false;
        for (const auto& ph : p.phones)
            if (ph.note == 10 && static_cast<Phoneme>(ph.phoneme) == Phoneme::L && ph.start < 1.8 - 1e-6)
                lightOnsetAnticipated = true;
        CHECK(lightOnsetAnticipated);
        // legacy (default) timeline is untouched: first phone at note.start, vowel later
        auto legacy = compiler.compile(sc.text, sc.notes);
        CHECK_NEAR(legacy.phones.front().start, 0.0, 1e-9);
        CHECK(legacy.notes[10].vowel_onset > legacy.notes[10].start + 1e-4);
    }
    {
        // phrase after a rest: the onset consonant is placed inside the rest,
        // the vowel still starts on the beat, and some silence remains.
        Score sc;
        sc.text = "Rise up tonight! We are running";
        sc.notes = makeNotes({0.0, 0.2, 0.4, 0.5, 1.0, 1.2, 1.4, 1.6},
                             {0.2, 0.2, 0.1, 0.3, 0.2, 0.2, 0.2, 0.2},
                             {64, 67, 69, 71, 69, 67, 66, 64});
        CompileOptions opts;
        opts.vowel_anchored_timing = true;
        opts.consonant_lead_ms = 65.0;
        auto p = compiler.compile(sc.text, sc.notes, opts);
        CHECK(p.notes.size() == 8);
        CHECK_NEAR(p.notes[4].vowel_onset, 1.0, 1e-9);   // "We" on the beat after the rest
        // onset of "We" (note 4) starts inside the rest, before the beat
        double first3 = 1e9, prevEnd = 0.0;
        for (const auto& ph : p.phones) {
            if (ph.note == 4) first3 = std::min(first3, ph.start);
            if (ph.note < 4) prevEnd = std::max(prevEnd, ph.end);
        }
        CHECK(first3 < 1.0 - 1e-6);
        CHECK(first3 > prevEnd + 1e-6);
        CHECK_NEAR(prevEnd, 0.8, 1e-9);
    }
    {
        // 16th note at 180 BPM as the very first note of a score: the onset
        // stays inside the note but is capped to 35% of the note, so the
        // vowel keeps its floor (37.5 ms of 83.3 ms) instead of collapsing
        // into a 17 ms fragment.
        Score sc;
        sc.text = "Run";
        sc.notes = makeNotes({0.0}, {1.0 / 12.0}, {64});
        CompileOptions opts;
        opts.vowel_anchored_timing = true;
        opts.consonant_lead_ms = 65.0;
        auto p = compiler.compile(sc.text, sc.notes, opts);
        CHECK(p.phones.size() == 3);  // R AH N
        double D = 1.0 / 12.0;
        if (p.phones.size() == 3) {
            CHECK(static_cast<Phoneme>(p.phones[0].phoneme) == Phoneme::R);
            CHECK(static_cast<Phoneme>(p.phones[1].phoneme) == Phoneme::AH);
            CHECK(static_cast<Phoneme>(p.phones[2].phoneme) == Phoneme::N);
            CHECK(p.phones[0].end - p.phones[0].start <= 0.35 * D + 1e-7);
            CHECK(p.phones[1].end - p.phones[1].start >= 0.45 * D - 1e-7);
            CHECK(p.phones[2].end - p.phones[2].start > 1e-3);
            CHECK_NEAR(p.phones.back().end, D, 1e-9);
        }
    }

    // --- whole-phrase "Vocal Hit" offset (hit_offset_ms) ---
    {
        Score sc;
        sc.text = "Rise up tonight";
        sc.notes = makeNotes({0.0, 0.2, 0.4}, {0.2, 0.1, 0.3}, {64, 67, 69});
        CompileOptions base;
        base.vowel_anchored_timing = true;
        base.consonant_lead_ms = 65.0;
        auto p0 = compiler.compile(sc.text, sc.notes, base);
        CHECK(!p0.phones.empty());
        // positive offset: whole phrase shifts later, internal timing unchanged
        CompileOptions late = base;
        late.hit_offset_ms = 40.0;
        auto pLate = compiler.compile(sc.text, sc.notes, late);
        CHECK(pLate.phones.size() == p0.phones.size());
        CHECK(pLate.words.size() == p0.words.size());
        CHECK_NEAR(pLate.notes.front().start, p0.notes.front().start + 0.040, 1e-9);
        CHECK_NEAR(pLate.phones.front().start, p0.phones.front().start + 0.040, 1e-9);
        for (size_t i = 0; i < pLate.phones.size(); ++i) {
            if (i < p0.phones.size()) {
                CHECK_NEAR(pLate.phones[i].start - p0.phones[i].start, 0.040, 1e-9);
                CHECK_NEAR(pLate.phones[i].end - p0.phones[i].end, 0.040, 1e-9);
            }
        }
        for (size_t i = 0; i < pLate.notes.size() && i < p0.notes.size(); ++i) {
            CHECK_NEAR(pLate.notes[i].start - p0.notes[i].start, 0.040, 1e-9);
            CHECK_NEAR(pLate.notes[i].end - p0.notes[i].end, 0.040, 1e-9);
        }
        CHECK_NEAR(pLate.words.front().start, p0.words.front().start + 0.040, 1e-9);
        CHECK_NEAR(pLate.syllables.front().start, p0.syllables.front().start + 0.040, 1e-9);
        CHECK_NEAR(pLate.phrases.front().start, p0.phrases.front().start + 0.040, 1e-9);
        CHECK_NEAR(pLate.duration, p0.duration + 0.040, 1e-9);

        // negative offset on a phrase starting at t=0 cannot start before 0
        CompileOptions early0 = base;
        early0.hit_offset_ms = -40.0;
        auto pEarly0 = compiler.compile(sc.text, sc.notes, early0);
        CHECK_NEAR(pEarly0.notes.front().start, 0.0, 1e-9);
        CHECK(pEarly0.phones.front().start >= -1e-9);
        CHECK_NEAR(pEarly0.phones.front().start, p0.phones.front().start, 1e-9);
        CHECK_NEAR(pEarly0.duration, p0.duration, 1e-9);

        // negative offset on a phrase that starts after a rest: shifts earlier
        Score sc2 = sc;
        for (auto& n : sc2.notes) n.start += 0.5;
        auto q0 = compiler.compile(sc2.text, sc2.notes, base);
        auto qEarly = compiler.compile(sc2.text, sc2.notes, early0);
        CHECK_NEAR(qEarly.notes.front().start, q0.notes.front().start - 0.040, 1e-9);
        CHECK_NEAR(qEarly.phones.front().start, q0.phones.front().start - 0.040, 1e-9);
        CHECK_NEAR(qEarly.duration, q0.duration - 0.040, 1e-9);

        // the shift also works with legacy (non-anchored) timing
        auto l0 = compiler.compile(sc.text, sc.notes);
        CompileOptions legLate;
        legLate.hit_offset_ms = 25.0;
        auto lLate = compiler.compile(sc.text, sc.notes, legLate);
        CHECK_NEAR(lLate.phones.front().start, l0.phones.front().start + 0.025, 1e-9);
        CHECK_NEAR(lLate.duration, l0.duration + 0.025, 1e-9);

        // default is zero: untouched
        CHECK_NEAR(compiler.compile(sc.text, sc.notes, base).phones.front().start,
                   p0.phones.front().start, 1e-12);
    }

    // --- sorting unsorted notes ---
    {
        Note l; l.start = 1.0; l.duration = 0.3; l.midi = 64;
        Note f; f.start = 0.0; f.duration = 0.3; f.midi = 60;
        auto p = compiler.compile("Stop me", {l, f});
        CHECK(p.notes.size() == 2);
        CHECK(p.notes[0].midi == 60);
        CHECK(p.notes[1].midi == 64);
        checkContiguous(p, "unsorted");
    }
}

} // namespace

TEST_MAIN()
