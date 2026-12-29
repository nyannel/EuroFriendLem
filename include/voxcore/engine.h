// VoxCore engine: voice controls, offline renderer and block-streaming renderer.
#pragma once

#include "voxcore/compiler.h"
#include "voxcore/types.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace vox {

// All normalized 0..1 controls below are the same controls the VST UI shows as
// 0..100 (or as documented physical units for the ones with units).
struct VoiceParams {
    // ---- timbre ----
    float formant_size = 1.00f; // 0.85..1.15, tract length / formant scaling
    float body = 0.55f;         // low-harmonic weight / chest density
    float brightness = 0.55f;   // glottal closure, spectral tilt
    float twang = 0.40f;        // epilaryngeal brightness / singer's formant region
    float air = 0.20f;          // aspiration noise in voiced sound
    float roughness = 0.00f;    // subharmonics f0/2, fry / rattle
    float register_bias = 0.00f; // -1..+1, chest <-> head/falsetto
    float nasal = 0.05f;        // nasal colouring of vowels

    // ---- singing process ----
    float glide_ms = 70.0f;            // 0..160 ms, base time for a note-to-note glide
    float scoop_cents = 15.0f;         // -100..+100 cents, + = from below
    float vibrato_depth_st = 0.70f;    // 0..2.5 semitones peak-to-peak
    float vibrato_rate_hz = 5.8f;      // 4..8 Hz
    float vibrato_delay_ms = 180.0f;   // 0..400 ms (notes shorter than delay+~0.25 s stay straight)
    float rearticulation = 0.45f;      // 0..1, repeated-note attack
    float consonant_timing = 1.0f;     // 0.5..1.5, compile-time consonant scale
    float dynamics = 0.60f;            // 0..1, velocity -> effort response

    // ---- advanced ----
    float articulation = 0.65f;        // 0..1, crispness vs coarticulation blur
    float humanize = 0.30f;            // 0..1, timing-independent micro variation
    float vibrato_irregularity = 0.35f;
    float breath_intake = 0.0f;        // 0..1, reserved (phase B)
    float breath_tone = 0.50f;         // 0..1, dark <-> bright noise
    float base_effort = 0.50f;         // 0..1

    void clamp();
};

struct RenderSettings {
    double sample_rate = 48000.0;
    uint32_t seed = 0x51A7E123u;
    float output_gain = 1.0f;
};

class StreamRenderer {
public:
    StreamRenderer(const CompiledPhrase& phrase, const VoiceParams& voice, RenderSettings settings);
    ~StreamRenderer();
    StreamRenderer(StreamRenderer&&) noexcept;
    StreamRenderer& operator=(StreamRenderer&&) noexcept;
    StreamRenderer(const StreamRenderer&) = delete;
    StreamRenderer& operator=(const StreamRenderer&) = delete;

    size_t totalFrames() const;
    size_t position() const;
    // Writes exactly `frames` samples: active audio first, then zero padding
    // after the phrase has ended. Returns how many frames were active (0 when
    // the phrase is already finished). Real-time safe after construction.
    size_t render(float* out, size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class Engine {
public:
    Engine() = default;

    size_t loadDictionary(const std::string& path) { return compiler_.loadDictionary(path); }
    const TextCompiler& compiler() const { return compiler_; }
    TextCompiler& compiler() { return compiler_; }

    CompiledPhrase compile(const Score& score, const VoiceParams& voice,
                           const CompileOptions& options = CompileOptions());

    std::vector<float> render(const CompiledPhrase& phrase, const VoiceParams& voice,
                              RenderSettings settings = RenderSettings());

private:
    TextCompiler compiler_;
};

} // namespace vox
