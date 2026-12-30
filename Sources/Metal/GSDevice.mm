#include <algorithm>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "GSDevice.h"
#include "../Runtime/PalFrameQueue.h"
#include "../Runtime/Presentation.h"
#include <stdexcept>
#include <unistd.h>

namespace {
constexpr NSUInteger sizeGS = 4u << 20;
struct AppleGPU final : MetalDevice {
    id<MTLDevice> gpu;
    id<MTLCommandQueue> queue, detailQueue;
    id<MTLComputePipelineState> pipeline, subpixelPipeline, scanPipeline, detailPipeline;
    id<MTLBuffer> scanout, samples, expected;
    MetalSurfacePtr presentedScene;
    bool produced = false;
    unsigned scale = 1;
    MetalSurfacePtr pool[PalFrameQueue::surfaceCount];
    id<MTLBuffer> memory;
    // The detail queue can outlive the GS page it reads.
    struct Batch {
        id<MTLBuffer> inputs[5]{};
        id<MTLCommandBuffer> native = nil, pending = nil;
        void waitNative() {
            if (!native)
                return;
            [native waitUntilCompleted];
            if (native.status != MTLCommandBufferStatusCompleted)
                throw std::runtime_error(native.error.localizedDescription.UTF8String ?: "Échec du rendu Metal");
            native = nil;
        }
        void finish() {
            if (!pending)
                return;
            [pending waitUntilCompleted];
            if (pending.status != MTLCommandBufferStatusCompleted)
                throw std::runtime_error(pending.error.localizedDescription.UTF8String
                                             ?: "Échec de la passe HD");
            pending = nil;
        }
    };
    static constexpr unsigned batchCount = 8;
    Batch batches[batchCount];
    unsigned nextBatch = 0;
    uint8_t* host = nullptr;

    AppleGPU() {
        @autoreleasepool {
            gpu = MTLCreateSystemDefaultDevice();
            if (!gpu)
                throw std::runtime_error("Metal indisponible");
            NSString* source = @"";
            NSError* error = nil;
            NSString* root = NSBundle.mainBundle.resourcePath;
            if (!NSBundle.mainBundle.bundleIdentifier &&
                (std::getenv("MELVINE_TEST_GIF") || std::getenv("MELVINE_TEST_HD")))
                root = @"Sources/Metal";
            for (NSString* name in @[ @"GSLayout.h", @"Raster.metal" ]) {
                NSString* path = [root stringByAppendingPathComponent:name];
                NSString* part = [NSString stringWithContentsOfFile:path
                                                           encoding:NSUTF8StringEncoding
                                                              error:&error];
                if (!part)
                    throw std::runtime_error(error.localizedDescription.UTF8String);
                source = [source stringByAppendingFormat:@"%@\n", part];
            }
            MTLCompileOptions* options = [MTLCompileOptions new];
            options.mathMode = MTLMathModeSafe;
            options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
            id<MTLLibrary> lib = [gpu newLibraryWithSource:source options:options error:&error];
            if (!lib)
                throw std::runtime_error(error.localizedDescription.UTF8String);
            for (bool fine : {false, true}) {
                auto constants = [MTLFunctionConstantValues new];
                [constants setConstantValue:&fine type:MTLDataTypeBool atIndex:0];
                auto function = [lib newFunctionWithName:@"drawGS" constantValues:constants error:&error];
                if (!function)
                    throw std::runtime_error(error.localizedDescription.UTF8String);
                auto state = [gpu newComputePipelineStateWithFunction:function error:&error];
                if (!state)
                    throw std::runtime_error(error.localizedDescription.UTF8String);
                if (fine)
                    subpixelPipeline = state;
                else
                    pipeline = state;
            }
            scanPipeline = [gpu newComputePipelineStateWithFunction:[lib newFunctionWithName:@"scanGS"]
                                                              error:&error];
            if (!scanPipeline)
                throw std::runtime_error(error.localizedDescription.UTF8String);
            detailPipeline = [gpu newComputePipelineStateWithFunction:[lib newFunctionWithName:@"detailGS"]
                                                                error:&error];
            if (!detailPipeline)
                throw std::runtime_error(error.localizedDescription.UTF8String);
            expected = [gpu newBufferWithLength:sizeGS options:MTLResourceStorageModePrivate];
            if (!expected)
                throw std::runtime_error("Metal scene memory unavailable");
            scanout = [gpu newBufferWithLength:640 * 512 * 4 options:MTLResourceStorageModeShared];
            if (!scanout)
                throw std::runtime_error("Mémoire de présentation indisponible");
            queue = [gpu newCommandQueue];
            detailQueue = [gpu newCommandQueue];
            if (!queue || !detailQueue)
                throw std::runtime_error("Échec de création de la file Metal");
            fprintf(stderr, "[Metal] %s, SIMD %lu\n", gpu.name.UTF8String, pipeline.threadExecutionWidth);
        }
    }

    ~AppleGPU() override {
        for (auto& batch : batches)
            [batch.native waitUntilCompleted];
    }
    void synchronize() override {
        for (auto& batch : batches)
            batch.waitNative();
    }
    void bind(uint8_t* vram) override {
        synchronize();
        host = vram;
        memory = nil;
        if (!(uintptr_t(host) % getpagesize()))
            memory = [gpu newBufferWithBytesNoCopy:host
                                            length:sizeGS
                                           options:MTLResourceStorageModeShared
                                       deallocator:nil];
        if (!memory)
            memory = [gpu newBufferWithLength:sizeGS options:MTLResourceStorageModeShared];
        if (!memory)
            throw std::runtime_error("Allocation VRAM Metal impossible");
        fprintf(stderr, "[Metal] VRAM %s\n", memory.contents == host ? "partagée" : "copiée");
    }

    MetalSurfacePtr acquire(unsigned width, unsigned height) {
        for (auto& slot : pool) {
            if (slot && slot.use_count() != 1)
                continue;
            NSUInteger pitch = width > 640 ? width * 4 : 640 * 4;
            if (!slot || slot->buffer.length < pitch * height) {
                slot = std::make_shared<MetalSurface>();
                slot->buffer = [gpu newBufferWithLength:pitch * height options:MTLResourceStorageModeShared];
                if (!slot->buffer) {
                    slot.reset();
                    return {};
                }
            }
            if (slot->texture.width != width || slot->texture.height != height) {
                auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                               width:width
                                                                              height:height
                                                                           mipmapped:NO];
                desc.usage = MTLTextureUsageShaderRead;
                desc.storageMode = MTLStorageModeShared;
                slot->texture = [slot->buffer newTextureWithDescriptor:desc offset:0 bytesPerRow:pitch];
                if (!slot->texture)
                    return {};
            }
            slot->ready = nil;
            return slot;
        }
        return {};
    }

    MetalSurfacePtr scan(const uint16_t* table, unsigned page, unsigned stride, unsigned field,
                         unsigned width, unsigned height, uint8_t* out) override {
        @autoreleasepool {
            // Both PAL fields share the same 448-line picture.
            if (!out && presentedScene && presentation::detail() == scale && page == 112 && stride == 8 &&
                width == 512 && height == 512)
                return presentedScene;
            MetalSurfacePtr surface;
            if (!out) {
                surface = acquire(width, height);
                if (!surface)
                    return {};
            }
            if (memory.contents != host)
                memcpy(memory.contents, host, sizeGS);
            auto cmd = [queue commandBuffer];
            cmd.label = @"Melvine scanout";
            auto enc = [cmd computeCommandEncoder];
            [enc setComputePipelineState:scanPipeline];
            [enc setBuffer:memory offset:0 atIndex:0];
            [enc setBuffer:(surface ? surface->buffer : scanout) offset:0 atIndex:1];
            [enc setBytes:table length:4096 atIndex:2];
            unsigned config[] = {page, stride, field, height};
            [enc setBytes:config length:sizeof(config) atIndex:3];
            [enc dispatchThreads:MTLSizeMake(width, height, 1) threadsPerThreadgroup:MTLSizeMake(32, 4, 1)];
            [enc endEncoding];
            [cmd commit];
            [cmd waitUntilCompleted];
            if (cmd.error)
                throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
            if (surface)
                return surface;
            for (unsigned y = 0; y < height; ++y)
                memcpy(out + y * 2560, static_cast<uint8_t*>(scanout.contents) + y * 2560, width * 4);
            return {};
        }
    }

    void submit(const TileGS* tiles, size_t count, const unsigned* indices, size_t indexCount,
                const SpanGS* rows, size_t rowCount, const DrawGS* draws, size_t drawCount,
                const uint8_t* data, size_t bytes, bool more) override {
        @autoreleasepool {
            if (memory.contents != host)
                memcpy(memory.contents, host, sizeGS);
            auto cmd = [queue commandBuffer];
            cmd.label = @"Melvine GS";
            auto enc = [cmd computeCommandEncoder];
            enc.label = @"Couleur, texture, profondeur GS";
            [enc setComputePipelineState:pipeline];
            [enc setBuffer:memory offset:0 atIndex:0];
            auto& batch = batches[nextBatch];
            batch.waitNative();
            batch.finish();
            auto& inputs = batch.inputs;
            auto bindInput = [&](unsigned i, const auto* src, size_t n) {
                size_t len = n * sizeof(*src);
                if (!inputs[i] || inputs[i].length < len)
                    inputs[i] = [gpu newBufferWithLength:std::max(size_t(4096), len * 5 / 4)
                                                 options:MTLResourceStorageModeShared];
                if (!inputs[i])
                    throw std::runtime_error("Allocation de commande Metal impossible");
                if (len)
                    memcpy(inputs[i].contents, src, len);
                [enc setBuffer:inputs[i] offset:0 atIndex:i + 1];
            };
            bindInput(0, tiles, count);
            bindInput(1, indices, indexCount);
            bindInput(2, rows, rowCount);
            bindInput(3, draws, drawCount);
            bindInput(4, data, bytes);
            unsigned resolution = presentation::detail();
            if (resolution != scale) {
                scale = resolution;
                presentedScene.reset();
                produced = false;
                if (scale > 1 && !samples) {
                    samples = [gpu newBufferWithLength:sizeGS * scale * scale
                                               options:MTLResourceStorageModePrivate];
                    if (!samples)
                        throw std::runtime_error("Metal sample allocation failed");
                }
            }
            bool scene = scale > 1 && draws[0].fb.base == 0 && draws[0].fb.stride == 8;
            if (scene)
                produced = true;
            bool blit = scale > 1 && produced && draws[0].fb.base == 112 && (draws[0].flags & 4096);
            if (draws[0].fb.base == 112)
                presentedScene.reset();
            [enc setBuffer:expected offset:0 atIndex:6];
            [enc setBuffer:expected offset:0 atIndex:7];
            unsigned factor = scale;
            [enc setBytes:&factor length:sizeof(factor) atIndex:8];
            [enc dispatchThreads:MTLSizeMake(count * tileWidthGS, 1, 1)
                threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
            [enc endEncoding];
            id<MTLCommandBuffer> presentationCommand = nil;
            if (blit) {
                unsigned width = 512 * scale, height = 448 * scale;
                presentedScene = acquire(width, height);
                if (presentedScene) {
                    // Snapshot before the game reuses this page for the next picture.
                    constexpr NSUInteger colorBytes = 240 * 8192;
                    constexpr NSUInteger tagBytes = (524288 + 512 * 448) * 4;
                    if (!presentedScene->snapshot) {
                        presentedScene->snapshot = [gpu newBufferWithLength:colorBytes + tagBytes
                                                                    options:MTLResourceStorageModePrivate];
                        if (!presentedScene->snapshot)
                            throw std::runtime_error("Mémoire de scène indisponible");
                    }
                    auto frozen = presentedScene->snapshot;
                    auto copy = [cmd blitCommandEncoder];
                    [copy copyFromBuffer:memory
                             sourceOffset:0
                                 toBuffer:frozen
                        destinationOffset:0
                                     size:colorBytes];
                    [copy copyFromBuffer:expected
                             sourceOffset:0
                                 toBuffer:frozen
                        destinationOffset:colorBytes
                                     size:tagBytes];
                    [copy endEncoding];
                    presentationCommand = [detailQueue commandBuffer];
                    presentationCommand.label = @"Melvine progressive";
                    auto resolve = [presentationCommand computeCommandEncoder];
                    [resolve setComputePipelineState:detailPipeline];
                    [resolve setBuffer:frozen offset:0 atIndex:0];
                    [resolve setBuffer:presentedScene->buffer offset:0 atIndex:1];
                    [resolve setBytes:data + draws[0].fb.table length:4096 atIndex:2];
                    static const unsigned lighting =
                        !std::getenv("MELVINE_TEST_HD") && !std::getenv("MELVINE_CLASSIC_LIGHT");
                    unsigned config[] = {112, 8, lighting, scale};
                    [resolve setBytes:config length:sizeof(config) atIndex:3];
                    [resolve setBuffer:samples offset:0 atIndex:4];
                    [resolve setBuffer:frozen offset:colorBytes atIndex:5];
                    [resolve dispatchThreads:MTLSizeMake(width, height, 1)
                        threadsPerThreadgroup:MTLSizeMake(32, 4, 1)];
                    [resolve endEncoding];
                    static bool announced = false;
                    if (!announced) {
                        fprintf(stderr, "[Metal] scene %ux%u, %u samples per pixel\n", width, height,
                                scale * scale);
                        announced = true;
                    }
                }
                produced = false;
            }
            [cmd commit];
            if (scene) {
                auto high = [detailQueue commandBuffer];
                high.label = @"Melvine HD";
                auto shade = [high computeCommandEncoder];
                [shade setComputePipelineState:subpixelPipeline];
                for (unsigned i = 0; i < 5; ++i)
                    [shade setBuffer:inputs[i] offset:0 atIndex:i + 1];
                for (unsigned i : {0u, 6u, 7u})
                    [shade setBuffer:samples offset:0 atIndex:i];
                [shade setBytes:&factor length:sizeof(factor) atIndex:8];
                [shade dispatchThreads:MTLSizeMake(count * tileWidthGS * scale * scale, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(128, 1, 1)];
                [shade endEncoding];
                [high commit];
                batch.pending = high;
                nextBatch = (nextBatch + 1) % batchCount;
            }
            batch.native = cmd;
            // Only page-aligned shared VRAM can stay on the GPU between chunks.
            if (more && scene && memory.contents == host)
                return;
            synchronize();
            if (presentationCommand) {
                // AppKit can prepare the next pass while the GPU resolves this surface.
                if (!presentedScene->resolved)
                    presentedScene->resolved = [gpu newSharedEvent];
                if (auto event = presentedScene->resolved) {
                    const uint64_t value = ++presentedScene->generation;
                    [presentationCommand encodeSignalEvent:event value:value];
                    [presentationCommand addCompletedHandler:^(id<MTLCommandBuffer> finished) {
                        if (finished.error) {
                            fprintf(stderr, "[Metal] %s\n", finished.error.localizedDescription.UTF8String);
                            if (event.signaledValue < value)
                                event.signaledValue = value;
                        }
                    }];
                }
                [presentationCommand commit];
                presentedScene->ready = presentationCommand;
            }
            if (memory.contents != host)
                memcpy(host, memory.contents, sizeGS);
        }
    }
};
} // namespace
std::unique_ptr<MetalDevice> makeMetalDevice() { return std::make_unique<AppleGPU>(); }

bool compareMetalSurface(const MetalSurfacePtr& surface, const uint8_t* pixels, unsigned width,
                         unsigned height) {
    if (!surface || !pixels || width != surface->texture.width || height != surface->texture.height)
        return false;
    [surface->ready waitUntilCompleted];
    if (surface->ready.error)
        return false;
    // Read through the texture view so the test catches stride errors.
    auto result = std::make_unique<uint8_t[]>(width * height * 4);
    [surface->texture getBytes:result.get()
                   bytesPerRow:width * 4
                    fromRegion:MTLRegionMake2D(0, 0, width, height)
                   mipmapLevel:0];
    for (unsigned y = 0; y < height; ++y)
        if (memcmp(result.get() + y * width * 4, pixels + y * std::max(640u, width) * 4, width * 4))
            return false;
    return true;
}
