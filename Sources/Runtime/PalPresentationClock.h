#pragma once
#include <algorithm>
#include <cstdint>

class PalPresentationClock {
    static constexpr double field = 0.020;
    static constexpr double margin = 0.004;
    uint64_t previousTick = 0;
    double previousTarget = 0;

  public:
    double schedule(uint64_t tick, double now) {
        double target = now + field;
        if (previousTarget > 0 && tick > previousTick) {
            const double due = previousTarget + double(tick - previousTick) * field;
            const double lead = due - now;
            if (lead >= -3 * field && lead <= 4 * field) {
                // AppKit sometimes hands us two fields together. Keep their PAL spacing.
                // Recover excess lead slowly so two targets don't share a 60 Hz refresh.
                const double excess = std::clamp(lead - (2 * field - margin), 0.0, 0.001);
                // A progressive pair needs time for the HD pass and the compositor.
                const double minimumLead = tick - previousTick == 2 ? field * 0.5 : margin;
                target = std::max(now + minimumLead, due - excess);
            } else {
                // A pause or fast-forward invalidates the old phase.
                target = std::max(target, previousTarget + 0.001);
            }
        }
        previousTick = tick;
        previousTarget = target;
        return target;
    }
};
