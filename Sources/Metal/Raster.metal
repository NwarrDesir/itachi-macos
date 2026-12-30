#include <metal_stdlib>
using namespace metal;
#pragma clang fp contract(off)

uint pixel(device const AddressGS& s, device const uchar* data, uint x, uint y) {
    uint page = s.base + (y >> s.sy) * s.stride + (x >> s.sx);
    uint index = ((y & ((1u << s.sy) - 1)) << s.sx) + (x & ((1u << s.sx) - 1));
    return (page << (s.sx + s.sy)) + ((device const ushort*)(data + s.table))[index];
}
int wrapGS(int coord, uint size, uint mode, uint lo, uint hi) {
    switch (mode & 3) {
    case 0:
        return uint(coord) & (size - 1);
    case 1:
        return clamp(coord, 0, int(size) - 1);
    case 2:
        return min(max(coord, int(lo)), int(hi));
    default:
        return (uint(coord) & lo) | hi;
    }
}
int4 colorGS(uint raw) { return int4(as_type<uchar4>(raw)); }
int4 texelGS(device const DrawGS& d, device const uchar* data, uint u, uint v) {
    uint p = pixel(d.tex, data, u, v);
    device const uchar* src = data + d.texture;
    uint k = d.kind;
    if (k >= 5) {
        uint idx;
        if (k == 5)
            idx = src[p];
        else if (k == 7)
            idx = (src[p >> 1] >> ((p & 1) * 4)) & 15;
        else {
            idx = src[p * 4 + 3];
            if (k == 8)
                idx &= 15;
            if (k == 9)
                idx >>= 4;
        }
        return colorGS(((device const uint*)(data + d.palette))[idx]);
    }
    int4 c;
    if (k == 3 || k == 4) {
        uint w = ((device const ushort*)src)[p];
        c = int4((w & 31) << 3, ((w >> 5) & 31) << 3, ((w >> 10) & 31) << 3, (w >> 15) << 7);
    } else
        c = colorGS(((device const uint*)src)[p]);
    if (k == 2)
        c.a = 0;
    if (k == 1 || k == 3)
        c.a = (k == 3 && c.a) ? int((d.texa >> 8) & 255)
                              : ((d.texa & 65536) && all(c.rgb == 0) ? 0 : int(d.texa & 255));
    return c;
}
int4 lerpGS(int4 a, int4 b, int t) {
    // The largest numerator is 255 * 256 + 128. Z24 uses a separate 32-bit path.
    return int4((ushort4(a) * ushort(256 - t) + ushort4(b) * ushort(t) + ushort(128)) >> 8);
}
int4 textureGS(device const DrawGS& d, device const uchar* data, float2 uv) {
    bool linear = d.flags & 2;
    float2 s = uv - 0.5f;
    int2 cell = linear ? int2(floor(s)) : int2(uv);
    uint u = wrapGS(cell.x, d.tw, d.wrap, d.minu, d.maxu);
    uint v = wrapGS(cell.y, d.th, d.wrap >> 2, d.minv, d.maxv);
    int4 a = texelGS(d, data, u, v);
    if (!linear)
        return a;
    int2 f = int2((s - float2(cell)) * 256.0f);
    uint right = wrapGS(cell.x + 1, d.tw, d.wrap, d.minu, d.maxu);
    uint bottom = wrapGS(cell.y + 1, d.th, d.wrap >> 2, d.minv, d.maxv);
    if (d.flags & 2048) {
        // Z24 rounds once, after both interpolations.
        int4 top = a * (256 - f.x) + texelGS(d, data, right, v) * f.x;
        int4 low = texelGS(d, data, u, bottom) * (256 - f.x) + texelGS(d, data, right, bottom) * f.x;
        return (top * (256 - f.y) + low * f.y + 32768) >> 16;
    }
    if (f.x)
        a = lerpGS(a, texelGS(d, data, right, v), f.x);
    if (!f.y)
        return a;
    int4 b = texelGS(d, data, u, bottom);
    if (f.x)
        b = lerpGS(b, texelGS(d, data, right, bottom), f.x);
    return lerpGS(a, b, f.y);
}
bool passAlpha(uint t, int a) {
    int ref = int((t >> 4) & 255);
    switch ((t >> 1) & 7) {
    case 0:
        return false;
    case 1:
        return true;
    case 2:
        return a < ref;
    case 3:
        return a <= ref;
    case 4:
        return a == ref;
    case 5:
        return a >= ref;
    case 6:
        return a > ref;
    default:
        return a != ref;
    }
}
int3 operand(uint v, int3 src, int3 dst) { return (v & 3) == 0 ? src : ((v & 3) == 1 ? dst : int3(0)); }

// Each lane owns one pixel and walks overlapping draws in submission order.
constant bool subpixelPass [[function_constant(0)]];
kernel void drawGS(device uint* native [[buffer(0)]], device const TileGS* tiles [[buffer(1)]],
                   device const uint* ids [[buffer(2)]], device const SpanGS* rows [[buffer(3)]],
                   device const DrawGS* draws [[buffer(4)]], device const uchar* data [[buffer(5)]],
                   device uint* samples [[buffer(6)]], device uint* expected [[buffer(7)]],
                   constant uint& scale [[buffer(8)]], uint2 gid [[thread_position_in_grid]]) {
    uint tid = gid.x;
    // Only sample zero is visible to the game.
    uint plane = 0;
    if (subpixelPass) {
        // Neighbouring lanes sample the same pixel, so they usually take the same branches.
        if (scale == 2) {
            plane = 1 + (tid & 3);
            tid >>= 2;
        } else {
            plane = 1 + tid % 9;
            tid /= 9;
        }
    }
    device uint* mem = subpixelPass ? samples + (plane - 1) * 1048576u : native;
    float2 sub = 0;
    if (subpixelPass)
        sub = (float2((plane - 1) % scale, (plane - 1) / scale) + 0.5) / float(scale) - 0.5;
    TileGS tile = tiles[tid / tileWidthGS];
    uint x = tile.x + (tid % tileWidthGS), y = tile.y;
    // One colour target per tile, so this pixel can stay in a register.
    device const AddressGS& target = draws[rows[ids[tile.start]].draw].fb;
    uint fp = pixel(target, data, x, y);
    uint raw = mem[fp];
    // A change of depth page, format or stride starts a new batch in MetalQueue.
    uint zp = 0xffffffffu, depth = 0, depthFormat = 0;
    bool depthDirty = false;
    bool dirty = false;
    uint lastFlags = 0;
    for (uint i = tile.start; i < tile.end; ++i) {
        device const SpanGS& s = rows[ids[i]];
        if (x < s.x0 || x > s.x1)
            continue;
        device const DrawGS& d = draws[s.draw];
        uint flags = d.flags, test = d.test, delta = x - s.x0;
        float dx = float(delta) + sub.x;
        if (flags & 4) {
            float w0 = s.w0 + d.a0 * dx + d.b0 * sub.y, w1 = s.w1 + d.a1 * dx + d.b1 * sub.y;
            if (w0 < -1e-4f || w1 < -1e-4f || 1.0f - w0 - w1 < -1e-4f)
                continue;
        }
        uint z = 0;
        if (flags & 8) {
            uint frac = d.zFraction * delta;
            z = s.zWhole + d.zWhole * delta + mulhi(d.zFraction, delta) + uint(frac + s.zFraction < frac);
            if (subpixelPass && (flags & 4)) {
                float residual = float(frac + s.zFraction) * 0x1p-32f;
                z += uint(
                    int(clamp(floor(residual + d.zx * sub.x + d.zy * sub.y), -2147483520.f, 2147483520.f)));
            }
            if (zp == 0xffffffffu) {
                zp = pixel(d.zb, data, x, y);
                depthFormat = d.zfmt;
                depth = depthFormat == 2 ? uint(((device ushort*)mem)[zp]) : mem[zp];
            }
            uint zt = (test >> 17) & 3;
            uint old = depthFormat == 1 ? depth & 0xffffff : depth;
            if (zt >= 2 && (z < old || (zt == 3 && z == old)))
                continue;
        }
        int4 c = colorGS(d.flatColor);
        if (flags & 16)
            for (uint j = 0; j < 4; ++j)
                c[j] = clamp(int(s.value[j] + d.dx[j] * dx + d.dy[j] * sub.y), 0, 255);
        if (flags & 1) {
            float2 uv = float2(s.value[5], s.value[6]) + float2(d.dx[5], d.dx[6]) * dx +
                        float2(d.dy[5], d.dy[6]) * sub.y;
            if (!(flags & 4))
                uv.x = s.value[5] + d.dx[5] * (float(int(x) - int(s.w0)) + 0.5f + sub.x);
            if (flags & 32) {
                if (flags & 4)
                    uv = float2(ushort2(uint2(max(float2(0), uv)))) / 16.0f;
                else
                    uv = float2(clamp(int2(uv * 16.0f + 0.5f), int2(0), int2(65535))) / 16.0f;
            } else if (flags & 4) {
                float q = s.value[7] + d.dx[7] * dx + d.dy[7] * sub.y;
                q = abs(q) > 1.0e-8f ? q : 1.0f;
                float iq = 1.0f / q;
                iq = fma(iq, fma(-q, iq, 1.0f), iq);
                uv = uv * iq * float2(d.tw, d.th);
            }
            int4 t = textureGS(d, data, uv);
            uint op = d.tfx & 3;
            int4 mod = (c * t) >> 7;
            c.rgb = op == 1 ? t.rgb : min(int3(255), mod.rgb + (op >= 2 ? c.a : 0));
            if (d.tfx & 4)
                c.a = min(255, op == 0 ? mod.a : (op == 2 ? t.a + c.a : t.a));
        }
        if (flags & 64) {
            int f = clamp(int(s.value[4] + d.dx[4] * dx + d.dy[4] * sub.y), 0, 255);
            c.rgb = ((c.rgb * f) >> 8) + ((colorGS(d.fog).rgb * (255 - f)) >> 8);
        }
        uint fail = ((test & 1) && !passAlpha(test, c.a)) ? ((test >> 12) & 3) : 4;
        if (fail == 0)
            continue;
        if ((test & 16384) && d.fmt != 1 && ((raw >> 31) != ((test >> 15) & 1)))
            continue;
        if (fail != 2) {
            int4 dst = colorGS(raw);
            if (d.fmt == 1)
                dst.a = 128;
            if ((flags & 128) && (!(flags & 256) || (c.a & 128))) {
                uint b = d.blend, sel = (b >> 4) & 3;
                int factor = sel == 0 ? c.a : (sel == 1 ? dst.a : int(d.fix));
                int3 rgb = ((operand(b, c.rgb, dst.rgb) - operand(b >> 2, c.rgb, dst.rgb)) * factor >> 7) +
                           operand(b >> 6, c.rgb, dst.rgb);
                c.rgb = clamp(rgb, int3(0), int3(255));
            }
            if (flags & 512)
                c.a |= 128;
            uint mask = d.mask | ((fail == 3 || d.fmt == 1) ? 0xff000000u : 0u);
            uint result = (as_type<uint>(uchar4(c)) & ~mask) | (raw & mask);
            dirty = true;
            lastFlags = flags;
            // Later CPU writes and overlays must survive the final blit.
            if (!subpixelPass && scale > 1) {
                if (d.fb.base == 0) {
                    // The upper half stores scene depth across additive effects.
                    if (d.fb.stride == 8 && x < 512 && y < 448 && (mask & 0xffffff) != 0xffffff) {
                        uint key = 524288 + y * 512 + x;
                        // Even transparent atlas padding can write Z.
                        bool visible = !(flags & 128) || (c.a >= 48 && any(abs(c.rgb - dst.rgb) > 18));
                        if (visible && (flags & 8192))
                            expected[key] = 0xffffffffu;
                        else if (visible && (flags & 12) == 12 && z && (!(flags & 128) || (flags & 1024)))
                            expected[key] = z & 0xffffff;
                        else if (!(flags & 128))
                            expected[key] = 0;
                    }
                }
            }
            raw = result;
        }
        if ((flags & 1024) && (fail == 4 || fail == 2)) {
            depthDirty = true;
            depth = depthFormat == 2 ? uint(ushort(z)) :
                    depthFormat == 1 ? ((depth & 0xff000000) | (z & 0xffffff)) : z;
        }
    }
    if (depthDirty) {
        if (depthFormat == 2)
            ((device ushort*)mem)[zp] = ushort(depth);
        else
            mem[zp] = depth;
    }
    if (dirty) {
        mem[fp] = raw;
        if (!subpixelPass && scale > 1) {
            if (target.base == 0)
                expected[fp] = raw;
            if (target.base == 112)
                expected[fp] = (lastFlags & 4096) ? raw : ~raw;
        }
    }
}

// Blending identical CRT inputs leaves RGB unchanged for every PMODE factor.
kernel void scanGS(device const uint* mem [[buffer(0)]], device uint* out [[buffer(1)]],
                   constant ushort* page [[buffer(2)]], constant uint4& cfg [[buffer(3)]],
                   uint2 pos [[thread_position_in_grid]]) {
    uint y = cfg.z == 0 ? pos.y : min((pos.y & ~1u) + cfg.z - 1, cfg.w - 1);
    uint p = cfg.x + (y >> 5) * cfg.y + (pos.x >> 6);
    uint sw = page[((y & 31) << 6) + (pos.x & 63)];
    out[pos.y * 640 + pos.x] = mem[((p << 11) + sw) & 0xfffff] | 0xff000000;
}

// Resolve before the 448-to-512 stretch.
kernel void detailGS(device const uint* mem [[buffer(0)]], device uint* out [[buffer(1)]],
                     constant ushort* page [[buffer(2)]], constant uint4& cfg [[buffer(3)]],
                     device const uint* samples [[buffer(4)]], device const uint* expected [[buffer(5)]],
                     uint2 pos [[thread_position_in_grid]]) {
    uint scale = cfg.w;
    uint x = pos.x / scale, y = pos.y / scale;
    uint src = (((y >> 5) * 8 + (x >> 6)) << 11) + page[((y & 31) << 6) + (x & 63)];
    uint destY = min(511u, ((2 * pos.y + 1) * 4) / (scale * 7));
    uint dst = (((destY >> 5) * 8 + (x >> 6) + 112) << 11) + page[((destY & 31) << 6) + (x & 63)];
    uint value = mem[dst];
    if (value == expected[dst] && mem[src] == expected[src]) {
        uint plane = (pos.y % scale) * scale + pos.x % scale;
        value = samples[plane * 1048576u + src];
    }
    // After blending, alpha holds inverse depth. Zero is reserved for the HUD.
    uint tag = 255;
    if (cfg.z) {
        uint z = expected[524288 + y * 512 + x];
        tag = z == 0xffffffffu ? 0u : 1u + uint(254.0 * saturate(sqrt(float(z) / 320000.f)));
    }
    out[pos.y * 512 * scale + pos.x] = (value & 0xffffff) | (tag << 24);
}
