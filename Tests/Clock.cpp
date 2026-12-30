#include "../Sources/Runtime/PalPresentationClock.h"
#include "../Sources/Runtime/PalFrameQueue.h"
#include <cassert>
#include <cmath>

struct MetalSurface {};

int main() {
    PalPresentationClock clock;
    const auto first = clock.schedule(42, 1.0);
    const auto late = clock.schedule(43, 1.041);
    assert(late >= 1.041 && late - first < 0.028);
    assert(std::abs(clock.schedule(44, 1.050) - late - 0.020) < 1e-8);
    assert(std::abs(clock.schedule(45, 9.0) - 9.020) < 1e-8);
    assert(std::abs(clock.schedule(1, 9.1) - 9.120) < 1e-8);

    // The second field is already ready when the first one leaves the queue.
    PalPresentationClock burst;
    double target = burst.schedule(1, 1.0);
    for (unsigned tick = 2; tick < 10002; ++tick) {
        double now = 1.0 + (tick - 1) * 0.020 + (tick % 2 ? 0.0 : 0.020);
        double next = burst.schedule(tick, now);
        assert(next - target > 1.0 / 60.0 && next >= now);
        assert(next - now < 0.045);
        target = next;
    }

    PalPresentationClock pairs;
    pairs.schedule(8, 1.0);
    const double delayed = pairs.schedule(10, 1.056);
    assert(std::abs(delayed - 1.066) < 1e-8);
    assert(std::abs(pairs.schedule(12, 1.080) - delayed - 0.040) < 1e-8);

    PalFrameQueue queue;
    using namespace std::chrono_literals;
    auto firstImage = std::make_shared<MetalSurface>();
    auto secondImage = std::make_shared<MetalSurface>();
    queue.publish(1, firstImage);
    queue.publish(2, firstImage);
    queue.publish(3, secondImage);
    auto a = queue.take(0ms);
    auto b = queue.take(0ms);
    auto c = queue.take(0ms);
    assert(a && a->tick == 1 && a->surface == firstImage);
    assert(b && b->tick == 2 && b->surface == firstImage);
    assert(c && c->tick == 3 && c->surface == secondImage);
    assert(!queue.take(0ms) && queue.overflowCount() == 0);

    for (unsigned i = 4; i <= 8; ++i)
        queue.publish(i, firstImage);
    assert(queue.overflowCount() == 2 && queue.take(0ms)->tick == 6);
    assert(queue.take(0ms)->tick == 7);
    queue.publish(9, {});
    queue.publish(10, {});
    assert(queue.current(10) && !queue.current(9));
    assert(queue.take(0ms)->tick == 8);
    assert(queue.take(0ms)->tick == 10 && !queue.take(0ms));
    queue.publish(11, firstImage);
    queue.publish(1, secondImage);
    assert(queue.take(0ms)->tick == 1 && !queue.take(0ms));
}
