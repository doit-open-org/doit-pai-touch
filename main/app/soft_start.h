#pragma once

#include <cstddef>
#include <cstdint>

namespace speaker {

// One envelope per playback session. A decoder packet boundary, a pause in
// a reply or an empty network queue must not repeatedly attenuate speech.
class SoftStart {
public:
    static constexpr int kBlockSamples = 160; // 10 ms at 16 kHz
    static constexpr int kSilentBlocks = 6;
    static constexpr int kFadeSamples = 4 * kBlockSamples;

    bool Begin(unsigned generation) {
        if (generation == generation_) return false;
        generation_ = generation;
        position_ = 0;
        return true;
    }

    void Apply(int16_t* samples, size_t count) {
        for (size_t i = 0; i < count && position_ < kFadeSamples; ++i) {
            // Ignore a silent Opus lead-in. Start the ramp at the first
            // sample above approximately -60 dBFS, including negative peaks.
            if (!position_ && samples[i] >= -32 && samples[i] <= 32) {
                samples[i] = 0;
                continue;
            }
            // Smoothstep has zero slope at both ends. Run it on the PCM,
            // never by issuing synchronous volume RPCs in the 10 ms loop.
            const float t = float(position_++) / (kFadeSamples - 1);
            const float gain = t * t * (3.f - 2.f * t);
            samples[i] = static_cast<int16_t>(samples[i] * gain);
        }
    }

private:
    unsigned generation_ = 0;
    int position_ = kFadeSamples;
};

} // namespace speaker
