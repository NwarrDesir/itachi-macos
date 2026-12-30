#pragma once
#include <algorithm>
#include <cstdint>

// Only presentation uses wall time. The EE counts PAL fields.
class PalPresentationClock {
    static constexpr double field = 0.020;
    static constexpr double margin = 0.004;
    static constexpr double maxCorrection = 0.008;
    uint64_t previousTick = 0;
    double previousTarget = 0;

  public:
    double schedule(uint64_t tick, double now) {
        double target = now + field;
        if (tick > previousTick && previousTarget > 0) {
            double due = previousTarget + double(tick - previousTick) * field;
            double lead = due - now;
            // After a pause the old deadline is meaningless.
            if (lead >= -3 * field && lead <= 3 * field) {
                if (lead < -field) {
                    target = now + margin;
                } else {
                    // Missing a deadline by 1 ms shouldn't cost another 20 ms.
                    double desired = std::clamp(lead, margin, 2 * field - margin);
                    target = due + std::clamp(desired - lead, -maxCorrection, maxCorrection);
                }
            }
            // An older drawable may still be queued.
            target = std::max(target, previousTarget + 0.001);
        }
        previousTick = tick;
        previousTarget = std::max(now, target);
        return previousTarget;
    }
};
