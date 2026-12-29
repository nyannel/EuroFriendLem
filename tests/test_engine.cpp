#include "voxcore/lem_engine.h"
#include "voxcore/lem_live.h"
#include "test_common.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace vox;

namespace {

std::vector<Note> firstPhraseNotes() {
    // "Rise up tonight, we are running in the light!" at 150 BPM (demo grid).
    const double st[] = {0.0, 0.2, 0.4, 0.5, 0.8, 1.0, 1.2, 1.4, 1.5, 1.6, 1.8};
    const double du[] = {0.2, 0.2, 0.1, 0.3, 0.2, 0.2, 0.2, 0.1, 0.1, 0.2, 0.6};
    const int mi[] = {64, 67, 69, 71, 69, 67, 66, 64, 66, 67, 69};
    std::vector<Note> notes;
    for (int i = 0; i < 11; ++i) {
        Note n;
        n.start = st[i];
        n.duration = du[i];
        n.midi = mi[i];
        n.velocity = 0.86f;
        notes.push_back(n);
    }
    return notes;
}

std::vector<Note> notesFromStart(double offset) {
    auto notes = firstPhraseNotes();
    for (auto& n : notes) n.start += offset;
    return notes;
}

std::vector<Note> secondPhraseNotes() {
    // "We are running in the light tonight!" at 150 BPM, starting at 2.6 s.
    const double st[] = {2.6, 2.8, 3.0, 3.2, 3.4, 3.5, 3.6, 3.8, 4.0};
    const double du[] = {0.2, 0.2, 0.2, 0.2, 0.1, 0.1, 0.2, 0.2, 0.6};
    const int mi[] = {71, 69, 67, 66, 64, 66, 67, 69, 71};
    std::vector<Note> notes;
    for (int i = 0; i < 9; ++i) {
        Note n;
        n.start = st[i];
        n.duration = du[i];
        n.midi = mi[i];
        n.velocity = 0.88f;
        notes.push_back(n);
    }
    return notes;
}

TextCompiler makeCompiler() {
    TextCompiler c;
    c.loadDictionary(std::string(VOXCORE_DATA_DIR) + "/cmudict.dict");
    return c;
}

void testBridgeAndTiming() {
    TextCompiler compiler = makeCompiler();
    const std::string text = "Rise up tonight, we are running in the light!";
    auto notes = firstPhraseNotes();

    // compileLemProgram must equal compiler.compile + compileLemTarget.
    LemOptions opt;
    LemProgram prog;
    std::string err;
    CHECK_MSG(compileLemProgram(compiler, text, notes, opt, prog, &err), err.c_str());
    CHECK(prog.target.phones.size() > 0);
    CHECK(prog.target.notes.size() == notes.size());
    CHECK(prog.target.words.size() == 9);  // Rise up tonight, we are running in the light!
    CHECK(prog.target.phones.front().label == "r");  // lowercase labels
    CHECK(!prog.text.empty() && prog.text == text);
    CHECK(prog.duration > 2.3 && prog.duration < 2.5);

    // Word char spans index the original text and cover each word.
    for (const auto& w : prog.target.words) {
        CHECK(w.char_begin >= 0 && w.char_end > w.char_begin);
        if (w.char_begin >= 0 && w.char_end > w.char_begin) {
            const std::string sub = text.substr(static_cast<size_t>(w.char_begin),
                                                static_cast<size_t>(w.char_end - w.char_begin));
            CHECK_MSG(sub == w.text, "word char span does not match text");
        }
    }
    CHECK(prog.target.words[2].text == "tonight,");

    // Bridge equals the direct compiler timeline (phone boundaries and labels).
    CompileOptions copt;
    copt.vowel_anchored_timing = true;
    copt.consonant_lead_ms = 65.0;
    auto direct = compiler.compile(text, notes, copt);
    LemTarget bridged;
    CHECK(compileLemTarget(direct, bridged));
    CHECK(bridged.phones.size() == direct.phones.size());
    for (size_t i = 0; i < bridged.phones.size() && i < direct.phones.size(); ++i) {
        CHECK_NEAR(bridged.phones[i].start, direct.phones[i].start, 1e-12);
        CHECK_NEAR(bridged.phones[i].end, direct.phones[i].end, 1e-12);
        std::string lab = phonemeName(static_cast<Phoneme>(direct.phones[i].phoneme));
        for (char& ch : lab) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        CHECK(bridged.phones[i].label == lab);
    }

    // Hit offset: +40 ms shifts the whole phrase, timings relative to each other unchanged.
    LemOptions late = opt;
    late.hitOffsetMs = 40.0;
    LemProgram progLate;
    CHECK(compileLemProgram(compiler, text, notes, late, progLate, &err));
    CHECK_NEAR(progLate.target.notes.front().start, prog.target.notes.front().start + 0.040, 1e-9);
    CHECK_NEAR(progLate.target.phones.front().start, prog.target.phones.front().start + 0.040, 1e-9);
    CHECK_NEAR(progLate.duration, prog.duration + 0.040, 1e-9);
    // negative offset at t=0 clamps; with the phrase at +0.5 s it really moves earlier
    LemOptions early = opt;
    early.hitOffsetMs = -40.0;
    LemProgram progEarly;
    CHECK(compileLemProgram(compiler, text, notes, early, progEarly, &err));
    CHECK_NEAR(progEarly.target.notes.front().start, 0.0, 1e-9);
    auto notesShifted = notesFromStart(0.5);
    LemOptions base;  // pass explicit base so auto transpose is the same in both compiles
    LemProgram p0, p1;
    CompileOptions cbase;
    cbase.vowel_anchored_timing = true;
    cbase.consonant_lead_ms = 65.0;
    CompiledPhrase ph0 = compiler.compile(text, notesShifted, cbase);
    LemTarget t0;
    CHECK(compileLemTarget(ph0, t0));
    CompileOptions cearly = cbase;
    cearly.hit_offset_ms = -40.0;
    CompiledPhrase ph1 = compiler.compile(text, notesShifted, cearly);
    LemTarget t1;
    CHECK(compileLemTarget(ph1, t1));
    CHECK_NEAR(t1.notes.front().start, t0.notes.front().start - 0.040, 1e-9);
    (void)base;

    // Consonant lead: shortening the lead lets the onset consonant start later
    // (closer to the vowel) and the vowel stays anchored on the beat.
    LemOptions tight = opt;
    tight.consonantLeadMs = 40.0;
    LemOptions wide = opt;
    wide.consonantLeadMs = 65.0;
    LemProgram pTight, pWide;
    CHECK(compileLemProgram(compiler, text, notes, tight, pTight, &err));
    CHECK(compileLemProgram(compiler, text, notes, wide, pWide, &err));
    CHECK(pWide.target.notes[0].vowel > pTight.target.notes[0].vowel + 1e-3);
    // interior vowel anchor unchanged by consonant lead
    CHECK_NEAR(pWide.target.notes[4].vowel, pTight.target.notes[4].vowel, 1e-12);
    CHECK_NEAR(pWide.target.notes[4].vowel, pWide.target.notes[4].start, 1e-9);
}

void testWordHighlight() {
    TextCompiler compiler = makeCompiler();
    const std::string text = "Rise up tonight, we are running in the light! We are running in the light tonight!";
    auto notes1 = firstPhraseNotes();
    auto notes2 = secondPhraseNotes();
    notes1.insert(notes1.end(), notes2.begin(), notes2.end());
    LemProgram prog;
    std::string err;
    CHECK(compileLemProgram(compiler, text, notes1, LemOptions(), prog, &err));
    CHECK(prog.target.words.size() == 16);
    // "Rise" 0.0-0.2, "up" 0.2-0.4, "tonight," 0.4-0.8, rest 2.4-2.6
    CHECK(lemWordAtTime(prog.target, -0.01) == -1);
    CHECK(lemWordAtTime(prog.target, 0.10) == 0);
    CHECK(lemWordAtTime(prog.target, 0.25) == 1);
    CHECK(lemWordAtTime(prog.target, 0.60) == 2);
    CHECK(lemWordAtTime(prog.target, 2.50) == -1);
    CHECK(lemWordAtTime(prog.target, 2.70) == 9);  // second phrase "We"
    CHECK(lemWordAtTime(prog.target, 10.0) == -1);
    // All char spans are in range and ordered.
    int prevEnd = 0;
    for (const auto& w : prog.target.words) {
        CHECK(w.char_begin >= prevEnd - 1);
        CHECK(w.char_end > w.char_begin && w.char_end <= static_cast<int>(text.size()));
        prevEnd = w.char_end;
    }
}

void testSessionState() {
    // No built-in musical presets in the core: the session only carries an
    // opaque preset id, the text and all LemOptions.
    LemSessionState st;
    const std::string song = "Rise up\ntonight, \\ test\tline!\r\nSecond phrase";
    st.presetId = "user:my preset";
    st.text = song;
    st.options.accent = 0.75;
    st.options.glideMs = 28.0;
    st.options.hitOffsetMs = -12.0;
    st.options.consonantLeadMs = 55.0;
    st.options.vibratoDepthCents = 22.5;
    st.options.eq = false;
    const std::string blob = serializeLemSessionState(st);
    LemSessionState back;
    std::string err;
    CHECK_MSG(deserializeLemSessionState(blob, back, &err), err.c_str());
    CHECK(back.presetId == "user:my preset");
    CHECK(back.text == song);
    CHECK(serializeLemSessionState(back) == blob);
    CHECK_NEAR(back.options.accent, 0.75, 1e-12);
    CHECK_NEAR(back.options.glideMs, 28.0, 1e-12);
    CHECK(!back.options.eq);

    // Editing parameters leaves the text untouched, and re-serializing keeps both.
    back.options.accent = 0.25;
    CHECK(back.text == song);
    LemSessionState back2;
    CHECK(deserializeLemSessionState(serializeLemSessionState(back), back2, &err));
    CHECK(back2.text == song);
    CHECK_NEAR(back2.options.accent, 0.25, 1e-12);

    // bad header / bad value are rejected
    LemSessionState bad;
    CHECK(!deserializeLemSessionState("voxcore-lem-state 99\n", bad, &err));
    CHECK(!deserializeLemSessionState("voxcore-lem-state 1\ntext hi\naccent notanumber\n", bad, &err));
    // unknown keys from a future version are ignored and missing keys use defaults
    CHECK(deserializeLemSessionState("voxcore-lem-state 1\npreset_id bank:factory\ntext hi\nfuture_knob 42\n", back, &err));
    CHECK(back.presetId == "bank:factory" && back.text == "hi");
    CHECK_NEAR(back.options.glideMs, 40.0, 1e-12);
    CHECK_NEAR(back.options.vibratoDepthCents, 30.0, 1e-12);
}

void testCache() {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "voxcore_test_take.wav";
    const int sr = 44100;
    const size_t n = static_cast<size_t>(sr * 0.35);
    std::vector<float> tone(n);
    for (size_t i = 0; i < n; ++i)
        tone[i] = static_cast<float>(0.25 * std::sin(2.0 * 3.14159265358979323846 * 220.0 * static_cast<double>(i) / sr));
    CHECK(writeWavFloat32(path.string(), tone, sr));

    TakeAnalysis a;
    std::string err;
    CHECK_MSG(analyzeTakeWav(path.string(), a, &err), err.c_str());
    CHECK(a.fftSize > 0 && a.spDim == a.fftSize / 2 + 1 && a.f0Len > 0);
    CHECK(a.sp.size() == static_cast<size_t>(a.f0Len) * static_cast<size_t>(a.spDim));
    CHECK(a.ap.size() == a.sp.size());
    CHECK(a.ref > 0.0);

    TakeAnalysisCache cache(16ull * 1024ull * 1024ull);
    auto one = cache.get(7, path.string(), true, &err);
    CHECK(one != nullptr);
    CHECK(cache.contains(7));
    CHECK(cache.takeCount() == 1);
    CHECK(cache.misses() == 1);
    CHECK(cache.bytes() > 0);
    auto again = cache.get(7, path.string(), true, &err);
    CHECK(again.get() == one.get());
    CHECK(cache.misses() == 1);
    // require-prepared miss (computeIfMissing=false) fails, does not analyze
    auto miss = cache.get(8, path.string(), false, &err);
    CHECK(miss == nullptr);
    CHECK(!err.empty());
    CHECK(cache.misses() == 1);
    CHECK(cache.get(8, path.string(), true, &err) != nullptr);
    CHECK(cache.misses() == 2);

    // LRU eviction: with a 1-byte budget every new take evicts the previous one.
    TakeAnalysisCache tiny(1);
    CHECK(tiny.get(1, path.string(), true, &err) != nullptr);
    CHECK(tiny.contains(1));
    CHECK(tiny.get(2, path.string(), true, &err) != nullptr);
    CHECK(tiny.contains(2));
    CHECK(!tiny.contains(1));
    CHECK(tiny.takeCount() == 1);
    tiny.clear();
    CHECK(tiny.takeCount() == 0 && tiny.bytes() == 0);

    // Persistent take cache: second cache instance loads the analysis from
    // disk instead of running WORLD again.
    const fs::path cacheDir = fs::temp_directory_path() / "voxcore_test_takecache";
    std::error_code ec;
    fs::remove_all(cacheDir, ec);
    {
        TakeAnalysisCache cold;
        cold.setDiskCacheDir(cacheDir.string());
        CHECK(cold.diskCacheDir() == cacheDir.string());
        auto first = cold.get(11, path.string(), true, &err);
        CHECK(first != nullptr);
        CHECK(cold.misses() == 1);
        CHECK(cold.diskWrites() == 1);

        TakeAnalysisCache warm;
        warm.setDiskCacheDir(cacheDir.string());
        auto loaded = warm.get(11, path.string(), true, &err);
        CHECK(loaded != nullptr);
        if (first && loaded) {
            CHECK(loaded->fftSize == first->fftSize);
            CHECK(loaded->spDim == first->spDim);
            CHECK(loaded->f0Len == first->f0Len);
            CHECK(loaded->ref == first->ref);
            CHECK(loaded->sp == first->sp);
            CHECK(loaded->ap == first->ap);
        }
        CHECK(warm.diskHits() == 1);
        CHECK(warm.misses() == 0);
        CHECK(warm.diskWrites() == 0);
    }
    // Concurrent misses for the same take share one analysis (single-flight).
    {
        TakeAnalysisCache shared(16ull * 1024ull * 1024ull);
        std::shared_ptr<const TakeAnalysis> a, b;
        std::string e1, e2;
        std::thread t1([&] { a = shared.get(21, path.string(), true, &e1); });
        std::thread t2([&] { b = shared.get(21, path.string(), true, &e2); });
        t1.join();
        t2.join();
        CHECK(a != nullptr && b != nullptr);
        CHECK(a.get() == b.get());
        CHECK(shared.misses() == 1);
        CHECK(shared.takeCount() == 1);
    }
    fs::remove_all(cacheDir, ec);

    std::remove(path.string().c_str());
}

void testLiveTargets() {
    TextCompiler compiler = makeCompiler();
    const std::string text = "Rise up tonight, we are running in the light!";
    auto sylls = compiler.syllables(text);
    CHECK(sylls.size() == 11);
    CHECK(sylls.front().wordText == "Rise");
    CHECK(sylls[2].word == 2 && sylls[3].word == 2);  // tonight = two syllables
    for (const auto& ss : sylls) {
        CHECK(ss.char_end > ss.char_begin && ss.char_end <= text.size());
        if (ss.char_end <= text.size()) {
            const std::string sub = text.substr(ss.char_begin, ss.char_end - ss.char_begin);
            CHECK_MSG(sub == ss.wordText, "live syllable span does not match original word");
        }
        CHECK(ss.vowel_pos >= 0 && ss.vowel_pos < static_cast<int>(ss.phones.size()));
    }

    LemOptions opt;
    opt.autoTranspose = false;
    opt.transpose = 2;
    LemStreamNoteSpec spec;
    spec.duration = 0.42;
    spec.midi = 67;
    spec.velocity = 0.85;
    spec.includeOnset = true;
    spec.includeCoda = true;
    spec.preRoll = 0.065;
    LemTarget light;
    std::string err;
    CHECK_MSG(buildLemStreamTarget(sylls[10], opt, spec, light, &err), err.c_str());
    CHECK(light.phones.size() == 3);  // l - ay - t
    CHECK(light.phones[0].label == "l");
    CHECK(light.phones[1].label == "ay");
    CHECK(light.phones[2].label == "t");
    CHECK(std::fabs(light.phones[1].start - 0.065) < 1e-6);  // vowel anchored at preRoll
    CHECK(light.phones[0].start >= 0.0 && light.phones[0].end <= light.phones[1].start + 1e-6);
    CHECK(light.phones[2].start >= light.phones[1].end - 1e-6);
    CHECK(light.words.size() == 1 && light.words[0].char_begin == static_cast<int>(sylls[10].char_begin));

    // Vowel-only continuation: one vowel phone on the new pitch, no onset/coda.
    LemStreamNoteSpec cont = spec;
    cont.vowelOnly = true;
    cont.includeOnset = false;
    cont.includeCoda = false;
    cont.preRoll = 0.0;
    cont.duration = 0.5;
    LemTarget vowel;
    CHECK_MSG(buildLemStreamTarget(sylls[10], opt, cont, vowel, &err), err.c_str());
    CHECK(vowel.phones.size() == 1 && vowel.phones[0].label == "ay");
    CHECK(std::fabs(vowel.phones[0].start) < 1e-6);
    CHECK(std::fabs(vowel.phones[0].end - 0.5) < 1e-6);

    // Legato start: a dummy previous-pitch note glides into the note's vowel.
    LemStreamNoteSpec leg = spec;
    leg.prevMidi = 64;
    LemTarget glided;
    CHECK_MSG(buildLemStreamTarget(sylls[10], opt, leg, glided, &err), err.c_str());
    CHECK(glided.notes.size() == 2);
    CHECK(glided.notes[0].midi == 64 && glided.notes[1].midi == 67);
    CHECK(glided.notes[1].start > glided.notes[0].start);

    // Empty syllable is rejected cleanly.
    ScoreSyllable empty;
    LemTarget bad;
    CHECK(!buildLemStreamTarget(empty, opt, spec, bad, &err));
    CHECK(!err.empty());
}

void testEngineLifecycle() {
    // Before loadVoice, preparation/render fail cleanly instead of crashing.
    LemEngine engine;
    CHECK(!engine.voiceLoaded());
    LemProgram prog;
    std::string err;
    CHECK(engine.compile("hello", firstPhraseNotes(), LemOptions(), prog, &err));
    CHECK(!prog.target.phones.empty());
    std::vector<float> audio;
    CHECK(!engine.prepare(prog, LemOptions(), &err));
    CHECK(!engine.render(prog, LemOptions(), audio, nullptr, &err));
    CHECK(engine.cache().takeCount() == 0);
}

}  // namespace

void runTests() {
    testBridgeAndTiming();
    testWordHighlight();
    testSessionState();
    testCache();
    testLiveTargets();
    testEngineLifecycle();
}

TEST_MAIN()
