#include "voxcore/engine.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vox {

namespace {
inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
}

void VoiceParams::clamp() {
    formant_size = clampf(formant_size, 0.80f, 1.20f);
    body = clampf(body, 0.0f, 1.0f);
    brightness = clampf(brightness, 0.0f, 1.0f);
    twang = clampf(twang, 0.0f, 1.0f);
    air = clampf(air, 0.0f, 1.0f);
    roughness = clampf(roughness, 0.0f, 1.0f);
    register_bias = clampf(register_bias, -1.0f, 1.0f);
    nasal = clampf(nasal, 0.0f, 1.0f);

    glide_ms = clampf(glide_ms, 0.0f, 200.0f);
    scoop_cents = clampf(scoop_cents, -100.0f, 100.0f);
    vibrato_depth_st = clampf(vibrato_depth_st, 0.0f, 2.5f);
    vibrato_rate_hz = clampf(vibrato_rate_hz, 3.0f, 9.0f);
    vibrato_delay_ms = clampf(vibrato_delay_ms, 0.0f, 600.0f);
    rearticulation = clampf(rearticulation, 0.0f, 1.0f);
    consonant_timing = clampf(consonant_timing, 0.5f, 1.5f);
    dynamics = clampf(dynamics, 0.0f, 1.0f);

    articulation = clampf(articulation, 0.0f, 1.0f);
    humanize = clampf(humanize, 0.0f, 1.0f);
    vibrato_irregularity = clampf(vibrato_irregularity, 0.0f, 1.0f);
    breath_intake = clampf(breath_intake, 0.0f, 1.0f);
    breath_tone = clampf(breath_tone, 0.0f, 1.0f);
    base_effort = clampf(base_effort, 0.15f, 1.0f);
}

CompiledPhrase Engine::compile(const Score& score, const VoiceParams& voice, const CompileOptions& options) {
    CompileOptions opts = options;
    opts.consonant_timing = clampf(voice.consonant_timing, 0.5f, 1.5f);
    return compiler_.compile(score.text, score.notes, opts);
}

std::vector<float> Engine::render(const CompiledPhrase& phrase, const VoiceParams& voice, RenderSettings settings) {
    StreamRenderer renderer(phrase, voice, settings);
    const size_t total = renderer.totalFrames();
    std::vector<float> out(total, 0.0f);
    size_t done = 0;
    while (done < total) {
        const size_t n = renderer.render(out.data() + done, total - done);
        if (n == 0) break;
        done += n;
    }
    return out;
}

} // namespace vox
