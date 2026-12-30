#include "../Sources/Runtime/PalPresentationClock.h"
#include <cassert>
#include <cmath>

int main() {
    PalPresentationClock clock;
    const auto first = clock.schedule(42, 1.0);
    const auto late = clock.schedule(43, 1.041);
    assert(late >= 1.041 && late - first < 0.028);
    assert(std::abs(clock.schedule(44, 1.050) - late - 0.020) < 1e-8);
    assert(std::abs(clock.schedule(45, 9.0) - 9.020) < 1e-8);
    assert(std::abs(clock.schedule(1, 9.1) - 9.120) < 1e-8);
}
