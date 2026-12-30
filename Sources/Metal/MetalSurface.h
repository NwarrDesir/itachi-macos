#pragma once
#include <memory>
#include <cstdint>

class GSRasterBackend;
struct GSPresentationRequest;
struct PresentationFrame;
struct MetalSurface;
using MetalSurfacePtr = std::shared_ptr<MetalSurface>;

#ifdef __OBJC__
#import <Metal/Metal.h>
struct MetalSurface {
    id<MTLBuffer> buffer;
    id<MTLTexture> texture;
    id<MTLCommandBuffer> ready = nil;
    id<MTLSharedEvent> resolved = nil;
    uint64_t generation = 0;
    id<MTLBuffer> snapshot = nil;
};
#endif

PresentationFrame presentForApple(GSRasterBackend&, const GSPresentationRequest&, MetalSurfacePtr&);
void melvineDidPresent(uint64_t, MetalSurfacePtr);
void presentAppleSurface(MetalSurfacePtr, uint64_t, uint32_t&, uint32_t&);
bool compareMetalSurface(const MetalSurfacePtr&, const uint8_t*, unsigned, unsigned);
