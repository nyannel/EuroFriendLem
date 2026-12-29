// vox_render: compile a simple score file and render a dry mono WAV.
//
// Score file format (one directive per line, '#' starts a comment):
//   tempo 150
//   text: Rise up tonight, we are running in the light!
//   note <startBeat> <durBeats> <midi> [velocity]
//
// Times are in beats and converted with the single tempo value.

#include "voxcore/engine.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool loadScore(const std::string& path, vox::Score& score, double& bpm, std::string& err) {
    std::ifstream in(path);
    if (!in) { err = "cannot open score file: " + path; return false; }
    bpm = 120.0;
    struct BeatNote { double start; double dur; int midi; float vel; };
    std::vector<BeatNote> bn;
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        line = trim(line);
        if (line.empty()) continue;
        if (line.rfind("tempo", 0) == 0) {
            std::istringstream iss(line.substr(5));
            if (!(iss >> bpm) || bpm <= 0.0) { err = "bad tempo at line " + std::to_string(lineNo); return false; }
            continue;
        }
        if (line.rfind("text:", 0) == 0) {
            std::string t = trim(line.substr(5));
            if (!score.text.empty()) score.text += " ";
            score.text += t;
            continue;
        }
        if (line.rfind("note", 0) == 0) {
            std::istringstream iss(line.substr(4));
            BeatNote b;
            b.vel = 0.85f;
            if (!(iss >> b.start >> b.dur >> b.midi)) { err = "bad note at line " + std::to_string(lineNo); return false; }
            iss >> b.vel;
            bn.push_back(b);
            continue;
        }
        err = "unknown directive at line " + std::to_string(lineNo);
        return false;
    }
    const double secPerBeat = 60.0 / bpm;
    score.notes.clear();
    for (const BeatNote& b : bn) {
        vox::Note n;
        n.start = b.start * secPerBeat;
        n.duration = b.dur * secPerBeat;
        n.midi = b.midi;
        n.velocity = b.vel;
        score.notes.push_back(n);
    }
    return true;
}

void writeWav16(const std::string& path, const std::vector<float>& samples, int sampleRate) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot open output file: " + path);
    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 2);
    const uint32_t riffSize = 36 + dataBytes;
    const uint16_t audioFormat = 1, channels = 1, bits = 16;
    const uint16_t blockAlign = channels * bits / 8;
    const uint32_t byteRate = static_cast<uint32_t>(sampleRate) * blockAlign;
    const uint32_t fmtSize = 16;
    auto u16 = [&](uint16_t v) {
        const char b[2] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff)};
        out.write(b, 2);
    };
    auto u32 = [&](uint32_t v) {
        const char b[4] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff),
                           static_cast<char>((v >> 16) & 0xff), static_cast<char>((v >> 24) & 0xff)};
        out.write(b, 4);
    };
    auto tag = [&](const char t[4]) { out.write(t, 4); };
    tag("RIFF"); u32(riffSize); tag("WAVE");
    tag("fmt "); u32(fmtSize);
    u16(audioFormat); u16(channels); u32(static_cast<uint32_t>(sampleRate)); u32(byteRate); u16(blockAlign); u16(bits);
    tag("data"); u32(dataBytes);
    for (float f : samples) {
        const int v = static_cast<int>(std::lrint(std::max(-1.0f, std::min(1.0f, f)) * 32767.0f));
        u16(static_cast<uint16_t>(static_cast<int16_t>(v)));
    }
}

void printUsage() {
    std::cerr << "usage: vox_render <score-file> <out.wav> [options]\n"
                 "  --dict <path>          CMUdict file (default: VOXCORE_DICT or compiled data dir)\n"
                 "  --sr <rate>            sample rate (default 48000)\n"
                 "  --param <name=value>   override a VoiceParams field (repeatable)\n"
                 "  --normalize            scale output peak to -1 dBFS (for auditions)\n"
                 "  --help\n";
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.size() < 2 || std::find(args.begin(), args.end(), "--help") != args.end()) {
        printUsage();
        return args.size() < 2 ? 2 : 0;
    }
    const std::string scorePath = args[0];
    const std::string outPath = args[1];
    std::string dictPath;
    int sampleRate = 48000;
    bool normalize = false;
    std::vector<std::pair<std::string, float>> overrides;

    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--dict" && i + 1 < args.size()) { dictPath = args[++i]; }
        else if (args[i] == "--sr" && i + 1 < args.size()) { sampleRate = std::atoi(args[++i].c_str()); }
        else if (args[i] == "--normalize") { normalize = true; }
        else if (args[i] == "--param" && i + 1 < args.size()) {
            const std::string kv = args[++i];
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) { std::cerr << "bad --param: " << kv << "\n"; return 2; }
            overrides.emplace_back(kv.substr(0, eq), std::strtof(kv.substr(eq + 1).c_str(), nullptr));
        } else {
            std::cerr << "unknown option: " << args[i] << "\n";
            printUsage();
            return 2;
        }
    }
    if (dictPath.empty()) {
        const char* env = std::getenv("VOXCORE_DICT");
        dictPath = env ? env : (std::string(VOXCORE_DATA_DIR) + "/cmudict.dict");
    }

    vox::Score score;
    double bpm = 120.0;
    std::string err;
    if (!loadScore(scorePath, score, bpm, err)) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }

    vox::Engine engine;
    const size_t dictSize = engine.loadDictionary(dictPath);
    if (dictSize == 0) {
        std::cerr << "warning: could not load dictionary " << dictPath << "; using tiny built-in fallback\n";
    }

    vox::VoiceParams voice;
    auto setParam = [&](const std::string& name, float value) {
        if (name == "formant_size") voice.formant_size = value;
        else if (name == "body") voice.body = value;
        else if (name == "brightness") voice.brightness = value;
        else if (name == "twang") voice.twang = value;
        else if (name == "air") voice.air = value;
        else if (name == "roughness") voice.roughness = value;
        else if (name == "register_bias") voice.register_bias = value;
        else if (name == "nasal") voice.nasal = value;
        else if (name == "glide_ms") voice.glide_ms = value;
        else if (name == "scoop_cents") voice.scoop_cents = value;
        else if (name == "vibrato_depth_st") voice.vibrato_depth_st = value;
        else if (name == "vibrato_rate_hz") voice.vibrato_rate_hz = value;
        else if (name == "vibrato_delay_ms") voice.vibrato_delay_ms = value;
        else if (name == "rearticulation") voice.rearticulation = value;
        else if (name == "consonant_timing") voice.consonant_timing = value;
        else if (name == "dynamics") voice.dynamics = value;
        else if (name == "articulation") voice.articulation = value;
        else if (name == "humanize") voice.humanize = value;
        else if (name == "vibrato_irregularity") voice.vibrato_irregularity = value;
        else if (name == "breath_tone") voice.breath_tone = value;
        else if (name == "base_effort") voice.base_effort = value;
        else { std::cerr << "warning: unknown param " << name << "\n"; }
    };
    for (const auto& kv : overrides) setParam(kv.first, kv.second);
    voice.clamp();

    vox::CompiledPhrase phrase = engine.compile(score, voice);
    for (const auto& w : phrase.warnings) std::cerr << "compiler: " << w << "\n";

    vox::RenderSettings rs;
    rs.sample_rate = sampleRate;
    std::vector<float> audio = engine.render(phrase, voice, rs);

    double peak = 0.0, sumSq = 0.0;
    for (float s : audio) {
        peak = std::max(peak, std::fabs(static_cast<double>(s)));
        sumSq += static_cast<double>(s) * static_cast<double>(s);
    }
    double rms = audio.empty() ? 0.0 : std::sqrt(sumSq / static_cast<double>(audio.size()));
    if (normalize && peak > 1e-9) {
        const float target = std::pow(10.0f, -1.0f / 20.0f);
        const float gain = static_cast<float>(target / peak);
        sumSq = 0.0;
        for (float& s : audio) {
            s = std::max(-1.0f, std::min(1.0f, s * gain));
            sumSq += static_cast<double>(s) * static_cast<double>(s);
        }
        peak = target;
        rms = std::sqrt(sumSq / static_cast<double>(audio.size()));
    }
    writeWav16(outPath, audio, sampleRate);

    std::cout << "rendered " << phrase.notes.size() << " notes, " << phrase.syllables.size() << " syllables, "
              << phrase.phones.size() << " phones, " << phrase.phrases.size() << " phrases\n";
    std::cout << "duration " << std::fixed << std::setprecision(3) << phrase.duration << " s, "
              << audio.size() << " frames @ " << sampleRate << " Hz, peak " << peak << ", rms " << rms
              << " (" << (rms > 0 ? 20.0 * std::log10(rms) : -999.0) << " dBFS)\n";
    std::cout << "wrote " << outPath << "\n";
    return 0;
}
