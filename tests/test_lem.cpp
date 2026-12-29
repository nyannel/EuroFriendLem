#include "test_common.h"

#include "voxcore/lem_synth.h"
#include "voxcore/unitbank.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace vox;

namespace {

UnitRec makeUnit(const UnitBank& bank, std::vector<std::string> phones, uint32_t take, float start,
                 std::vector<float> relDur, int midi, const char* prev, const char* next, float rms = 0.04f) {
    UnitRec u{};
    std::memset(&u, 0, sizeof(u));
    u.n_phones = static_cast<uint8_t>(phones.size());
    for (size_t k = 0; k < phones.size(); ++k) {
        int id = bank.labelId(phones[k]);
        if (id < 0) id = 0;
        u.phones[k] = static_cast<uint8_t>(id);
        u.rel_dur[k] = relDur[k];
    }
    float total = 0.0f;
    for (float d : relDur) total += d;
    u.take = take;
    u.start = start;
    u.end = start + total;
    u.midi_first = static_cast<int8_t>(midi);
    u.midi_last = static_cast<int8_t>(midi);
    u.n_notes = 1;
    u.prev = static_cast<uint16_t>(bank.labelId(prev));
    u.next = static_cast<uint16_t>(bank.labelId(next));
    u.rms = rms;
    return u;
}

void buildMiniBank(UnitBank& bank) {
    for (const char* s : {"SP", "r", "ay", "z", "ah", "p"}) bank.ensureLabel(s);
    bank.ensureTake("take0.wav");
    auto& units = bank.section(0).units;
    units.push_back(makeUnit(bank, {"r"}, 0, 0.0f, {0.08f}, 64, "SP", "ay"));
    units.push_back(makeUnit(bank, {"r", "ay"}, 0, 0.2f, {0.05f, 0.15f}, 64, "n", "z"));
    units.push_back(makeUnit(bank, {"ay"}, 0, 0.5f, {0.15f}, 64, "r", "z"));
    units.push_back(makeUnit(bank, {"z"}, 0, 0.7f, {0.08f}, 64, "ay", "SP"));
    units.push_back(makeUnit(bank, {"ah"}, 0, 0.9f, {0.12f}, 64, "p", "SP"));
    units.push_back(makeUnit(bank, {"z", "ah"}, 0, 1.2f, {0.08f, 0.12f}, 64, "ay", "SP"));
    // distinct MFCC edges so the join cost is testable
    for (size_t i = 0; i < units.size(); ++i) {
        for (int k = 0; k < 12; ++k) {
            units[i].mfcc_first[k] = static_cast<float>(i) + 0.01f * k;
            units[i].mfcc_last[k] = static_cast<float>(i) + 0.01f * k;
        }
    }
    bank.section(1).lang = 1;
    bank.buildIndex(0);
    bank.buildIndex(1);
}

LemTarget makeRiseGapTarget(bool gap) {
    LemTarget t;
    t.notes = {{0.0, 0.3, 64, 0.0, 0.85}, {0.6, 0.9, 64, 0.6, 0.85}};
    if (gap) {
        t.phones = {{0.0, 0.04, "r", 0, 0, 0}, {0.04, 0.145, "ay", 0, 0, 0}, {0.145, 0.225, "z", 0, 0, 0},
                    {0.6, 0.72, "ah", 1, 1, 1}};
    } else {
        t.notes[1].start = 0.225;
        t.notes[1].end = 0.345;
        t.phones = {{0.0, 0.04, "r", 0, 0, 0}, {0.04, 0.145, "ay", 0, 0, 0}, {0.145, 0.225, "z", 0, 0, 0},
                    {0.225, 0.345, "ah", 1, 1, 1}};
    }
    t.words = {{0, 0.0, 0.2, "Rise"}, {1, gap ? 0.6 : 0.225, gap ? 0.72 : 0.345, "up"}};
    return t;
}

void testTargetParsingAndOverrides() {
    const std::string text =
        "NOTE 0.0 0.3 64 0.05 0.90\n"
        "PHONE 0.0 0.05 T 0 0 0\n"
        "PHONE 0.05 0.12 AH 0 0 0\n"
        "PHONE 0.12 0.30 N 0 0 0\n"
        "WORD 0 0.0 0.30 tonight,\n";
    LemTarget t;
    CHECK(parseLemTargetText(text, t));
    CHECK(t.notes.size() == 1);
    CHECK_NEAR(t.notes[0].velocity, 0.90, 1e-9);
    CHECK(t.phones.size() == 3);
    CHECK(t.phones[1].label == "ah");
    CHECK(t.words.size() == 1 && t.words[0].text == "tonight,");
    applyLemPronOverrides(t);
    CHECK(t.phones[1].label == "uw");  // "tonight" sung as /t uw n ayt/
    // other words keep their reduced vowel
    LemTarget t2 = t;
    t2.words[0].text = "the";
    t2.phones[1].label = "ah";
    applyLemPronOverrides(t2);
    CHECK(t2.phones[1].label == "ah");
}

void testTranspose() {
    std::vector<LemNote> notes = {{0.0, 0.5, 64, 0.0, 0.85}, {0.5, 1.0, 67, 0.0, 0.85},
                                  {1.0, 1.25, 69, 0.0, 0.85}, {1.25, 2.0, 71, 0.0, 0.85}};
    // duration-weighted mean = 68.18 -> centring on 65.8 is -2
    CHECK(defaultTranspose(notes, 65.8) == -2);
}

void testAccent() {
    LemTarget t;
    t.notes = {{0.0, 0.7, 64, 0.0, 0.85}};
    // "light" /l ay t/: no vowel is inserted after a word-final consonant
    // (the old epenthetic "o" sounded like a hiccup right after the word).
    t.phones = {{0.0, 0.1, "l", 0, 0, 0}, {0.1, 0.46, "ay", 0, 0, 0}, {0.46, 0.7, "t", 0, 0, 0}};
    t.words = {{0, 0.0, 0.7, "light"}};
    LemTarget out;
    accentTransform(t, 1.0, out);
    CHECK(out.phones.size() == 4);
    CHECK(out.phones[0].label == "r");
    CHECK(out.phones[1].label == "a");
    CHECK(out.phones[2].label == "i");
    CHECK(out.phones[3].label == "t");
    CHECK(out.phones.front().start == 0.0);
    CHECK_NEAR(out.phones.back().end, 0.7, 1e-9);
    for (size_t k = 1; k < out.phones.size(); ++k)
        CHECK_NEAR(out.phones[k].start, out.phones[k - 1].end, 1e-9);

    // Inside a consonant cluster epenthesis stays: "stop" -> s u t a p
    LemTarget stop;
    stop.notes = {{0.0, 0.9, 64, 0.0, 0.85}};
    stop.phones = {{0.0, 0.1, "s", 0, 0, 0}, {0.1, 0.18, "t", 0, 0, 0},
                   {0.18, 0.7, "aa", 0, 0, 0}, {0.7, 0.9, "p", 0, 0, 0}};
    stop.words = {{0, 0.0, 0.9, "stop"}};
    LemTarget stopOut;
    accentTransform(stop, 1.0, stopOut);
    CHECK(stopOut.phones.size() == 5);
    CHECK(stopOut.phones[0].label == "s");
    CHECK(stopOut.phones[1].label == "u");  // cluster epenthesis between s and t
    CHECK(stopOut.phones[2].label == "t");
    CHECK(stopOut.phones[3].label == "a");
    CHECK(stopOut.phones[4].label == "p");  // nothing after the final p
    CHECK_NEAR(stopOut.phones.back().end, 0.9, 1e-9);

    // A very short cluster epenthetic vowel (< 90 ms) is dropped as a fragment:
    // "stop" on a 0.2 s note would give u = ~14 ms, so it is not inserted.
    LemTarget fastStop = stop;
    fastStop.notes = {{0.0, 0.2, 64, 0.0, 0.85}};
    fastStop.phones = {{0.0, 0.03, "s", 0, 0, 0}, {0.03, 0.05, "t", 0, 0, 0},
                       {0.05, 0.15, "aa", 0, 0, 0}, {0.15, 0.2, "p", 0, 0, 0}};
    fastStop.words = {{0, 0.0, 0.2, "stop"}};
    LemTarget fastStopOut;
    accentTransform(fastStop, 1.0, fastStopOut);
    CHECK(fastStopOut.phones.size() == 4);
    CHECK(fastStopOut.phones[0].label == "s");
    CHECK(fastStopOut.phones[1].label == "t");
    CHECK_NEAR(fastStopOut.phones.back().end, 0.2, 1e-9);

    // "love" /l ah v/ -> r a b u
    LemTarget t2;
    t2.notes = t.notes;
    t2.phones = {{0.0, 0.08, "l", 0, 0, 0}, {0.08, 0.34, "ah", 0, 0, 0}, {0.34, 0.5, "v", 0, 0, 0}};
    t2.words = {{0, 0.0, 0.5, "love"}};
    accentTransform(t2, 1.0, out);
    CHECK(out.phones.size() == 3);
    CHECK(out.phones[0].label == "r" && out.phones[1].label == "a" && out.phones[2].label == "b");

    // accent = 0 means no word is accented; word-level mix keeps the same phone count per word
    LemTarget mix;
    accentTransform(t2, 0.5, mix);
    CHECK(!mix.phones.empty());
    // deterministic: two calls give identical labels
    LemTarget mix2;
    accentTransform(t2, 0.5, mix2);
    CHECK(mix.phones.size() == mix2.phones.size());
    for (size_t k = 0; k < mix.phones.size(); ++k) CHECK(mix.phones[k].label == mix2.phones[k].label);
}

void testAccentNoteBoundaries() {
    // "tonight" over two notes (to | night): the accent transform must keep
    // every mapped phone inside the note of its source phone, otherwise the
    // second note starts ahead/behind the beat (the "rushes 4/4" artefact).
    LemTarget t;
    t.notes = {{0.0, 0.1, 61, 0.0, 0.85}, {0.3, 0.6, 63, 0.3, 0.85}};
    t.phones = {{0.0, 0.03, "t", 0, 0, 0}, {0.03, 0.1, "ah", 0, 0, 0},
                {0.3, 0.36, "n", 1, 0, 1}, {0.36, 0.54, "ay", 1, 0, 1}, {0.54, 0.6, "t", 1, 0, 1}};
    t.words = {{0, 0.0, 0.6, "tonight"}};
    LemTarget out;
    accentTransform(t, 1.0, out);
    CHECK(out.phones.size() == 6);  // t o | n a i t
    for (const auto& p : out.phones) {
        CHECK(p.note == 0 || p.note == 1);
        if (p.note < 0 || p.note > 1) continue;
        const LemNote& n = t.notes[static_cast<size_t>(p.note)];
        CHECK_MSG(p.start >= n.start - 1e-9 && p.end <= n.end + 1e-9,
                  "accent phone leaves its note interval");
    }
    // note 0 occupies 0.0..0.1, note 1 occupies 0.3..0.6 exactly
    double end0 = 0.0, start1 = 1e9, end1 = 0.0;
    for (const auto& p : out.phones) {
        if (p.note == 0) end0 = std::max(end0, p.end);
        if (p.note == 1) {
            start1 = std::min(start1, p.start);
            end1 = std::max(end1, p.end);
        }
    }
    CHECK_NEAR(end0, 0.1, 1e-9);
    CHECK_NEAR(start1, 0.3, 1e-9);
    CHECK_NEAR(end1, 0.6, 1e-9);

    // "running" over two notes (run | ning) with accent mix 0.5 as well
    LemTarget r;
    r.notes = {{0.0, 0.2, 61, 0.0, 0.85}, {0.2, 0.4, 63, 0.2, 0.85}};
    r.phones = {{0.0, 0.05, "r", 0, 0, 0}, {0.05, 0.2, "ah", 0, 0, 0},
                {0.2, 0.27, "n", 1, 0, 1}, {0.27, 0.34, "ih", 1, 0, 1}, {0.34, 0.4, "ng", 1, 0, 1}};
    r.words = {{0, 0.0, 0.4, "running"}};
    for (double acc : {0.5, 1.0}) {
        LemTarget ro;
        accentTransform(r, acc, ro);
        CHECK(!ro.phones.empty());
        for (const auto& p : ro.phones) {
            const LemNote& n = r.notes[static_cast<size_t>(p.note)];
            CHECK_MSG(p.start >= n.start - 1e-9 && p.end <= n.end + 1e-9,
                      "accent phone leaves its note interval (running)");
        }
    }
}

void testF0Grid() {
    // long note (vibrato) -> legato note (glide at the beat) -> phrase after a
    // rest with an anticipated voiced onset.
    LemTarget t;
    t.notes = {{0.0, 0.8, 60, 0.0, 0.85}, {0.8, 1.2, 64, 0.8, 0.85}, {1.6, 2.0, 67, 1.6, 0.85}};
    t.phones = {{0.0, 0.8, "aa", 0, 0, 0}, {0.8, 1.2, "iy", 1, 1, 1},
                {1.55, 1.6, "aa", 2, 2, 2}, {1.6, 2.0, "aa", 2, 2, 2}};
    t.words = {{0, 0.0, 0.8, "a"}, {1, 0.8, 1.2, "b"}, {2, 1.6, 2.0, "c"}};
    LemOptions opt;
    const int nFrames = 500;  // 2.5 s at 5 ms
    auto f0 = buildLemF0(t, 0, 0, nFrames, opt);
    auto centsDiff = [](double a, double b) {
        return std::abs(1200.0 * std::log2(std::max(a, 1e-9) / std::max(b, 1e-9)));
    };
    auto pitch = [](int midi) { return 440.0 * std::pow(2.0, (midi - 69) / 12.0); };

    // 1) vibrato phase/depth is continuous across the legato note boundary:
    // frame 159 = 0.795 s, frame 160 = 0.800 s.
    CHECK(f0[159] > 0.0 && f0[160] > 0.0);
    CHECK_MSG(centsDiff(f0[160], f0[159]) < 15.0, "F0 stepped at a note boundary");
    // and the vibrato really moves the pitch inside the long note
    LemOptions noVib = opt;
    noVib.vibratoDepthCents = 0.0;
    auto f0NoVib = buildLemF0(t, 0, 0, nFrames, noVib);
    double maxVib = 0.0;
    for (int f = 80; f < 150; ++f) maxVib = std::max(maxVib, centsDiff(f0[static_cast<size_t>(f)], f0NoVib[static_cast<size_t>(f)]));
    CHECK_MSG(maxVib > 5.0, "vibrato did not engage on the long note");
    // near the note end the vibrato depth is faded out
    CHECK_MSG(centsDiff(f0[159], f0NoVib[159]) < 5.0, "vibrato did not fade out before the note end");

    // 2) glide length: 20 ms after the beat the default 40 ms glide is halfway,
    // with glideMs=0 the new pitch has already arrived.
    LemOptions noGlide = opt;
    noGlide.glideMs = 0.0;
    auto f0NoGlide = buildLemF0(t, 0, 0, nFrames, noGlide);
    const int fAt = 164;  // 0.820 s
    CHECK_MSG(centsDiff(f0[static_cast<size_t>(fAt)], f0NoGlide[static_cast<size_t>(fAt)]) > 150.0,
              "glideMs has no effect");
    CHECK_MSG(centsDiff(f0NoGlide[static_cast<size_t>(fAt)], pitch(64)) < 8.0,
              "glideMs=0 did not reach the new pitch at the beat");
    LemOptions longGlide = opt;
    longGlide.glideMs = 80.0;
    auto f0LongGlide = buildLemF0(t, 0, 0, nFrames, longGlide);
    CHECK_MSG(centsDiff(f0LongGlide[static_cast<size_t>(fAt)], f0[static_cast<size_t>(fAt)]) > 80.0,
              "glide length did not change the mid-glide pitch");

    // 3) phrase after a rest: the anticipated onset at 1.55-1.60 already sings
    // the new note's pitch; it must not hold the previous phrase's pitch or
    // glide from it.
    const int fOnset = 314;  // 1.570 s
    CHECK(f0[fOnset] > 0.0);
    CHECK_MSG(centsDiff(f0[fOnset], pitch(67)) < 8.0, "phrase-start onset does not use the new note's pitch");
    CHECK_MSG(centsDiff(f0[320], pitch(67)) < 8.0, "phrase-start note glided from the previous phrase");
}

void testSelection() {
    UnitBank bank;
    buildMiniBank(bank);
    LemOptions opt;
    opt.transpose = 0;

    // 1) Phrase-initial sonorant: the clean 'r' (prev SP) must be used and the
    //    mid-word 'r ay' unit must be split, even though it looks cheaper.
    std::vector<LemSelection> path;
    LemTarget gap = makeRiseGapTarget(true);
    std::string err;
    CHECK_MSG(selectLemUnits(bank, gap, 0, opt, 0, path, &err), err.c_str());
    CHECK(path.size() == 4);
    if (path.size() == 4) {
        CHECK(path[0].i == 0 && path[0].j == 1);  // clean phrase-initial r
        CHECK(path[1].i == 1 && path[1].j == 2);
        CHECK(path[2].i == 2 && path[2].j == 3);
        CHECK(path[3].i == 3 && path[3].j == 4);
        // 2) A unit must never span the rest gap: 'z ah' would otherwise be
        //    cheaper than separate 'z' + 'ah' and would swallow the pause.
        const UnitRec& zUnit = bank.units(0)[path[2].unit];
        CHECK(zUnit.n_phones == 1);
        for (const auto& s : path) {
            for (int k = s.i + 1; k < s.j; ++k)
                CHECK(gap.phones[k].start - gap.phones[k - 1].end <= 0.02 + 1e-9);
        }
        // coverage is contiguous and complete
        for (size_t k = 1; k < path.size(); ++k) CHECK(path[k].i == path[k - 1].j);
        CHECK(path.back().j == static_cast<int>(gap.phones.size()));
        // spans are source-relative and contiguous
        const UnitRec& u0 = bank.units(0)[path[0].unit];
        CHECK_NEAR(path[0].spans[0].first, u0.start, 1e-6);
        CHECK_NEAR(path[0].spans[0].second, u0.end, 1e-6);
    }

    // Without a pause the same phones may be covered by the single 'z ah' unit.
    LemTarget noGap = makeRiseGapTarget(false);
    CHECK_MSG(selectLemUnits(bank, noGap, 0, opt, 0, path, &err), err.c_str());
    CHECK(path.size() == 3);
    if (path.size() == 3) {
        CHECK(path[2].i == 2 && path[2].j == 4);
        const UnitRec& u = bank.units(0)[path[2].unit];
        CHECK(u.n_phones == 2);
    }
}

void testCosts() {
    // join cost: matching MFCC edges are cheaper than mismatched ones
    UnitRec a{}, b{}, c{};
    std::memset(&a, 0, sizeof(a));
    std::memset(&b, 0, sizeof(b));
    std::memset(&c, 0, sizeof(c));
    a.n_phones = 1; a.phones[0] = 1; a.next = 2; a.rms = 0.04f; a.midi_last = 64;
    b.n_phones = 1; b.phones[0] = 2; b.prev = 1; b.rms = 0.04f; b.midi_first = 64;
    c.n_phones = 1; c.phones[0] = 2; c.prev = 1; c.rms = 0.04f; c.midi_first = 64;
    for (int k = 0; k < 12; ++k) {
        a.mfcc_last[k] = 1.0f;
        b.mfcc_first[k] = 1.0f;  // matching boundary
        c.mfcc_first[k] = 40.0f;  // mismatched boundary
    }
    UnitBank bank;
    const double close = lemConcatCost(bank, 0, a, 0, b);
    const double far = lemConcatCost(bank, 0, a, 0, c);
    CHECK(far > close + 0.5);

    // duration cost: a unit whose length matches the target is cheaper
    UnitBank mini;
    buildMiniBank(mini);
    LemOptions opt;
    LemTarget t = makeRiseGapTarget(true);
    std::vector<int> midi = {64, 64, 64, 64};
    UnitRec fit{}, tooLong{};
    std::memset(&fit, 0, sizeof(fit));
    std::memset(&tooLong, 0, sizeof(tooLong));
    fit.n_phones = 1; fit.start = 0.0f; fit.end = 0.08f; fit.prev = mini.labelId("ay"); fit.next = mini.labelId("SP");
    fit.midi_first = 64; fit.midi_last = 64; fit.n_notes = 1; fit.rms = 0.04f;
    tooLong = fit; tooLong.end = 0.5f;
    std::array<std::pair<double, double>, 8> spans{};
    spans[0] = {0.0, 0.08};
    const double c1 = lemTargetCost(mini, 0, fit, t, 2, 3, midi, spans, opt);
    spans[0] = {0.0, 0.5};
    const double c2 = lemTargetCost(mini, 0, tooLong, t, 2, 3, midi, spans, opt);
    CHECK(c1 < c2 - 0.5);
}

void testEQAndWav() {
    // EQ must kill sub-160 Hz rumble and lift air above 6 kHz.
    const int sr = 44100, n = sr;  // 1 second
    auto tone = [&](double f) {
        std::vector<double> y(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) y[static_cast<size_t>(i)] = std::sin(2.0 * 3.14159265358979323846 * f * i / sr);
        return y;
    };
    auto rms = [](const std::vector<double>& y) {
        double s = 0.0;
        for (double v : y) s += v * v;
        return std::sqrt(s / std::max<size_t>(1, y.size()));
    };
    auto low = tone(80.0), mid = tone(1000.0), high = tone(8000.0);
    const double low0 = rms(low), high0 = rms(high);
    lemApplyRefEQ(low, sr);
    lemApplyRefEQ(mid, sr);
    lemApplyRefEQ(high, sr);
    CHECK(rms(low) < low0 * 0.35);  // high-pass at 160 Hz (2nd order: -11 dB at 80 Hz)
    CHECK(rms(high) > high0 * 2.0); // +22 dB high shelf at 6.5 kHz
    CHECK(rms(mid) > 0.2 && rms(mid) < 2.0);

    // WAV float32 write + read round-trip
    const std::string path = "/tmp/voxcore_test_lem.wav";
    std::vector<float> data(4410);
    for (size_t i = 0; i < data.size(); ++i) data[i] = 0.5f * std::sin(0.05f * static_cast<float>(i));
    CHECK(writeWavFloat32(path, data, 44100));
    std::vector<double> back;
    int fs = 0;
    CHECK(readWavMono(path, back, &fs));
    CHECK(fs == 44100);
    CHECK(back.size() == data.size());
    if (back.size() == data.size()) {
        double maxErr = 0.0;
        for (size_t i = 0; i < data.size(); ++i) maxErr = std::max(maxErr, std::fabs(back[i] - data[i]));
        CHECK(maxErr < 1e-6);
    }
    std::remove(path.c_str());
}

void testRefVoiced() {
    CHECK(lemPhoneIsVoiced(0, "ay"));
    CHECK(!lemPhoneIsVoiced(0, "t"));
    CHECK(lemPhoneIsVowel("ay"));
    CHECK(lemPhoneIsVowel("a"));
    CHECK(!lemPhoneIsVowel("r"));
    CHECK(lemPhoneIsVoiced(1, "a"));
}

}  // namespace

void runTests() {
    testTargetParsingAndOverrides();
    testTranspose();
    testAccent();
    testAccentNoteBoundaries();
    testF0Grid();
    testSelection();
    testCosts();
    testEQAndWav();
    testRefVoiced();
}

TEST_MAIN()
