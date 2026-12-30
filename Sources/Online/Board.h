#pragma once
#include <CoreGraphics/CoreGraphics.h>
#include <array>
#include <cstdint>
#include <algorithm>

namespace board {
// MDL_modename04 has a spare 256 x 48 strip. The carousel animates it for us.
inline bool paint(uint8_t* sheet) {
    constexpr int width = 256, height = 48;
    std::array<uint8_t, width * height> pixels{};
    auto cs = CGColorSpaceCreateDeviceGray();
    auto c = CGBitmapContextCreate(pixels.data(), width, height, 8, width, cs, kCGImageAlphaNone);
    CGColorSpaceRelease(cs);
    if (!c)
        return false;
    auto path = CGPathCreateMutable();
    CGContextTranslateCTM(c, 20, 48);
    CGContextScaleCTM(c, .77, -1);
    CGFloat x = 5;
    auto point = [&](CGFloat u, CGFloat v) { return CGPointMake(x + u + (36 - v) * .24, v); };
    auto start = [&](int a, int b) {
        auto p = point(a, b);
        CGPathMoveToPoint(path, nullptr, p.x, p.y);
    };
    auto line = [&](int a, int b) {
        auto p = point(a, b);
        CGPathAddLineToPoint(path, nullptr, p.x, p.y);
    };
    auto arc = [&](int a, int b, int d, int e) {
        auto p = point(a, b), q = point(d, e);
        CGPathAddQuadCurveToPoint(path, nullptr, p.x, p.y, q.x, q.y);
    };
    auto end = [&] { CGPathCloseSubpath(path); };
    auto e = [&] {
        start(7, 29);
        arc(9, 35, 17, 29);
        line(15, 34);
        arc(8, 41, 2, 34);
        arc(-3, 25, 5, 17);
        arc(11, 10, 17, 19);
        arc(21, 27, 7, 29);
        end();
        start(5, 26);
        arc(14, 24, 12, 20);
        arc(8, 17, 5, 26);
        end();
        x += 20;
    };
    auto n = [&] {
        start(0, 17);
        line(3, 14);
        arc(6, 14, 7, 18);
        arc(13, 12, 17, 17);
        arc(21, 19, 17, 31);
        line(20, 30);
        arc(18, 36, 13, 37);
        arc(9, 36, 12, 24);
        arc(12, 18, 7, 24);
        line(5, 35);
        line(1, 37);
        arc(-1, 34, 1, 24);
        end();
        x += 22;
    };
    // Jouer
    start(1, 10);
    line(4, 6);
    arc(15, 8, 24, 4);
    arc(30, 8, 27, 13);
    line(22, 14);
    arc(25, 33, 16, 39);
    arc(9, 44, 2, 35);
    arc(-1, 31, 1, 26);
    line(5, 24);
    arc(10, 36, 13, 29);
    arc(15, 26, 13, 14);
    arc(4, 16, 1, 10);
    end();
    x += 26;
    start(1, 21);
    arc(2, 15, 7, 14);
    line(11, 17);
    arc(19, 18, 18, 28);
    arc(17, 37, 8, 37);
    arc(-1, 36, 1, 21);
    end();
    start(6, 23);
    arc(5, 35, 12, 30);
    arc(16, 24, 10, 21);
    end();
    x += 21;
    start(0, 17);
    arc(4, 12, 7, 17);
    arc(4, 33, 9, 29);
    arc(12, 27, 11, 17);
    line(15, 14);
    arc(21, 15, 17, 29);
    line(20, 34);
    arc(15, 38, 12, 34);
    arc(5, 40, 1, 34);
    arc(-1, 31, 0, 17);
    end();
    x += 22;
    e();
    start(0, 18);
    line(3, 14);
    arc(6, 13, 8, 19);
    arc(14, 11, 17, 16);
    line(15, 22);
    arc(6, 21, 6, 34);
    line(2, 38);
    arc(0, 37, 1, 27);
    end();
    x += 26;
    // en
    e();
    n();
    x += 9;
    // ligne
    start(0, 33);
    line(2, 10);
    arc(2, 6, 8, 6);
    line(10, 10);
    arc(6, 19, 5, 35);
    line(2, 37);
    end();
    x += 12;
    start(0, 35);
    arc(0, 12, 7, 17);
    arc(9, 19, 5, 30);
    line(8, 29);
    arc(5, 38, 0, 35);
    end();
    start(0, 11);
    line(3, 6);
    arc(10, 7, 7, 12);
    line(4, 15);
    end();
    x += 12;
    start(13, 16);
    line(17, 14);
    line(20, 18);
    arc(17, 23, 18, 33);
    arc(18, 46, 3, 42);
    line(1, 37);
    arc(13, 40, 12, 32);
    arc(1, 38, 0, 26);
    arc(2, 13, 13, 16);
    end();
    start(6, 25);
    arc(5, 32, 11, 28);
    arc(16, 19, 10, 20);
    end();
    x += 22;
    n();
    e();

    // Blend coverage first. Averaging palette indices gave the letters green flecks.
    CGContextSetLineJoin(c, kCGLineJoinRound);
    auto mask = [&](CGFloat stroke) {
        CGContextClearRect(c, CGContextConvertRectToUserSpace(c, CGRectMake(0, 0, width, height)));
        CGContextAddPath(c, path);
        CGContextSetLineWidth(c, stroke);
        CGContextSetGrayStrokeColor(c, 1, 1);
        CGContextSetGrayFillColor(c, 1, 1);
        CGContextDrawPath(c, stroke ? kCGPathStroke : kCGPathEOFill);
        return pixels;
    };
    auto shadow = mask(10), ivory = mask(2.8), fill = mask(0);
    CGContextRelease(c);
    CGPathRelease(path);

    // TEX_modesel02, top to bottom. Row zero in the texture is the bottom row.
    constexpr uint8_t ramp[height] = {51,  51,  51,  51,  51,  51,  51,  51,  52,  53,  55,  55,
                                      57,  60,  61,  65,  65,  67,  71,  74,  80,  87,  89,  95,
                                      102, 109, 120, 124, 136, 145, 147, 160, 164, 189, 195, 204,
                                      208, 208, 208, 212, 214, 214, 214, 214, 214, 214, 214, 214};
    constexpr uint8_t edge[] = {28, 30, 33, 42, 69, 100, 134, 192, 233, 238};
    for (int y = 0; y < height; ++y)
        for (int col = 0; col < width; ++col) {
            auto i = y * width + col;
            uint8_t index = (shadow[i] * 28 + 127) / 255;
            if (ivory[i])
                index = edge[(ivory[i] * 9 + 127) / 255];
            if (fill[i] > 112)
                index = ramp[y];
            else if (fill[i])
                index = 238;
            pixels[(height - 1 - y) * width + col] = index;
        }
    auto target = sheet + 320 * width;
    if (std::equal(pixels.begin(), pixels.end(), target))
        return true;
    if (std::any_of(target, target + pixels.size(), [](uint8_t v) { return v != 0; }))
        return false;
    std::copy(pixels.begin(), pixels.end(), target);
    return true;
}
} // namespace board
