#pragma once
#include "../Metal/MetalSurface.h"
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <utility>

// A pair of PAL fields can finish between two AppKit polls.
class PalFrameQueue {
  public:
    struct Frame {
        uint64_t tick;
        MetalSurfacePtr surface;
    };
    static constexpr unsigned capacity = 3;
    // Three drawables, the AppKit handoff, the current field and the next scanout.
    static constexpr unsigned surfaceCount = 3 + capacity + 2;

    void publish(uint64_t tick, MetalSurfacePtr surface) {
        {
            std::lock_guard lock(mutex);
            if (tick <= latest)
                clear();
            // The CPU fallback reuses one pixel buffer. Keep any earlier Metal frames.
            if (count && !frames[(first + count - 1) % capacity].surface)
                --count;
            latest = tick;
            if (count == capacity) {
                // AppKit stopped draining. Don't block the VU worker and starve audio.
                first = (first + 1) % capacity;
                --count;
                ++overruns;
            }
            frames[(first + count) % capacity] = {tick, std::move(surface)};
            ++count;
        }
        ready.notify_one();
    }

    std::optional<Frame> take(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        if (!ready.wait_for(lock, timeout, [this] { return count != 0; }))
            return std::nullopt;
        Frame result = std::move(frames[first]);
        first = (first + 1) % capacity;
        --count;
        return result;
    }

    bool current(uint64_t tick) {
        std::lock_guard lock(mutex);
        return tick == latest;
    }

    uint64_t overflowCount() {
        std::lock_guard lock(mutex);
        return overruns;
    }

  private:
    void clear() {
        frames = {};
        first = count = 0;
    }
    std::mutex mutex;
    std::condition_variable ready;
    std::array<Frame, capacity> frames{};
    unsigned first = 0, count = 0;
    uint64_t latest = 0, overruns = 0;
};
