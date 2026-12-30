#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace AppleAudio {
constexpr unsigned capacity = 16384;
struct Stereo {
    float l, r;
};
struct Stream {
    Stereo samples[capacity]{};
    alignas(64) std::atomic<uint64_t> in{0};
    alignas(64) std::atomic<uint64_t> out{0}, discard{0};
    std::atomic<bool> paused{true}, starved{false};
    std::atomic<float> speed{1};
    double fraction = 0;
    uint64_t rendered = 0, underflows = 0;

    // One writer on the IOP thread. Only the Core Audio callback advances out.
    void render(float* left, float* right, unsigned frames) {
        const bool running = !paused.load(std::memory_order_acquire);
        uint64_t pos = out.load(std::memory_order_relaxed);
        auto cut = discard.load(std::memory_order_acquire);
        if (cut > pos) {
            pos = cut;
            fraction = 0;
        }
        auto end = in.load(std::memory_order_acquire);
        auto ratio = speed.load(std::memory_order_relaxed);
        unsigned i = 0;
        if (running) {
            while (i < frames) {
                // A whole sample needs no lookahead, even at the end of the ring.
                if (pos + (fraction != 0) >= end) {
                    end = in.load(std::memory_order_acquire);
                    if (pos + (fraction != 0) >= end)
                        break;
                }
                Stereo a = samples[pos % capacity];
                if (fraction != 0) {
                    Stereo b = samples[(pos + 1) % capacity];
                    a.l += float(fraction) * (b.l - a.l);
                    a.r += float(fraction) * (b.r - a.r);
                }
                left[i] = a.l;
                right[i] = a.r;
                fraction += ratio;
                unsigned consumed = unsigned(fraction);
                fraction -= consumed;
                pos += consumed;
                ++i;
            }
            rendered += i;
            starved.store(i != frames, std::memory_order_relaxed);
            if (i != frames) {
                ++underflows;
                pos = end;
                fraction = 0;
            }
        }
        std::fill(left + i, left + frames, 0.f);
        std::fill(right + i, right + frames, 0.f);
        out.store(pos, std::memory_order_release);
    }
};
} // namespace AppleAudio
