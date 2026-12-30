#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_memory.h"
#include "../Sources/Runtime/PalPresentationClock.h"
#include "../Sources/Runtime/Presentation.h"
#include "../Sources/Metal/MetalSurface.h"
#include "../Sources/Runtime/PalFrameQueue.h"
#include <fstream>
#include "runtime/gs/gs_cpu_backend.h"
#include <cstdio>
#include <cstdlib>

std::unique_ptr<GSRasterBackend> makeMetalBackend();

// Black VRAM masks blend and rounding errors.
static int checkSurfaces() {
    std::vector<uint8_t> a(4 << 20);
    uint32_t word = 129;
    for (auto& byte : a) {
        word = word * 1664525u + 1013904223u;
        byte = word >> 24;
    }
    auto b = a;
    GSCpuBackend cpu;
    auto gpu = makeMetalBackend();
    cpu.Initialize(a.data(), a.size());
    gpu->Initialize(b.data(), b.size());
    // Split uploads at odd offsets, across page boundaries and across the end of VRAM.
    for (auto format : {GS_PSM_T4, GS_PSM_T8, GS_PSM_CT32}) {
        for (auto width : {63u, 128u, 259u}) {
            GSTransferCommand t{};
            t.direction = 0;
            t.bitbltbuf.dbp = 16349;
            t.bitbltbuf.dbw = 6;
            t.bitbltbuf.dpsm = format;
            t.trxpos.dsax = 9;
            t.trxpos.dsay = 57;
            t.trxreg.rrw = width;
            t.trxreg.rrh = 139;
            std::vector<uint8_t> pixels(4099);
            cpu.BeginTransfer(t);
            gpu->BeginTransfer(t);
            for (unsigned i = 0; i < 80; ++i) {
                for (auto& byte : pixels) {
                    word = word * 1664525u + 1013904223u;
                    byte = word >> 24;
                }
                unsigned n = i == 0 ? 13 : pixels.size();
                cpu.UploadImage(pixels.data(), n);
                gpu->UploadImage(pixels.data(), n);
                auto x = cpu.GetTransferSnapshot(), y = gpu->GetTransferSnapshot();
                if (x.x != y.x || x.y != y.y || x.direction != y.direction ||
                    x.copiedPixels != y.copiedPixels || x.totalPixels != y.totalPixels || a != b) {
                    std::fprintf(stderr, "Transfer mismatch, format %u width %u packet %u\n",
                                 unsigned(format), width, i);
                    return 1;
                }
                if (x.direction == 3)
                    break;
            }
            if (gpu->GetTransferSnapshot().direction != 3)
                return 1;
        }
    }
    std::fprintf(stderr, "T4, T8 and CT32 page uploads passed\n");
    GSPrimitiveBatch spr{};
    auto& s = spr.state;
    auto& c = s.context;
    s.prim.type = GS_PRIM_SPRITE;
    spr.vertexCount = 2;
    s.prim.fst = s.prim.tme = true;
    s.linearFilter = true;
    c.scissor = {0, 511, 0, 511};
    c.frame = {112, 8, GS_PSM_CT32, 0};
    c.tex0.tbw = 8;
    c.tex0.tcc = 1;
    c.clamp = 5;
    c.test = 0x20002;
    s.textureWidth = 1024;
    s.textureHeight = 512;
    auto &lo = spr.vertices[0], &hi = spr.vertices[1];
    hi.r = hi.g = hi.b = hi.a = 128;
    lo.v = 8;
    hi.v = 7176;
    hi.y = 512;
    for (unsigned x = 0; x < 512; x += 64) {
        lo.x = x;
        hi.x = x + 64;
        lo.u = x * 16 + 8;
        hi.u = lo.u + 1024;
        cpu.Submit(spr);
        gpu->Submit(spr);
    }
    gpu->Flush();
    if (a != b) {
        std::fprintf(stderr, "field copy mismatch\n");
        return 1;
    }
    GSPresentationRequest req{};
    req.dispfb1 = req.dispfb2 = 0x1070;
    req.display1 = req.display2 = 0x1ff9ff02048290ull;
    req.pmode = 0x7f67;
    MetalSurfacePtr held[PalFrameQueue::surfaceCount];
    std::vector<uint8_t> original;
    for (unsigned field = 0; field <= std::size(held); ++field) {
        req.smode2 = field ? 1 : 0;
        req.vsyncTick = field;
        auto expected = cpu.Present(req);
        if (expected.pixels != gpu->Present(req).pixels) {
            std::fprintf(stderr, "scanout mismatch %u\n", field);
            return 1;
        }
        MetalSurfacePtr texture;
        auto output = presentForApple(*gpu, req, texture);
        if (field < std::size(held)) {
            if (!output.pixels.empty() ||
                !compareMetalSurface(texture, expected.pixels.data(), expected.width, expected.height)) {
                std::fprintf(stderr, "direct texture mismatch %u\n", field);
                return 1;
            }
            held[field] = std::move(texture);
            if (!field)
                original = std::move(expected.pixels);
        } else if (texture || output.pixels != expected.pixels)
            return 1;
    }
    if (!compareMetalSurface(held[0], original.data(), 512, 512))
        return 1;
    held[2].reset();
    presentForApple(*gpu, req, held[2]);
    if (!held[2])
        return 1;
    std::fprintf(stderr, "Direct Metal texture, retained surfaces, pool exhaustion and reuse passed\n");
    c.frame = {480, 4, GS_PSM_Z24, 0};
    c.zbuf.zmask = true;
    c.tex0.tbp0 = 0x1e00;
    c.tex0.psm = GS_PSM_Z24;
    c.test = 0x30000;
    s.textureWidth = 512;
    lo.x = lo.y = lo.u = lo.v = 0;
    hi.x = hi.y = 256;
    hi.u = 8192;
    hi.v = 7167;
    cpu.Submit(spr);
    gpu->Submit(spr);
    gpu->Flush();
    if (a != b) {
        std::fprintf(stderr, "depth copy mismatch\n");
        return 1;
    }
    c.frame = {0, 8, GS_PSM_CT32, 0x0308000};
    c.tex0.psm = GS_PSM_CT32;
    c.tex0.tbp0 = 0x3000;
    c.zbuf = {240, GS_PSM_Z24, false};
    s.prim.abe = true;
    s.prim.fge = true;
    s.fogR = 20;
    hi.fog = 204;
    s.textureWidth = s.textureHeight = 128;
    hi.x = hi.y = 64;
    hi.u = hi.v = 2048;
    hi.z = 0xaabbcc;
    for (unsigned i = 0; i < 16; ++i) {
        c.test = 0x5000d | (i % 4) << 12 | (0x7f << 4);
        c.alpha = 0x44;
        c.tex0.tfx = i / 4;
        cpu.Submit(spr);
        gpu->Submit(spr);
        gpu->Flush();
        if (a != b) {
            std::fprintf(stderr, "alpha/depth mismatch %u\n", i);
            return 1;
        }
    }
    for (auto format : {GS_PSM_Z16, GS_PSM_Z16S, GS_PSM_Z24, GS_PSM_Z32}) {
        c.zbuf.psm = format;
        s.prim.tme = false;
        c.test = 0x50000;
        for (auto z : {0xffff1234u, 0xffffu, 0xffeeffu, 0xffeeffu, 0x1234u}) {
            hi.z = z;
            hi.r = z >> 16;
            cpu.Submit(spr);
            gpu->Submit(spr);
        }
        gpu->Flush();
        if (a != b) {
            std::fprintf(stderr, "Depth overdraw mismatch %u\n", unsigned(format));
            return 1;
        }
    }
    std::fprintf(stderr, "Metal field copy, 3 scanouts, Z24 and 16 alpha cases passed\n");
    return 0;
}

// Replay the same HL_GSCAP stream from cold VRAM on both backends.
static int checkPackets(const char* file) {
    std::ifstream input(file, std::ios::binary);
    if (!input)
        return 2;
    std::vector<uint8_t> a(4 << 20), b(a.size()), packet;
    GSRegisters aRegs{}, bRegs{};
    GS cpu, gpu;
    cpu.init(a.data(), a.size(), &aRegs);
    gpu.init(b.data(), b.size(), &bRegs);
    gpu.setRasterBackend(makeMetalBackend());
    unsigned path = 0, size = 0, count = 0, errors = 0;
    auto compare = [&] {
        cpu.latchHostPresentationFrame();
        gpu.latchHostPresentationFrame();
        unsigned different = 0, peak = 0;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i] != b[i]) {
                ++different;
                peak = std::max(peak, unsigned(std::abs(int(a[i]) - int(b[i]))));
            }
        std::fprintf(stderr, "[GIF] packets=%u bytesDifferent=%u maxDelta=%u\n", count, different, peak);
        errors += different != 0;
    };
    bool dirty = false;
    while (input.peek() != EOF) {
        if (!input.read(reinterpret_cast<char*>(&path), 4) || !input.read(reinterpret_cast<char*>(&size), 4))
            return 2;
        if (path == 255) {
            if (dirty)
                compare();
            dirty = false;
            continue;
        }
        if (path > 3 || !size || size % 16 || size > (16u << 20))
            return 2;
        packet.resize(size);
        if (!input.read(reinterpret_cast<char*>(packet.data()), size))
            return 2;
        cpu.processGIFPacket(packet.data(), size);
        gpu.processGIFPacket(packet.data(), size);
        ++count;
        dirty = true;
    }
    if (dirty)
        compare();
    return !count || errors;
}

#include "MiniTest.h"

void reset_ps2_test_function_table();
void register_ps2_runtime_io_tests();

// A scaled-up 1x image cannot reproduce partial coverage on this diagonal.
static int checkDetail() {
    presentation::inScene = !std::getenv("MELVINE_TEST_MENU");
    const unsigned scale = presentation::detail();
    if (scale < 2)
        return 1;
    std::vector<uint8_t> vram(4 << 20);
    auto gpu = makeMetalBackend();
    gpu->Initialize(vram.data(), vram.size());
    GSPrimitiveBatch clear{};
    clear.state.context.scissor = {0, 511, 0, 447};
    clear.state.context.frame = {0, 8, GS_PSM_CT32, 0};
    clear.state.context.test = 0x20002;
    clear.state.prim.type = GS_PRIM_SPRITE;
    clear.vertexCount = 2;
    clear.vertices[1].x = 512;
    clear.vertices[1].y = 448;
    clear.vertices[1].r = clear.vertices[1].g = clear.vertices[1].b = 0;
    // Exceed the in-flight slots, then read the result as a texture.
    auto stripe = clear;
    stripe.vertices[1].x = 2;
    stripe.state.context.test = 0x20000;
    stripe.state.context.zbuf.zmask = true;
    GSCpuBackend reference;
    auto expectedVRAM = vram;
    reference.Initialize(expectedVRAM.data(), expectedVRAM.size());
    for (unsigned i = 0; i < 740; ++i) {
        stripe.vertices[0].x = i % 255 * 2;
        stripe.vertices[1].x = stripe.vertices[0].x + 2;
        stripe.vertices[1].r = i & 255;
        reference.Submit(stripe);
        gpu->Submit(stripe);
    }
    auto read = stripe;
    read.state.context.frame.fbp = 112;
    read.state.prim.fst = read.state.prim.tme = true;
    read.state.context.tex0.tbw = 8;
    read.state.context.tex0.tcc = 1;
    read.state.textureWidth = read.state.textureHeight = 512;
    read.vertices[0].x = 0;
    read.vertices[1].x = 512;
    read.vertices[1].u = 512 * 16;
    read.vertices[1].v = 448 * 16;
    read.vertices[1].r = 128;
    reference.Submit(read);
    gpu->Submit(read);
    gpu->Flush();
    if (expectedVRAM != vram || vram[0] == 0) {
        std::fprintf(stderr, "Pipelined VRAM mismatch\n");
        return 1;
    }
    gpu->Submit(clear);
    GSPrimitiveBatch triangle = clear;
    triangle.vertexCount = 3;
    triangle.state.prim.type = GS_PRIM_TRIANGLE;
    triangle.vertices[1].x = 256;
    triangle.vertices[1].y = 0;
    triangle.vertices[2].x = 0;
    triangle.vertices[2].y = 256;
    triangle.vertices[2].r = 255;
    triangle.vertices[2].g = triangle.vertices[2].b = 0;
    gpu->Submit(triangle);
    gpu->Flush();
    auto copy = clear;
    auto& s = copy.state;
    s.context.frame.fbp = 112;
    s.context.scissor.y1 = 511;
    s.prim.fst = s.prim.tme = true;
    s.linearFilter = true;
    s.context.tex0.tbw = 8;
    s.context.tex0.tcc = 1;
    s.context.clamp = 5;
    s.textureWidth = 1024;
    s.textureHeight = 512;
    auto &lo = copy.vertices[0], &hi = copy.vertices[1];
    hi.r = hi.g = hi.b = hi.a = 128;
    lo.v = 8;
    hi.v = 7176;
    hi.y = 512;
    for (unsigned x = 0; x < 512; x += 64) {
        lo.x = x;
        hi.x = x + 64;
        lo.u = x * 16 + 8;
        hi.u = lo.u + 1024;
        gpu->Submit(copy);
    }
    gpu->Flush();
    gpu->Submit(clear);
    gpu->Flush();
    GSPresentationRequest req{};
    req.dispfb1 = req.dispfb2 = 0x1070;
    req.display1 = req.display2 = 0x1ff9ff02048290ull;
    req.pmode = 0x7f67;
    req.smode2 = 1;
    unsigned w = 512 * scale, h = 448 * scale;
    std::vector<uint32_t> expected(w * h, 0xff000000);
    for (unsigned y = 0; y < 256 * scale; ++y)
        for (unsigned x = 0; x + y + 1 <= 256 * scale; ++x)
            expected[y * w + x] |= 255;
    MetalSurfacePtr first, second;
    presentForApple(*gpu, req, first);
    ++req.vsyncTick;
    presentForApple(*gpu, req, second);
    if (first != second || !compareMetalSurface(first, reinterpret_cast<uint8_t*>(expected.data()), w, h)) {
        std::fprintf(stderr, "HD coverage or snapshot mismatch at %ux%u\n", w, h);
        return 1;
    }
    std::fprintf(stderr, "Independent sample coverage and snapshot passed at %ux%u\n", w, h);
    return 0;
}

int main() {
    if (std::getenv("MELVINE_TEST_HD"))
        return checkDetail();
    if (auto* file = std::getenv("MELVINE_TEST_GIF"))
        return std::string_view(file) == "surfaces" ? checkSurfaces() : checkPackets(file);
    MiniTest::BeforeEach(reset_ps2_test_function_table);
    register_ps2_runtime_io_tests();
    MiniTest::Case("PAL presentation", [](TestCase& suite) {
        suite.Run("50 Hz with alternating 35 and 5 ms fields", [](TestCase& t) {
            PalPresentationClock clock;
            for (unsigned i = 0; i < 1501; ++i) {
                double due = 1.0 + i * 0.020;
                double ready = due + (i % 2 ? 0.015 : 0.0);
                t.IsTrue(std::abs(clock.schedule(i, ready) - (due + 0.020)) < 1e-8, "PAL phase drift");
            }
        });
        suite.Run("brief overrun and recovery", [](TestCase& t) {
            PalPresentationClock clock;
            double first = clock.schedule(42, 1.0);
            double late = clock.schedule(43, 1.041);
            t.IsTrue(late >= 1.041 && late - first < 0.028, "one ms overrun added a full field");
            t.IsTrue(std::abs(clock.schedule(44, 1.050) - late - 0.020) < 1e-8, "lost phase after overrun");
        });
        suite.Run("missed tick, pause and restart", [](TestCase& t) {
            PalPresentationClock clock;
            double first = clock.schedule(7, 1.0);
            t.IsTrue(std::abs(clock.schedule(9, 1.040) - first - 0.040) < 1e-8,
                     "missing field compressed time");
            t.IsTrue(std::abs(clock.schedule(10, 9.0) - 9.020) < 1e-8, "stale time after pause");
            t.IsTrue(std::abs(clock.schedule(1, 9.1) - 9.120) < 1e-8, "stale time after restart");
        });
        suite.Run("burst of completed drawables stays ordered", [](TestCase& t) {
            PalPresentationClock clock;
            double previous = clock.schedule(1, 1.0);
            for (unsigned tick = 2; tick <= 6; ++tick) {
                double target = clock.schedule(tick, 1.0 + tick * 0.0005);
                t.IsTrue(target > previous, "presentation order reversed");
                previous = target;
            }
        });
    });
    return MiniTest::Run();
}
