// Plain 32-bit fields, shared by clang and the Metal compiler.
struct AddressGS {
    unsigned table, base, stride, sx, sy;
};
struct DrawGS {
    AddressGS fb, zb, tex;
    unsigned fmt, zfmt, test, flags, mask, blend, fix, fog;
    unsigned kind, tw, th, wrap, minu, maxu, minv, maxv;
    unsigned palette, texture, texa, tfx, flatColor;
    float dx[8]; // RGBA, fog, STQ or UV
    unsigned zWhole, zFraction;
    float a0, a1, b0, b1;
    float dy[8], zx, zy;
};
struct SpanGS {
    unsigned draw, x0, x1, zWhole, zFraction;
    float w0, w1, value[8];
};
struct TileGS {
    unsigned x, y, start, end;
};

// Two SIMD groups per span for four samples per pixel.
enum : unsigned { tileWidthGS = 16 };
