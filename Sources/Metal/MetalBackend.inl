// Transfers and unsupported draws still go through the CPU backend.
#include "Presentation.h"
class MelvineMetal final : public GSRasterBackend {
    mutable std::mutex gate;
    GSCpuBackend gs;
    mutable MetalQueue queue;
    std::unique_ptr<GSCpuBackend> reference;
    std::vector<uint8_t> mirror;
    unsigned checks = 0, mismatches = 0;
    const bool logDraws = std::getenv("MELVINE_DIAG") != nullptr;
    uint64_t seq = 0, lastBatch = 0;
    unsigned field = 0;
    // The last filter tap reads the first row we just wrote. Flush before drawing that row.
    std::vector<GSPrimitiveBatch> edgeCopies;
    int nextColumn = 0;
    void finishCopies() {
        if (edgeCopies.empty())
            return;
        queue.flush();
        gs.m_forceSlowPath = true;
        for (auto& last : edgeCopies) {
            gs.m_texturePageCache.Invalidate();
            gs.DrawSprite(last);
        }
        gs.m_forceSlowPath = false;
        edgeCopies.clear();
        nextColumn = 0;
    }
    bool copyDepth(const GSPrimitiveBatch& b) {
        const auto& s = b.state;
        const auto& c = s.context;
        const auto &a = b.vertices[0], &v = b.vertices[1];
        if (!s.prim.fst || !s.prim.tme || s.prim.abe || c.frame.psm != GS_PSM_Z24 ||
            c.tex0.psm != GS_PSM_Z24 || c.tex0.tbp0 != 0x1e00 || c.tex0.tbw != 8 || c.frame.fbp != 0x1e0 ||
            c.frame.fbw != 4 || s.textureWidth != 512 || s.textureHeight != 512 || (c.clamp & 15) != 5 ||
            c.test != 0x30000 || !c.zbuf.zmask || a.u || a.v || v.u != 8192 || v.v != 7167 || c.scissor.x0 ||
            c.scissor.y0 || c.scissor.x1 < 255 || c.scissor.y1 < 255 || int(a.x) != (c.xyoffset.ofx >> 4) ||
            int(a.y) != (c.xyoffset.ofy >> 4) || int(v.x) - int(a.x) != 256 || int(v.y) - int(a.y) != 256)
            return false;
        GSDrawState setup = s;
        setup.context.frame.psm = GS_PSM_CT24;
        FastPixel out;
        FastTexture tex;
        if (!out.init(setup, gs.m_vram) || !out.fb.init(GS_PSM_Z24, c.frame.fbp * 32, 4) ||
            !tex.init(s, gs.m_vram, nullptr))
            return false;
        if (!queue.sprite(s, out, &tex, 0, v, 0, 255, 0, 255, 0, 0, 0, 0, 2.0f, 447.0f / 256.0f))
            return false;
        queue.draws.back().flags |= 2048;
        gs.m_texturePageCache.Invalidate();
        return true;
    }
    bool copyField(const GSPrimitiveBatch& b) {
        const auto& s = b.state;
        const auto& c = s.context;
        const auto &a = b.vertices[0], &v = b.vertices[1];
        if (!s.prim.fst || !s.prim.tme || c.frame.psm != GS_PSM_CT32 || c.tex0.psm != GS_PSM_CT32 ||
            c.tex0.tbp0 || c.tex0.tbw != 8 || c.frame.fbp != 112 || c.frame.fbw != 8 ||
            s.textureWidth < 512 || s.textureHeight < 448 || (c.clamp & 15) != 5 || (c.test & 65536))
            return false;
        int x = int(a.x) - (c.xyoffset.ofx >> 4), y = int(a.y) - (c.xyoffset.ofy >> 4);
        int right = int(v.x) - (c.xyoffset.ofx >> 4), bottom = int(v.y) - (c.xyoffset.ofy >> 4);
        if (y || bottom != 512 || x < 0 || right > 512 || right <= x || (a.u >> 4) != x ||
            (v.u >> 4) != right || (a.v >> 4) != 0 || (v.v >> 4) != 448 || c.scissor.y0 ||
            c.scissor.y1 < 511 || c.scissor.x0 > x || c.scissor.x1 < right - 1)
            return false;
        FastPixel out;
        FastTexture tex;
        if (!out.init(s, gs.m_vram) || !tex.init(s, gs.m_vram, nullptr))
            return false;
        tex.w = 512;
        tex.h = 448;
        if (!edgeCopies.empty() && nextColumn != x)
            finishCopies();
        if (!queue.sprite(s, out, &tex, 0, v, x, right - 1, 0, 510, x, 0, float(x), 0, 1.0f, 0.875f))
            return false;
        queue.draws.back().flags |= 4096;
        edgeCopies.push_back(b);
        edgeCopies.back().state.context.scissor.y0 = 511;
        nextColumn = right;
        if (right == 512)
            finishCopies();
        return true;
    }
    void check() {
        if (!reference)
            return;
        ++checks;
        if (std::memcmp(mirror.data(), gs.m_vram, mirror.size())) {
            auto pos = std::mismatch(mirror.begin(), mirror.end(), gs.m_vram).first - mirror.begin();
            if (++mismatches <= 10 || checks % 100 == 0)
                fprintf(stderr, "[Metal diff] check=%u addr=%zx cpu=%02x gpu=%02x\n", checks, size_t(pos),
                        mirror[pos], gs.m_vram[pos]);
            // Resync after a mismatch so one stale byte only gets reported once.
            if (std::getenv("MELVINE_ISOLATE_DIFF")) {
                unsigned n = 0, maxDelta = 0;
                for (size_t i = 0; i < mirror.size(); ++i)
                    if (mirror[i] != gs.m_vram[i]) {
                        ++n;
                        maxDelta = std::max(maxDelta, unsigned(std::abs(int(mirror[i]) - int(gs.m_vram[i]))));
                    }
                if (mismatches <= 10 || checks % 100 == 0)
                    fprintf(stderr, "[Metal diff] isolated bytes=%u max=%u\n", n, maxDelta);
                std::memcpy(gs.m_vram, mirror.data(), mirror.size());
            }
        }
        if (checks % 100 == 0 || checks == 1)
            fprintf(stderr, "[Metal diff] checks=%u mismatches=%u submits=%llu GPU=%llu CPU=%llu\n", checks,
                    mismatches, queue.batches, queue.primitives, queue.fallback);
    }

  public:
    void Initialize(uint8_t* ptr, uint32_t size) override {
        gs.Initialize(ptr, size);
        queue.gpu->bind(ptr);
        if (std::getenv("MELVINE_VERIFY_METAL")) {
            mirror.assign(ptr, ptr + size);
            reference = std::make_unique<GSCpuBackend>();
            reference->Initialize(mirror.data(), size);
        }
    }
    void Reset() override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
        gs.Reset();
        if (reference)
            reference->Reset();
    }
    void Submit(const GSPrimitiveBatch& source) override {
        const auto& s = source.state;
        const auto& c = s.context;
        // HiddenLeaf's HUD rule keeps portraits and health bars out of the camera stretch.
        float scale = presentation::scale();
        bool front = !(c.test & 65536) || (((c.test >> 17) & 3) == 1 && c.zbuf.zmask);
        if (scale < 0.999f && presentation::inScene.load(std::memory_order_relaxed) && c.frame.fbw == 8 &&
            (c.frame.fbp == 0 || c.frame.fbp == 112) && front &&
            ((s.prim.tme && s.prim.fst && c.tex0.tfx == 0 && c.tex0.tbp0 && c.tex0.tbp0 != 112 * 32 &&
              c.tex0.tbp0 != 448 * 32 && c.tex0.tbp0 != 480 * 32 && c.tex0.tbp0 != 488 * 32) ||
             (!s.prim.tme && s.prim.type == GS_PRIM_SPRITE)) &&
            source.vertexCount >= 2) {
            float left = source.vertices[0].x, right = left;
            for (unsigned i = 1; i < source.vertexCount; ++i) {
                left = std::min(left, source.vertices[i].x);
                right = std::max(right, source.vertices[i].x);
            }
            if (right - left < 460 &&
                (s.prim.tme || std::abs(source.vertices[1].y - source.vertices[0].y) < 300)) {
                auto hud = source;
                float center = float(c.xyoffset.ofx >> 4) + 256;
                for (unsigned i = 0; i < hud.vertexCount; ++i)
                    hud.vertices[i].x = center + (hud.vertices[i].x - center) * scale;
                if (c.scissor.x0 || c.scissor.x1 < 511) {
                    hud.state.context.scissor.x0 = unsigned(256 + (int(c.scissor.x0) - 256) * scale);
                    hud.state.context.scissor.x1 = unsigned(256 + (int(c.scissor.x1) - 256) * scale + 0.5f);
                }
                submitBatch(hud);
                return;
            }
        }
        submitBatch(source);
    }
    void submitBatch(const GSPrimitiveBatch& b) {
        std::lock_guard lock(gate);
        if (!b.vertexCount)
            return;
        const auto type = b.state.prim.type;
        if (type == GS_PRIM_SPRITE && copyField(b)) {
            if (reference)
                reference->Submit(b);
            return;
        }
        finishCopies();
        bool accepted = false;
        if (type >= GS_PRIM_TRIANGLE && type <= GS_PRIM_SPRITE) {
            gs.m_metal = &queue;
            accepted = type == GS_PRIM_SPRITE ? gs.DrawSpriteFast(b) : gs.DrawTriangleFast(b);
            gs.m_metal = nullptr;
        }
        if (!accepted && type == GS_PRIM_SPRITE)
            accepted = copyDepth(b);
        if (!accepted) {
            if (logDraws && (field == 3200 || (field >= 5500 && field < 5504))) {
                auto& c = b.state.context;
                auto& v = b.vertices;
                fprintf(stderr,
                        "fallback %u %u fb%x width%u p%x z%x tex%x p%x %dx%d uv%d,%d-%d,%d "
                        "xy%.0f,%.0f-%.0f,%.0f clamp%llx test%llx\n",
                        field, type, c.frame.fbp, c.frame.fbw, c.frame.psm, c.zbuf.zbp, c.tex0.tbp0,
                        c.tex0.psm, b.state.textureWidth, b.state.textureHeight, v[0].u, v[0].v, v[1].u,
                        v[1].v, v[0].x, v[0].y, v[1].x, v[1].y, c.clamp, c.test);
            }
            queue.flush();
            ++queue.fallback;
            gs.Submit(b);
        }
        if (reference)
            reference->Submit(b);
    }
    void LoadClut(const GSTex0Reg& t, const GSTexClutReg& c) override {
        std::lock_guard lock(gate);
        finishCopies();
        if (t.cld && t.cld < 6 && !(t.cld >= 4 && gs.m_clutCbp[t.cld - 4] == t.cbp) &&
            (isFourBitIndexedPsm(t.psm) || isEightBitIndexedPsm(t.psm)) &&
            (t.csm || queue.touches(t.cbp / 32, (t.cbp + 3) / 32)))
            queue.flush();
        gs.LoadClut(t, c);
        if (reference)
            reference->LoadClut(t, c);
    }
    void BeginTransfer(const GSTransferCommand& t) override {
        std::lock_guard lock(gate);
        finishCopies();
        if (t.direction != 0)
            queue.flush();
        gs.BeginTransfer(t);
        if (reference)
            reference->BeginTransfer(t);
    }
    // Linear pixels on the bus, swizzled pixels in VRAM. A run stops at a page or row boundary.
    template<unsigned bits>
    void uploadPages(const uint8_t* src, unsigned bytes) {
        const auto& t = gs.m_transfer;
        auto& state = gs.m_transferState;
        FastSwizzle sw;
        if (!sw.init(t.bitbltbuf.dpsm, t.bitbltbuf.dbp, std::max(1u, unsigned(t.bitbltbuf.dbw)))) {
            gs.UploadImage(src, bytes);
            return;
        }
        const unsigned width = t.trxreg.rrw;
        const unsigned remaining = state.totalPixels - state.copiedPixels;
        const unsigned count = std::min<uint64_t>(remaining, uint64_t(bytes) * 8 / bits);
        if (!count)
            return;
        unsigned col = state.copiedPixels % width;
        unsigned y = t.trxpos.dsay + state.copiedPixels / width;
        for (unsigned i = 0; i < count;) {
            const unsigned x = t.trxpos.dsax + col;
            const unsigned page = sw.basePage + (y >> sw.yShift) * sw.pagesPerRow + (x >> sw.xShift);
            const unsigned offset = page * sw.pagePixels;
            const auto* row = sw.table + ((y & sw.yMask) << sw.xShift) + (x & sw.xMask);
            const unsigned n = std::min({count - i, width - col, sw.xMask + 1 - (x & sw.xMask)});
            for (unsigned j = 0; j < n; ++j) {
                unsigned pixel = offset + row[j];
                if constexpr (bits == 4) {
                    unsigned value = (src[(i + j) >> 1] >> (((i + j) & 1) * 4)) & 15;
                    auto& dst = gs.m_vram[(pixel >> 1) & kVramByteMask];
                    unsigned shift = (pixel & 1) * 4;
                    dst = (dst & ~(15u << shift)) | (value << shift);
                } else if constexpr (bits == 8) {
                    gs.m_vram[pixel & kVramByteMask] = src[i + j];
                } else {
                    memcpy(gs.m_vram + ((pixel * 4) & kVramByteMask), src + (i + j) * 4, 4);
                }
            }
            i += n;
            col += n;
            if (col == width) {
                col = 0;
                ++y;
            }
        }
        state.copiedPixels += count;
        if (count == remaining) {
            // The GS leaves the cursor on the last packed byte for T4.
            if constexpr (bits == 4) {
                unsigned last = state.copiedPixels - 1 - ((count - 1) & 1);
                state.x = t.trxpos.dsax + last % width;
                state.y = t.trxpos.dsay + last / width;
            }
            state.totalPixels = 0;
            state.direction = 3;
        } else {
            state.x = t.trxpos.dsax + col;
            state.y = y;
        }
    }
    void UploadImage(const uint8_t* data, uint32_t size) override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.upload(gs.m_transfer);
        if (data && size && gs.m_vram && gs.m_transferState.direction == 0 &&
            gs.m_transferState.totalPixels && gs.m_transfer.trxreg.rrw) {
            switch (gs.m_transfer.bitbltbuf.dpsm) {
            case GS_PSM_T4: uploadPages<4>(data, size); break;
            case GS_PSM_T8: uploadPages<8>(data, size); break;
            case GS_PSM_CT32: uploadPages<32>(data, size); break;
            default: gs.UploadImage(data, size); break;
            }
        }
        if (reference)
            reference->UploadImage(data, size);
    }
    void Flush() override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
    }
    void TextureFlush() override {
        std::lock_guard lock(gate);
        finishCopies();
        gs.TextureFlush();
        if (reference)
            reference->TextureFlush();
    }
    void Sync(GSSyncReason reason) override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
        if (reason == GSSyncReason::Finish)
            check();
    }
    PresentationFrame Present(const GSPresentationRequest& r) override { return presentImpl(r, nullptr); }
    PresentationFrame presentImpl(const GSPresentationRequest& r, MetalSurfacePtr* surface) {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
        check();
        field = r.vsyncTick;
        queue.trace = logDraws && field == 5501;
        if (logDraws && (field % 250 == 0 || (field >= 5500 && field <= 5506)))
            fprintf(stderr, "field %u submits %llu GPU %llu\n", field, queue.batches - lastBatch,
                    queue.primitives - seq);
        lastBatch = queue.batches;
        seq = queue.primitives;
        auto mode = decodePmode(r.pmode);
        auto frame = decodeDisplayFrame(r.dispfb1);
        auto origin = decodeDisplayReadOrigin(r.dispfb1);
        if (mode.enableCrt1 && mode.enableCrt2 && !mode.slbg && r.dispfb1 == r.dispfb2 &&
            r.display1 == r.display2 && !origin.x && !origin.y && frame.fbp && frame.fbw &&
            (frame.psm == GS_PSM_CT32 || frame.psm == GS_PSM_CT24)) {
            PresentationFrame out{};
            decodeDisplaySize(r.display1, out.width, out.height);
            out.sourceFbp = out.displayFbp = frame.fbp;
            auto sm = decodeSMode2(r.smode2);
            unsigned parity = sm.interlaced && !sm.frameMode ? 1 + (r.vsyncTick & 1u) : 0;
            if (surface) {
                *surface = queue.gpu->scan(GSMem::GetFastPageInfo(frame.psm).table, frame.fbp, frame.fbw,
                                           parity, out.width, out.height, nullptr);
                if (*surface) {
                    if (reference) {
                        auto cpu = gs.PresentFromLocalMemory(r);
                        if (!cpu || cpu.width != out.width || cpu.height != out.height ||
                            !compareMetalSurface(*surface, cpu.pixels.data(), out.width, out.height))
                            throw std::runtime_error("Metal texture differs from GS");
                    }
                    return out;
                }
            }
            out.pixels.resize(kHostFrameWidth * kHostFrameHeight * 4);
            queue.gpu->scan(GSMem::GetFastPageInfo(frame.psm).table, frame.fbp, frame.fbw, parity, out.width,
                            out.height, out.pixels.data());
            if (reference && gs.PresentFromLocalMemory(r).pixels != out.pixels)
                throw std::runtime_error("Metal scanout differs from GS");
            return out;
        }
        return gs.PresentFromLocalMemory(r);
    }
    bool ClearFramebuffer(const GSContext& c, uint32_t rgba) override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
        if (reference)
            reference->ClearFramebuffer(c, rgba);
        return gs.ClearFramebuffer(c, rgba);
    }
    uint32_t ConsumeLocalToHostBytes(uint8_t* dst, uint32_t size) override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
        if (reference)
            reference->ConsumeLocalToHostBytes(dst, size);
        return gs.ConsumeLocalToHostBytes(dst, size);
    }
    uint32_t ReadVram(uint32_t p, uint32_t b, uint32_t w, uint32_t x, uint32_t y) const override {
        std::lock_guard lock(gate);
        const_cast<MelvineMetal*>(this)->finishCopies();
        queue.flush();
        return gs.ReadVram(p, b, w, x, y);
    }
    void WriteVram(uint32_t p, uint32_t b, uint32_t w, uint32_t x, uint32_t y, uint32_t v) override {
        std::lock_guard lock(gate);
        finishCopies();
        queue.flush();
        gs.WriteVram(p, b, w, x, y, v);
        if (reference)
            reference->WriteVram(p, b, w, x, y, v);
    }
    void SnapshotVram(std::vector<uint8_t>& v) const override {
        std::lock_guard lock(gate);
        const_cast<MelvineMetal*>(this)->finishCopies();
        queue.flush();
        gs.SnapshotVram(v);
    }
    GSTransferSnapshot GetTransferSnapshot() const override {
        std::lock_guard lock(gate);
        return gs.GetTransferSnapshot();
    }
};
std::unique_ptr<GSRasterBackend> makeMetalBackend() { return std::make_unique<MelvineMetal>(); }

PresentationFrame presentForApple(GSRasterBackend& backend, const GSPresentationRequest& r,
                                  MetalSurfacePtr& surface) {
    surface.reset();
    if (auto* metal = dynamic_cast<MelvineMetal*>(&backend))
        return metal->presentImpl(r, &surface);
    return backend.Present(r);
}
