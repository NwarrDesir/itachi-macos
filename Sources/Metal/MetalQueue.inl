// Reuse the CPU backend's GS register and page decoding.
#include "GSDevice.h"
#include "Presentation.h"
#include <unordered_map>
#include <source_location>

struct MetalQueue {
    std::unique_ptr<MetalDevice> gpu = makeMetalDevice();
    std::vector<DrawGS> draws;
    std::vector<SpanGS> rows;
    std::vector<uint8_t> data;
    std::unordered_map<const void*, unsigned> tables;
    std::unordered_map<uint64_t, unsigned> palettes, textures;
    static constexpr unsigned width = 1024, height = 1024;
    std::vector<std::vector<unsigned>> bins{width * height / tileWidthGS};
    std::vector<unsigned> active, indices;
    std::vector<TileGS> tiles;
    struct Pages {
        unsigned first = 512, last = 0;
        bool overlaps(Pages p) const {
            return first != 512 && p.first != 512 && first <= p.last && p.first <= last;
        }
        void extend(Pages p) {
            first = std::min(first, p.first);
            last = std::max(last, p.last);
        }
    };
    Pages color, depth;
    bool touches(unsigned first, unsigned last) const {
        return last >= 512 || color.overlaps({first, last}) || depth.overlaps({first, last});
    }
    unsigned stride = 0, depthType = 0, colorType = 0;
    uint64_t batches = 0, primitives = 0, fallback = 0;

    unsigned append(const void* src, size_t len) {
        unsigned offset = data.size();
        auto bytes = static_cast<const uint8_t*>(src);
        data.insert(data.end(), bytes, bytes + len);
        return offset;
    }
    AddressGS address(const FastSwizzle& sw, bool texture = false) {
        auto [it, add] = tables.try_emplace(sw.table, 0u);
        if (add)
            it->second = append(sw.table, sw.pagePixels * 2);
        return {it->second, texture ? 0u : sw.basePage, sw.pagesPerRow, sw.xShift, sw.yShift};
    }
    bool trace = false;
    void flush(std::source_location where = std::source_location::current()) {
        send(false, where);
        if (inFlight)
            gpu->synchronize();
        inFlight = false;
        color = {};
        depth = {};
    }
    bool inFlight = false;
    void send(bool more, std::source_location where = std::source_location::current()) {
        if (trace && !active.empty())
            fprintf(stderr, "Batch %s %u count=%zu rows=%zu bytes=%zu\n", where.function_name(), where.line(),
                    draws.size(), rows.size(), data.size());
        if (!active.empty()) {
            for (unsigned id : active) {
                auto& bin = bins[id];
                unsigned start = indices.size();
                indices.insert(indices.end(), bin.begin(), bin.end());
                tiles.push_back(
                    {id * tileWidthGS % width, id * tileWidthGS / width, start, unsigned(indices.size())});
                bin.clear();
            }
            gpu->submit(tiles.data(), tiles.size(), indices.data(), indices.size(), rows.data(), rows.size(),
                        draws.data(), draws.size(), data.data(), data.size(), more);
            inFlight = more;
            ++batches;
            primitives += draws.size();
            tiles.clear();
            indices.clear();
            active.clear();
        }
        draws.clear();
        rows.clear();
        data.clear();
        palettes.clear();
        tables.clear();
        textures.clear();
    }
    static unsigned endPage(const FastSwizzle& s, unsigned x, unsigned y) {
        return s.basePage + (y >> s.yShift) * s.pagesPerRow + (x >> s.xShift);
    }
    void upload(const GSTransferCommand& t) {
        if (color.first == 512)
            return;
        FastSwizzle sw;
        const auto& b = t.bitbltbuf;
        if (!t.trxreg.rrw || !t.trxreg.rrh)
            return;
        // A 16-colour CLUT fits in one block. Counting an extra page wrapped the last page to zero.
        if (!sw.init(b.dpsm, b.dbp, std::max(1u, unsigned(b.dbw))))
            flush();
        else {
            unsigned x = t.trxpos.dsax + t.trxreg.rrw - 1, y = t.trxpos.dsay + t.trxreg.rrh - 1;
            bool singleBlock = b.dpsm == GS_PSM_CT32 && x < 8 && y < 8;
            unsigned extra = (b.dbp & 31) && !singleBlock;
            if (touches(sw.basePage, endPage(sw, x, y) + extra))
                flush();
        }
        textures.clear(); // previously queued draws retain their immutable snapshots
    }
    bool begin(const GSDrawState& s, const FastPixel& out, const FastTexture* tex, int x, int y,
               uint64_t paletteKey) {
        const auto& ctx = s.context;
        if (out.fmt == kStore16 || unsigned(x) >= width || unsigned(y) >= height ||
            (unsigned(x) >> out.fb.xShift) >= out.fb.pagesPerRow || endPage(out.fb, x, y) >= 512)
            return false;
        Pages fb{out.fb.basePage, endPage(out.fb, x, y)}, zb;
        if (out.needZ) {
            unsigned last = endPage(out.zb, x, y);
            if (last >= 512 || (unsigned(x) >> out.zb.xShift) >= out.zb.pagesPerRow)
                return false;
            zb = {out.zb.basePage, last};
            if (zb.overlaps(fb))
                return false;
        }
        unsigned texEnd = 0;
        if (tex) {
            auto maximum = [](int size, int mode, unsigned lo, unsigned hi) {
                return mode < 2 ? unsigned(size - 1) : mode == 2 ? hi : (lo | hi);
            };
            texEnd = endPage(tex->sw, maximum(tex->w, tex->wrapU, tex->minU, tex->maxU),
                             maximum(tex->h, tex->wrapV, tex->minV, tex->maxV)) +
                     !!(ctx.tex0.tbp0 & 31);
            if (texEnd >= 512)
                return false;
            Pages source{tex->sw.basePage, texEnd};
            if (source.overlaps(fb) || source.overlaps(zb))
                return false;
            if (touches(source.first, source.last))
                flush();
        }
        if (color.first != 512 &&
            (color.first != fb.first || colorType != ctx.frame.psm || stride != out.fb.pagesPerRow ||
             (out.needZ && depth.first != 512 && (depth.first != zb.first || depthType != ctx.zbuf.psm)) ||
             depth.overlaps(fb) || color.overlaps(zb) || data.size() > 16 * 1024 * 1024 ||
             rows.size() > 500000 || draws.size() > 65535))
            flush();
        // Keep the page ranges until flush: a later texture can read an earlier chunk.
        if (rows.size() >= 32768 && !fb.first && out.fb.pagesPerRow == 8 && presentation::detail() > 1)
            send(true);
        colorType = ctx.frame.psm;
        stride = out.fb.pagesPerRow;
        if (out.needZ) {
            depth.extend(zb);
            depthType = ctx.zbuf.psm;
        }
        color.extend(fb);
        auto& d = draws.emplace_back();
        d.fb = address(out.fb);
        d.fmt = out.fmt;
        if (out.needZ) {
            d.zb = address(out.zb);
            d.zfmt = out.zfmt;
        }
        d.test = unsigned(ctx.test);
        d.flags = (tex ? 1u : 0u) | (s.linearFilter ? 2u : 0u) | (out.needZ ? 8u : 0u) |
                  (s.prim.fst ? 32u : 0u) | (out.fge ? 64u : 0u) | (out.abe ? 128u : 0u) |
                  (out.pabe ? 256u : 0u) | (out.fba ? 512u : 0u) | (out.zte && !out.zmask ? 1024u : 0u);
        auto atlas = ctx.tex0.tbp0;
        if (s.prim.tme && s.prim.fst && out.ztst == 1 && atlas && atlas != 112 * 32 && atlas != 448 * 32 &&
            atlas != 480 * 32 && atlas != 488 * 32)
            d.flags |= 8192;
        d.mask = out.fbmsk;
        d.blend = unsigned(ctx.alpha);
        d.fix = out.fix;
        d.fog = pack32(out.fogR, out.fogG, out.fogB, 0);
        if (tex) {
            d.tex = address(tex->sw, true);
            d.kind = tex->kind;
            d.tw = tex->w;
            d.th = tex->h;
            d.wrap = unsigned(ctx.clamp);
            d.minu = tex->minU;
            d.maxu = tex->maxU;
            d.minv = tex->minV;
            d.maxv = tex->maxV;
            d.texa = tex->texa.ta0 | (tex->texa.ta1 << 8) | (tex->texa.aem << 16);
            d.tfx = ctx.tex0.tfx | (ctx.tex0.tcc << 2);
            if (tex->palette) {
                auto [it, add] = palettes.try_emplace(paletteKey, 0u);
                if (add)
                    it->second = append(tex->palette, isFourBitIndexedPsm(ctx.tex0.psm) ? 64 : 1024);
                d.palette = it->second;
            }
            unsigned base = tex->sw.basePage;
            auto [it, add] = textures.try_emplace((base << 10) | texEnd, 0u);
            if (add)
                it->second = append(tex->vram + base * 8192, (texEnd - base + 1) * 8192);
            d.texture = it->second;
        }
        return true;
    }
    static void split(double z, unsigned& whole, unsigned& frac) {
        double i = std::floor(z);
        whole = unsigned(int64_t(i));
        frac = unsigned((z - i) * 4294967296.0);
    }
    SpanGS& span(int y, int x0, int x1, double z) {
        unsigned index = rows.size();
        auto& s = rows.emplace_back();
        s.draw = draws.size() - 1;
        s.x0 = x0;
        s.x1 = x1;
        split(z, s.zWhole, s.zFraction);
        for (unsigned id = (y * width + x0) / tileWidthGS; id <= (y * width + x1) / tileWidthGS; ++id) {
            if (bins[id].empty())
                active.push_back(id);
            bins[id].push_back(index);
        }
        return s;
    }
    bool sprite(const GSDrawState& state, const FastPixel& out, const FastTexture* tex, uint64_t key,
                const GSVertex& v, int x0, int x1, int y0, int y1, int ox, int oy, float u, float t, float du,
                float dv) {
        if (out.ztst == 0)
            return true;
        if (!begin(state, out, tex, x1, y1, key))
            return false;
        auto& d = draws.back();
        d.flatColor = pack32(v.r, v.g, v.b, v.a);
        d.dx[5] = du;
        d.dy[6] = dv;
        for (int y = y0; y <= y1; ++y) {
            auto& s = span(y, x0, x1, v.z);
            s.value[4] = v.fog;
            s.value[5] = u;
            s.w0 = float(ox);
            s.value[6] = t + dv * (float(y - oy) + 0.5f);
        }
        return true;
    }
};
