#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "Online.h"
#include "Board.h"
#include <algorithm>
#include <cstring>
#include <cstdio>

// HiddenLeaf documents the unused fourth board in docs/menu-online.md (SLES_556.05).
namespace {
using Fn = PS2Runtime::RecompiledFunction;
Fn build, choose, description, printLine, printBox, sound, box, opened;
uint32_t menu = 0;
bool selected = false, choosing = false;
constexpr uint32_t base = 0xfe000;
uint32_t get(const uint8_t* ram, uint32_t a) {
    uint32_t x;
    std::memcpy(&x, ram + a, 4);
    return x;
}
void put(uint8_t* ram, uint32_t a, uint32_t x) { std::memcpy(ram + a, &x, 4); }
bool valid(uint32_t p, uint32_t n) { return p >= 0x100000 && p <= 0x2000000 - n; }
uint8_t* atlas(uint8_t* ram) {
    constexpr char name[] = "TEX_modesel02";
    auto end = ram + 0x2000000;
    for (auto at = ram + 0x100000; at < end;) {
        auto p = static_cast<uint8_t*>(memmem(at, end - at, name, sizeof name));
        if (!p || end - p < 48)
            break;
        at = p + 1;
        auto obj = get(p, 44);
        if (!valid(obj, 48) || get(ram, obj) != p - ram)
            continue;
        auto block = get(ram, obj + 40);
        if (!valid(block, 12) || get(ram, block + 8) != 8192)
            continue;
        auto pixels = get(ram, block + 4);
        if (valid(pixels, 131072))
            return ram + pixels;
    }
    return nullptr;
}
void list(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    auto m = GPR_U32(ctx, 4);
    build(ram, ctx, rt);
    selected = false;
    menu = 0;
    if (!valid(m, 0xd4) || get(ram, m + 4) != 6)
        return;
    constexpr uint32_t ids[] = {0, 1, 2, 4, 5, 6};
    if (memcmp(ram + m + 8, ids, sizeof ids))
        return;
    auto tex = atlas(ram);
    if (!tex)
        return;
    if (!board::paint(tex))
        return;
    memmove(ram + m + 24, ram + m + 20, 12);
    put(ram, m + 20, 3);
    put(ram, m + 4, 7);
    menu = m;
}
void stringResult(uint8_t* ram, R5900Context* ctx, uint32_t addr, const char* s) {
    snprintf(reinterpret_cast<char*>(ram + addr), 128, "%s", s);
    SET_GPR_U32(ctx, 2, addr);
    ctx->pc = GPR_U32(ctx, 31);
}
void info(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    if (menu && GPR_U32(ctx, 4) == 3 && GPR_U32(ctx, 31) == 0x397064) {
        stringResult(ram, ctx, base,
                     "Affrontez un joueur en <color00FFFF>ligne<WHITE> ou en r\xe9seau local.");
        return;
    }
    description(ram, ctx, rt);
}
void dialog(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    auto window = GPR_U32(ctx, 4);
    if (!selected || GPR_U32(ctx, 31) != 0x397460 || !valid(window, 128) || window != get(ram, menu + 0xc8) ||
        get(ram, menu + 0xc4) != 4) {
        printBox(ram, ctx, rt);
        return;
    }
    // 393D30 sets these margins but always starts on the first line.
    auto original = *ctx;
    auto margin = get(ram, window + 104);
    put(ram, window + 104, (margin & 0xffff0000u) | 24);
    int line = 0;
    for (auto& text : online::menuLines()) {
        if (text.empty()) {
            ++line;
            continue;
        }
        *ctx = original;
        auto addr = base + 128 * (line + 1);
        snprintf(reinterpret_cast<char*>(ram + addr), 128, "%s", text.c_str());
        SET_GPR_U32(ctx, 6, addr);
        float y = 12.f - int16_t(margin >> 16) + line * 25;
        memcpy(&ctx->f[13], &y, 4);
        memset(&ctx->f[14], 0, 4);
        memset(&ctx->f[15], 0, 4);
        ctx->pc = 0x393a80;
        printLine(ram, ctx, rt);
        ++line;
    }
    put(ram, window + 104, margin);
    *ctx = original;
    ctx->pc = GPR_U32(ctx, 31);
}
void pick(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    choosing = menu && GPR_U32(ctx, 4) == menu && GPR_U32(ctx, 5) == 1 && get(ram, menu + 36) == 3;
    selected = choosing;
    if (choosing)
        online::openMenu();
    choose(ram, ctx, rt);
    choosing = false;
}
void fx(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    if (choosing && GPR_U32(ctx, 4) == 63)
        SET_GPR_U32(ctx, 4, 88);
    sound(ram, ctx, rt);
}
void boxSize(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    if (choosing && GPR_U32(ctx, 31) == 0x395fcc) {
        float y = 90, h = 212;
        memcpy(&ctx->f[13], &y, 4);
        memcpy(&ctx->f[15], &h, 4);
    }
    box(ram, ctx, rt);
}
void input(uint8_t* ram, R5900Context* ctx, PS2Runtime* rt) {
    bool reading = selected && GPR_U32(ctx, 31) == 0x396d7c;
    opened(ram, ctx, rt);
    if (reading && GPR_U32(ctx, 2) && menu && get(ram, menu) == 5) {
        auto bits = get(ram, menu + 48);
        auto action = online::menuInput(bits, get(ram, menu + 56));
        using M = online::Menu;
        // Let the game close the box only when leaving the top level.
        if (action == M::Exit) {
            selected = false;
            put(ram, menu + 48, 0x10);
            return;
        }
        put(ram, menu + 48, bits & ~0x50u);
        if (action == M::Stay)
            return;
        auto saved = *ctx;
        SET_GPR_U32(ctx, 4,
                    (action == M::Move                            ? 0x57
                     : action == M::Reject                        ? 0x3f
                     : (action == M::Back || action == M::Cancel) ? 0x33
                                                                  : 0x58));
        ctx->pc = 0x1dd470;
        sound(ram, ctx, rt);
        *ctx = saved;
    }
}
} // namespace
void installModeSelect(PS2Runtime* rt) {
    if (online::enabled())
        return;
    constexpr uint32_t bootMode = 0x5dc30c;
    auto ram = rt->memory().getRDRAM();
    if (get(ram, 0x395ce0) != 0xac800004 || get(ram, 0x395f30) != 0x24020005 ||
        get(ram, 0x3d1870) != 0x2442a810 || get(ram, 0x393d30) != 0x27bdffd0 ||
        get(ram, bootMode) != 0xffffffff ||
        !std::all_of(ram + base, ram + base + 1024, [](auto x) { return !x; }))
        return;
    struct Hook {
        uint32_t pc;
        Fn& original;
        Fn replacement;
    };
    Hook hooks[] = {{0x395ce0, build, list},      {0x395f20, choose, pick}, {0x3d1850, description, info},
                    {0x393d30, printBox, dialog}, {0x1dd470, sound, fx},    {0x38f4f0, box, boxSize},
                    {0x391120, opened, input}};
    if (!(printLine = rt->lookupFunction(0x393a80)))
        return;
    for (auto& h : hooks)
        if (!(h.original = rt->lookupFunction(h.pc)))
            return;
    for (auto& h : hooks)
        rt->registerFunction(h.pc, h.replacement);
}
