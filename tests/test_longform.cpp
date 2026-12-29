#include "voxcore/engine.h"
#include "voxcore/phonemes.h"
#include "test_common.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

using namespace vox;

namespace {

Engine makeEngine() {
    Engine e;
    e.loadDictionary(std::string(VOXCORE_DATA_DIR) + "/cmudict.dict");
    return e;
}

double windowRms(const std::vector<float>& a, double sr, size_t i0, size_t i1) {
    (void)sr;
    if (i1 <= i0) return 0.0;
    double s = 0.0;
    for (size_t i = i0; i < i1; ++i) s += static_cast<double>(a[i]) * a[i];
    return std::sqrt(s / static_cast<double>(i1 - i0));
}

void runTests() {
    Engine e = makeEngine();
    CHECK(e.compiler().g2p().hasDictionary());

    // ---------- 120 s continuous phrase: 1000 syllables, 1000 notes, no rests ----------
    {
        const int repeats = 200;           // 200 x "Stop me baby now" = 1000 syllables
        const int syllables = repeats * 5;
        const double noteDur = 0.12;       // 16th-like at 125 BPM; 1000 * 0.12 = 120 s
        std::string text;
        for (int r = 0; r < repeats; ++r) {
            if (r) text += ' ';
            text += "Stop me baby now";
        }
        std::vector<Note> notes;
        static const int scale[] = {60, 60, 62, 64, 65, 64, 62, 60, 60, 67, 64, 62};
        for (int i = 0; i < syllables; ++i) {
            Note n;
            n.start = i * noteDur;
            n.duration = noteDur;
            n.midi = scale[i % 12];
            n.velocity = 0.75f + 0.15f * static_cast<float>(i % 3) / 2.0f;
            notes.push_back(n);
        }

        VoiceParams v;
        auto p = e.compile({text, notes}, v);
        CHECK(p.syllables.size() == static_cast<size_t>(syllables));
        CHECK(p.notes.size() == static_cast<size_t>(syllables));
        CHECK(p.unassigned_syllables == 0);
        CHECK(p.warnings.empty());
        CHECK(p.phrases.size() == 1); // one monolithic phrase, no rests
        CHECK_NEAR(p.duration, 120.0, 1e-6);
        CHECK(p.phones.size() >= 2400); // 200 x (stop 4 + me 2 + baby 4 + now 2)
        CHECK_NEAR(p.phones.front().start, 0.0, 1e-9);
        CHECK_NEAR(p.phones.back().end, 120.0, 1e-7);
        bool contiguous = true;
        bool positive = true;
        for (size_t i = 0; i < p.phones.size(); ++i) {
            if (p.phones[i].end <= p.phones[i].start + 1e-9) positive = false;
            if (i > 0 && std::fabs(p.phones[i].start - p.phones[i - 1].end) > 1e-7) contiguous = false;
        }
        CHECK_MSG(positive, "all phones must have positive duration even in 120 ms notes");
        CHECK_MSG(contiguous, "there must be no holes between phones in a continuous phrase");
        bool allSyllablesHavePhones = true;
        for (const auto& st : p.syllables) {
            if (!st.assigned || st.notes.size() != 1 || st.phones.empty()) allSyllablesHavePhones = false;
        }
        CHECK(allSyllablesHavePhones);
        bool wordsClean = true;
        for (size_t i = 0; i < p.words.size(); ++i) {
            const auto& w = p.words[i];
            if (w.char_end <= w.char_begin || w.char_end > text.size()) wordsClean = false;
            if (w.syllables.empty() || w.end <= w.start) wordsClean = false;
            if (i > 0 && w.start < p.words[i - 1].end - 1e-9) wordsClean = false;
        }
        CHECK(wordsClean);

        const auto t0 = std::chrono::steady_clock::now();
        auto offline = e.render(p, v);
        const auto t1 = std::chrono::steady_clock::now();
        CHECK(offline.size() == static_cast<size_t>(std::llround(120.0 * 48000.0)));
        bool finite = true;
        double peak = 0.0;
        for (float s : offline) {
            finite = finite && std::isfinite(s);
            peak = std::max(peak, std::fabs(static_cast<double>(s)));
        }
        CHECK(finite);
        CHECK(peak > 0.03);
        CHECK(peak <= 1.0 + 1e-6);

        // No unintended holes: every 50 ms window of the 120 s body must carry voice.
        size_t silentWindows = 0;
        const size_t win = 2400; // 50 ms
        const size_t firstWindow = static_cast<size_t>(0.05 * 48000.0);
        const size_t lastWindow = offline.size() - win;
        double minRms = 1e9;
        for (size_t i = firstWindow; i + win <= lastWindow; i += win) {
            const double r = windowRms(offline, 48000.0, i, i + win);
            minRms = std::min(minRms, r);
            if (r < 2e-4) ++silentWindows;
        }
        std::cout << "  longform: 1000 syllables / 120 s, phones=" << p.phones.size()
                  << ", peak=" << peak << ", min 50ms RMS=" << minRms
                  << ", silent windows=" << silentWindows << "\n";
        CHECK_MSG(silentWindows == 0, "unexpected silent fragments inside a continuous phrase");

        // Chunked streaming must reproduce the offline result for the whole 120 s.
        StreamRenderer r(p, v, RenderSettings());
        std::vector<float> streamed(offline.size(), 0.0f);
        std::vector<float> block(513, 0.0f);
        size_t pos = 0;
        while (pos < offline.size()) {
            const size_t active = r.render(block.data(), block.size());
            if (active == 0) break;
            for (size_t i = 0; i < active && pos + i < offline.size(); ++i) streamed[pos + i] = block[i];
            pos += active;
        }
        double maxDiff = 0.0;
        for (size_t i = 0; i < offline.size(); ++i) {
            maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(offline[i] - streamed[i])));
        }
        const double renderSeconds = std::chrono::duration<double>(t1 - t0).count();
        std::cout << "  longform chunked diff=" << maxDiff << ", offline render took " << renderSeconds
                  << " s (" << 120.0 / std::max(1e-6, renderSeconds) << "x realtime)\n";
        CHECK(maxDiff < 1e-6);
    }

    // ---------- severe mismatch: 100 long notes, 400 syllables -> auto-split ----------
    {
        std::string text;
        for (int r = 0; r < 80; ++r) { if (r) text += ' '; text += "Stop me baby now"; } // 400 syllables
        std::vector<Note> notes;
        for (int i = 0; i < 100; ++i) {
            Note n;
            n.start = i * 1.0;
            n.duration = 1.0;
            n.midi = 60 + (i % 7);
            notes.push_back(n);
        }
        auto p = e.compile({text, notes}, VoiceParams());
        CHECK(p.notes.size() == 400);
        CHECK(p.syllables.size() == 400);
        CHECK(p.unassigned_syllables == 0);
        CHECK_NEAR(p.duration, 100.0, 1e-7);
        bool allAssigned = true, contiguous = true, positive = true;
        for (const auto& st : p.syllables) allAssigned = allAssigned && st.assigned;
        for (size_t i = 0; i < p.phones.size(); ++i) {
            if (p.phones[i].end <= p.phones[i].start) positive = false;
            if (i > 0 && std::fabs(p.phones[i].start - p.phones[i - 1].end) > 1e-7) contiguous = false;
        }
        CHECK(allAssigned);
        CHECK(positive);
        CHECK(contiguous);
        // Each original 1.0 s note is split into four 0.25 s repeated notes.
        bool gridOk = true;
        for (size_t i = 0; i < p.notes.size(); ++i) {
            if (std::fabs(p.notes[i].start - i * 0.25) > 1e-6 || std::fabs(p.notes[i].end - (i + 1) * 0.25) > 1e-6) gridOk = false;
        }
        CHECK(gridOk);
    }

    // ---------- tiny notes with heavy consonant clusters ----------
    {
        std::vector<Note> notes;
        for (int i = 0; i < 40; ++i) {
            Note n;
            n.start = i * 0.025;
            n.duration = 0.025;
            n.midi = 50 + (i % 12);
            notes.push_back(n);
        }
        std::string text;
        for (int i = 0; i < 8; ++i) { if (i) text += ' '; text += "strengths"; }
        auto p = e.compile({text, notes}, VoiceParams());
        CHECK(p.unassigned_syllables == 0);
        CHECK(!p.phones.empty());
        bool positive = true, ordered = true;
        for (size_t i = 0; i < p.phones.size(); ++i) {
            if (p.phones[i].end <= p.phones[i].start) positive = false;
            if (i > 0 && p.phones[i].start < p.phones[i - 1].end - 1e-9) ordered = false;
            if (i > 0 && std::fabs(p.phones[i].start - p.phones[i - 1].end) > 1e-7) ordered = false;
        }
        CHECK_MSG(positive, "tiny notes must still give every phone positive duration");
        CHECK_MSG(ordered, "tiny notes must not overlap or leave holes");
        auto audio = e.render(p, VoiceParams());
        bool finite = true;
        for (float s : audio) finite = finite && std::isfinite(s);
        CHECK(finite);
        CHECK(!audio.empty());
    }

    // ---------- long held note: no drift / no dropouts over 30 s ----------
    {
        Note n; n.start = 0.0; n.duration = 30.0; n.midi = 57; n.velocity = 0.85f;
        VoiceParams v;
        auto p = e.compile({"a", {n}}, v);
        auto audio = e.render(p, v);
        CHECK(audio.size() == static_cast<size_t>(std::llround(30.0 * 48000.0)));
        size_t quiet = 0;
        for (int w = 1; w < 29; ++w) {
            const double r = windowRms(audio, 48000.0, static_cast<size_t>(w * 48000.0), static_cast<size_t>((w + 1) * 48000.0));
            if (r < 5e-3) ++quiet;
        }
        std::cout << "  long held note: quiet 1s windows=" << quiet << "\n";
        CHECK(quiet == 0);
    }
}

} // namespace

TEST_MAIN()
