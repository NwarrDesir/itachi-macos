#pragma once
#include <memory>
#include <cstdint>
#include "GSLayout.h"
#include "MetalSurface.h"

struct MetalDevice {
    virtual ~MetalDevice() = default;
    virtual void bind(uint8_t* vram) = 0;
    virtual MetalSurfacePtr scan(const uint16_t* table, unsigned page, unsigned stride, unsigned field,
                                 unsigned width, unsigned height, uint8_t* out) = 0;
    virtual void synchronize() = 0;
    virtual void submit(const TileGS* tiles, size_t count, const unsigned* indices, size_t indexCount,
                        const SpanGS* rows, size_t rowCount, const DrawGS* draws, size_t drawCount,
                        const uint8_t* data, size_t bytes, bool more) = 0;
};
std::unique_ptr<MetalDevice> makeMetalDevice();
