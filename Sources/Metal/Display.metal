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
    // Interpolating four normals keeps contours steady during slow pans.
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
    float2 grad = mix(mix(g[0][0], g[0][1], f.x), mix(g[1][0], g[1][1], f.x), f.y);
    float strength = dot(grad, grad);
    if (strength > 0.0016) {
        float2 n = grad * rsqrt(strength);
        // Sample along the stroke to avoid bleeding into its neighbour.
        float3 edge = 0;
        float sum = 0;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                float2 r = float2(x - 1, y - 1) - f;
                float offset = dot(r, n);
                float weight = saturate(1.0 - 0.218 * dot(r, r) - 0.58 * offset * offset);
                weight *= weight;
                sum += weight;
                edge += weight * c[y][x];
            }
        rgb = mix(rgb, edge / sum, 0.93 * smoothstep(0.0016, 0.065, strength));
    }
    float3 mean = (a + b + d + e) * 0.25;
    float detail = luma(rgb - mean);
    float3 filtered = rgb;
    rgb += detail * 0.21 * (1.0 - smoothstep(0.08, 0.42, abs(detail)));
    rgb = clamp(rgb, min(lo, filtered), max(hi, filtered));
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
