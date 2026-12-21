#include "app/soft_start.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>

using speaker::SoftStart;
using Block = std::array<int16_t, SoftStart::kBlockSamples>;

int main() {
    for (int16_t peak : {INT16_MIN, INT16_MAX, -1234, 1234}) {
        SoftStart envelope;
        assert(envelope.Begin(1));
        Block pcm{};
        // Opus padding and noise below the threshold must not use up the ramp.
        for (int level : {0, -32, 32}) {
            pcm.fill(level);
            envelope.Apply(pcm.data(), pcm.size());
            for (auto sample : pcm) assert(sample == 0);
        }

        int previous = 0;
        for (int offset = 0; offset < SoftStart::kFadeSamples; offset += pcm.size()) {
            pcm.fill(peak);
            assert(!envelope.Begin(1)); // Same session after a rebuffer.
            envelope.Apply(pcm.data(), pcm.size());
            if (!offset) assert(pcm.front() == 0);
            for (auto sample : pcm) {
                assert(peak < 0 ? (sample <= previous && sample >= peak)
                                : (sample >= previous && sample <= peak));
                assert(std::abs(sample - previous) <= 80); // No step at a block boundary.
                previous = sample;
            }
        }
        assert(previous == peak);
        pcm.fill(peak);
        envelope.Apply(pcm.data(), pcm.size());
        for (auto sample : pcm) assert(sample == peak);

        // A new conversation must fade again, even mid-block after silence.
        assert(envelope.Begin(3));
        pcm.fill(0);
        pcm.back() = peak;
        envelope.Apply(pcm.data(), pcm.size());
        assert(pcm.back() == 0);
    }
    puts("Audio: smooth signed fade-in, quiet lead-in, packet boundaries and restart passed");
}
