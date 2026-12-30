#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "Presentation.h"
#include "../Online/Online.h"
#include <algorithm>
#include <cstdio>

// Camera offsets from HiddenLeaf, hl_game.cpp (SLES_556.05).
namespace {
using Function = PS2Runtime::RecompiledFunction;
Function matrices = nullptr, input = nullptr, sequence = nullptr;
uint64_t clockTick = 0, lastInput = 0, lastSequence = 0;
uint32_t fighters[4]{};
uint32_t word(const uint8_t* ram, uint32_t offset) {
    uint32_t v;
    std::memcpy(&v, ram + offset, 4);
    return v;
}
bool scene(const uint8_t* ram) {
    if (std::memcmp(ram + 0x6c6d00, "MWo3", 4))
        return false;
    auto mode = word(ram, 0x6c6d04);
    if (mode == 2)
        return true;
    if (mode != 1 || word(ram, 0x617d3c))
        return false;
    if (lastInput && clockTick - lastInput < 6)
        return true;
    if (lastSequence && clockTick - lastSequence <= 6)
        return true;
    if (!lastInput || clockTick - std::max(lastInput, lastSequence) > 25)
        return false;
    for (uint32_t f : fighters) {
        if (f < 0x100000 || f > 0x2000000 - 0xc00)
            continue;
        if (word(ram, f + 0xb00) & 0xff00u)
            return true;
        auto move = word(ram, f + 0xa4c);
        if ((word(ram, f + 0x18e) & 65535) == 8 && move >= 0x100000 && move <= 0x2000000 - 20 &&
            (word(ram, move + 16) & 0xf00000))
            return true;
    }
    return false;
}
void fighter(uint8_t* ram, R5900Context* ctx, PS2Runtime* runtime) {
    if (!lastInput || clockTick - lastInput > 25)
        std::fill_n(fighters, 4, 0u);
    lastInput = clockTick;
    auto address = GPR_U32(ctx, 4);
    if (online::enabled())
        online::fighter(ram, address, clockTick);
    for (auto& f : fighters)
        if (f == address || !f) {
            f = address;
            break;
        }
    input(ram, ctx, runtime);
}
void special(uint8_t* ram, R5900Context* ctx, PS2Runtime* runtime) {
    lastSequence = clockTick;
    sequence(ram, ctx, runtime);
}
void project(uint8_t* ram, R5900Context* ctx, PS2Runtime* runtime) {
    const auto camera = GPR_U32(ctx, 4) & 0x1ffffff;
    bool use = scene(ram);
    presentation::inScene.store(use, std::memory_order_relaxed);
    // This value enters guest RAM. Both players need the same projection.
    float x = online::enabled() ? 0.837f : presentation::scale();
    if (!use || x == 1 || camera < 0x100000 || camera > 0x2000000 - 0x280) {
        matrices(ram, ctx, runtime);
        return;
    }
    auto field = ram + camera + 0x274;
    uint32_t saved = word(ram, camera + 0x274);
    std::memcpy(field, &x, 4);
    matrices(ram, ctx, runtime);
    std::memcpy(field, &saved, 4);
}
} // namespace
void updateProjection(PS2Runtime* runtime, uint64_t tick) {
    clockTick = tick;
    if (tick == 1 && !presentation::validation()) {
        matrices = runtime->lookupFunction(0x10dd00);
        input = runtime->lookupFunction(0x21e660);
        sequence = runtime->lookupFunction(0x36e690);
        if (!matrices || !input) {
            std::fprintf(stderr, "[Projection] camera unavailable\n");
            return;
        }
        runtime->registerFunction(0x10dd00, project);
        runtime->registerFunction(0x21e660, fighter);
        if (sequence)
            runtime->registerFunction(0x36e690, special);
    }
    if (matrices)
        presentation::inScene.store(scene(runtime->memory().getRDRAM()), std::memory_order_relaxed);
}
