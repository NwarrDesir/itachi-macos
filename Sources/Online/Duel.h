#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace duel {
constexpr uint32_t entry = 4760;
constexpr unsigned version = 0x4d560104;
constexpr unsigned maxDelay = 6, history = 10;
#pragma pack(push, 1)
struct Pad {
    uint16_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
    bool operator==(const Pad&) const = default;
};
// Little-endian wire layout. Transport appends a 16-byte tag.
struct Packet {
    uint32_t protocol = version;
    uint8_t side = 0, delay = 0, count = 0, flags = 0;
    uint32_t number = 0, echo = 0, ack = 0, first = 0, check = 0;
    uint64_t digest = 0;
    Pad pads[history]{};
    char name[16]{};
};
#pragma pack(pop)
static_assert(sizeof(Packet) == 112 && sizeof(Pad) == 6);
enum : uint8_t { Ready = 1, Leave = 2, Probe = 4, DirectEcho = 8 };
inline Pad route(unsigned tick, int port) {
    constexpr uint16_t cross = 1 << 14, start = 8;
    constexpr unsigned actions[][3] = {{555, 64, 0},     {650, cross, 0},  {2866, start, 0}, {3116, start, 0},
                                       {3306, 16, 0},    {3436, cross, 0}, {3965, 64, 0},    {4001, cross, 0},
                                       {4373, cross, 0}, {4409, cross, 0}, {4700, start, 1}};
    for (auto& a : actions)
        if (a[2] == unsigned(port) && tick - a[0] < 6)
            return Pad{uint16_t(a[1])};
    return {};
}

// Frame numbers distinguish a late packet from the next lap of the ring.
class Timeline {
    struct Frame {
        uint32_t at = 0;
        Pad pad;
    };
    std::array<Frame, 128> local{}, remote{};
    struct Mark {
        uint32_t at = 0;
        uint64_t hash = 0;
    };
    std::array<Mark, 8> mine{}, theirs{};
    uint32_t latest = 0, peerAck = 0, mark = 0;
    bool compare(unsigned i) {
        return !mine[i].at || mine[i].at != theirs[i].at || mine[i].hash == theirs[i].hash;
    }

  public:
    uint32_t done = 0, verified = 0;
    unsigned lag = 0;
    bool failed = false;
    void start(unsigned d) {
        lag = std::clamp(d, 1u, maxDelay);
        for (unsigned n = 1; n <= lag; ++n)
            local[n] = remote[n] = {n, {}};
        latest = lag;
    }
    void push(uint32_t frame, Pad pad, uint64_t digest) {
        if (frame != done + 1 || latest + 1 != frame + lag) {
            failed = true;
            return;
        }
        latest = frame + lag;
        local[latest % 128] = {latest, pad};
        if (frame % 25 == 1) {
            mark = frame;
            auto i = (mark / 25) % 8;
            mine[i] = {mark, digest};
            if (!compare(i))
                failed = true;
            else if (theirs[i].at == mark)
                verified = mark;
        }
    }
    void fill(Packet& out) const {
        out.ack = done;
        out.first = std::min(peerAck + 1, latest + 1);
        out.count = uint8_t(std::min<unsigned>(history, latest + 1 - out.first));
        for (unsigned i = 0; i < out.count; ++i)
            out.pads[i] = local[(out.first + i) % 128].pad;
        out.check = mark;
        out.digest = mine[(mark / 25) % 8].hash;
    }
    void take(const Packet& p) {
        if (p.count > history || p.ack > latest || !p.first || p.first > done + 64 || p.check > done + 64 ||
            (p.check && p.check % 25 != 1))
            return;
        peerAck = std::max(peerAck, p.ack);
        for (unsigned i = 0; i < p.count; ++i) {
            uint32_t n = p.first + i;
            if (n <= done)
                continue;
            auto& slot = remote[n % 128];
            if (slot.at == n && slot.pad != p.pads[i])
                failed = true;
            else
                slot = {n, p.pads[i]};
        }
        if (p.check && p.check + 100 >= done) {
            auto i = (p.check / 25) % 8;
            if (theirs[i].at == p.check && theirs[i].hash != p.digest)
                failed = true;
            theirs[i] = {p.check, p.digest};
            if (!compare(i))
                failed = true;
            else if (mine[i].at == p.check)
                verified = std::max(verified, p.check);
        }
    }
    bool ready() const {
        // Both machines must agree on frame 1 before either player can move.
        bool checkpoint = mark == verified || (mark > 1 && done + 1 < mark + lag);
        return !failed && checkpoint && remote[(done + 1) % 128].at == done + 1;
    }
    void pop(int seat, Pad* p) {
        ++done;
        p[seat] = local[done % 128].pad;
        p[1 - seat] = remote[done % 128].pad;
    }
};
} // namespace duel
