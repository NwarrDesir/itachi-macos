#include <metal_stdlib>
using namespace metal;
struct Out {
    float4 pos [[position]];
    float2 uv;
};
vertex Out displayVertex(uint i [[vertex_id]]) {
    float2 uv = float2((i << 1) & 2, i & 2);
    return {float4(uv * float2(2, -2) + float2(-1, 1), 0, 1), uv};
}

float4 cubic(float t) {
    float t2 = t * t, t3 = t2 * t;
    return float4(-t + 2 * t2 - t3, 2 - 5 * t2 + 3 * t3, t + 4 * t2 - 3 * t3, t3 - t2) * 0.5;
}
float luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
// Depth is packed in alpha. Zero marks the HUD.
kernel void lightWorld(texture2d<float> scene [[texture(0)]],
                       texture2d<half, access::write> light [[texture(1)]],
                       uint2 p [[thread_position_in_grid]]) {
    constexpr sampler tap(coord::normalized, filter::linear, address::clamp_to_edge);
    constexpr sampler point(coord::normalized, filter::nearest, address::clamp_to_edge);
    float2 step = 1.f / float2(512, 448), uv = (float2(p) + 0.5) * step;
    float4 centre = scene.sample(tap, uv, level(0));
    if (centre.a == 0) {
        light.write(half4(0), p);
        return;
    }
    float3 src = centre.rgb;
    float z = centre.a;
    float y = luma(src);
    float3 glow = 0;
    float occ = 0, local = 0, weight = 0;
    float rim = 0;
    // Opposite samples cancel the slope of a flat floor.
    constexpr float2 axes[] = {{1, 0}, {0.8660254, 0.5},  {0.5, 0.8660254},
                               {0, 1}, {-0.5, 0.8660254}, {-0.8660254, 0.5}};
    constexpr float radii[] = {2.4, 6.0, 13.0, 26.0};
    for (int ring = 0; ring < 4; ++ring)
        for (int i = 0; i < 6; ++i) {
            float2 dir = axes[i];
            if (ring & 1)
                dir = float2(0.966 * dir.x - 0.259 * dir.y, 0.259 * dir.x + 0.966 * dir.y);
            float2 offset = dir * step * radii[ring];
            float pair = 0;
            for (int side = -1; side <= 1; side += 2) {
                float4 t = scene.sample(point, uv + offset * float(side), level(0));
                if (t.a == 0)
                    continue;
                float dz = t.a - z;
                float ty = luma(t.rgb);
                float3 energy = t.rgb * t.rgb;
                glow += energy * smoothstep(0.76, 1.0, ty);
                if (ring < 2) {
                    float w = 1.0 - smoothstep(0.012, 0.09, abs(dz));
                    local += ty * w;
                    weight += w;
                    pair += clamp(dz, -0.10, 0.10) * (1.0 - smoothstep(0.08, 0.20, abs(dz)));
                    if (!ring)
                        rim += smoothstep(0.07, 0.3, -dz) * smoothstep(0.48, 0.88, ty);
                }
            }
            if (ring < 2)
                occ += smoothstep(0.008, 0.058, pair);
        }
    float3 col = src;
    float farPlane = 1.0 - smoothstep(0.075, 0.45, z);
    float sky = (1.0 - smoothstep(0.048, 0.175, z)) * smoothstep(0.44, 0.81, y);
    float ink = smoothstep(0.045, 0.22, y);
    float shoulder = 1.0 - smoothstep(0.78, 1.0, y);
    // Back off near outlines and bright effects.
    float detail = y - (local + y) / (weight + 1.0);
    col += clamp(detail * 0.39, -0.052, 0.052) * ink * shoulder;
    col *= 1.0 - 0.27 * occ / 12.f;
    float middle = 4.0 * y * (1.0 - y);
    col += (y - 0.46) * middle * 0.18;
    col += (src - y) * (0.14 * middle);
    col +=
        middle * mix(float3(-0.027, -0.002, 0.047), float3(0.039, 0.012, -0.022), smoothstep(0.26, 0.7, y));
    col = mix(col, float3(0.50, 0.72, 0.89), farPlane * 0.105 * ink);
    col += float3(-0.078, -0.020, 0.095) * sky * (1.0 - smoothstep(0.91, 1.0, y));
    col += rim * (1.f / 12.f) * float3(0.28, 0.235, 0.16) * ink * shoulder;
    col += (glow / 48.f) * float3(0.45, 0.355, 0.265) * (1.0 - saturate(col));
    light.write(half4(half3(col - src), 1), p);
}

fragment float4 displayPixel(Out v [[stage_in]], texture2d<float> image [[texture(0)]],
                             texture2d<half> light [[texture(1)]], constant float4& mode [[buffer(0)]]) {
    constexpr sampler nearestFilter(coord::normalized, filter::nearest, address::clamp_to_edge);
    if (mode.x == 0)
        return float4(image.sample(nearestFilter, v.uv).rgb, 1);
    float2 uv = v.uv;
    // The menu has no camera. Stretch the edges more than the centre.
    float p = uv.x * 2 - 1;
    uv.x += mode.y * p * (1 - p * p);
    float2 extent = float2(image.get_width(), image.get_height());
    float2 pixel = uv * extent - 0.5, f = fract(pixel);
    float2 inv = 1.0 / extent;
    float2 centre = uv - f * inv;
    float4 wx = cubic(f.x), wy = cubic(f.y);
    float3 c[4][4];
    float3 rgb = 0;
    for (int y = 0; y < 4; y++) {
        float3 row = 0;
        for (int x = 0; x < 4; x++) {
            c[y][x] = image.sample(nearestFilter, centre + float2(x - 1, y - 1) * inv).rgb;
            row += wx[x] * c[y][x];
        }
        rgb += wy[y] * row;
    }
    float3 a = c[1][1], b = c[1][2], d = c[2][1], e = c[2][2];
    float3 lo = min(min(a, b), min(d, e)), hi = max(max(a, b), max(d, e));
    rgb = clamp(rgb, lo, hi);
    float2 g[2][2];
    float l[4][4];
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            l[y][x] = luma(c[y][x]);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) {
            float diag = l[y + 2][x + 2] - l[y][x], cross = l[y][x + 2] - l[y + 2][x];
            g[y][x] = float2(diag + cross + 2 * (l[y + 1][x + 2] - l[y + 1][x]),
                             diag - cross + 2 * (l[y + 2][x + 1] - l[y][x + 1])) *
                      0.25;
        }
    bool ink = mode.w > 0 || (mode.z > 0 && image.sample(nearestFilter, uv).a == 0);
    // An outline can have opposite gradients within one pixel. Average their
    // orientations instead of cancelling them at the middle of the stroke.
    float3 tensor = 0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            float2 u = g[j][i];
            float2 k = 1.0 - abs(float2(i, j) - f);
            tensor += k.x * k.y * float3(u.x * u.x, u.x * u.y, u.y * u.y);
        }
    float energy = tensor.x + tensor.z;
    if (energy > 0.0001) {
        float2 angle = float2(tensor.x - tensor.z, 2 * tensor.y) / (energy + 0.0001);
        float3 edge = 0;
        float sum = 0;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                float2 r = float2(x - 1, y - 1) - f;
                float across = dot(angle, float2(r.x * r.x - r.y * r.y, 2 * r.x * r.y));
                float weight = exp2(-1.47 * dot(r, r) - 0.79 * across);
                float2 fade = saturate(2.f - abs(r));
                weight *= fade.x * fade.y;
                sum += weight;
                edge += weight * c[y][x];
            }
        float3 smoothEdge = edge / sum;
        float hard = smoothstep(0.005, 0.14, energy);
        rgb = mix(rgb, smoothEdge, smoothstep(0.0001, 0.003, energy) * (0.50 + 0.50 * hard));
    }
    // Interpolate local colour limits to avoid jumps at texel boundaries.
    float3 lower[2][2], upper[2][2];
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) {
            float3 mn = lo, mx = hi;
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 3; ++i) {
                    mn = min(mn, c[y + j][x + i]);
                    mx = max(mx, c[y + j][x + i]);
                }
            lower[y][x] = mn;
            upper[y][x] = mx;
        }
    float3 low = mix(mix(lower[0][0], lower[0][1], f.x), mix(lower[1][0], lower[1][1], f.x), f.y);
    float3 high = mix(mix(upper[0][0], upper[0][1], f.x), mix(upper[1][0], upper[1][1], f.x), f.y);
    float3 span = high - low;
    // Text and painted portraits are often already filtered in the atlas.
    if (ink) {
        constexpr sampler tap(coord::normalized, filter::linear, address::clamp_to_edge);
        float2 h = float2(2.0 * inv.x, 0), vstep = float2(0, 2.0 * inv.y);
        float3 surround = (image.sample(tap, uv + h).rgb + image.sample(tap, uv - h).rgb +
                           image.sample(tap, uv + vstep).rgb + image.sample(tap, uv - vstep).rgb) * 0.25;
        float3 relief = clamp((rgb - surround) * 0.42, -0.07, 0.07);
        rgb += clamp(relief, low - rgb, high - rgb) * (1.0 - smoothstep(0.06, 0.45, energy));
    }
    float3 t = saturate((rgb - low) / max(span, 0.001));
    float contrast = luma(span);
    float weight = smoothstep(0.04, 0.3, contrast);
    // Leave hard stairs to the directional filter.
    float aliased = smoothstep(0.76, 1.10, energy / (contrast * contrast + 0.0001));
    float width = ink ? 0.215 : 0.375;
    weight *= 1.0 - 0.72 * aliased;
    float3 coverage = smoothstep(0.5 - width, 0.5 + width, t);
    rgb += span * (coverage - t) * weight * (ink ? 0.93 : 0.50);
    if (mode.z > 0) {
        constexpr sampler linearFilter(coord::normalized, filter::linear, address::clamp_to_edge);
        float3 delta = float3(light.sample(linearFilter, uv).rgb);
        if (image.sample(nearestFilter, uv).a > 0)
            rgb += delta;
    }
    float y = luma(rgb);
    float chroma = max3(rgb.r, rgb.g, rgb.b) - min3(rgb.r, rgb.g, rgb.b);
    rgb += (rgb - y) * (0.065 * (1 - chroma));
    rgb += 0.1 * y * (1 - y) * (y - 0.5);
    return float4(saturate(rgb), 1);
}
