#include "voxcore/lem_live.h"

#include "voxcore/phonemes.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

namespace vox {
namespace {

double onsetCap(PhoneClass cls) {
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

double codaCap(PhoneClass cls, const char* name) {
    switch (cls) {
        case PhoneClass::Stop: return 0.045;
        case PhoneClass::Affricate: return 0.055;
        case PhoneClass::Fricative: return 0.045;
        case PhoneClass::Nasal: return 0.045;
        case PhoneClass::Liquid:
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

constexpr double kPi = 3.14159265358979323846;

double smoothStep(double x) {
    if (x < 0.0) return 0.0;
    if (x > 1.0) return 1.0;
    return x * x * (3.0 - 2.0 * x);
}

// Slow micro-intonation used by the wavetable sustain (matches the offline
// prototype that was approved by ear).
double microCentsAt(const LemOptions& opt, double tt) {
    if (!opt.perf) return 0.0;
    const double scale = opt.microCents / 3.0;
    return scale * (3.0 * std::sin(2.0 * kPi * 0.37 * tt + 0.7) +
                    1.5 * std::sin(2.0 * kPi * 0.83 * tt + 1.1));
}

std::string lowerPhonemeName(Phoneme p) {
    std::string s = phonemeName(p);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

bool buildLemStreamTarget(const ScoreSyllable& syl, const LemOptions& opt,
                          const LemStreamNoteSpec& spec, LemTarget& out, std::string* error) {
    out = LemTarget{};
    out.wordStart = syl.wordStart;
    const int nph = static_cast<int>(syl.phones.size());
    if (nph == 0 || spec.duration <= 1e-4) {
        if (error) *error = "empty syllable";
        return false;
    }
    const int vpos = syl.vowel_pos;
    const double duration = spec.duration;
    const double preRoll = std::max(0.0, spec.preRoll);
    const double ctiming = 1.0;

    // Optional legato dummy note so buildLemF0 knows the previous pitch and
    // glides from it on the vowel anchor (the anticipated onset stays on the
    // previous pitch, like in the offline phrase renderer).
    if (spec.prevMidi >= 0) {
        LemNote pn;
        pn.start = std::max(0.0, preRoll - 0.1);
        pn.end = preRoll;
        pn.midi = spec.prevMidi;
        pn.vowel = preRoll;
        pn.velocity = spec.velocity;
        out.notes.push_back(pn);
    }
    const int curNote = static_cast<int>(out.notes.size());
    LemNote cn;
    cn.start = preRoll;
    cn.end = preRoll + duration;
    cn.midi = spec.midi;
    cn.vowel = preRoll;
    cn.velocity = spec.velocity;
    out.notes.push_back(cn);

    auto emit = [&](int idx, double t0, double t1, bool stressed) {
        LemPhone p;
        p.start = t0;
        p.end = t1;
        p.label = lowerPhonemeName(syl.phones[static_cast<size_t>(idx)]);
        p.note = curNote;
        p.word = syl.word;
        p.syllable = 0;
        (void)stressed;
        out.phones.push_back(std::move(p));
    };

    if (spec.vowelOnly) {
        const int vi = vpos >= 0 ? vpos : 0;
        emit(vi, preRoll, preRoll + duration, true);
    } else {
        const int onsetCount = (spec.includeOnset && vpos > 0) ? vpos : 0;
        const int firstCoda = (vpos >= 0) ? vpos + 1 : nph;
        const int lastCoda = spec.includeCoda ? nph : firstCoda;

        // Onset consonants, ending at the vowel anchor (preRoll).
        double leadCap = std::min(std::max(0.0, opt.consonantLeadMs) / 1000.0, preRoll);
        std::vector<double> onset(static_cast<size_t>(onsetCount), 0.0);
        double onsetSum = 0.0;
        for (int k = 0; k < onsetCount; ++k) {
            const PhoneData& d = phoneData(syl.phones[static_cast<size_t>(k)]);
            onset[static_cast<size_t>(k)] = std::min(static_cast<double>(d.nominal_dur) * ctiming, onsetCap(d.cls));
            onsetSum += onset[static_cast<size_t>(k)];
        }
        if (onsetSum > leadCap && onsetSum > 1e-12) {
            const double s = leadCap / onsetSum;
            for (double& x : onset) x *= s;
            onsetSum = leadCap;
        }
        double t = preRoll - onsetSum;
        for (int k = 0; k < onsetCount; ++k) {
            emit(k, t, t + onset[static_cast<size_t>(k)], false);
            t += onset[static_cast<size_t>(k)];
        }
        if (vpos >= 0 && vpos < nph) {
            // Coda (optional), capped so the vowel holds its floor.
            const int codaCount = std::max(0, lastCoda - firstCoda);
            std::vector<double> coda(static_cast<size_t>(codaCount), 0.0);
            double csum = 0.0;
            for (int k = 0; k < codaCount; ++k) {
                const int idx = firstCoda + k;
                const PhoneData& d = phoneData(syl.phones[static_cast<size_t>(idx)]);
                coda[static_cast<size_t>(k)] =
                    std::min(static_cast<double>(d.nominal_dur) * ctiming, codaCap(d.cls, d.name));
                csum += coda[static_cast<size_t>(k)];
            }
            const PhoneData& vd = phoneData(syl.phones[static_cast<size_t>(vpos)]);
            double vowelEnd = 0.0;
            if (spec.vowelBridge >= 0.0) {
                const double bridge = std::min(spec.vowelBridge, duration);
                if (csum > duration - bridge && csum > 1e-12) {
                    const double s = std::max(0.0, duration - bridge) / csum;
                    for (double& x : coda) x *= s;
                    csum = std::max(0.0, duration - bridge);
                }
                vowelEnd = preRoll + bridge;
            } else {
                const double vmin = std::min(0.45 * duration, vowelFloorFor(duration, vd.diphthong));
                const double budget = std::max(0.0, duration - vmin);
                if (csum > budget && csum > 1e-12) {
                    const double s = budget / csum;
                    for (double& x : coda) x *= s;
                    csum = budget;
                }
                vowelEnd = preRoll + duration - csum;
            }
            if (!(vowelEnd > preRoll + 1e-4)) vowelEnd = preRoll + 1e-4;
            emit(vpos, preRoll, vowelEnd, syl.stressed);
            double ct = vowelEnd;
            for (int k = 0; k < codaCount; ++k) {
                emit(firstCoda + k, ct, ct + coda[static_cast<size_t>(k)], false);
                ct += coda[static_cast<size_t>(k)];
            }
        } else {
            // No vowel in the syllable: lay the phones out evenly.
            double tt = preRoll;
            for (int k = 0; k < nph; ++k) {
                const double d = duration / nph;
                emit(k, tt, tt + d, false);
                tt += d;
            }
        }
    }

    LemWord w;
    w.index = syl.word;
    w.start = preRoll;
    w.end = preRoll + duration;
    w.text = syl.wordText;
    w.char_begin = static_cast<int>(syl.char_begin);
    w.char_end = static_cast<int>(syl.char_end);
    out.words.push_back(std::move(w));
    if (out.phones.empty()) {
        if (error) *error = "syllable produced no phones";
        return false;
    }
    return true;
}


// ===========================================================================
// Live engine
// ===========================================================================
namespace {

constexpr int kSR = 44100;
constexpr int kLatencySamples = static_cast<int>(kSR * LemLiveEngine::kLatencySeconds + 0.5);
constexpr double kBodyHold = LemLiveEngine::kBodyHoldSeconds;
constexpr double kExtDur = LemLiveEngine::kExtensionSeconds;
constexpr int kMaxSegments = 48;
constexpr int kSegRingSize = 64;
// Must hold all active segments plus a full ready ring dropped at once on a
// transport seek/rewind.
constexpr int kDoneRingSize = 128;
// Large enough to hold a dense passage while the worker is stalled on a cold
// WORLD analysis, so note-on/note-off pairs are not lost.
constexpr int kEventRingSize = 512;

template <typename T, size_t N>
struct SpscRing {
    std::array<std::atomic<T>, N> buf{};
    std::atomic<size_t> head{0};
    std::atomic<size_t> tail{0};

    bool push(const T& v) {
        const size_t h = head.load(std::memory_order_relaxed);
        const size_t t = tail.load(std::memory_order_acquire);
        if (h - t >= N - 1) return false;
        buf[h % N].store(v, std::memory_order_relaxed);
        head.store(h + 1, std::memory_order_release);
        return true;
    }
    bool pop(T& v) {
        const size_t t = tail.load(std::memory_order_relaxed);
        const size_t h = head.load(std::memory_order_acquire);
        if (t == h) return false;
        v = buf[t % N].load(std::memory_order_relaxed);
        tail.store(t + 1, std::memory_order_release);
        return true;
    }
    void clear() {
        head.store(0, std::memory_order_relaxed);
        tail.store(0, std::memory_order_relaxed);
    }
};

enum : uint8_t { kSegBody = 0, kSegExt = 1, kSegTail = 2, kSegFull = 3, kSegStop = 4, kSegRelease = 5 };
enum : uint8_t { kEvNoteOn = 1, kEvNoteOff = 2, kEvRewind = 3 };

struct Event {
    int64_t samples = 0;
    uint64_t noteId = 0;
    uint64_t epoch = 0;
    int32_t midi = 60;
    int32_t hitSamples = 0;
    float velocity = 0.85f;
    uint8_t type = 0;
};

struct Segment {
    std::vector<float> samples;
    int64_t start = 0;
    uint64_t noteId = 0;
    uint64_t epoch = 0;
    uint8_t kind = 0;
};

void applyFade(std::vector<float>& v, int inSamples, int outSamples) {
    const int n = static_cast<int>(v.size());
    inSamples = std::max(0, std::min(inSamples, n));
    outSamples = std::max(0, std::min(outSamples, n));
    for (int i = 0; i < inSamples; ++i) v[static_cast<size_t>(i)] *= static_cast<float>(i) / inSamples;
    for (int i = 0; i < outSamples; ++i) {
        const int idx = n - outSamples + i;
        v[static_cast<size_t>(idx)] *= static_cast<float>(outSamples - i) / outSamples;
    }
}

double onsetSeconds(const ScoreSyllable& syl, const LemOptions& opt) {
    if (syl.vowel_pos <= 0) return 0.0;
    double sum = 0.0;
    for (int k = 0; k < syl.vowel_pos && k < static_cast<int>(syl.phones.size()); ++k) {
        const PhoneData& d = phoneData(syl.phones[static_cast<size_t>(k)]);
        sum += std::min(static_cast<double>(d.nominal_dur), onsetCap(d.cls));
    }
    const double leadCap = std::max(0.0, opt.consonantLeadMs) / 1000.0;
    return std::min(sum, leadCap);
}


struct WordSpan {
    int64_t startOut = 0;
    int64_t endOut = INT64_MAX;
    int32_t begin = -1;
    int32_t end = -1;
    uint64_t noteId = 0;
};

}  // namespace

struct LemLiveEngine::Impl {
    explicit Impl(LemEngine& e) : engine(e) {
        pool = std::make_unique<Segment[]>(kMaxSegments);
        for (size_t i = 0; i < kMaxSegments; ++i) freeRing.push(static_cast<int>(i));
    }
    ~Impl() { stop(); }

    LemEngine& engine;
    std::unique_ptr<Segment[]> pool;

    // worker <-> audio segment rings
    SpscRing<int, kSegRingSize> readyRing;
    SpscRing<int, kDoneRingSize> doneRing;
    SpscRing<int, kSegRingSize> freeRing;
    SpscRing<Event, kEventRingSize> eventRing;

    std::atomic<int64_t> outPos{0};
    // Transport generation: bumped on rewind/seek. Segments and events from
    // an older generation are discarded, so a seek/loop restart never mixes
    // with the previous pass.
    std::atomic<uint64_t> epoch{1};
    std::atomic<int64_t> hitSamplesAtomic{0};
    std::atomic<uint64_t> nextNoteId{1};
    // Wall-clock time of the last note event. Prewarm also yields during the
    // short gaps between notes of a phrase, otherwise it restarts its analysis
    // pool in every 50 ms gap and starves the live worker.
    std::atomic<int64_t> lastNoteActivityMs{0};

    // UI <-> worker text / options
    mutable std::mutex uiMu;
    std::string pendingText;
    LemOptions pendingOptions;
    std::atomic<uint64_t> textVersion{1};
    std::atomic<uint64_t> optionVersion{1};
    std::string publishedText;
    LemOptions publishedOptions;

    // word highlight (worker writes, UI reads; protected by hlMu)
    mutable std::mutex hlMu;
    std::array<WordSpan, 64> spans{};
    int spanCount = 0;

    // audio thread active segments and note ends
    int active[kMaxSegments] = {};
    int activeCount = 0;
    struct NoteEnd { uint64_t id = 0; int64_t endOut = INT64_MAX; };
    std::array<NoteEnd, 64> noteEnds{};
    int noteEndCursor = 0;
    struct AudioNote { uint64_t id = 0; int32_t midi = -1; int32_t hitSamples = 0; bool active = false; };
    AudioNote audioNote;

    // worker state
    std::thread workerThread;
    std::thread prewarmThread;
    std::atomic<bool> running{false};
    std::atomic<bool> workerQuit{false};
    std::atomic<bool> prewarmQuit{false};
    std::atomic<bool> anyNoteActive{false};
    std::mutex prewarmCvMu;
    std::condition_variable prewarmCv;
    mutable std::mutex syllableMu;
    bool workerRunning = false;
    bool offlineMode = false;  // synchronous rendering in process() (bounce)

    // Note job (worker thread only)
    struct Job {
        bool valid = false;
        bool held = false;
        uint64_t noteId = 0;
        int32_t midi = 60;
        int transpose = 0;
        float velocity = 0.85f;
        int64_t eventSamples = 0;
        int64_t startOut = 0;
        int64_t bodyHoldEnd = 0;
        int64_t hitSamples = 0;
        // Approved wavetable sustain: one pitch period from near the end of
        // the vowel, plus the raw coda slice with the final consonants lifted.
        std::vector<float> codaTail;     // coda slice (pre-roll + consonant + decay), gain-shaped
        std::vector<float> releaseGain;  // raw vowel decay envelope before the coda
        std::vector<float> block;        // one pitch period (wavetable)
        int periodSamples = 0;
        int64_t attachSample = 0;        // raw local sample where body is cut / ext starts
        int64_t codaCoreSamples = 0;     // coda consonants only (no extra decay)
        int64_t preConsSamples = 0;
        int64_t extGenerated = 0;        // extension samples generated from attach
        double extPhase = 0.0;           // wavetable phase [0,1) at extGenerated
        std::vector<std::pair<int64_t, double>> extCheckpoints;
        LemOptions jobOpt;               // snapshot of options for extension synthesis
        double baseF0 = 220.0;
        double attachSec = 0.0;
        int extCount = 0;
        int64_t nextExtTrigger = 0;
        uint64_t epoch = 0;
        ScoreSyllable syl;
        bool melisma = false;
    } job;
    struct LastNote { bool valid = false; int64_t endSamples = 0; int32_t midi = 60; };
    LastNote lastNote;

    std::vector<ScoreSyllable> syllables;
    size_t syllableCursor = 0;
    LemOptions workerOptions;
    // Pitch shift applied to every note. The live instrument is pitch-exact:
    // a MIDI note always sounds at its own pitch (plus the explicit
    // transpose), so auto-transpose is an offline-render option only and is
    // deliberately ignored here.
    int transpose = 0;

    uint64_t prewarmTextVersion = 0;  // worker text version bookkeeping

    // audio methods ---------------------------------------------------------
    void drainDone() {
        int idx = -1;
        while (doneRing.pop(idx)) freeRing.push(idx);
    }
    int allocSegment() {
        int idx = -1;
        if (!freeRing.pop(idx)) {
            // While the worker processes a backlog of queued events the audio
            // thread has already finished old segments into doneRing. Recycle
            // them right here; waiting for the end of the batch can exhaust the
            // 48-segment pool and make notes/extension silently disappear.
            drainDone();
            if (!freeRing.pop(idx)) return -1;
        }
        return idx;
    }
    void publishSegment(int idx) {
        if (!readyRing.push(idx)) freeRing.push(idx);
    }
    void setNoteEnd(uint64_t id, int64_t endOut) {
        for (auto& e : noteEnds)
            if (e.id == id) { e.endOut = endOut; return; }
        noteEnds[static_cast<size_t>(noteEndCursor)] = NoteEnd{id, endOut};
        noteEndCursor = (noteEndCursor + 1) % static_cast<int>(noteEnds.size());
    }
    int64_t findNoteEnd(uint64_t id) const {
        for (const auto& e : noteEnds)
            if (e.id == id) return e.endOut;
        return INT64_MAX;
    }

    static int64_t wallMs() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    void audioNoteOn(double timeSec, int midi, double velocity) {
        anyNoteActive.store(true, std::memory_order_relaxed);
        lastNoteActivityMs.store(wallMs(), std::memory_order_relaxed);
        const uint64_t curEpoch = epoch.load(std::memory_order_acquire);
        int64_t evS = static_cast<int64_t>(std::llround(timeSec * kSR));
        if (audioNote.active) {
            // Monophonic: steal/cut the previous note at the new note-on.
            Event off;
            off.samples = evS;
            off.noteId = audioNote.id;
            off.midi = audioNote.midi;
            off.hitSamples = audioNote.hitSamples;
            off.velocity = 0.0f;
            off.type = kEvNoteOff;
            off.epoch = curEpoch;
            eventRing.push(off);
            setNoteEnd(audioNote.id, evS + kLatencySamples + audioNote.hitSamples);
            audioNote.active = false;
        }
        const int64_t hitSamples = hitSamplesAtomic.load(std::memory_order_relaxed);
        const uint64_t id = nextNoteId.fetch_add(1, std::memory_order_relaxed);
        Event on;
        on.samples = evS;
        on.noteId = id;
        on.midi = midi;
        on.hitSamples = hitSamples;
        on.velocity = static_cast<float>(velocity);
        on.type = kEvNoteOn;
        on.epoch = curEpoch;
        eventRing.push(on);
        audioNote.id = id;
        audioNote.midi = midi;
        audioNote.hitSamples = hitSamples;
        audioNote.active = true;
    }

    void audioNoteOff(double timeSec, int midi) {
        if (!audioNote.active || audioNote.midi != midi) return;
        lastNoteActivityMs.store(wallMs(), std::memory_order_relaxed);
        const int64_t evS = static_cast<int64_t>(std::llround(timeSec * kSR));
        Event off;
        off.samples = evS;
        off.noteId = audioNote.id;
        off.midi = audioNote.midi;
        off.hitSamples = audioNote.hitSamples;
        off.velocity = 0.0f;
        off.type = kEvNoteOff;
        off.epoch = epoch.load(std::memory_order_acquire);
        eventRing.push(off);
        setNoteEnd(audioNote.id, evS + kLatencySamples + audioNote.hitSamples);
        audioNote.active = false;
        anyNoteActive.store(false, std::memory_order_relaxed);
    }

    void audioAllNotesOff(double timeSec) {
        if (audioNote.active) audioNoteOff(timeSec, audioNote.midi);
        anyNoteActive.store(false, std::memory_order_relaxed);
    }

    void audioRewind(double timeSec) {
        const uint64_t newEpoch = epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        audioNote = AudioNote{};
        anyNoteActive.store(false, std::memory_order_relaxed);
        lastNoteActivityMs.store(wallMs(), std::memory_order_relaxed);
        Event e;
        e.samples = static_cast<int64_t>(std::llround(timeSec * kSR));
        e.type = kEvRewind;
        e.epoch = newEpoch;
        eventRing.push(e);
    }

    void audioProcess(float* out, int frames) {
        const uint64_t curEpoch = epoch.load(std::memory_order_acquire);
        // Move newly finished (or stale transport generation) segments to done.
        int live = 0;
        for (int i = 0; i < activeCount; ++i) {
            const int idx = active[i];
            const Segment& seg = pool[idx];
            const int64_t segEnd = seg.start + static_cast<int64_t>(seg.samples.size());
            if (seg.epoch != curEpoch || outPos.load(std::memory_order_relaxed) >= segEnd)
                doneRing.push(idx);
            else active[live++] = idx;
        }
        activeCount = live;
        int idx = 0;
        while (readyRing.pop(idx)) {
            const Segment& seg = pool[idx];
            if (seg.epoch != curEpoch) {
                doneRing.push(idx);
                continue;
            }
            if (activeCount < kMaxSegments) {
                const int64_t segEnd = seg.start + static_cast<int64_t>(seg.samples.size());
                if (segEnd > outPos.load(std::memory_order_relaxed)) active[activeCount++] = idx;
                else doneRing.push(idx);
            } else {
                doneRing.push(idx);
            }
        }
        const int64_t base = outPos.load(std::memory_order_relaxed);
        const int64_t fadeSamples = static_cast<int64_t>(0.018 * kSR);
        const int64_t replSamples = static_cast<int64_t>(0.015 * kSR);
        for (int n = 0; n < frames; ++n) {
            const int64_t pos = base + n;
            float acc = 0.0f;
            for (int a = 0; a < activeCount; ++a) {
                const int si = active[a];
                const Segment& seg = pool[si];
                if (seg.epoch != curEpoch) continue;
                const int64_t len = static_cast<int64_t>(seg.samples.size());
                if (pos < seg.start || pos >= seg.start + len) continue;
                const int64_t local = pos - seg.start;
                float gain = 1.0f;
                if (seg.kind == kSegBody || seg.kind == kSegExt) {
                    // A later segment of the same note replaces this one.
                    int64_t replStart = INT64_MAX;
                    bool skip = false;
                    for (int b = 0; b < activeCount; ++b) {
                        if (b == a) continue;
                        const Segment& o = pool[active[b]];
                        if (o.noteId != seg.noteId) continue;
                        if (o.kind > seg.kind || (o.kind == kSegExt && seg.kind == kSegExt && o.start > seg.start)) {
                            if (o.start <= pos) replStart = std::min(replStart, o.start);
                            if (o.kind == kSegFull && o.start <= pos) skip = true;
                        }
                    }
                    if (skip) continue;
                    if (replStart != INT64_MAX && pos >= replStart) {
                        const double g = 1.0 - static_cast<double>(pos - replStart) / static_cast<double>(replSamples);
                        if (g <= 0.0) continue;
                        gain *= static_cast<float>(g);
                    }
                    const int64_t endOut = findNoteEnd(seg.noteId);
                    if (endOut != INT64_MAX && pos > endOut - fadeSamples) {
                        const double g = static_cast<double>(endOut - pos) / static_cast<double>(fadeSamples);
                        if (g <= 0.0) continue;
                        if (g < 1.0) gain *= static_cast<float>(g);
                    }
                }
                acc += gain * seg.samples[static_cast<size_t>(local)];
            }
            acc *= 0.65f;
            if (acc > 0.98f) acc = 0.98f;
            else if (acc < -0.98f) acc = -0.98f;
            out[n] = acc;
        }
        outPos.store(base + frames, std::memory_order_relaxed);
    }

    // worker methods --------------------------------------------------------
    int64_t playPos() const { return outPos.load(std::memory_order_relaxed); }

    void updateWordSpan(uint64_t noteId, int64_t startOut, int64_t endOut, int begin, int end,
                        bool newSpan) {
        std::lock_guard<std::mutex> lock(hlMu);
        if (newSpan) {
            if (spanCount >= static_cast<int>(spans.size())) {
                for (int i = 1; i < spanCount; ++i) spans[static_cast<size_t>(i - 1)] = spans[static_cast<size_t>(i)];
                --spanCount;
            }
            WordSpan w;
            w.noteId = noteId;
            w.startOut = startOut;
            w.endOut = endOut;
            w.begin = begin;
            w.end = end;
            spans[static_cast<size_t>(spanCount++)] = w;
        } else {
            for (int i = spanCount - 1; i >= 0; --i) {
                if (spans[static_cast<size_t>(i)].noteId == noteId) {
                    spans[static_cast<size_t>(i)].endOut = endOut;
                    break;
                }
            }
        }
    }

    bool renderAndPublish(const LemTarget& target, const LemOptions& opt, int64_t startOut,
                          uint64_t noteId, uint8_t kind, int64_t trimSamples, int fadeIn,
                          int fadeOut, uint64_t epoch) {
        std::vector<float> out;
        std::string err;
        if (!engine.renderTarget(target, opt, out, nullptr, false, &err)) return false;
        if (trimSamples > 0 && static_cast<int64_t>(out.size()) > trimSamples)
            out.resize(static_cast<size_t>(trimSamples));
        if (out.empty()) return false;
        applyFade(out, fadeIn, fadeOut);
        const int idx = allocSegment();
        if (idx < 0) return false;
        Segment& seg = pool[idx];
        seg.samples.swap(out);
        seg.start = startOut;
        seg.noteId = noteId;
        seg.epoch = epoch;
        seg.kind = kind;
        publishSegment(idx);
        return true;
    }

    LemOptions noteOptions(const LemOptions& o) const {
        LemOptions r = o;
        r.autoTranspose = false;
        r.transpose = transpose;
        // Reuse an already-warmed take when it is at most ~2 semitones away
        // instead of running a cold WORLD analysis in the middle of playback.
        // A larger bonus audibly shifts formants/timbre: WORLD repitches F0
        // exactly, but a unit from a distant register keeps its original
        // formant structure and sounds robotic/repetitive.
        r.cachedTakeBonus = 2.0;
        return r;
    }

    void finishJob(int64_t endEventSamples) {
        if (!job.valid) return;
        lastNote.valid = true;
        lastNote.endSamples = endEventSamples;
        lastNote.midi = job.midi;
        job = Job{};
    }

    void handleNoteOn(const Event& ev, int64_t knownEndEventSamples = -1,
                      int64_t knownEndOutSamples = INT64_MAX) {
        const LemOptions opt = workerOptions;
        transpose = opt.transpose;
        if (syllables.empty()) {
            // Nothing to sing; still track legato boundary.
            job = Job{};
            job.valid = true;
            job.held = true;
            job.noteId = ev.noteId;
            job.midi = ev.midi;
            job.velocity = ev.velocity;
            job.eventSamples = ev.samples;
            job.hitSamples = ev.hitSamples;
            job.startOut = ev.samples + kLatencySamples + ev.hitSamples;
            job.epoch = ev.epoch;
            job.syl = ScoreSyllable{};
            job.melisma = false;
            job.bodyHoldEnd = job.startOut;
            job.nextExtTrigger = INT64_MAX;
            job.extCount = -1;  // marks the empty-text dummy job
            return;
        }
        ScoreSyllable syl;
        bool melisma = false;
        // One syllable per note; when the text ends, wrap to the first syllable
        // so a repeating host pattern sings the whole lyric again instead of
        // looping the last word forever.
        if (syllableCursor >= syllables.size()) syllableCursor = 0;
        syl = syllables[syllableCursor++];

        // If the matching note-off is already queued and its output end is in
        // the past, this note is stale (worker fell behind on a cold analysis).
        // Skip it without rendering, but keep the syllable cursor aligned with
        // the note sequence so the following notes sing the right syllables.
        const int64_t skipMargin = static_cast<int64_t>(0.020 * kSR);
        if (knownEndOutSamples != INT64_MAX && knownEndOutSamples <= playPos() + skipMargin) {
            if (knownEndEventSamples >= 0) lastNote = LastNote{true, knownEndEventSamples, ev.midi};
            job = Job{};
            return;
        }

        const double lead = std::max(0.0, opt.consonantLeadMs) / 1000.0;
        const int leadSamples = static_cast<int>(std::llround(lead * kSR));
        int64_t startOut = ev.samples + kLatencySamples + ev.hitSamples - leadSamples;
        int prevMidi = -1;
        if (lastNote.valid && ev.samples - lastNote.endSamples <= static_cast<int64_t>(0.020 * kSR) &&
            ev.samples >= lastNote.endSamples - static_cast<int64_t>(0.020 * kSR)) {
            prevMidi = lastNote.midi;
        }

        job = Job{};
        job.valid = true;
        job.held = true;
        job.noteId = ev.noteId;
        job.midi = ev.midi;
        job.transpose = transpose;
        job.velocity = ev.velocity;
        job.eventSamples = ev.samples;
        job.startOut = startOut;
        job.hitSamples = ev.hitSamples;
        job.epoch = ev.epoch;
        job.syl = syl;
        job.melisma = melisma;

        const LemOptions ropt = noteOptions(opt);
        LemTarget bodyTarget;
        LemStreamNoteSpec spec;
        spec.duration = kBodyHold;
        spec.midi = ev.midi;
        spec.velocity = ev.velocity;
        spec.includeOnset = !melisma;
        spec.includeCoda = true;
        spec.vowelOnly = melisma;
        spec.prevMidi = prevMidi;
        spec.preRoll = lead;
        if (!buildLemStreamTarget(syl, opt, spec, bodyTarget)) { job = Job{}; return; }

        std::vector<float> out;
        std::string rerr;
        if (!engine.renderTarget(bodyTarget, ropt, out, nullptr, false, &rerr) || out.empty()) {
            job = Job{};
            return;
        }

        // Cold WORLD analysis may have taken longer than the 300 ms lookahead.
        // Never publish a body whose whole window is already in the past: if
        // the note is still alive, start the syllable now instead of dropping
        // it (or playing its middle); if it already ended, skip it cleanly.
        const int64_t minStartOut = playPos() + static_cast<int64_t>(0.020 * kSR);
        if (startOut < minStartOut) startOut = minStartOut;
        if (knownEndOutSamples != INT64_MAX && knownEndOutSamples <= startOut + skipMargin) {
            if (knownEndEventSamples >= 0) lastNote = LastNote{true, knownEndEventSamples, ev.midi};
            job = Job{};
            return;
        }
        job.startOut = startOut;

        const int64_t leadSamples64 = static_cast<int64_t>(leadSamples);
        int vi = -1;
        for (size_t k = 0; k < bodyTarget.phones.size(); ++k) {
            if (lemPhoneIsVowel(bodyTarget.phones[k].label)) { vi = static_cast<int>(k); break; }
        }
        if (vi < 0) vi = 0;
        int64_t vowelStartLocal = static_cast<int64_t>(std::llround(bodyTarget.phones[static_cast<size_t>(vi)].start * kSR));
        vowelStartLocal = std::max<int64_t>(0, std::min<int64_t>(vowelStartLocal, static_cast<int64_t>(out.size())));
        if (vowelStartLocal == 0) vowelStartLocal = leadSamples64;
        int64_t vowelEndLocal = static_cast<int64_t>(std::llround(bodyTarget.phones[static_cast<size_t>(vi)].end * kSR));
        vowelEndLocal = std::max<int64_t>(vowelStartLocal, std::min<int64_t>(vowelEndLocal, static_cast<int64_t>(out.size())));

        bool haveCoda = false;
        int64_t codaStartLocal = vowelEndLocal;
        int64_t codaEndLocal = vowelEndLocal;
        int64_t codaCore = 0;
        if (!melisma && vi + 1 < static_cast<int>(bodyTarget.phones.size())) {
            codaStartLocal = static_cast<int64_t>(std::llround(bodyTarget.phones[static_cast<size_t>(vi + 1)].start * kSR));
            codaEndLocal = static_cast<int64_t>(std::llround(bodyTarget.phones.back().end * kSR));
            if (codaEndLocal > codaStartLocal) {
                haveCoda = true;
                codaCore = codaEndLocal - codaStartLocal;
                vowelEndLocal = codaStartLocal;
            }
        }

        // --- Wavetable sustain analysis (same algorithm as the approved offline
        // prototype): pick one pitch period near the end of the body vowel with
        // healthy level, cut the body right after it and loop that period with
        // vibrato + micro-intonation from the attachment point on.
        const float* v = out.data() + static_cast<size_t>(vowelStartLocal);
        const size_t vn = static_cast<size_t>(std::max<int64_t>(0, vowelEndLocal - vowelStartLocal));
        if (vn < 16) { job.valid = false; return; }
        double sumSq = 0.0;
        for (size_t i = 0; i < vn; ++i) sumSq += static_cast<double>(v[i]) * static_cast<double>(v[i]);
        const double vrms = std::sqrt(sumSq / static_cast<double>(vn));
        if (vrms < 1e-5) { job.valid = false; return; }

        const double nominalF0 = 440.0 * std::pow(2.0, (ev.midi + transpose - 69) / 12.0);
        const double nominalPeriod = nominalF0 > 1.0 ? static_cast<double>(kSR) / nominalF0 : 200.0;
        int period = static_cast<int>(std::max(4.0, std::floor(nominalPeriod + 0.5)));
        if (nominalPeriod > 4.0) {
            const int lagLo = std::max(4, static_cast<int>(std::floor(nominalPeriod * 0.80)));
            const int lagHi = std::max(lagLo + 1, static_cast<int>(std::ceil(nominalPeriod * 1.20)));
            const size_t probeEnd = std::max<size_t>(
                static_cast<size_t>(lagHi) + 8,
                std::min(vn, (vn * 2) / 3));
            const int win = static_cast<int>(std::min<size_t>(
                static_cast<size_t>(std::llround(nominalPeriod * 3.0)),
                probeEnd > static_cast<size_t>(lagHi) ? probeEnd - static_cast<size_t>(lagHi) : 0));
            if (win >= 8) {
                double best = -1e30;
                int bestLag = period;
                for (int lag = lagLo; lag <= lagHi; ++lag) {
                    double dot = 0.0, e1 = 0.0, e2 = 0.0;
                    for (int i = 0; i < win; ++i) {
                        const double a = v[probeEnd - static_cast<size_t>(win) + static_cast<size_t>(i)];
                        const double b = v[probeEnd - static_cast<size_t>(win) + static_cast<size_t>(i) -
                                           static_cast<size_t>(lag)];
                        dot += a * b; e1 += a * a; e2 += b * b;
                    }
                    const double score = dot / (std::sqrt(e1 * e2) + 1e-12);
                    if (score > best) { best = score; bestLag = lag; }
                }
                if (bestLag >= 4) period = bestLag;
            }
        }
        size_t P = static_cast<size_t>(std::max(4, period));
        if (P > vn) P = std::max<size_t>(4, std::min<size_t>(vn, P));
        if (P > vn || P < 4) { job.valid = false; return; }

        const double rmsThreshold = 0.75 * vrms;
        size_t blockStart = vn - P;
        double bestRms = -1.0;
        size_t bestStart = blockStart;
        for (size_t ss = vn - P;;) {
            double br = 0.0;
            for (size_t k = 0; k < P; ++k) br += static_cast<double>(v[ss + k]) * static_cast<double>(v[ss + k]);
            const double brms = std::sqrt(br / static_cast<double>(P));
            if (brms > bestRms) { bestRms = brms; bestStart = ss; }
            if (brms >= rmsThreshold) { blockStart = ss; break; }
            if (ss < P * 3) break;
            ss -= P;
        }
        if (bestRms < rmsThreshold && blockStart == vn - P) blockStart = bestStart;

        const int64_t attachSample = std::min<int64_t>(
            static_cast<int64_t>(out.size()),
            vowelStartLocal + static_cast<int64_t>(blockStart + P));
        job.block.assign(v + blockStart, v + blockStart + P);
        job.periodSamples = static_cast<int>(P);
        job.attachSample = attachSample;
        job.attachSec = static_cast<double>(attachSample) / kSR;
        job.baseF0 = nominalF0;
        job.jobOpt = opt;
        job.jobOpt.autoTranspose = false;
        job.jobOpt.transpose = job.transpose;
        job.extGenerated = 0;
        job.extPhase = 0.0;
        job.extCheckpoints.clear();
        job.extCount = 0;

        // --- Natural coda release: the sustain fades following the raw vowel's
        // own amplitude decay over the last 85 ms before the coda, then the
        // rendered coda slice plays. Its consonants are already lifted to an
        // audible level by the synth core (liftConsonants), so the same balance
        // applies here and in full-note/offline rendering.
        if (haveCoda) {
            const int64_t decay = static_cast<int64_t>(0.020 * kSR);
            const int64_t preCons = static_cast<int64_t>(0.005 * kSR);
            const int64_t sliceEnd = std::min<int64_t>(static_cast<int64_t>(out.size()), codaEndLocal + decay);
            int64_t tailSliceStart = std::max<int64_t>(0, codaStartLocal - preCons);

            const int64_t rel = static_cast<int64_t>(0.085 * kSR);
            const int64_t rawRelStart = std::max<int64_t>(0, codaStartLocal - rel);
            auto envAt = [&](int64_t x) {
                const int64_t a = std::max<int64_t>(0, std::min<int64_t>(x, static_cast<int64_t>(out.size()) - 1));
                const int64_t b = std::max<int64_t>(a + 1, std::min<int64_t>(
                    codaStartLocal, a + std::max<int64_t>(8, static_cast<int64_t>(P))));
                double e = 0.0;
                for (int64_t k = a; k < b; ++k) e += static_cast<double>(out[static_cast<size_t>(k)]) *
                                                  static_cast<double>(out[static_cast<size_t>(k)]);
                return std::sqrt(e / static_cast<double>(b - a));
            };
            const double refEnv = std::max(1e-6, envAt(rawRelStart));
            job.releaseGain.resize(static_cast<size_t>(rel));
            const int64_t smooth = static_cast<int64_t>(0.004 * kSR);
            const int64_t step = std::max<int64_t>(1, smooth / 4);
            for (int64_t i = 0; i < rel; ++i) {
                const int64_t raw = rawRelStart + i;
                double sum = 0.0; int cnt = 0;
                for (int64_t d = -smooth / 2; d <= smooth / 2; d += step) {
                    const int64_t x = std::max<int64_t>(rawRelStart, std::min<int64_t>(raw + d, codaStartLocal - 1));
                    sum += envAt(x); ++cnt;
                }
                double g = std::min(1.0, (cnt ? sum / cnt : envAt(raw)) / refEnv);
                job.releaseGain[static_cast<size_t>(i)] = static_cast<float>(g);
            }

            const int64_t tailLen = sliceEnd - tailSliceStart;
            job.codaTail.assign(static_cast<size_t>(std::max<int64_t>(0, tailLen)), 0.0f);
            const int64_t fadeIn = std::min(preCons, tailLen);
            const int64_t fadeOut = static_cast<int64_t>(0.015 * kSR);
            for (int64_t i = 0; i < tailLen; ++i) {
                const int64_t raw = tailSliceStart + i;
                double g = 1.0;
                if (i < fadeIn) g = static_cast<double>(i + 1) / static_cast<double>(fadeIn);
                if (i >= tailLen - fadeOut) g *= static_cast<double>(tailLen - i) / static_cast<double>(fadeOut);
                job.codaTail[static_cast<size_t>(i)] =
                    static_cast<float>(static_cast<double>(out[static_cast<size_t>(raw)]) * g);
            }
            job.codaCoreSamples = codaCore;
            job.preConsSamples = preCons;
        }

        // Body = raw render up to the attachment point, no end fade (the
        // extension starts with block[0] right after block[P-1]).
        if (attachSample <= 0 || attachSample > static_cast<int64_t>(out.size())) { job.valid = false; return; }
        out.resize(static_cast<size_t>(attachSample));
        applyFade(out, static_cast<int>(0.002 * kSR), 0);

        const int idx = allocSegment();
        if (idx < 0) { job = Job{}; return; }
        {
            Segment& seg = pool[idx];
            seg.samples.swap(out);
            seg.start = startOut;
            seg.noteId = ev.noteId;
            seg.epoch = ev.epoch;
            seg.kind = kSegBody;
            publishSegment(idx);
        }
        // Only advertise the word once a body segment actually exists; a
        // failed render must not leave a permanently highlighted span.
        updateWordSpan(ev.noteId, startOut + leadSamples, INT64_MAX,
                       static_cast<int>(syl.char_begin), static_cast<int>(syl.char_end), true);
        job.bodyHoldEnd = startOut + attachSample;
        job.nextExtTrigger = job.bodyHoldEnd - static_cast<int64_t>(0.12 * kSR);
    }

    void publishSilence(int64_t startOut, uint64_t noteId, uint8_t kind, int64_t length,
                        uint64_t epoch) {
        if (length <= 0) return;
        const int idx = allocSegment();
        if (idx < 0) return;
        Segment& seg = pool[idx];
        seg.samples.assign(static_cast<size_t>(length), 0.0f);
        seg.start = startOut;
        seg.noteId = noteId;
        seg.epoch = epoch;
        seg.kind = kind;
        publishSegment(idx);
    }

    void handleNoteOff(const Event& ev, int64_t nextOnsetSamples) {
        if (!job.valid || job.noteId != ev.noteId) {
            // A note-off for an older/skipped note must never finish the
            // currently held note.
            return;
        }
        job.held = false;
        const LemOptions opt = workerOptions;
        LemOptions ropt = noteOptions(opt);
        ropt.transpose = job.transpose;  // keep the pitch this note started with
        const int64_t endOut = ev.samples + kLatencySamples + ev.hitSamples;
        updateWordSpan(ev.noteId, 0, endOut, 0, 0, false);

        if (job.extCount < 0) {  // text was empty
            finishJob(ev.samples);
            return;
        }
        // Already past the output end (worker was late): there is nothing
        // left to fade; the audio thread has already applied the note end.
        if (endOut <= playPos() + static_cast<int64_t>(0.005 * kSR)) {
            finishJob(ev.samples);
            return;
        }
        const double lead = std::max(0.0, opt.consonantLeadMs) / 1000.0;
        const int64_t durationSamples = std::max<int64_t>(0, ev.samples - job.eventSamples);
        const double duration = std::max(0.02, static_cast<double>(durationSamples) / kSR);
        const double outDuration = std::max(0.0, static_cast<double>(endOut - job.startOut) / kSR);
        const double nextOnset = std::max(0.0, std::min(static_cast<double>(nextOnsetSamples) / kSR,
                                                     duration * 0.45));
        const int64_t nextOnsetActual = static_cast<int64_t>(std::llround(nextOnset * kSR));
        const int64_t codaEndOut = endOut - nextOnsetActual;

        // Short notes: the whole exact note (onset + vowel + coda) can still be
        // rendered and placed before its scheduled start. A note that started
        // late (late-clamped startOut) is trimmed to its actual output window.
        const int64_t remaining = job.startOut - playPos();
        const double effectiveDur = std::max(0.03, std::min(duration, outDuration) - nextOnset);
        const double estRenderSamples = (0.020 + effectiveDur * 0.05) * kSR;
        if (remaining > static_cast<int64_t>(estRenderSamples) && job.syl.word >= 0 &&
            outDuration > nextOnset + 0.02) {
            LemStreamNoteSpec spec;
            spec.duration = effectiveDur;
            spec.midi = job.midi;
            spec.velocity = job.velocity;
            spec.includeOnset = !job.melisma;
            spec.includeCoda = true;
            spec.vowelOnly = job.melisma;
            spec.prevMidi = -1;
            spec.preRoll = lead;
            LemTarget full;
            if (buildLemStreamTarget(job.syl, opt, spec, full)) {
                const bool fok = renderAndPublish(full, ropt, job.startOut, job.noteId, kSegFull, 0,
                                     static_cast<int>(0.002 * kSR), static_cast<int>(0.012 * kSR),
                                     job.epoch);
                if (fok) {
                    finishJob(ev.samples);
                    return;
                }
            }
        }

        const bool haveCoda = !job.codaTail.empty() && job.codaCoreSamples > 0;
        const int64_t codaEndRel = endOut - job.startOut - nextOnsetActual;
        // Release ends where the coda starts (or at the note end without coda).
        const int64_t releaseEndRel = haveCoda ? (codaEndRel - job.codaCoreSamples) : codaEndRel;
        const int64_t relWindow = haveCoda ? static_cast<int64_t>(0.085 * kSR)
                                           : static_cast<int64_t>(0.050 * kSR);

        auto publishTailOnly = [&]() {
            if (haveCoda) {
                const int64_t tailStart = codaEndOut - job.codaCoreSamples - job.preConsSamples;
                const int idx = allocSegment();
                if (idx >= 0) {
                    Segment& seg = pool[idx];
                    seg.samples = job.codaTail;
                    seg.start = tailStart;
                    seg.noteId = job.noteId;
                    seg.epoch = job.epoch;
                    seg.kind = kSegTail;
                    publishSegment(idx);
                }
            } else if (nextOnsetActual > 0) {
                const int64_t len = nextOnsetActual + static_cast<int64_t>(0.020 * kSR);
                publishSilence(codaEndOut, job.noteId, kSegStop, len, job.epoch);
            }
        };

        if (job.block.empty() || job.periodSamples < 4 || job.attachSample <= 0 ||
            releaseEndRel <= job.attachSample + 8) {
            // The note never reached the wavetable sustain: bridge if possible,
            // then play the coda tail as before.
            const int64_t tailStartGuess = codaEndOut - job.codaCoreSamples;
            if (job.extCount == 0 && tailStartGuess > job.bodyHoldEnd + static_cast<int64_t>(0.002 * kSR)) {
                if (scheduleExtension(0)) {
                    ++job.extCount;
                    job.nextExtTrigger = INT64_MAX;
                }
            }
            publishTailOnly();
            finishJob(ev.samples);
            return;
        }

        const int64_t releaseEndN = releaseEndRel - job.attachSample;
        // If the note ends right at the body/sustain boundary there is almost
        // no vowel left to fade into the coda, and whether a sustain extension
        // happened to be prepared before note-off depended on thread/block
        // timing (live could lose the first coda milliseconds that offline
        // kept). Materialise the short sustain piece deterministically so both
        // paths crossfade into the coda identically.
        if (job.extCount == 0 && releaseEndN >= 0 &&
            releaseEndN < static_cast<int64_t>(0.005 * kSR)) {
            if (scheduleExtension(0)) {
                ++job.extCount;
                job.nextExtTrigger = INT64_MAX;
            }
        }
        const int64_t releaseStartN = std::max<int64_t>(0, releaseEndN - relWindow);
        const int64_t wavCount = releaseEndN - releaseStartN;
        if (wavCount <= 0) {
            publishTailOnly();
            finishJob(ev.samples);
            return;
        }

        // Make sure the extension covers everything before the release start.
        bool coverageOk = true;
        while (job.extGenerated < releaseStartN) {
            if (!scheduleExtension(0)) { coverageOk = false; break; }
            ++job.extCount;
        }
        if (!coverageOk || job.extGenerated < releaseStartN) {
            publishTailOnly();
            finishJob(ev.samples);
            return;
        }
        const bool overlapsOldExt = job.extGenerated > releaseStartN;
        const double phase = phaseAtExt(releaseStartN);
        std::vector<float> seg(static_cast<size_t>(wavCount), 0.0f);
        double unusedPhase = 0.0;
        generateExtSamples(releaseStartN, phase, wavCount, seg, unusedPhase);

        if (haveCoda && job.releaseGain.size() >= static_cast<size_t>(wavCount)) {
            const size_t off = job.releaseGain.size() - static_cast<size_t>(wavCount);
            for (int64_t i = 0; i < wavCount; ++i)
                seg[static_cast<size_t>(i)] *= job.releaseGain[off + static_cast<size_t>(i)];
        } else {
            for (int64_t i = 0; i < wavCount; ++i)
                seg[static_cast<size_t>(i)] *= static_cast<float>(wavCount - i) / static_cast<float>(wavCount);
        }
        const int64_t replSamples = static_cast<int64_t>(0.015 * kSR);
        if (overlapsOldExt) {
            // audioProcess fades the old extension out over 15 ms from the
            // release start; the release fades in with the complementary ramp.
            const int64_t fi = std::min(replSamples, wavCount);
            for (int64_t i = 0; i < fi; ++i)
                seg[static_cast<size_t>(i)] *= static_cast<float>(i + 1) / static_cast<float>(replSamples);
        }
        if (haveCoda) {
            const int64_t offset = wavCount - job.preConsSamples;
            const int64_t total = std::max<int64_t>(wavCount, offset + static_cast<int64_t>(job.codaTail.size()));
            seg.resize(static_cast<size_t>(total), 0.0f);
            for (size_t k = 0; k < job.codaTail.size(); ++k) {
                const int64_t pos = offset + static_cast<int64_t>(k);
                if (pos >= 0 && pos < total) seg[static_cast<size_t>(pos)] += job.codaTail[k];
            }
        }
        const int idx = allocSegment();
        if (idx >= 0) {
            Segment& s = pool[idx];
            s.samples.swap(seg);
            s.start = job.startOut + job.attachSample + releaseStartN;
            s.noteId = job.noteId;
            s.epoch = job.epoch;
            s.kind = kSegRelease;
            publishSegment(idx);
        } else {
            publishTailOnly();
        }
        finishJob(ev.samples);
    }


    double advanceExtPhase(int64_t nStart, double phase, int64_t count) const {
        const int P = job.periodSamples;
        if (P < 4) return phase;
        const LemOptions& o = job.jobOpt;
        const double ramp = std::max(1e-3, o.vibratoRampS);
        for (int64_t i = 0; i < count; ++i) {
            const int64_t n = nStart + i;
            const double t = job.attachSec + static_cast<double>(n) / kSR;
            double cents = microCentsAt(o, t);
            if (o.perf) {
                const double env = smoothStep(static_cast<double>(n) / kSR / ramp);
                cents += o.vibratoDepthCents * env * std::sin(2.0 * kPi * o.vibratoRateHz * t);
            }
            const double f = job.baseF0 * std::pow(2.0, cents / 1200.0);
            phase += f / static_cast<double>(kSR);
            if (phase >= 1.0) phase -= std::floor(phase);
        }
        return phase;
    }

    void generateExtSamples(int64_t nStart, double phase, int64_t count,
                            std::vector<float>& out, double& outPhase) const {
        out.assign(static_cast<size_t>(std::max<int64_t>(0, count)), 0.0f);
        const int P = job.periodSamples;
        if (P < 4 || job.block.size() != static_cast<size_t>(P)) { outPhase = phase; return; }
        const LemOptions& o = job.jobOpt;
        const double ramp = std::max(1e-3, o.vibratoRampS);
        for (int64_t i = 0; i < count; ++i) {
            const int64_t n = nStart + i;
            const double t = job.attachSec + static_cast<double>(n) / kSR;
            double cents = microCentsAt(o, t);
            if (o.perf) {
                const double env = smoothStep(static_cast<double>(n) / kSR / ramp);
                cents += o.vibratoDepthCents * env * std::sin(2.0 * kPi * o.vibratoRateHz * t);
            }
            const double f = job.baseF0 * std::pow(2.0, cents / 1200.0);
            const double x = phase * static_cast<double>(P);
            int i0 = static_cast<int>(std::floor(x));
            const double fr = x - static_cast<double>(i0);
            const int i1 = ((i0 + 1) % P + P) % P;
            i0 = ((i0 % P) + P) % P;
            out[static_cast<size_t>(i)] = static_cast<float>(
                job.block[static_cast<size_t>(i0)] * (1.0 - fr) +
                job.block[static_cast<size_t>(i1)] * fr);
            phase += f / static_cast<double>(kSR);
            if (phase >= 1.0) phase -= std::floor(phase);
        }
        outPhase = phase;
    }

    double phaseAtExt(int64_t n) const {
        int64_t bestN = 0;
        double phase = 0.0;
        for (const auto& cp : job.extCheckpoints) {
            if (cp.first <= n && cp.first >= bestN) { bestN = cp.first; phase = cp.second; }
        }
        if (n > bestN) phase = advanceExtPhase(bestN, phase, n - bestN);
        return phase;
    }

    bool scheduleExtension(int64_t start) {
        (void)start;  // position is always contiguous after the last generated chunk
        if (job.block.empty() || job.periodSamples < 4) return false;
        const int64_t len = static_cast<int64_t>(kExtDur * kSR);
        std::vector<float> samples;
        double nextPhase = 0.0;
        generateExtSamples(job.extGenerated, job.extPhase, len, samples, nextPhase);
        const int idx = allocSegment();
        if (idx < 0) return false;
        Segment& seg = pool[idx];
        seg.samples.swap(samples);
        seg.start = job.startOut + job.attachSample + job.extGenerated;
        seg.noteId = job.noteId;
        seg.epoch = job.epoch;
        seg.kind = kSegExt;
        if (!readyRing.push(idx)) { freeRing.push(idx); return false; }
        job.extCheckpoints.push_back({job.extGenerated, job.extPhase});
        job.extPhase = nextPhase;
        job.extGenerated += len;
        return true;
    }

    void ensureExtensions(int64_t untilPos) {
        if (!job.valid || !job.held || job.extCount < 0) return;
        while (job.nextExtTrigger != INT64_MAX && job.nextExtTrigger < untilPos) {
            if (scheduleExtension(0)) {
                ++job.extCount;
                job.nextExtTrigger = job.startOut + job.attachSample + job.extGenerated -
                                     static_cast<int64_t>(0.12 * kSR);
            } else {
                job.nextExtTrigger = INT64_MAX;
            }
        }
    }

    void maybeExtension() { ensureExtensions(playPos() + 1); }

    bool syncPendingState() {
        bool did = false;
        if (textVersion.load(std::memory_order_acquire) != prewarmTextVersion) {
            takePendingText();
            did = true;
        }
        if (optionVersion.load(std::memory_order_acquire) != lastOptionVersion) {
            lastOptionVersion = optionVersion.load(std::memory_order_acquire);
            takePendingOptions();
            did = true;
        }
        return did;
    }

    // Shared by the realtime worker thread and the synchronous offline path.
    // Must only be called from one thread at a time (worker or audio thread in
    // offline mode).
    bool drainEventsSync() {
        // Drain audio events, then process them; for a note-off look ahead for
        // a same-time note-on (legato) so the coda leaves room for the next
        // note's anticipated onset.
        Event ev;
        const uint64_t curEpoch = epoch.load(std::memory_order_acquire);
        while (eventRing.pop(ev)) {
            if (ev.type == kEvRewind || ev.epoch == curEpoch) batch.push_back(ev);
        }
        if (batch.empty()) return false;
        for (size_t bi = 0; bi < batch.size(); ++bi) {
            const Event& e = batch[bi];
            if (e.epoch != epoch.load(std::memory_order_acquire)) continue;
            if (e.type == kEvNoteOn) {
                int64_t knownEndEvent = -1;
                int64_t knownEndOut = INT64_MAX;
                for (size_t bj = bi + 1; bj < batch.size(); ++bj) {
                    if (batch[bj].type == kEvNoteOff && batch[bj].noteId == e.noteId) {
                        knownEndEvent = batch[bj].samples;
                        knownEndOut = batch[bj].samples + kLatencySamples + batch[bj].hitSamples;
                        break;
                    }
                }
                handleNoteOn(e, knownEndEvent, knownEndOut);
            } else if (e.type == kEvRewind) {
                syllableCursor = 0;
                lastNote = LastNote{};
                job = Job{};
                {
                    std::lock_guard<std::mutex> lock(hlMu);
                    spanCount = 0;
                }
            } else if (e.type == kEvNoteOff) {
                int64_t nextOnset = 0;
                for (size_t bj = bi + 1; bj < batch.size(); ++bj) {
                    if (batch[bj].type == kEvNoteOff) continue;
                    if (batch[bj].type == kEvNoteOn && batch[bj].samples == e.samples) {
                        const ScoreSyllable* ns = nullptr;
                        if (!syllables.empty()) {
                            const size_t nextIdx = syllableCursor < syllables.size()
                                ? syllableCursor : 0;
                            ns = &syllables[nextIdx];
                        }
                        if (ns) nextOnset = static_cast<int64_t>(std::llround(onsetSeconds(*ns, workerOptions) * kSR));
                    }
                    break;
                }
                handleNoteOff(e, nextOnset);
            }
        }
        batch.clear();
        return true;
    }

    void processOffline(float* out, int frames) {
        syncPendingState();
        drainEventsSync();
        // Keep the wavetable sustain a little ahead of the whole block; the
        // host may consume thousands of blocks per second in a bounce.
        ensureExtensions(outPos.load(std::memory_order_relaxed) + frames +
                         static_cast<int64_t>(0.12 * kSR));
        drainDone();
        audioProcess(out, frames);
    }

    void takePendingText() {
        std::string text;
        {
            std::lock_guard<std::mutex> lock(uiMu);
            text = pendingText;
        }
        publishedText = text;
        {
            std::lock_guard<std::mutex> lock(syllableMu);
            syllables = engine.syllables(text);
        }
        syllableCursor = 0;
        prewarmTextVersion = textVersion.load();
    }
    void takePendingOptions() {
        std::lock_guard<std::mutex> lock(uiMu);
        workerOptions = pendingOptions;
        publishedOptions = workerOptions;
        transpose = workerOptions.transpose;
    }

    void prewarmLoop() {
        uint64_t seenT = textVersion.load(std::memory_order_acquire);
        uint64_t seenO = optionVersion.load(std::memory_order_acquire);
        uint64_t warmedT = 0, warmedO = 0;
        bool firstRun = true;
        while (!prewarmQuit.load(std::memory_order_relaxed)) {
            // The first pass starts immediately (the host has just activated
            // us). Later passes wait for one quiet interval so typing does not
            // prewarm every intermediate text.
            if (!firstRun) {
                std::unique_lock<std::mutex> lock(prewarmCvMu);
                prewarmCv.wait_for(lock, std::chrono::milliseconds(200),
                                   [this] { return prewarmQuit.load(std::memory_order_relaxed); });
            }
            const bool initialPass = firstRun;
            firstRun = false;
            if (prewarmQuit.load(std::memory_order_relaxed)) break;
            const uint64_t tv = textVersion.load(std::memory_order_acquire);
            const uint64_t ov = optionVersion.load(std::memory_order_acquire);
            if (tv == warmedT && ov == warmedO) { seenT = tv; seenO = ov; continue; }
            if (tv != seenT || ov != seenO) {
                seenT = tv;
                seenO = ov;
                if (!initialPass) continue;
            }
            std::string text;
            LemOptions opt;
            {
                std::lock_guard<std::mutex> lock(uiMu);
                text = pendingText;
                opt = pendingOptions;
            }
            std::vector<ScoreSyllable> syls;
            {
                std::lock_guard<std::mutex> lock(syllableMu);
                syls = engine.syllables(text);
            }
            LemOptions wopt = opt;
            wopt.autoTranspose = false;  // live is pitch-exact, same as note rendering
            wopt.transpose = opt.transpose;
            wopt.cachedTakeBonus = 2.0;  // reuse near-register takes (same as live)
            // Warm C3..C5 in 2-semitone steps, centre-out so the most common
            // registers are ready first. Every note in this range is within 1
            // semitone of an anchor; cachedTakeBonus=2 lets it reuse that
            // anchor's takes without pulling units from a distant register
            // (so formants/timbre stay natural even on a cold cache).
            static const int kAnchors[] = {60, 58, 62, 56, 64, 54, 66, 52, 68, 50, 70, 48, 72};
            const int kAnchorCount = static_cast<int>(sizeof(kAnchors) / sizeof(kAnchors[0]));
            const double lead = std::max(0.0, opt.consonantLeadMs) / 1000.0;
            unsigned hw = std::thread::hardware_concurrency();
            if (hw == 0) hw = 1;
            const unsigned activeBudget = std::max(1u, hw / 4);
            const unsigned idleBudget = std::max(1u, std::min<unsigned>(hw, 8));
            auto makeTarget = [&](const ScoreSyllable& syl, int anchor) {
                LemStreamNoteSpec spec;
                spec.duration = kBodyHold;
                spec.midi = anchor - opt.transpose;  // sounding pitch = anchor
                spec.velocity = 0.85;
                spec.includeOnset = true;
                spec.includeCoda = true;
                spec.prevMidi = -1;
                spec.preRoll = lead;
                LemTarget target;
                if (buildLemStreamTarget(syl, wopt, spec, target)) return target;
                return LemTarget{};
            };
            auto busyNow = [&]() -> bool {
                const int64_t last = lastNoteActivityMs.load(std::memory_order_relaxed);
                return anyNoteActive.load(std::memory_order_relaxed) ||
                       (last != 0 && wallMs() - last < 800);
            };
            auto prepareChunk = [&](const std::vector<LemTarget>& chunk) {
                if (chunk.empty()) return;
                std::string err;
                for (;;) {
                    if (prewarmQuit.load(std::memory_order_relaxed)) return;
                    if (textVersion.load(std::memory_order_acquire) != tv ||
                        optionVersion.load(std::memory_order_acquire) != ov)
                        return;
                    if (busyNow()) {
                        // Background budget while notes play: warming continues
                        // without starving the live worker.
                        engine.prepareTargets(chunk, wopt, &err, nullptr, nullptr, activeBudget);
                        return;
                    }
                    bool complete = false;
                    std::function<bool()> yield = [&]() { return busyNow(); };
                    engine.prepareTargets(chunk, wopt, &err, &yield, &complete, idleBudget);
                    if (complete) return;
                    // A note started mid-batch: finish the rest with the small
                    // active budget instead of 8 competing threads.
                }
            };
            for (int ai = 0; ai < kAnchorCount; ++ai) {
                if (prewarmQuit.load(std::memory_order_relaxed)) break;
                if (textVersion.load(std::memory_order_acquire) != tv ||
                    optionVersion.load(std::memory_order_acquire) != ov)
                    break;
                std::vector<LemTarget> chunk;
                chunk.reserve(syls.size());
                for (size_t i = 0; i < syls.size(); ++i) {
                    LemTarget target = makeTarget(syls[i], kAnchors[ai]);
                    if (!target.phones.empty()) chunk.push_back(std::move(target));
                }
                prepareChunk(chunk);
            }
            warmedT = tv;
            warmedO = ov;
            seenT = tv;
            seenO = ov;
        }
    }

    void workerLoop() {
        while (!workerQuit.load(std::memory_order_relaxed)) {
            bool did = syncPendingState();
            if (drainEventsSync()) did = true;
            maybeExtension();
            // Idle work: recycle segments.
            drainDone();
            if (!did) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    uint64_t lastOptionVersion = 0;
    std::vector<Event> batch;

    bool start() {
        if (workerRunning) return true;
        workerQuit.store(false);
        workerRunning = true;
        // reset audio state
        epoch.fetch_add(1, std::memory_order_acq_rel);
        outPos.store(0);
        activeCount = 0;
        audioNote = AudioNote{};
        job = Job{};
        lastNote = LastNote{};
        {
            std::lock_guard<std::mutex> lock(uiMu);
            workerOptions = pendingOptions;
            publishedOptions = pendingOptions;
            transpose = workerOptions.transpose;
            hitSamplesAtomic.store(static_cast<int64_t>(std::llround(pendingOptions.hitOffsetMs * kSR / 1000.0)),
                                   std::memory_order_relaxed);
        }
        // reset rings and pool ownership
        eventRing.clear();
        readyRing.clear();
        doneRing.clear();
        freeRing.clear();
        for (size_t i = 0; i < kMaxSegments; ++i) freeRing.push(static_cast<int>(i));
        {
            std::lock_guard<std::mutex> lock(hlMu);
            spanCount = 0;
        }
        prewarmTextVersion = 0;
        lastOptionVersion = 0;
        anyNoteActive.store(false, std::memory_order_relaxed);
        lastNoteActivityMs.store(0, std::memory_order_relaxed);
        if (offlineMode) {
            // Synchronous bounce: no worker/prewarm threads touch the state.
            workerQuit.store(true, std::memory_order_relaxed);
            prewarmQuit.store(true, std::memory_order_relaxed);
        } else {
            workerQuit.store(false, std::memory_order_relaxed);
            prewarmQuit.store(false, std::memory_order_relaxed);
            workerThread = std::thread([this] { workerLoop(); });
            prewarmThread = std::thread([this] { prewarmLoop(); });
        }
        return true;
    }

    void stop() {
        if (!workerRunning) return;
        workerQuit.store(true, std::memory_order_relaxed);
        prewarmQuit.store(true, std::memory_order_relaxed);
        prewarmCv.notify_all();
        if (prewarmThread.joinable()) prewarmThread.join();
        if (workerThread.joinable()) workerThread.join();
        workerRunning = false;
    }

    void setOfflineMode(bool offline) {
        if (offlineMode == offline) return;
        if (workerRunning) stop();  // caller restarts via start() when active
        offlineMode = offline;
    }

    void switchToOffline() {
        if (offlineMode) return;
        if (workerRunning) stop();  // joins threads, keeps transport/pool state
        offlineMode = true;
        workerRunning = true;
        workerQuit.store(true, std::memory_order_relaxed);
        prewarmQuit.store(true, std::memory_order_relaxed);
    }
};

LemLiveEngine::LemLiveEngine(LemEngine& engine) : impl_(std::make_unique<Impl>(engine)) {}
LemLiveEngine::~LemLiveEngine() = default;

bool LemLiveEngine::start(int sampleRate) {
    (void)sampleRate;  // internal engine rate is 44.1 kHz; the host wrapper resamples
    return impl_->start();
}
void LemLiveEngine::stop() { impl_->stop(); }
void LemLiveEngine::setOfflineMode(bool offline) { impl_->setOfflineMode(offline); }
void LemLiveEngine::switchToOffline() { impl_->switchToOffline(); }

void LemLiveEngine::setText(const std::string& text) {
    {
        std::lock_guard<std::mutex> lock(impl_->uiMu);
        impl_->pendingText = text;
    }
    impl_->textVersion.fetch_add(1, std::memory_order_release);
    impl_->prewarmCv.notify_all();
}
void LemLiveEngine::setOptions(const LemOptions& options) {
    {
        std::lock_guard<std::mutex> lock(impl_->uiMu);
        impl_->pendingOptions = options;
    }
    impl_->hitSamplesAtomic.store(static_cast<int64_t>(std::llround(options.hitOffsetMs * kSR / 1000.0)),
                                  std::memory_order_relaxed);
    impl_->optionVersion.fetch_add(1, std::memory_order_release);
    impl_->prewarmCv.notify_all();
}
std::string LemLiveEngine::text() const {
    std::lock_guard<std::mutex> lock(impl_->uiMu);
    return impl_->pendingText;
}
LemOptions LemLiveEngine::options() const {
    std::lock_guard<std::mutex> lock(impl_->uiMu);
    return impl_->pendingOptions;
}

void LemLiveEngine::noteOn(double timeSec, int midi, double velocity) {
    impl_->audioNoteOn(timeSec, midi, velocity);
}
void LemLiveEngine::noteOff(double timeSec, int midi) { impl_->audioNoteOff(timeSec, midi); }
void LemLiveEngine::allNotesOff(double timeSec) { impl_->audioAllNotesOff(timeSec); }
void LemLiveEngine::rewind(double timeSec) { impl_->audioRewind(timeSec); }
void LemLiveEngine::reset() {
    impl_->audioAllNotesOff(impl_->outPos.load() / static_cast<double>(kSR));
}

void LemLiveEngine::process(float* out, int frames) {
    if (impl_->offlineMode) impl_->processOffline(out, frames);
    else impl_->audioProcess(out, frames);
}
double LemLiveEngine::clockSeconds() const {
    return impl_->outPos.load(std::memory_order_relaxed) / static_cast<double>(kSR);
}

bool LemLiveEngine::wordAt(double timeSec, int& charBegin, int& charEnd) const {
    const int64_t t = static_cast<int64_t>(std::llround(timeSec * kSR));
    std::lock_guard<std::mutex> lock(impl_->hlMu);
    for (int i = impl_->spanCount - 1; i >= 0; --i) {
        const WordSpan& w = impl_->spans[static_cast<size_t>(i)];
        if (t >= w.startOut && t < w.endOut && w.begin >= 0) {
            charBegin = w.begin;
            charEnd = w.end;
            return true;
        }
    }
    return false;
}
bool LemLiveEngine::currentWord(int& charBegin, int& charEnd) const {
    return wordAt(clockSeconds(), charBegin, charEnd);
}

}  // namespace vox
