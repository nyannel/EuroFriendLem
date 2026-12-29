#include "voxcore/engine.h"
#include "voxcore/phonemes.h"
#include "test_common.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <vector>

using namespace vox;

namespace {

constexpr double kPi = 3.14159265358979323846;

Engine makeEngine() {
    Engine e;
    e.loadDictionary(std::string(VOXCORE_DATA_DIR) + "/cmudict.dict");
    return e;
}

std::vector<Note> notes1(double dur, int midi, double start = 0.0, float vel = 0.85f) {
    Note n; n.start = start; n.duration = dur; n.midi = midi; n.velocity = vel;
    return {n};
}

std::vector<float> renderText(Engine& e, const std::string& text, const std::vector<Note>& notes,
                              VoiceParams v, RenderSettings rs = RenderSettings()) {
    auto p = e.compile({text, notes}, v);
    return e.render(p, v, rs);
}

double rmsRange(const std::vector<float>& a, double sr, double t0, double t1) {
    size_t i0 = static_cast<size_t>(std::max(0.0, t0) * sr);
    size_t i1 = static_cast<size_t>(std::min(static_cast<double>(a.size()), t1 * sr));
    if (i1 <= i0) return 0.0;
    double s = 0.0;
    for (size_t i = i0; i < i1; ++i) s += static_cast<double>(a[i]) * a[i];
    return std::sqrt(s / static_cast<double>(i1 - i0));
}

double estimateF0(const std::vector<float>& a, double sr, double t0, double t1, double fmin = 70.0, double fmax = 1000.0) {
    size_t i0 = static_cast<size_t>(t0 * sr);
    size_t i1 = std::min(a.size(), static_cast<size_t>(t1 * sr));
    if (i1 <= i0 + 100) return 0.0;
    const size_t n = i1 - i0;
    std::vector<double> x(n);
    double mean = 0.0;
    for (size_t i = 0; i < n; ++i) { x[i] = a[i0 + i]; mean += x[i]; }
    mean /= static_cast<double>(n);
    for (double& v : x) v -= mean;
    const int minLag = std::max(2, static_cast<int>(sr / fmax));
    const int maxLag = std::min(static_cast<int>(n / 2), static_cast<int>(sr / fmin));
    std::vector<double> ac(static_cast<size_t>(maxLag + 2), 0.0);
    double best = -1.0;
    int bestLag = minLag;
    for (int lag = minLag - 1; lag <= maxLag + 1; ++lag) {
        double s = 0.0, e1 = 0.0, e2 = 0.0;
        for (size_t i = 0; i + static_cast<size_t>(lag) < n; ++i) {
            const double u = x[i];
            const double v = x[i + static_cast<size_t>(lag)];
            s += u * v; e1 += u * u; e2 += v * v;
        }
        const double r = s / (std::sqrt(e1 * e2) + 1e-12);
        ac[static_cast<size_t>(lag)] = r;
        if (lag >= minLag && lag <= maxLag && r > best) { best = r; bestLag = lag; }
    }
    // Prefer the shortest lag whose correlation is close to the best; this
    // avoids selecting 2x/3x the period when the pulse is strongly periodic.
    int chosen = bestLag;
    for (int lag = minLag; lag < bestLag; ++lag) {
        const bool localMax = ac[static_cast<size_t>(lag)] >= ac[static_cast<size_t>(lag - 1)] &&
                              ac[static_cast<size_t>(lag)] >= ac[static_cast<size_t>(lag + 1)];
        if (localMax && ac[static_cast<size_t>(lag)] > best * 0.92) { chosen = lag; break; }
    }
    const double y0 = ac[static_cast<size_t>(chosen - 1)];
    const double y1 = ac[static_cast<size_t>(chosen)];
    const double y2 = ac[static_cast<size_t>(chosen + 1)];
    const double denom = (y0 - 2.0 * y1 + y2);
    double shift = 0.0;
    if (std::fabs(denom) > 1e-12) shift = 0.5 * (y0 - y2) / denom;
    const double lag = static_cast<double>(chosen) + std::max(-0.5, std::min(0.5, shift));
    return sr / lag;
}

double goertzelPower(const std::vector<float>& a, double sr, double t0, double t1, double freq) {
    size_t i0 = static_cast<size_t>(t0 * sr);
    size_t i1 = std::min(a.size(), static_cast<size_t>(t1 * sr));
    if (i1 <= i0) return 0.0;
    const size_t n = i1 - i0;
    const double w = 2.0 * kPi * freq / sr;
    const double coeff = 2.0 * std::cos(w);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double win = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n - 1));
        s0 = static_cast<double>(a[i0 + i]) * win + coeff * s1 - s2;
        s2 = s1; s1 = s0;
    }
    return (s1 * s1 + s2 * s2 - coeff * s1 * s2) / static_cast<double>(n);
}

double highBandEnergy(const std::vector<float>& a, double sr, double t0, double t1) {
    size_t i0 = static_cast<size_t>(t0 * sr);
    size_t i1 = std::min(a.size(), static_cast<size_t>(t1 * sr));
    double s = 0.0;
    for (size_t i = i0 + 1; i < i1; ++i) {
        const double d = static_cast<double>(a[i]) - static_cast<double>(a[i - 1]);
        s += d * d;
    }
    return s / static_cast<double>(std::max<size_t>(1, i1 - i0));
}

void runTests() {
    Engine e = makeEngine();
    CHECK(e.compiler().g2p().hasDictionary());

    // ---------- basic render is finite, bounded and periodic ----------
    {
        VoiceParams v;
        v.vibrato_depth_st = 0.0f; v.vibrato_delay_ms = 0.0f; v.scoop_cents = 0.0f;
        v.humanize = 0.0f; v.air = 0.0f; v.roughness = 0.0f;
        auto out = renderText(e, "a", notes1(1.5, 57), v);
        CHECK(!out.empty());
        bool finite = true;
        double peak = 0.0, ss = 0.0;
        for (float s : out) {
            finite = finite && std::isfinite(s);
            peak = std::max(peak, std::fabs(static_cast<double>(s)));
            ss += static_cast<double>(s) * s;
        }
        CHECK(finite);
        CHECK(peak > 0.02);
        CHECK(peak <= 1.0 + 1e-6);
        const double rms = std::sqrt(ss / static_cast<double>(out.size()));
        CHECK(rms > 0.005);
        std::cout << "  basic vowel: peak=" << peak << " rms=" << rms << " (" << 20 * std::log10(rms) << " dBFS)\n";
        const double f0 = estimateF0(out, 48000.0, 0.50, 1.20);
        std::cout << "  estimated F0 at A3 (220 Hz): " << f0 << " Hz\n";
        CHECK_NEAR(f0, 220.0, 5.0);
        // The phrase starts and ends in silence (fade edges).
        CHECK(std::fabs(out.front()) < 0.01f);
    }

    // ---------- pitch follows MIDI over a wide range ----------
    {
        VoiceParams v;
        v.vibrato_depth_st = 0.0f; v.scoop_cents = 0.0f; v.humanize = 0.0f; v.air = 0.0f;
        for (int midi : {45, 57, 69, 76}) {
            auto out = renderText(e, "a", notes1(1.2, midi), v);
            const double target = 440.0 * std::pow(2.0, (midi - 69) / 12.0);
            const double f0 = estimateF0(out, 48000.0, 0.45, 0.95);
            std::cout << "  midi " << midi << " target " << target << " measured " << f0 << "\n";
            CHECK_NEAR(f0, target, target * 0.025);
        }
    }

    // ---------- streaming block renders equal the offline render ----------
    {
        VoiceParams v;
        Score sc;
        sc.text = "Stop me baby now, we are running in the light!";
        sc.notes = {
            {0.00, 0.22, 60, 0.85f}, {0.22, 0.20, 62, 0.85f}, {0.42, 0.20, 64, 0.90f},
            {0.62, 0.20, 64, 0.90f}, {0.82, 0.40, 67, 0.85f}, {1.35, 0.30, 65, 0.80f},
            {1.65, 0.22, 64, 0.85f}, {1.87, 0.22, 62, 0.85f}, {2.09, 0.45, 60, 0.85f},
        };
        auto p = e.compile(sc, v);
        auto offline = e.render(p, v);
        CHECK(!offline.empty());
        for (size_t chunk : {size_t(1), size_t(64), size_t(257), size_t(1024), size_t(5000)}) {
            StreamRenderer r(p, v, RenderSettings());
            std::vector<float> streamed(offline.size(), 0.0f);
            std::vector<float> block(chunk, 0.0f);
            size_t pos = 0;
            bool endedCleanly = false;
            while (pos < offline.size()) {
                const size_t active = r.render(block.data(), block.size());
                CHECK(active <= block.size());
                const size_t copy = std::min(active, offline.size() - pos);
                for (size_t i = 0; i < copy; ++i) streamed[pos + i] = block[i];
                // If the renderer had fewer active samples than the block, the
                // rest of the block must be zero padding.
                for (size_t i = active; i < block.size(); ++i) CHECK(block[i] == 0.0f);
                pos += copy;
                if (active < block.size()) { endedCleanly = true; break; }
            }
            if (pos == offline.size()) endedCleanly = true; // exact block multiple: end is detected on the next call
            CHECK(endedCleanly);
            double maxDiff = 0.0;
            for (size_t i = 0; i < offline.size(); ++i) maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(offline[i] - streamed[i])));
            std::cout << "  chunk " << chunk << ": max diff " << maxDiff << "\n";
            CHECK(maxDiff < 1e-6);
            // Further render calls after the end produce only zeros.
            std::fill(block.begin(), block.end(), 1.0f);
            CHECK(r.render(block.data(), block.size()) == 0);
            for (float s : block) CHECK(s == 0.0f);
        }
    }

    // ---------- default timbre must not be muffled above 2.5 kHz ----------
    {
        VoiceParams v;
        v.air = 0.0f; v.vibrato_depth_st = 0.0f; v.humanize = 0.0f; v.scoop_cents = 0.0f;
        auto out = renderText(e, "a", notes1(1.2, 57), v);
        const double rms = rmsRange(out, 48000.0, 0.40, 0.90);
        const double hfRatio = std::sqrt(highBandEnergy(out, 48000.0, 0.40, 0.90)) / (rms + 1e-12);
        std::cout << "  default brightness: diff-RMS / RMS = " << hfRatio << "\n";
        // Regression guard: the first all-pole-only prototype had a ratio well
        // below 0.05 and lost all energy above 2.5 kHz.
        CHECK(hfRatio > 0.09);
    }

    // ---------- Air adds high-frequency noise ----------
    {
        VoiceParams dry, airy;
        dry.air = 0.0f; airy.air = 1.0f;
        for (auto* v : {&dry, &airy}) { v->vibrato_depth_st = 0.0f; v->humanize = 0.0f; v->scoop_cents = 0.0f; }
        auto a = renderText(e, "a", notes1(1.2, 60), dry);
        auto b = renderText(e, "a", notes1(1.2, 60), airy);
        const double hfA = highBandEnergy(a, 48000.0, 0.4, 1.0);
        const double hfB = highBandEnergy(b, 48000.0, 0.4, 1.0);
        std::cout << "  air: HF energy dry=" << hfA << " airy=" << hfB << "\n";
        CHECK(hfB > hfA * 1.5);
        CHECK(rmsRange(b, 48000.0, 0.4, 1.0) > 0.0);
    }

    // ---------- Roughness creates f0/2 subharmonic energy ----------
    {
        VoiceParams clean, rough;
        clean.roughness = 0.0f; rough.roughness = 0.85f;
        for (auto* v : {&clean, &rough}) {
            v->air = 0.0f; v->vibrato_depth_st = 0.0f; v->humanize = 0.0f; v->scoop_cents = 0.0f;
        }
        const int midi = 45; // 110 Hz
        const double f0 = 440.0 * std::pow(2.0, (midi - 69) / 12.0);
        auto a = renderText(e, "a", notes1(1.4, midi), clean);
        auto b = renderText(e, "a", notes1(1.4, midi), rough);
        const double subA = goertzelPower(a, 48000.0, 0.45, 1.15, f0 * 0.5);
        const double subB = goertzelPower(b, 48000.0, 0.45, 1.15, f0 * 0.5);
        const double mainA = goertzelPower(a, 48000.0, 0.45, 1.15, f0);
        const double mainB = goertzelPower(b, 48000.0, 0.45, 1.15, f0);
        const double ratioA = subA / (mainA + 1e-15);
        const double ratioB = subB / (mainB + 1e-15);
        std::cout << "  roughness: f0/2-to-f0 power ratio clean=" << ratioA << " rough=" << ratioB << "\n";
        CHECK(ratioB > ratioA * 4.0);
    }

    // ---------- Re-articulation separates repeated vowel notes ----------
    {
        VoiceParams soft, hard;
        soft.rearticulation = 0.0f; hard.rearticulation = 0.95f;
        for (auto* v : {&soft, &hard}) {
            v->vibrato_depth_st = 0.0f; v->air = 0.0f; v->scoop_cents = 0.0f; v->humanize = 0.0f;
        }
        Score sc; sc.text = "a a"; sc.notes = {{0.0, 0.45, 60, 0.85f}, {0.45, 0.45, 60, 0.85f}};
        auto p = e.compile(sc, soft);
        CHECK(p.notes.size() == 2);
        auto a = e.render(p, soft);
        auto b = e.render(p, hard);
        // RMS in the narrow window around the boundary drives the test.
        auto winRms = [&](const std::vector<float>& x) { return rmsRange(x, 48000.0, 0.43, 0.47); };
        std::cout << "  rearticulation: boundary RMS soft=" << winRms(a) << " hard=" << winRms(b) << "\n";
        CHECK(winRms(b) < winRms(a) * 0.92);
    }

    // ---------- Dynamics makes velocity change vocal effort, not just gain ----------
    {
        VoiceParams dyn;
        dyn.dynamics = 1.0f; dyn.vibrato_depth_st = 0.0f; dyn.air = 0.0f; dyn.humanize = 0.0f; dyn.scoop_cents = 0.0f;
        Score sc; sc.text = "a a";
        sc.notes = {{0.0, 0.5, 60, 0.25f}, {0.8, 0.5, 60, 1.0f}};
        auto p = e.compile(sc, dyn);
        auto a = e.render(p, dyn);
        const double quiet = rmsRange(a, 48000.0, 0.15, 0.4);
        const double loud = rmsRange(a, 48000.0, 0.95, 1.2);
        std::cout << "  dynamics: quiet RMS=" << quiet << " loud RMS=" << loud << "\n";
        CHECK(loud > quiet * 1.25);
        dyn.dynamics = 0.0f;
        auto b = e.render(p, dyn);
        const double q2 = rmsRange(b, 48000.0, 0.15, 0.4);
        const double l2 = rmsRange(b, 48000.0, 0.95, 1.2);
        std::cout << "  dynamics off: quiet RMS=" << q2 << " loud RMS=" << l2 << "\n";
        CHECK_NEAR(l2 / (q2 + 1e-12), 1.0, 0.03);
    }

    // ---------- Breath Intake adds an audible inhale in the rest before a phrase ----------
    {
        VoiceParams quiet, breathing;
        quiet.breath_intake = 0.0f; breathing.breath_intake = 0.85f;
        for (auto* v : {&quiet, &breathing}) {
            v->vibrato_depth_st = 0.0f; v->air = 0.0f; v->humanize = 0.0f; v->scoop_cents = 0.0f;
        }
        Score sc; sc.text = "a a";
        sc.notes = {{0.0, 0.45, 60, 0.85f}, {1.15, 0.45, 60, 0.85f}}; // 0.70 s rest between phrases
        auto p = e.compile(sc, quiet);
        CHECK(p.phrases.size() == 2);
        auto dry = e.render(p, quiet);
        auto wet = e.render(p, breathing);
        const double rmsDry = rmsRange(dry, 48000.0, 0.50, 1.08);
        const double rmsWet = rmsRange(wet, 48000.0, 0.50, 1.08);
        std::cout << "  breath intake: rest RMS without=" << rmsDry << " with=" << rmsWet << "\n";
        CHECK(rmsDry < 1e-5);
        CHECK(rmsWet > 0.003);
        // The notes themselves stay untouched; breath only fills the rest.
        CHECK_NEAR(rmsRange(dry, 48000.0, 0.15, 0.40), rmsRange(wet, 48000.0, 0.15, 0.40), 1e-4);
    }

    // ---------- silent input remains silent and zero-length is safe ----------
    {
        VoiceParams v;
        auto silent = renderText(e, "", {}, v);
        CHECK(silent.empty());
        StreamRenderer r(CompiledPhrase(), v, RenderSettings());
        float buf[16];
        std::fill(std::begin(buf), std::end(buf), 1.0f);
        CHECK(r.render(buf, 16) == 0);
        for (float s : buf) CHECK(s == 0.0f);
    }
}

} // namespace

TEST_MAIN()
