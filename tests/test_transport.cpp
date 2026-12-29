#include "voxcore/transport.h"
#include "test_common.h"

using vox::TransportTracker;

namespace {

void testArrangementEditsDoNotRestart() {
    TransportTracker t;
    // First start at project 0 restarts once.
    auto d = t.update(true, true, 0, 44100, 512);
    CHECK(d.restartLyric && d.cutSound);
    // Normal advance.
    d = t.update(true, true, 512, 44100, 512);
    CHECK(!d.restartLyric && !d.cutSound);
    // PDC / edit jumps the reported project time forward by 2 s: not a rewind.
    d = t.update(true, true, 512 * 2 + 88200, 44100, 512);
    CHECK(!d.restartLyric && !d.cutSound);
    // Small jitter backwards (100 samples): still not a rewind.
    const int64_t now = 512 * 2 + 88200 + 512;
    d = t.update(true, true, now - 100, 44100, 512);
    CHECK(!d.restartLyric && !d.cutSound);
    // Forward gaps and repeated/frozen positions are ignored.
    d = t.update(true, true, now + 5000, 44100, 512);
    CHECK(!d.restartLyric && !d.cutSound);
    d = t.update(true, true, now + 5000, 44100, 512);
    CHECK(!d.restartLyric && !d.cutSound);
}

void testStopAndResume() {
    TransportTracker t;
    t.update(true, true, 0, 44100, 512);
    for (int i = 1; i < 100; ++i) t.update(true, true, i * 512, 44100, 512);
    const int64_t stoppedAt = 99 * 512 + 512;
    // Stop: cut sound, keep the lyric cursor.
    auto d = t.update(true, false, stoppedAt, 44100, 512);
    CHECK(d.cutSound && !d.restartLyric);
    // Host keeps processing stopped blocks: no repeated cut.
    d = t.update(true, false, stoppedAt, 44100, 512);
    CHECK(!d.cutSound && !d.restartLyric);
    // Transient stop/play around an edit, resuming at the same position:
    // continue the lyric, do not start over.
    d = t.update(true, true, stoppedAt, 44100, 512);
    CHECK(!d.cutSound && !d.restartLyric);
}

void testRealRestartsRewind() {
    TransportTracker t;
    t.update(true, true, 0, 44100, 512);
    const int64_t sr = 44100;
    for (int i = 1; i < 500; ++i) t.update(true, true, i * 512, 44100, 512);
    const int64_t endPos = 499 * 512 + 512;
    // Loop wrap / seek back (5 s -> 0.5 s): restart the lyric.
    auto d = t.update(true, true, sr / 2, 44100, 512);
    CHECK(d.restartLyric && d.cutSound);
    // Advance normally after the wrap.
    d = t.update(true, true, sr / 2 + 512, 44100, 512);
    CHECK(!d.restartLyric && !d.cutSound);
    // Stop, then play again from the top: restart the lyric.
    const int64_t later = sr / 2 + 512 + 200 * 512;
    d = t.update(true, true, later, 44100, 512);
    CHECK(!d.restartLyric);
    d = t.update(true, false, later + 512, 44100, 512);
    CHECK(d.cutSound && !d.restartLyric);
    d = t.update(true, true, 0, 44100, 512);
    CHECK(d.restartLyric && d.cutSound);
    (void)endPos;
}

void testNoContextAndReset() {
    TransportTracker t;
    t.update(true, true, 0, 44100, 256);
    auto d = t.update(false, false, 0, 44100, 256);
    CHECK(!d.cutSound && !d.restartLyric);
    // Without a context the tracker state is preserved: a normal next block
    // still advances and does not restart.
    d = t.update(true, true, 256, 44100, 256);
    CHECK(!d.cutSound && !d.restartLyric);
    t.reset();
    d = t.update(true, true, 0, 44100, 256);
    CHECK(d.restartLyric && d.cutSound);
}

}  // namespace

void runTests() {
    testArrangementEditsDoNotRestart();
    testStopAndResume();
    testRealRestartsRewind();
    testNoContextAndReset();
}

TEST_MAIN()
