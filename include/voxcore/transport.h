// Host transport changes -> lyric restart policy, free of VST3 types so the
// rules can be unit tested.
#pragma once

#include <cstdint>

namespace vox {

// The live instrument must keep singing across arrangement edits. DAWs often
// update projectTimeSamples when an edit changes latency compensation or when
// the playhead is nudged, so only a clear backward relocation (loop wrap, seek
// back, restart from the top) resets the lyric. Forward jumps and small gaps
// are just edits.
class TransportTracker {
public:
    struct Decision {
        bool cutSound = false;     // stop currently sounding notes
        bool restartLyric = false; // rewind the syllable cursor / drop segments
    };

    Decision update(bool hasContext, bool playing, int64_t projectTimeSamples,
                    int sampleRate, int blockFrames) {
        Decision d;
        if (!hasContext) return d;
        if (!playing) {
            // Stop: cut the sound, but keep the syllable cursor. If playback
            // resumes later from the same/forward position (a transient stop
            // around an edit), the lyric continues where it left off.
            if (wasPlaying_) d.cutSound = true;
            wasPlaying_ = false;
            return d;
        }

        const int64_t sr = sampleRate > 0 ? sampleRate : 44100;
        const int64_t backThreshold = sr / 4;  // 250 ms
        bool restart = false;
        if (havePosition_) {
            if (wasPlaying_) {
                const int64_t expected = lastProjectTime_ + lastBlockFrames_;
                if (projectTimeSamples + backThreshold < expected) restart = true;
            } else if (projectTimeSamples + backThreshold < lastProjectTime_) {
                // Resumed after a stop, clearly before where playback stopped.
                restart = true;
            }
        } else if (projectTimeSamples == 0) {
            // First playback start from the top: start at the first syllable
            // even if some notes were auditioned while stopped.
            restart = true;
        }

        if (restart) {
            d.cutSound = true;
            d.restartLyric = true;
        }
        wasPlaying_ = true;
        havePosition_ = true;
        lastProjectTime_ = projectTimeSamples;
        lastBlockFrames_ = blockFrames > 0 ? blockFrames : 0;
        return d;
    }

    void reset() {
        wasPlaying_ = false;
        havePosition_ = false;
        lastProjectTime_ = 0;
        lastBlockFrames_ = 0;
    }

private:
    bool wasPlaying_ = false;
    bool havePosition_ = false;
    int64_t lastProjectTime_ = 0;
    int64_t lastBlockFrames_ = 0;
};

}  // namespace vox
