// VoxCore parametric singing synthesizer (prototype).
//
// Signal flow:
//   text/MIDI timeline -> 500 Hz control frames -> glottal source + aspiration
//   + subharmonic source -> time-varying formant tract -> static timbre EQ ->
//   mixed with consonant frication -> DC blocker -> dry mono output.
//
// The control-rate blocks (articulation, glottal shape, noise, vibrato) are
// deliberately separated from the DSP so learned models can replace their
// heuristics later without touching the renderer.

#include "voxcore/engine.h"
#include "voxcore/phonemes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace vox {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kControlRate = 500.0;
// 0 = parallel band-pass formant bank, 1 = all-pole Klatt cascade.
// Kept switchable while the prototype's intelligibility/timbre is being tuned.
#ifndef VOX_TRACT_MODE
#define VOX_TRACT_MODE 1
#endif
constexpr int kTractMode = VOX_TRACT_MODE;
constexpr double kTractGain = (kTractMode == 1) ? 0.07 : 0.95; // output scaling of the formant tract
constexpr double kNoiseTractComp = (kTractMode == 1) ? 0.17 : 0.22; // frication bypasses the tract
constexpr double kAirBypass = 0.10;      // dry high-frequency breath layer after the tract
constexpr double kHfBypass = 0.0;       // direct high-passed glottal source ("radiation" path)
constexpr double kHfCutoff = 1700.0;     // Hz, first-order high-pass on the bypass path
// Hybrid high-frequency enhancement for the cascade tract. The cascade gives
// clear F1/F2 cues; a second, brighter pulse feeds broad F3/F4/F5 bands and a
// high-passed direct path, restoring the 2.5-10 kHz energy the cascade loses.
constexpr double kHfEnhGain = 0.22;
constexpr double kHfDirectMix = 0.20;
constexpr double kPulseScaleBright = 0.095;
constexpr double kHhTractScale = 0.08;   // white noise level for /h/ injected at the glottis
constexpr double kPulseScale = 0.11;
constexpr float kFormant4Base = 3400.0f;
constexpr float kFormant5Base = 4400.0f;

inline double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }
inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
inline double lerpd(double a, double b, double t) { return a + (b - a) * t; }
inline double smoothstep01(double x) {
    x = clampd(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

struct Rng {
    uint64_t state = 0x123456789ABCDEF0ull;
    explicit Rng(uint64_t seed = 1) { state = seed ? seed : 0x9E3779B97F4A7C15ull; }
    uint32_t nextU32() {
        uint64_t x = state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state = x;
        return static_cast<uint32_t>((x * 2685821657736338717ull) >> 32);
    }
    double noise() { // triangular-ish, unit-ish variance, range -1..1
        const double a = static_cast<double>(nextU32()) * (2.0 / 4294967295.0) - 1.0;
        const double b = static_cast<double>(nextU32()) * (2.0 / 4294967295.0) - 1.0;
        return 0.70710678 * (a + b);
    }
    double uniform01() { return static_cast<double>(nextU32()) / 4294967295.0; }
};

inline uint32_t hashMix(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
inline double hashPhase(uint32_t seed, int index, uint32_t salt) {
    const uint32_t h = hashMix(seed ^ (static_cast<uint32_t>(index) * 0x9E3779B1u) ^ (salt * 0x85EBCA6Bu));
    return static_cast<double>(h) * (kTwoPi / 4294967296.0);
}
inline double hashSigned(uint32_t seed, int index, uint32_t salt) {
    const uint32_t h = hashMix(seed ^ (static_cast<uint32_t>(index) * 0x9E3779B1u) ^ (salt * 0x85EBCA6Bu));
    return static_cast<double>(h) / 2147483648.0 - 1.0;
}

struct KeyCurve {
    std::vector<std::pair<double, float>> keys;

    void add(double t, float v) { keys.emplace_back(t, v); }

    void finalize() {
        std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        size_t w = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            if (w > 0 && std::abs(keys[i].first - keys[w - 1].first) < 1e-9) {
                keys[w - 1].second = keys[i].second;
            } else {
                keys[w++] = keys[i];
            }
        }
        keys.resize(w);
    }

    float eval(double t) const {
        if (keys.empty()) return 0.0f;
        if (t <= keys.front().first) return keys.front().second;
        if (t >= keys.back().first) return keys.back().second;
        auto it = std::lower_bound(keys.begin(), keys.end(), t,
                                   [](const std::pair<double, float>& p, double value) { return p.first < value; });
        if (it == keys.begin()) return it->second;
        const auto& prev = *(it - 1);
        const double span = it->first - prev.first;
        if (span <= 1e-12) return it->second;
        const double a = (t - prev.first) / span;
        return static_cast<float>(prev.second + (it->second - prev.second) * a);
    }
};

void smoothGaussian(std::vector<float>& a, double sigma_frames) {
    if (a.empty() || sigma_frames <= 0.05) return;
    const int radius = static_cast<int>(std::ceil(3.0 * sigma_frames));
    std::vector<float> kernel(static_cast<size_t>(2 * radius + 1));
    double sum = 0.0;
    for (int i = -radius; i <= radius; ++i) {
        const double w = std::exp(-0.5 * (static_cast<double>(i) / sigma_frames) * (static_cast<double>(i) / sigma_frames));
        kernel[static_cast<size_t>(i + radius)] = static_cast<float>(w);
        sum += w;
    }
    for (float& w : kernel) w = static_cast<float>(w / sum);
    std::vector<float> out(a.size(), 0.0f);
    const int n = static_cast<int>(a.size());
    for (int i = 0; i < n; ++i) {
        double acc = 0.0;
        for (int j = -radius; j <= radius; ++j) {
            const int idx = std::min(n - 1, std::max(0, i + j));
            acc += a[static_cast<size_t>(idx)] * kernel[static_cast<size_t>(j + radius)];
        }
        out[static_cast<size_t>(i)] = static_cast<float>(acc);
    }
    a.swap(out);
}

struct NoiseSeg {
    double start = 0.0;
    double end = 0.0;
    float gain = 0.0f;
    float center = 2500.0f;
    float q = 1.0f;
    double attack = 0.01;
    double release = 0.01;
};

struct ControlFrame {
    float f0 = 220.0f;
    float voiced = 0.0f;      // smoothed voiced excitation target
    float f1 = 500.0f, f2 = 1500.0f, f3 = 2500.0f, f4 = kFormant4Base, f5 = kFormant5Base;
    float noise_gain = 0.0f;
    float noise_center = 2500.0f;
    float noise_q = 1.0f;
    float effort = 0.5f;
    float artic = 0.0f;       // phrase fades and repeated-note dips
    float nasal_depth = 0.0f; // automatic antiformant for nasal consonants
    float nasal_freq = 1800.0f;
    float hh_gain = 0.0f;     // /h/: broadband glottal noise shaped by the tract
};

struct ControlTrack {
    std::vector<ControlFrame> frames;
    double duration = 0.0;
    size_t total_frames = 0;
};

struct BiquadCoef { double b0 = 0.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };
struct ResonatorCoef { double A = 1.0, B = 0.0, C = 0.0; };

ResonatorCoef klattCoef(double f, double bw, double sr) {
    f = clampd(f, 60.0, sr * 0.45);
    bw = clampd(bw, 30.0, sr * 0.2);
    const double r = std::exp(-kPi * bw / sr);
    const double b = 2.0 * r * std::cos(kTwoPi * f / sr);
    const double c = -r * r;
    ResonatorCoef out;
    out.B = b;
    out.C = c;
    out.A = 1.0 - b - c;
    return out;
}

BiquadCoef rbjBandpass(double f, double q, double sr) {
    f = clampd(f, 80.0, sr * 0.45);
    q = clampd(q, 0.25, 12.0);
    const double w0 = kTwoPi * f / sr;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a0 = 1.0 + alpha;
    BiquadCoef c;
    c.b0 = alpha / a0;
    c.b1 = 0.0;
    c.b2 = -alpha / a0;
    c.a1 = -2.0 * std::cos(w0) / a0;
    c.a2 = (1.0 - alpha) / a0;
    return c;
}

BiquadCoef rbjPeaking(double f, double q, double gain_db, double sr) {
    f = clampd(f, 100.0, sr * 0.42);
    q = clampd(q, 0.25, 12.0);
    if (std::abs(gain_db) < 1e-6) return BiquadCoef{1.0, 0.0, 0.0, 0.0, 0.0};
    const double A = std::pow(10.0, gain_db / 40.0);
    const double w0 = kTwoPi * f / sr;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double c = std::cos(w0);
    const double a0 = 1.0 + alpha / A;
    BiquadCoef out;
    out.b0 = (1.0 + alpha * A) / a0;
    out.b1 = (-2.0 * c) / a0;
    out.b2 = (1.0 - alpha * A) / a0;
    out.a1 = (-2.0 * c) / a0;
    out.a2 = (1.0 - alpha / A) / a0;
    return out;
}

// Bright glottal flow derivative used only for the high-frequency enhancement
// path in cascade mode. The closing branch reaches zero flow with a non-zero
// slope, so the derivative jumps at closure: a rich upper-harmonic source.
double glottalDerivativeBright(double p, double oq, double skew) {
    if (p >= oq) return 0.0;
    const double tp = oq * skew;
    if (p < tp) {
        const double x = p / tp;
        return (6.0 * x - 6.0 * x * x) / tp;
    }
    const double tf = oq - tp;
    const double x = (p - tp) / tf;
    return (-2.0 * x) / tf;
}

// Smooth glottal flow derivative for the main cascade path. Its taper gives
// clear, non-buzzy low/mid harmonics; on its own it is too dull above 2.5 kHz,
// which the bright enhancement path compensates for.
double glottalDerivative(double p, double oq, double skew) {
    if (p >= oq) return 0.0;
    const double tp = oq * skew;
    if (p < tp) {
        return (0.5 * kPi / tp) * std::sin(kPi * p / tp);
    }
    const double tf = oq - tp;
    return -(0.5 * kPi / tf) * std::sin(kPi * (p - tp) / tf);
}

struct StaticBiquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    double process(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x;
        y2 = y1; y1 = y;
        return y;
    }

    static StaticBiquad normalize(double b0, double b1, double b2, double a0, double a1, double a2) {
        StaticBiquad f;
        f.b0 = b0 / a0; f.b1 = b1 / a0; f.b2 = b2 / a0;
        f.a1 = a1 / a0; f.a2 = a2 / a0;
        return f;
    }
    static StaticBiquad peaking(double sr, double f0, double q, double gain_db) {
        if (std::abs(gain_db) < 1e-6) return {};
        const double A = std::pow(10.0, gain_db / 40.0);
        const double w0 = kTwoPi * clampd(f0, 20.0, sr * 0.45) / sr;
        const double alpha = std::sin(w0) / (2.0 * q);
        const double c = std::cos(w0);
        return normalize(1 + alpha * A, -2 * c, 1 - alpha * A,
                         1 + alpha / A, -2 * c, 1 - alpha / A);
    }
    static StaticBiquad lowShelf(double sr, double f0, double gain_db) {
        if (std::abs(gain_db) < 1e-6) return {};
        const double A = std::pow(10.0, gain_db / 40.0);
        const double w0 = kTwoPi * clampd(f0, 20.0, sr * 0.45) / sr;
        const double alpha = std::sin(w0) / (2.0 * 0.70710678);
        const double c = std::cos(w0);
        const double s = 2.0 * std::sqrt(A) * alpha;
        return normalize(A * ((A + 1) - (A - 1) * c + s),
                         2 * A * ((A - 1) - (A + 1) * c),
                         A * ((A + 1) - (A - 1) * c - s),
                         (A + 1) + (A - 1) * c + s,
                         -2 * ((A - 1) + (A + 1) * c),
                         (A + 1) + (A - 1) * c - s);
    }
    static StaticBiquad highShelf(double sr, double f0, double gain_db) {
        if (std::abs(gain_db) < 1e-6) return {};
        const double A = std::pow(10.0, gain_db / 40.0);
        const double w0 = kTwoPi * clampd(f0, 20.0, sr * 0.45) / sr;
        const double alpha = std::sin(w0) / (2.0 * 0.70710678);
        const double c = std::cos(w0);
        const double s = 2.0 * std::sqrt(A) * alpha;
        return normalize(A * ((A + 1) + (A - 1) * c + s),
                         -2 * A * ((A - 1) + (A + 1) * c),
                         A * ((A + 1) + (A - 1) * c - s),
                         (A + 1) - (A - 1) * c + s,
                         2 * ((A - 1) - (A + 1) * c),
                         (A + 1) - (A - 1) * c - s);
    }
};

struct NoteInfo {
    int first_phone = -1;
    int last_phone = -1;
};

// ---------------------------------------------------------------------------
// Control planning
// ---------------------------------------------------------------------------

ControlTrack buildControlTrack(const CompiledPhrase& phrase, const VoiceParams& v, RenderSettings rs) {
    ControlTrack track;
    track.duration = std::max(0.0, phrase.duration);
    if (phrase.empty() || track.duration <= 1e-6) return track;

    track.total_frames = static_cast<size_t>(std::ceil(track.duration * rs.sample_rate));
    const int n = static_cast<int>(std::ceil(track.duration * kControlRate)) + 2;
    const double dt = 1.0 / kControlRate;

    KeyCurve kf1, kf2, kf3, kvoiced, knasalDepth, knasalFreq;
    kvoiced.add(0.0, 0.0f);
    kvoiced.add(track.duration, 0.0f);
    knasalDepth.add(0.0, 0.0f);
    knasalDepth.add(track.duration, 0.0f);
    std::vector<NoiseSeg> noises;
    std::vector<NoiseSeg> hhNoises; // /h/ noise goes through the formant tract, not the bypass

    auto addFormantHold = [&](KeyCurve& c, double t0, double t1, float value) {
        c.add(t0, value);
        const double edge = std::min(0.02, (t1 - t0) * 0.25);
        c.add(std::max(t0, t1 - edge), value);
    };
    auto addNoise = [&](double a, double b, float gain, float center, float q, double attack, double release) {
        if (b <= a + 1e-6 || gain <= 1e-5f) return;
        NoiseSeg s;
        s.start = a; s.end = b; s.gain = gain; s.center = center; s.q = q;
        const double d = b - a;
        s.attack = clampd(attack, 0.0005, d * 0.45);
        s.release = clampd(release, 0.0005, d * 0.45);
        noises.push_back(s);
    };

    const int phoneCount = static_cast<int>(phrase.phones.size());
    for (int pi = 0; pi < phoneCount; ++pi) {
        const PhoneEvent& ev = phrase.phones[static_cast<size_t>(pi)];
        const PhoneData& pd = phoneData(static_cast<Phoneme>(ev.phoneme));
        const double t0 = ev.start, t1 = ev.end, dur = t1 - t0;
        if (dur <= 1e-9) continue;
        const double edge = std::min(0.02, dur * 0.25);
        const bool nextContiguous = (pi + 1 < phoneCount) && (phrase.phones[static_cast<size_t>(pi + 1)].start - t1 < 1e-6);

        // ---- formant targets ----
        if (pd.vowel) {
            if (pd.diphthong && !ev.melisma_hold) {
                kf1.add(t0, pd.f1a); kf2.add(t0, pd.f2a); kf3.add(t0, pd.f3a);
                const double holdA = t0 + 0.25 * dur;
                kf1.add(holdA, pd.f1a); kf2.add(holdA, pd.f2a); kf3.add(holdA, pd.f3a);
                // Leave roughly the last third for the off-glide hold; a
                // 16th-note diphthong still needs an audible second target.
                const double move = t0 + 0.72 * dur;
                kf1.add(move, pd.f1b); kf2.add(move, pd.f2b); kf3.add(move, pd.f3b);
                const double holdEnd = std::max(move, t1 - edge);
                kf1.add(holdEnd, pd.f1b); kf2.add(holdEnd, pd.f2b); kf3.add(holdEnd, pd.f3b);
            } else if (pd.diphthong && ev.melisma_hold) {
                addFormantHold(kf1, t0, t1, pd.f1b);
                addFormantHold(kf2, t0, t1, pd.f2b);
                addFormantHold(kf3, t0, t1, pd.f3b);
            } else {
                addFormantHold(kf1, t0, t1, pd.f1a);
                addFormantHold(kf2, t0, t1, pd.f2a);
                addFormantHold(kf3, t0, t1, pd.f3a);
            }
        } else {
            addFormantHold(kf1, t0, t1, pd.f1a);
            addFormantHold(kf2, t0, t1, pd.f2a);
            addFormantHold(kf3, t0, t1, pd.f3a);
        }

        // ---- voiced excitation targets ----
        switch (pd.cls) {
            case PhoneClass::Vowel:
            case PhoneClass::Nasal:
            case PhoneClass::Liquid:
            case PhoneClass::Glide:
                kvoiced.add(t0, pd.voiced_gain);
                kvoiced.add(std::max(t0, t1 - edge), pd.voiced_gain);
                break;
            case PhoneClass::Fricative:
                kvoiced.add(t0, pd.voiced_gain);
                kvoiced.add(std::max(t0, t1 - edge), pd.voiced_gain);
                if (pd.id == Phoneme::HH) {
                    // English /h/ is a voiceless vowel: broadband glottal noise
                    // that must be shaped by the following vowel's formants,
                    // otherwise it sounds like generic hiss and words such as
                    // "here" or "higher" lose their onset.
                    NoiseSeg hs;
                    hs.start = t0; hs.end = t1; hs.gain = pd.fric_gain;
                    hs.center = pd.fric_center; hs.q = pd.fric_q;
                    hs.attack = clampd(0.014, 0.0005, dur * 0.35);
                    hs.release = clampd(0.022, 0.0005, dur * 0.40);
                    hhNoises.push_back(hs);
                } else {
                    addNoise(t0, t1, pd.fric_gain, pd.fric_center, pd.fric_q,
                             std::min(0.012, 0.20 * dur), std::min(0.018, 0.25 * dur));
                }
                break;
            case PhoneClass::Stop: {
                kvoiced.add(t0, pd.voiced_gain);
                kvoiced.add(std::max(t0, t1 - edge), pd.voiced_gain);
                const double cEnd = t0 + pd.closure_frac * dur;
                const double burstDur = std::min(0.018, 0.20 * dur);
                addNoise(cEnd, std::min(t1, cEnd + burstDur), pd.burst_gain, pd.burst_center, pd.burst_q,
                         0.002, std::min(0.005, burstDur * 0.4));
                if (pd.asp_gain > 0.0f) {
                    const double aStart = cEnd + burstDur * 0.45;
                    const double rest = t1 - aStart;
                    if (rest > 0.004) {
                        addNoise(aStart, t1, pd.asp_gain, pd.asp_center, pd.asp_q,
                                 std::min(0.007, 0.25 * rest), std::min(0.02, 0.3 * rest));
                    }
                }
                break;
            }
            case PhoneClass::Affricate: {
                const double cEnd = t0 + pd.closure_frac * dur;
                const double burstDur = std::min(0.012, 0.15 * dur);
                if (pd.voiced) {
                    const float bar = 0.08f;
                    const double fricAt = std::min(t1 - edge, cEnd + std::min(0.008, 0.15 * dur));
                    kvoiced.add(t0, bar);
                    kvoiced.add(cEnd, bar);
                    kvoiced.add(fricAt, pd.voiced_gain);
                    kvoiced.add(std::max(fricAt, t1 - edge), pd.voiced_gain);
                } else {
                    kvoiced.add(t0, 0.0f);
                    kvoiced.add(std::max(t0, t1 - edge), 0.0f);
                }
                addNoise(cEnd, std::min(t1, cEnd + burstDur), pd.burst_gain, pd.burst_center, pd.burst_q,
                         0.002, std::min(0.004, burstDur * 0.4));
                const double fStart = cEnd + burstDur * 0.25;
                const double fDur = t1 - fStart;
                if (fDur > 0.004) {
                    addNoise(fStart, t1, pd.fric_gain, pd.fric_center, pd.fric_q,
                             std::min(0.006, 0.2 * fDur), std::min(0.014, 0.25 * fDur));
                }
                break;
            }
            case PhoneClass::Silence:
                break;
        }
        // Nasal murmur antiformant (spectral zero). It is active only on nasal
        // consonants and is smoothed into neighbouring vowels, giving the
        // low-frequency murmur + "hollow" mid-band that distinguishes /n/ from
        // /l/ and helps words like "night" stay intelligible.
        if (pd.nasal_depth > 1e-4f) {
            knasalDepth.add(t0, pd.nasal_depth);
            knasalDepth.add(std::max(t0, t1 - edge), pd.nasal_depth);
            knasalFreq.add(t0, pd.nasal_zero > 1.0f ? pd.nasal_zero : 1800.0f);
            knasalFreq.add(std::max(t0, t1 - edge), pd.nasal_zero > 1.0f ? pd.nasal_zero : 1800.0f);
            const bool nextNasal = (pi + 1 < phoneCount) &&
                                   (phoneData(static_cast<Phoneme>(phrase.phones[static_cast<size_t>(pi + 1)].phoneme)).nasal_depth > 1e-4f);
            if (!nextNasal) knasalDepth.add(t1, 0.0f);
        }

        // Close the voiced envelope at the end of a phrase or before a rest.
        if (!nextContiguous) {
            kvoiced.add(t1, 0.0f);
        }
    }
    // Breath intakes in real rests. They are noise segments, never phonemes,
    // and only appear before phrases that are preceded by enough silence.
    if (v.breath_intake > 1e-3f) {
        for (size_t pi = 0; pi < phrase.phrases.size(); ++pi) {
            const PhraseSpan& pf = phrase.phrases[pi];
            const double prevEnd = (pi == 0) ? 0.0 : phrase.phrases[pi - 1].end;
            const double gap = pf.start - prevEnd;
            if (gap < 0.28) continue;
            const double inhaleEnd = pf.start - 0.045;
            const double inhaleDur = clampd(gap * 0.55, 0.16, 0.38);
            const double inhaleStart = std::max(prevEnd + 0.02, inhaleEnd - inhaleDur);
            if (inhaleEnd - inhaleStart < 0.10) continue;
            addNoise(inhaleStart, inhaleEnd, 0.55f * clampf(v.breath_intake, 0.0f, 1.0f),
                     1700.0f, 0.55f, std::min(0.10, 0.35 * (inhaleEnd - inhaleStart)),
                     std::min(0.08, 0.30 * (inhaleEnd - inhaleStart)));
        }
    }

    kf1.finalize(); kf2.finalize(); kf3.finalize(); kvoiced.finalize();
    knasalDepth.finalize(); knasalFreq.finalize();

    std::vector<float> f1(static_cast<size_t>(n), 500.0f);
    std::vector<float> f2(static_cast<size_t>(n), 1500.0f);
    std::vector<float> f3(static_cast<size_t>(n), 2500.0f);
    std::vector<float> voiced(static_cast<size_t>(n), 0.0f);
    std::vector<float> noiseGain(static_cast<size_t>(n), 0.0f);
    std::vector<float> noiseCNum(static_cast<size_t>(n), 0.0f);
    std::vector<float> noiseQNum(static_cast<size_t>(n), 0.0f);
    std::vector<float> hhGain(static_cast<size_t>(n), 0.0f);
    std::vector<float> effort(static_cast<size_t>(n), clampf(v.base_effort, 0.05f, 1.0f));
    std::vector<float> artic(static_cast<size_t>(n), 0.0f);
    std::vector<float> f0(static_cast<size_t>(n), 220.0f);
    std::vector<float> nasalDepth(static_cast<size_t>(n), 0.0f);
    std::vector<float> nasalFreq(static_cast<size_t>(n), 1800.0f);

    for (int k = 0; k < n; ++k) {
        const double t = k * dt;
        f1[static_cast<size_t>(k)] = kf1.eval(t);
        f2[static_cast<size_t>(k)] = kf2.eval(t);
        f3[static_cast<size_t>(k)] = kf3.eval(t);
        voiced[static_cast<size_t>(k)] = clampf(kvoiced.eval(t), 0.0f, 1.5f);
        nasalDepth[static_cast<size_t>(k)] = clampf(knasalDepth.eval(t), 0.0f, 1.0f);
        nasalFreq[static_cast<size_t>(k)] = knasalFreq.eval(t) > 1.0f ? knasalFreq.eval(t) : 1800.0f;
    }

    // Noise segments are accumulated per frame (overlapping segments add).
    for (const NoiseSeg& s : noises) {
        const int a = std::max(0, static_cast<int>(std::floor(s.start * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil(s.end * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double t = k * dt;
            if (t < s.start - 1e-9 || t > s.end + 1e-9) continue;
            const double ea = (s.attack > 1e-9) ? smoothstep01((t - s.start) / s.attack) : 1.0;
            const double er = (s.release > 1e-9) ? smoothstep01((s.end - t) / s.release) : 1.0;
            const double env = ea * er;
            if (env <= 0.0) continue;
            const size_t kk = static_cast<size_t>(k);
            noiseGain[kk] += s.gain * static_cast<float>(env);
            noiseCNum[kk] += static_cast<float>(s.gain * env * s.center);
            noiseQNum[kk] += static_cast<float>(s.gain * env * s.q);
        }
    }
    for (int k = 0; k < n; ++k) {
        if (noiseGain[static_cast<size_t>(k)] > 1e-6f) {
            noiseCNum[static_cast<size_t>(k)] /= noiseGain[static_cast<size_t>(k)];
            noiseQNum[static_cast<size_t>(k)] /= noiseGain[static_cast<size_t>(k)];
        } else {
            noiseCNum[static_cast<size_t>(k)] = 2500.0f;
            noiseQNum[static_cast<size_t>(k)] = 1.0f;
        }
    }
    // /h/ aspiration envelope is kept separate: it feeds the tract input.
    for (const NoiseSeg& s : hhNoises) {
        const int a = std::max(0, static_cast<int>(std::floor(s.start * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil(s.end * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double t = k * dt;
            if (t < s.start - 1e-9 || t > s.end + 1e-9) continue;
            const double ea = (s.attack > 1e-9) ? smoothstep01((t - s.start) / s.attack) : 1.0;
            const double er = (s.release > 1e-9) ? smoothstep01((s.end - t) / s.release) : 1.0;
            const double env = ea * er;
            if (env > 0.0) hhGain[static_cast<size_t>(k)] += s.gain * static_cast<float>(env);
        }
    }

    // Coarticulation smoothing of formant trajectories. Diphthong targets and
    // consonant loci stay where the compiler put them; only the transitions
    // are rounded. Less crisp articulation -> wider window.
    const double art = clampd(v.articulation, 0.0, 1.0);
    double avgNoteDur = 0.4;
    if (!phrase.notes.empty()) {
        double sum = 0.0;
        for (const auto& pn : phrase.notes) sum += (pn.end - pn.start);
        avgNoteDur = sum / static_cast<double>(phrase.notes.size());
    }
    // Fast syllabic passages get a narrower coarticulation window, otherwise
    // 16th-note consonants and vowel targets smear into each other.
    const double speedFactor = clampd(avgNoteDur / 0.40, 0.65, 1.0);
    const double sigma_sec = clampd(lerpd(0.026, 0.0085, art) * speedFactor, 0.0065, 0.028);
    const double sigma_frames = sigma_sec * kControlRate;
    smoothGaussian(f1, sigma_frames);
    smoothGaussian(f2, sigma_frames);
    smoothGaussian(f3, sigma_frames);
    smoothGaussian(nasalDepth, 0.016 * kControlRate);
    smoothGaussian(nasalFreq, 0.012 * kControlRate);

    // Note-level effort and phrase/re-articulation envelope.
    std::vector<NoteInfo> noteInfo(phrase.notes.size());
    for (int pi = 0; pi < phoneCount; ++pi) {
        const PhoneEvent& ev = phrase.phones[static_cast<size_t>(pi)];
        if (ev.note >= 0 && ev.note < static_cast<int>(noteInfo.size())) {
            if (noteInfo[static_cast<size_t>(ev.note)].first_phone < 0)
                noteInfo[static_cast<size_t>(ev.note)].first_phone = pi;
            noteInfo[static_cast<size_t>(ev.note)].last_phone = pi;
        }
    }

    for (const PhraseSpan& ps : phrase.phrases) {
        const double fadeIn = 0.006;
        const double fadeOut = 0.020;
        const int a = std::max(0, static_cast<int>(std::floor(ps.start * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil(ps.end * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double t = k * dt;
            if (t < ps.start - 1e-9 || t > ps.end + 1e-9) continue;
            double env = 1.0;
            if (t < ps.start + fadeIn) env *= smoothstep01((t - ps.start) / fadeIn);
            if (t > ps.end - fadeOut) env *= smoothstep01((ps.end - t) / fadeOut);
            artic[static_cast<size_t>(k)] = static_cast<float>(env);
        }
    }

    for (int ni = 0; ni < static_cast<int>(phrase.notes.size()); ++ni) {
        const PerformanceNote& pn = phrase.notes[static_cast<size_t>(ni)];
        const double eff = clampd(static_cast<double>(v.base_effort) +
                                  static_cast<double>(v.dynamics) * (static_cast<double>(pn.velocity) - 0.70) * 0.95,
                                  0.15, 1.0);
        const int a = std::max(0, static_cast<int>(std::floor(pn.start * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil(pn.end * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double t = k * dt;
            if (t >= pn.start - 1e-9 && t <= pn.end + 1e-9) {
                effort[static_cast<size_t>(k)] = static_cast<float>(eff);
            }
        }
    }
    smoothGaussian(effort, 0.012 * kControlRate);

    // Re-articulation dips at note boundaries where a vowel follows a vowel.
    for (int ni = 1; ni < static_cast<int>(phrase.notes.size()); ++ni) {
        const PerformanceNote& prev = phrase.notes[static_cast<size_t>(ni - 1)];
        const PerformanceNote& cur = phrase.notes[static_cast<size_t>(ni)];
        if (cur.melisma) continue;
        if (cur.start - prev.end > 0.02) continue;
        const int lp = noteInfo[static_cast<size_t>(ni - 1)].last_phone;
        const int fp = noteInfo[static_cast<size_t>(ni)].first_phone;
        if (lp < 0 || fp < 0) continue;
        const PhoneData& prevPd = phoneData(static_cast<Phoneme>(phrase.phones[static_cast<size_t>(lp)].phoneme));
        const PhoneData& curPd = phoneData(static_cast<Phoneme>(phrase.phones[static_cast<size_t>(fp)].phoneme));
        if (!(prevPd.vowel && curPd.vowel)) continue; // consonant-initial notes have their own attack
        const double re = clampd(v.rearticulation, 0.0, 1.0);
        const double typeScale = (cur.repeated || cur.midi == prev.midi) ? 1.0 : 0.45;
        const double depth = 0.60 * re * typeScale;
        const double sigma = 0.006 + 0.020 * re;
        const double boundary = cur.start;
        const int a = std::max(0, static_cast<int>(std::floor((boundary - 4.0 * sigma) * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil((boundary + 4.0 * sigma) * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double d = (k * dt - boundary) / sigma;
            const double dip = depth * std::exp(-0.5 * d * d);
            artic[static_cast<size_t>(k)] *= static_cast<float>(1.0 - dip);
        }
    }

    // Phrase arcs and per-note micro-dynamics. Without these, a held vowel is
    // a flat organ-like tone; a small mid-phrase swell and a short onset
    // emphasis make the line breathe while remaining predictable.
    for (const PhraseSpan& ps : phrase.phrases) {
        const double span = std::max(0.05, ps.end - ps.start);
        const int a = std::max(0, static_cast<int>(std::floor(ps.start * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil(ps.end * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double t = k * dt;
            if (t < ps.start || t > ps.end) continue;
            const double x = clampd((t - ps.start) / span, 0.0, 1.0);
            const double arc = 0.95 + 0.06 * std::pow(std::sin(kPi * x), 0.8);
            artic[static_cast<size_t>(k)] *= static_cast<float>(arc);
        }
    }
    for (const PerformanceNote& pn : phrase.notes) {
        const int a = std::max(0, static_cast<int>(std::floor(pn.start * kControlRate)));
        const int b = std::min(n - 1, static_cast<int>(std::ceil(pn.end * kControlRate)));
        for (int k = a; k <= b; ++k) {
            const double t = k * dt;
            if (t < pn.start || t > pn.end) continue;
            const double u = t - pn.start;
            const double contour = 1.0 + 0.035 * std::exp(-u / 0.055);
            artic[static_cast<size_t>(k)] *= static_cast<float>(contour);
        }
    }

    // F0 plan: note-local scoop/portamento, delayed vibrato, humanisation.
    const double glide_s = std::max(0.0, static_cast<double>(v.glide_ms)) / 1000.0;
    const double scoop_st = static_cast<double>(v.scoop_cents) / 100.0;
    const double vib_depth_st = clampd(v.vibrato_depth_st, 0.0, 3.0);
    const double vib_rate = clampd(v.vibrato_rate_hz, 2.0, 10.0);
    const double vib_delay = clampd(v.vibrato_delay_ms, 0.0, 600.0) / 1000.0;
    const double humanize = clampd(v.humanize, 0.0, 1.0);
    const double irr = clampd(v.vibrato_irregularity, 0.0, 1.0);

    // Each note starts from where the previous note actually ended (including
    // any vibrato/drift phase at its last frame), so legato boundaries have no
    // pitch discontinuity. Transitions are smooth-step glides of an
    // interval-dependent duration, not fast exponential snaps.
    std::vector<double> actualEndMidi(phrase.notes.size(), 0.0);
    for (int ni = 0; ni < static_cast<int>(phrase.notes.size()); ++ni) {
        const PerformanceNote& pn = phrase.notes[static_cast<size_t>(ni)];
        const double dur = pn.end - pn.start;
        // Keep note-to-note tuning offsets tiny: humanize should make the voice
        // breathe, not sound out of tune.
        const double offset_st = humanize * 1.2 * hashSigned(rs.seed, ni, 1) / 100.0;
        const double target = static_cast<double>(pn.midi) + offset_st;
        const bool hasPrev = (ni > 0);
        const bool legato = hasPrev && (pn.start - phrase.notes[static_cast<size_t>(ni - 1)].end < 0.02) &&
                            (pn.start - phrase.notes[static_cast<size_t>(ni - 1)].end > -0.02);
        const double startMidi = legato ? actualEndMidi[static_cast<size_t>(ni - 1)] : (target - scoop_st);
        const double interval = std::fabs(startMidi - target);
        // Later notes in a phrase that begin with a consonant still land on
        // pitch when the vowel starts; a new phrase scoops from the vowel onset.
        const double anchor = legato ? pn.start
                                     : clampd(pn.vowel_onset > 0.0 ? pn.vowel_onset : pn.start, pn.start, pn.end);
        const double glideDur = (glide_s < 5e-4) ? 0.0
                                : clampd(glide_s * (0.70 + 0.08 * interval), 0.025, 0.22);
        const double scoopDur = (std::fabs(scoop_st) < 1e-5) ? 0.0
                                : clampd(std::max(glide_s, 0.045) * (1.0 + 0.10 * std::fabs(scoop_st)), 0.045, 0.16);

        const double phS = hashPhase(rs.seed, ni, 2);
        const double phD = hashPhase(rs.seed, ni, 3);
        const double ph1 = hashPhase(rs.seed, ni, 4);
        const double ph2 = hashPhase(rs.seed, ni, 5);

        double lastTotalMidi = target;
        const int k0 = std::max(0, static_cast<int>(std::ceil(pn.start * kControlRate - 1e-9)));
        const int k1 = std::min(n - 1, static_cast<int>(std::floor(pn.end * kControlRate + 1e-9)));
        for (int k = k0; k <= k1; ++k) {
            const double t = k * dt;
            if (t < pn.start - 1e-9 || t > pn.end + 1e-9) continue;
            const double u = t - pn.start;
            double pitchMidi = target;
            if (legato) {
                const double g = (glideDur <= 1e-9) ? 1.0 : smoothstep01(u / glideDur);
                pitchMidi = startMidi + (target - startMidi) * g;
            } else {
                if (t < anchor) {
                    pitchMidi = startMidi;
                } else {
                    const double g = (scoopDur <= 1e-9) ? 1.0 : smoothstep01((t - anchor) / scoopDur);
                    pitchMidi = startMidi + (target - startMidi) * g;
                }
            }
            // Delayed, note-local vibrato. Short notes stay straight; longer
            // notes earn vibrato only after a gradual onset, so fast syllabic
            // passages do not wobble like a toy synth.
            double centsVib = 0.0;
            if (vib_depth_st > 1e-4 && (dur - vib_delay) > 0.25) {
                const double ramp = clampd(0.38 * (dur - vib_delay), 0.09, 0.28);
                const double env = smoothstep01((u - vib_delay) / ramp);
                if (env > 0.0) {
                    const double depthMod = 1.0 + irr * 0.24 * std::sin(kTwoPi * 0.29 * u + phD);
                    const double phase = kTwoPi * vib_rate * u + irr * 1.0 * std::sin(kTwoPi * 0.37 * u + phS);
                    centsVib = 50.0 * vib_depth_st * env * depthMod * std::sin(phase);
                }
            }
            // Subtle slow human drift (cents), well below one tenth of a semitone.
            const double drift = humanize * (1.4 * std::sin(kTwoPi * 0.31 * u + ph1) +
                                             0.6 * std::sin(kTwoPi * 0.73 * u + ph2));
            const double totalMidi = pitchMidi + (centsVib + drift) / 100.0;
            lastTotalMidi = totalMidi;
            f0[static_cast<size_t>(k)] = static_cast<float>(440.0 * std::pow(2.0, (totalMidi - 69.0) / 12.0));
        }
        actualEndMidi[static_cast<size_t>(ni)] = lastTotalMidi;
    }

    // Pitch-dependent formant tuning: on high notes F1 rises toward a harmonic
    // of the fundamental instead of leaving the voice thin. F2/F3 keep vowel
    // identity. This is deliberately conservative in the prototype.
    const double fscale = clampd(v.formant_size, 0.80, 1.20);
    const double tuneBase = (0.62 + 0.16 * clampd(v.register_bias, -1.0, 1.0)) * 0.80;
    track.frames.resize(static_cast<size_t>(n));
    for (int k = 0; k < n; ++k) {
        const size_t kk = static_cast<size_t>(k);
        ControlFrame& cf = track.frames[kk];
        cf.f0 = f0[kk];
        cf.voiced = voiced[kk];
        const double ff0 = f0[kk];
        const double tune = clampd((ff0 - 280.0) / 250.0, 0.0, 1.0) * tuneBase;
        double ff1 = f1[kk] * fscale;
        const double f2s = f2[kk] * fscale;
        const double f3s = f3[kk] * fscale;
        const double fTarget = 0.94 * ff0;
        if (fTarget > ff1) ff1 += (fTarget - ff1) * tune;
        cf.f1 = static_cast<float>(std::min(ff1, 1100.0 * fscale));
        cf.f2 = static_cast<float>(f2s);
        cf.f3 = static_cast<float>(f3s);
        cf.f4 = static_cast<float>(kFormant4Base * fscale);
        cf.f5 = static_cast<float>(kFormant5Base * fscale);
        cf.noise_gain = noiseGain[kk];
        cf.noise_center = noiseCNum[kk];
        cf.noise_q = noiseQNum[kk];
        cf.effort = effort[kk];
        cf.artic = artic[kk];
        cf.nasal_depth = nasalDepth[kk];
        cf.nasal_freq = nasalFreq[kk];
        cf.hh_gain = hhGain[kk];
    }
    return track;
}

} // namespace

// ---------------------------------------------------------------------------
// StreamRenderer
// ---------------------------------------------------------------------------

struct StreamRenderer::Impl {
    CompiledPhrase phrase;
    VoiceParams voice;
    RenderSettings settings;
    ControlTrack track;
    size_t pos = 0;

    Rng rng;
    uint64_t rngSeed = 1;

    // Glottal oscillators.
    double phase = 0.0;
    double subPhase = 0.0;
    double pitchMul = 1.0;
    double cycleShimmer = 1.0;
    uint64_t cycleCount = 0;

    // Aspiration noise shaping.
    double aspLp = 0.0;

    // Parallel formant bank: five independent band-passes summed with fixed
    // relative gains, plus a direct high-passed glottal ("radiation") path.
    std::array<double, 5> fx1{}, fx2{}, fy1{}, fy2{};
    std::array<double, 5> cy1{}, cy2{};
    double hfLp = 0.0;
    int cachedK = -1;
    std::array<BiquadCoef, 5> caF{}, cbF{};
    std::array<ResonatorCoef, 5> caR{}, cbR{};
    BiquadCoef caN{}, cbN{};
    double nx1 = 0.0, nx2 = 0.0, ny1 = 0.0, ny2 = 0.0;
    BiquadCoef caNas{}, cbNas{};
    double nasX1 = 0.0, nasX2 = 0.0, nasY1 = 0.0, nasY2 = 0.0;

    // Static timbre filters (voiced path).
    StaticBiquad bodyShelf, brightShelf, twangPeak, nasalPeak, nasalDip;
    double dcX1 = 0.0, dcY1 = 0.0;

    // Derived voice constants.
    double air = 0.2, roughness = 0.0, breathTone = 0.5, humanize = 0.35;
    double jitterCents = 0.0, shimmerAmt = 0.0;

    Impl(const CompiledPhrase& p, const VoiceParams& vIn, RenderSettings s)
        : phrase(p), voice(vIn), settings(s) {
        voice.clamp();
        if (settings.sample_rate < 8000.0) settings.sample_rate = 8000.0;
        if (settings.sample_rate > 192000.0) settings.sample_rate = 192000.0;
        settings.output_gain = clampf(settings.output_gain, 0.0f, 4.0f);
        if (settings.seed == 0) settings.seed = 1;
        rngSeed = (static_cast<uint64_t>(settings.seed) << 32) ^ 0x9E3779B97F4A7C15ull;
        rng = Rng(rngSeed ^ 0xD1B54A32D192ED03ull);

        track = buildControlTrack(phrase, voice, settings);

        air = clampd(voice.air, 0.0, 1.0);
        roughness = clampd(voice.roughness, 0.0, 1.0);
        breathTone = clampd(voice.breath_tone, 0.0, 1.0);
        humanize = clampd(voice.humanize, 0.0, 1.0);
        jitterCents = humanize * 2.0;
        shimmerAmt = humanize * 0.035;

        const double sr = settings.sample_rate;
        bodyShelf = StaticBiquad::lowShelf(sr, 180.0, (static_cast<double>(voice.body) - 0.5) * 8.0);
        brightShelf = StaticBiquad::highShelf(sr, 1800.0, 8.0 + (static_cast<double>(voice.brightness) - 0.5) * 12.0);
        twangPeak = StaticBiquad::peaking(sr, 3000.0, 1.1, static_cast<double>(voice.twang) * 7.0 - 1.0);
        nasalPeak = StaticBiquad::peaking(sr, 300.0, 1.0, static_cast<double>(voice.nasal) * 3.5);
        nasalDip = StaticBiquad::peaking(sr, 850.0, 0.8, -static_cast<double>(voice.nasal) * 4.5);
    }

    void computeCoefs(int k) {
        const int n = static_cast<int>(track.frames.size());
        if (n <= 0) return;
        const ControlFrame& a = track.frames[static_cast<size_t>(std::max(0, std::min(n - 1, k)))];
        const ControlFrame& b = track.frames[static_cast<size_t>(std::max(0, std::min(n - 1, k + 1)))];
        const double sr = settings.sample_rate;
        // Bandwidths of the parallel resonators. Upper formants are broad so
        // they add presence instead of acting as narrow, ringy filters.
        const double bws[5] = {
            80.0 + 40.0 * air, 105.0 + 20.0 * air, 175.0, 260.0, 360.0
        };
        const double fa[5] = {a.f1, a.f2, a.f3, a.f4, a.f5};
        const double fb[5] = {b.f1, b.f2, b.f3, b.f4, b.f5};
        const double cbws[5] = {
            70.0 + 55.0 * air, 90.0 + 20.0 * air, 120.0, 165.0, 220.0
        };
        for (int i = 0; i < 5; ++i) {
            const double qa = clampd(fa[i] / bws[i], 0.5, 11.0);
            const double qb = clampd(fb[i] / bws[i], 0.5, 11.0);
            caF[static_cast<size_t>(i)] = rbjBandpass(fa[i], qa, sr);
            cbF[static_cast<size_t>(i)] = rbjBandpass(fb[i], qb, sr);
            caR[static_cast<size_t>(i)] = klattCoef(fa[i], cbws[i], sr);
            cbR[static_cast<size_t>(i)] = klattCoef(fb[i], cbws[i], sr);
        }
        // Noise bandpass uses geometric interpolation of centre in Q space;
        // coefficients themselves are linearly interpolated per sample.
        const double cfa = clampd(a.noise_center, 120.0, sr * 0.42);
        const double cfb = clampd(b.noise_center, 120.0, sr * 0.42);
        const double qa = clampd(a.noise_q, 0.35, 4.0);
        const double qb = clampd(b.noise_q, 0.35, 4.0);
        caN = rbjBandpass(cfa, qa, sr);
        cbN = rbjBandpass(cfb, qb, sr);
        // Automatic nasal antiformant. Depth 0 gives an exact identity biquad,
        // so oral frames pass through untouched while interpolation morphs the
        // notch in and out smoothly around nasal consonants.
        caNas = rbjPeaking(a.nasal_freq, 2.4, -22.0 * static_cast<double>(a.nasal_depth), sr);
        cbNas = rbjPeaking(b.nasal_freq, 2.4, -22.0 * static_cast<double>(b.nasal_depth), sr);
    }

    size_t render(float* out, size_t frames) {
        if (!out) return 0;
        if (track.frames.size() < 2 || track.total_frames == 0) {
            std::fill(out, out + frames, 0.0f);
            return 0;
        }
        const size_t remaining = (pos < track.total_frames) ? (track.total_frames - pos) : 0;
        const size_t active = std::min(frames, remaining);
        const double sr = settings.sample_rate;
        const int nFrames = static_cast<int>(track.frames.size());
        const double outGain = static_cast<double>(settings.output_gain);
        const double aspCut = 1200.0 + 4500.0 * breathTone;
        const double aspLpCoef = 1.0 - std::exp(-kTwoPi * aspCut / sr);
        const double roughnessAmt = std::pow(roughness, 1.15);
        const double registerBias = clampd(voice.register_bias, -1.0, 1.0);
        const double bright = clampd(voice.brightness, 0.0, 1.0);
        const double twangAmt = clampd(voice.twang, 0.0, 1.0);
        const double airAmt = air;
        const double hfLpCoef = 1.0 - std::exp(-kTwoPi * kHfCutoff / sr);
        const double hfGain = kHfBypass * (0.70 + 0.60 * bright) * (1.0 + 0.25 * twangAmt);
        static constexpr double kFormantGains[5] = {1.00, 0.95, 0.62, 0.42, 0.30};
        (void)hfLpCoef; (void)hfGain;

        for (size_t i = 0; i < active; ++i) {
            const double fp = static_cast<double>(pos) * kControlRate / sr;
            int k = static_cast<int>(std::floor(fp));
            if (k < 0) k = 0;
            if (k > nFrames - 2) k = nFrames - 2;
            const double alpha = clampd(fp - static_cast<double>(k), 0.0, 1.0);
            if (k != cachedK) {
                computeCoefs(k);
                cachedK = k;
            }
            const ControlFrame& A = track.frames[static_cast<size_t>(k)];
            const ControlFrame& B = track.frames[static_cast<size_t>(k + 1)];
            const double f0 = lerpd(A.f0, B.f0, alpha);
            const double voiced = lerpd(A.voiced, B.voiced, alpha);
            const double artic = lerpd(A.artic, B.artic, alpha);
            const double noiseGain = lerpd(A.noise_gain, B.noise_gain, alpha);
            const double hhGain = lerpd(A.hh_gain, B.hh_gain, alpha);
            const double effort = lerpd(A.effort, B.effort, alpha);

            // --- glottal source ---
            const double oq = clampd(0.62 - 0.16 * (effort - 0.5) - 0.10 * (bright - 0.5)
                                     + 0.10 * (airAmt - 0.20) - 0.05 * registerBias, 0.30, 0.94);
            const double skew = clampd(0.70 + 0.12 * (bright - 0.5) - 0.03 * (airAmt - 0.20)
                                       + 0.02 * registerBias, 0.60, 0.84);

            if (f0 > 1.0) {
                phase += f0 * pitchMul / sr;
                if (phase >= 1.0) {
                    phase -= std::floor(phase);
                    ++cycleCount;
                    // cycle-to-cycle jitter and amplitude shimmer
                    const double j = rng.noise();
                    const double s = rng.noise();
                    pitchMul = std::pow(2.0, (j * jitterCents) / 1200.0);
                    cycleShimmer = 1.0 + s * shimmerAmt;
                }
                subPhase += 0.5 * f0 * pitchMul / sr;
                if (subPhase >= 1.0) subPhase -= std::floor(subPhase);
            }

            const double mainPulse = glottalDerivative(phase, oq, skew);
            double pulse = mainPulse;
            if (roughnessAmt > 1e-5) {
                // Period-doubling: a weaker pulse on the f0/2 grid plus
                // alternation of the main pulse gives a rough/fry layer.
                const double subPulse = glottalDerivative(subPhase, oq, skew);
                const double alt = (cycleCount & 1ull) ? (1.0 + 0.25 * roughnessAmt) : (1.0 - 0.25 * roughnessAmt);
                pulse = mainPulse * alt + subPulse * (0.42 * roughnessAmt);
            }
            const double periodicity = (1.0 - 0.18 * roughnessAmt);
            double src = pulse * kPulseScale * periodicity * cycleShimmer;

            const double voiceAmp = clampd(voiced, 0.0, 1.5) * clampd(artic, 0.0, 1.2) *
                                    (0.48 + 0.62 * effort);
            src *= voiceAmp;
            const double glottalSrc = src; // noise-free source for the HF radiation path
            // Brighter phase-locked pulse for the high-frequency enhancement.
            const double oqB = clampd(oq - 0.04, 0.30, 0.94);
            const double skewB = clampd(skew + 0.08, 0.62, 0.86);
            const double hfPulse = glottalDerivativeBright(phase, oqB, skewB);
            const double hfSrc = hfPulse * kPulseScaleBright * periodicity * cycleShimmer * voiceAmp;
            double hfEnh = 0.0;

            // Aspiration: high-passed noise added to the glottal source and
            // shaped by the same vocal tract.
            const double wn = rng.noise();
            aspLp += aspLpCoef * (wn - aspLp);
            const double aspHp = wn - aspLp;
            const double aspLevel = (0.018 + 0.58 * std::pow(airAmt, 1.5)) * (1.15 - 0.42 * effort);
            src += aspHp * (aspLevel * 0.42 * voiceAmp);
            // A dry high-frequency breath component after the tract keeps
            // "Air" audible on bright speakers where the cascade is steep.
            const double airBypass = aspHp * (kAirBypass * std::pow(airAmt, 1.3) * (0.50 + 0.70 * effort) * voiceAmp);
            // /h/: noise injected before the tract, so it takes the colour of
            // the following vowel instead of sounding like a bypass hiss.
            if (hhGain > 1e-5) {
                src += rng.noise() * (hhGain * kHhTractScale);
            }

            // --- time-varying formant tract ---
            double voicedOut = 0.0;
            if constexpr (kTractMode == 1) {
                // All-pole Klatt cascade: clear formant peaks and transitions,
                // but a steep high-frequency roll-off unless compensated.
                double x = src;
                for (int f = 0; f < 5; ++f) {
                    const size_t fi = static_cast<size_t>(f);
                    const double Acoef = lerpd(caR[fi].A, cbR[fi].A, alpha);
                    const double Bcoef = lerpd(caR[fi].B, cbR[fi].B, alpha);
                    const double Ccoef = lerpd(caR[fi].C, cbR[fi].C, alpha);
                    const double y = Acoef * x + Bcoef * cy1[fi] + Ccoef * cy2[fi];
                    cy2[fi] = cy1[fi];
                    cy1[fi] = y;
                    x = y;
                }
                voicedOut = x * kTractGain;

                // High-frequency enhancement: broad upper-formant bands
                // driven by the bright pulse, plus a direct high-passed path.
                double hfBands = 0.0;
                for (int f = 2; f < 5; ++f) {
                    const size_t fi = static_cast<size_t>(f);
                    const double b0 = lerpd(caF[fi].b0, cbF[fi].b0, alpha);
                    const double b2 = lerpd(caF[fi].b2, cbF[fi].b2, alpha);
                    const double a1 = lerpd(caF[fi].a1, cbF[fi].a1, alpha);
                    const double a2 = lerpd(caF[fi].a2, cbF[fi].a2, alpha);
                    const double y = b0 * hfSrc + b2 * fx2[fi] - a1 * fy1[fi] - a2 * fy2[fi];
                    fx2[fi] = fx1[fi];
                    fx1[fi] = hfSrc;
                    fy2[fi] = fy1[fi];
                    fy1[fi] = y;
                    hfBands += kFormantGains[f] * y;
                }
                hfLp += hfLpCoef * (hfSrc - hfLp);
                const double hfDirect = hfSrc - hfLp;
                const double hfGainNow = kHfEnhGain * (0.55 + 0.90 * bright) * (1.0 + 0.25 * twangAmt);
                hfEnh = (hfBands + kHfDirectMix * hfDirect) * hfGainNow;
            } else {
                // Parallel bank of five band-passes plus a direct high-passed
                // glottal "radiation" path. Each formant stays independent and
                // upper harmonics remain present.
                double bandSum = 0.0;
                for (int f = 0; f < 5; ++f) {
                    const size_t fi = static_cast<size_t>(f);
                    const double b0 = lerpd(caF[fi].b0, cbF[fi].b0, alpha);
                    const double b2 = lerpd(caF[fi].b2, cbF[fi].b2, alpha);
                    const double a1 = lerpd(caF[fi].a1, cbF[fi].a1, alpha);
                    const double a2 = lerpd(caF[fi].a2, cbF[fi].a2, alpha);
                    const double y = b0 * src + b2 * fx2[fi] - a1 * fy1[fi] - a2 * fy2[fi];
                    fx2[fi] = fx1[fi];
                    fx1[fi] = src;
                    fy2[fi] = fy1[fi];
                    fy1[fi] = y;
                    bandSum += kFormantGains[f] * y;
                }
                hfLp += hfLpCoef * (glottalSrc - hfLp);
                const double hfDirect = glottalSrc - hfLp;
                voicedOut = (bandSum + hfGain * hfDirect) * kTractGain;
            }
            // Nasal antiformant (transposed direct form I with interpolated
            // coefficients). When inactive this is an identity biquad.
            {
                const double b0 = lerpd(caNas.b0, cbNas.b0, alpha);
                const double b1 = lerpd(caNas.b1, cbNas.b1, alpha);
                const double b2 = lerpd(caNas.b2, cbNas.b2, alpha);
                const double a1 = lerpd(caNas.a1, cbNas.a1, alpha);
                const double a2 = lerpd(caNas.a2, cbNas.a2, alpha);
                const double ny = b0 * voicedOut + b1 * nasX1 + b2 * nasX2 - a1 * nasY1 - a2 * nasY2;
                nasX2 = nasX1; nasX1 = voicedOut;
                nasY2 = nasY1; nasY1 = ny;
                voicedOut = ny;
            }
            voicedOut = bodyShelf.process(voicedOut);
            voicedOut = brightShelf.process(voicedOut);
            voicedOut = twangPeak.process(voicedOut);
            voicedOut = nasalPeak.process(voicedOut);
            voicedOut = nasalDip.process(voicedOut);
            voicedOut += hfEnh;
            voicedOut += airBypass;

            // --- frication / burst noise ---
            double noiseOut = 0.0;
            if (noiseGain > 1e-5) {
                const double nn = rng.noise();
                const double b0 = lerpd(caN.b0, cbN.b0, alpha);
                const double b2 = lerpd(caN.b2, cbN.b2, alpha);
                const double a1 = lerpd(caN.a1, cbN.a1, alpha);
                const double a2 = lerpd(caN.a2, cbN.a2, alpha);
                const double y = b0 * nn + b2 * nx2 - a1 * ny1 - a2 * ny2;
                nx2 = nx1; nx1 = nn;
                ny2 = ny1; ny1 = y;
                noiseOut = y * noiseGain;
            }
            double mix = voicedOut + noiseOut * kNoiseTractComp;

            // DC blocker.
            const double dc = mix - dcX1 + 0.995 * dcY1;
            dcX1 = mix;
            dcY1 = dc;

            double y = dc * outGain;
            if (!std::isfinite(y)) y = 0.0;
            // Transparent below 0.98; a short tanh knee above it prevents hard
            // clipping on extreme parameter combinations without colouring
            // normal levels.
            const double ay = std::fabs(y);
            if (ay > 0.98) y = std::copysign(0.98 + 0.02 * std::tanh((ay - 0.98) / 0.02), y);
            out[i] = static_cast<float>(clampd(y, -1.0, 1.0));
            ++pos;
        }
        if (active < frames) {
            std::fill(out + active, out + frames, 0.0f);
        }
        return active;
    }
};

StreamRenderer::StreamRenderer(const CompiledPhrase& phrase, const VoiceParams& voice, RenderSettings settings)
    : impl_(std::make_unique<Impl>(phrase, voice, settings)) {}
StreamRenderer::~StreamRenderer() = default;
StreamRenderer::StreamRenderer(StreamRenderer&&) noexcept = default;
StreamRenderer& StreamRenderer::operator=(StreamRenderer&&) noexcept = default;

size_t StreamRenderer::totalFrames() const { return impl_->track.total_frames; }
size_t StreamRenderer::position() const { return impl_->pos; }
size_t StreamRenderer::render(float* out, size_t frames) { return impl_->render(out, frames); }

} // namespace vox
