// lem_render: render a dump_target timeline with the Lem unit-selection synth
// (C++ implementation of the Lem unit-selection renderer).
//
// Usage:
//   lem_render bank.vxb audio_dir target.txt out.wav [options]
// Options:
//   --accent 0..1            native English <-> Japanese-accented English
//   --transpose N            semitones (default: auto, centre on reference median)
//   --max-len N              max unit length in phones (default 8)
//   --ref-weight W           brightness cost weight (default 0.08)
//   --no-perf                disable vibrato / micro-intonation / dynamics
//   --no-eq                  disable dry reference EQ
//   --protect-consonants     floor consonant durations inside units
//   --glide-ms N             note-to-note glide length inside legato runs
//   --hit-ms N               whole-phrase shift (+ later / - earlier), clamped at t=0
#include "voxcore/lem_engine.h"
#include "voxcore/lem_synth.h"
#include "voxcore/unitbank.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace vox;

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr,
                     "usage: %s bank.vxb audio_dir target.txt out.wav [--accent A] [--transpose N]\n"
                     "       [--max-len N] [--ref-weight W] [--no-perf] [--no-eq] [--protect-consonants]\n"
                     "       [--glide-ms N] [--hit-ms N]\n",
                     argv[0]);
        return 2;
    }
    const std::string bankPath = argv[1];
    const std::string audioDir = argv[2];
    const std::string targetPath = argv[3];
    const std::string outPath = argv[4];
    LemOptions opt;
    for (int i = 5; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return (i + 1 < argc) ? argv[++i] : ""; };
        if (a == "--accent") opt.accent = std::atof(next());
        else if (a == "--transpose") { opt.autoTranspose = false; opt.transpose = std::atoi(next()); }
        else if (a == "--max-len") opt.maxLen = std::atoi(next());
        else if (a == "--ref-weight") opt.refWeight = std::atof(next());
        else if (a == "--no-perf") opt.perf = false;
        else if (a == "--no-eq") opt.eq = false;
        else if (a == "--protect-consonants") opt.protectConsonants = true;
        else if (a == "--glide-ms") opt.glideMs = std::atof(next());
        else if (a == "--hit-ms") opt.hitOffsetMs = std::atof(next());
        else {
            std::fprintf(stderr, "unknown option: %s\n", a.c_str());
            return 2;
        }
    }
    UnitBank bank;
    std::string err;
    if (!bank.load(bankPath, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    LemTarget target;
    if (!parseLemTarget(targetPath, target, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (opt.hitOffsetMs != 0.0) shiftLemTarget(target, opt.hitOffsetMs);
    std::vector<float> audio;
    int sr = 0;
    if (!renderLem(bank, audioDir, target, opt, audio, &sr, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (!writeWavFloat32(outPath, audio, sr)) {
        std::fprintf(stderr, "error: cannot write %s\n", outPath.c_str());
        return 1;
    }
    std::printf("wrote %s dur=%.3f units=? phones=%zu sr=%d accent=%.2f\n", outPath.c_str(),
                audio.size() / static_cast<double>(sr), target.phones.size(), sr, opt.accent);
    return 0;
}
