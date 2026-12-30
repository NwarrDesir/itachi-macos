#include "../Sources/Online/Duel.h"
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>
using namespace duel;
static Pad actual(int player, unsigned n) {
    return Pad{uint16_t(n * (player + 1)), uint8_t(n), uint8_t(n >> 8), uint8_t(100 * player),
               uint8_t(n * 3)};
}

int main() {
    assert(route(555, 0).buttons == 64 && route(555, 1).buttons == 0);
    assert(route(4700, 1).buttons == 8 && route(4700, 0).buttons == 0);
    for (unsigned lag = 1; lag <= maxDelay; ++lag) {
        Timeline t[2];
        std::mt19937 rnd(lag);
        for (auto& line : t)
            line.start(lag);
        struct Message {
            unsigned at;
            int to;
            Packet p;
        };
        std::vector<Message> messages;
        unsigned pushed[2] = {}, applied[2] = {};
        for (unsigned step = 0; step < 200000 && (applied[0] < 4000 || applied[1] < 4000); ++step) {
            for (int i = 0; i < 2; ++i) {
                auto n = t[i].done + 1;
                if (n > pushed[i] && n <= 4000) {
                    t[i].push(n, actual(i, n), n * 1234567ull);
                    pushed[i] = n;
                }
                Packet p;
                t[i].fill(p);
                if (rnd() % 100 >= 15) {
                    messages.push_back({unsigned(step + rnd() % 6), 1 - i, p});
                    if (rnd() % 5 == 0)
                        messages.push_back({step + 10, 1 - i, p});
                }
            }
            std::erase_if(messages, [&](auto& m) {
                if (m.at != step)
                    return false;
                t[m.to].take(m.p);
                return true;
            });
            for (int i = 0; i < 2; ++i) {
                assert(!t[i].failed);
                if (!t[i].ready() || applied[i] >= 4000)
                    continue;
                Pad pads[2];
                t[i].pop(i, pads);
                ++applied[i];
                for (int seat = 0; seat < 2; ++seat)
                    assert(pads[seat] == (applied[i] <= lag ? Pad{} : actual(seat, applied[i] - lag)));
            }
        }
        assert(applied[0] == 4000 && applied[1] == 4000);
    }
    Timeline a, b;
    a.start(2);
    b.start(2);
    a.push(1, {}, 1);
    b.push(1, {}, 2);
    Packet p;
    a.fill(p);
    b.take(p);
    assert(b.failed && !b.ready());
    Timeline c;
    c.start(2);
    c.push(1, {}, 1);
    auto malformed = p;
    malformed.count = 255;
    c.take(malformed);
    assert(!c.ready());
    c.take(p);
    assert(c.ready());
    p.pads[2].buttons = 1;
    c.take(p);
    assert(c.failed);
    puts("Duel: 24000 fields with loss, duplicates, delays, reordering and ring wrap passed. Mismatch and "
         "conflict rejected.");
}
