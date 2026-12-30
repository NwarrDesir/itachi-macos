#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <GameController/GameController.h>
#include "PalPresentationClock.h"
#include "MetalSurface.h"
#include "Presentation.h"
#include "../Online/Online.h"
#include "../Online/Session.h"
#include <unistd.h>
#include <vector>
#include <algorithm>
#include <atomic>
#include <array>
#include <stdexcept>
#include <cstring>

@interface MelvineView : NSView <NSWindowDelegate> {
  @public
    bool keys[128];
    bool closing;
}
@end

@implementation MelvineView
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (void)keyDown:(NSEvent*)e {
    if (online::key(e))
        return;
    if ((online::enabled() || session::playing()) && e.keyCode == 101)
        return;
    if (e.keyCode == 101) { // F9 toggles the original 4:3 presentation
        if (!e.isARepeat)
            presentation::original.store(!presentation::original.load());
        return;
    }
    if (e.keyCode < 128)
        keys[e.keyCode] = true;
}
- (void)keyUp:(NSEvent*)e {
    if (e.keyCode < 128)
        keys[e.keyCode] = false;
}
- (void)flagsChanged:(NSEvent*)e {
    // Separate key codes, one trigger per Shift key.
    keys[56] = (e.modifierFlags & 2) != 0;
    keys[60] = (e.modifierFlags & 4) != 0;
}
- (void)windowDidResignKey:(NSNotification*)n {
    memset(keys, 0, sizeof keys);
}
- (void)windowWillClose:(NSNotification*)n {
    closing = true;
}
- (void)updateLayerSize {
    CAMetalLayer* metal = (CAMetalLayer*)self.layer;
    metal.contentsScale = self.window.backingScaleFactor ?: 1;
    auto size = [self convertRectToBacking:self.bounds].size;
    metal.drawableSize = size;
    if (online::enabled())
        presentation::cameraScale.store(0.837f);
    else if (size.width > 0 && size.height > 0)
        presentation::cameraScale.store(std::clamp(float(4 * size.height / (3 * size.width)), 0.5f, 1.f));
}
- (void)windowDidResize:(NSNotification*)n {
    [self updateLayerSize];
}
- (void)windowDidChangeBackingProperties:(NSNotification*)n {
    [self updateLayerSize];
}
@end

namespace {
NSWindow* window;
MelvineView* view;
CAMetalLayer* layer;
id<MTLCommandQueue> displayQueue;
id<MTLRenderPipelineState> displayPipeline;
id<MTLComputePipelineState> lightingPipeline;
id<MTLTexture> lighting;
const bool worldLighting = !std::getenv("MELVINE_CLASSIC_LIGHT");
id<MTLTexture> images[3];
dispatch_semaphore_t available[3];
unsigned slot;
// Hold the surface until the next field. The pool can otherwise reuse the same address.
MetalSurfacePtr lastProgressive;
CGSize lastSize{};
const char* captureTicks = std::getenv("MELVINE_FINAL_FRAMES");
bool captureTick(uint64_t tick) {
    if (!captureTicks)
        return false;
    const char* p = captureTicks;
    while (*p) {
        char* end = nullptr;
        auto at = std::strtoull(p, &end, 10);
        if (end == p)
            return false;
        if (tick == at || tick == at + 1)
            return true;
        p = (*end == ',') ? end + 1 : end;
    }
    return false;
}
const unsigned measureFrom = std::getenv("MELVINE_TIMING_FROM")
                                 ? unsigned(std::strtoul(std::getenv("MELVINE_TIMING_FROM"), nullptr, 10))
                                 : 0;
std::array<std::atomic<int64_t>, 1501> displayed{};
unsigned directFields = 0, uploadedFields = 0, hiddenFields = 0, pairedFields = 0;
uint64_t pads[2];
std::atomic<uint64_t> playerPad{0x80808080ffff7300ull};

void samplePads() {
    NSArray<GCController*>* controllers = GCController.controllers;
    for (unsigned port = 0; port < 2; ++port) {
        uint16_t buttons = 0;
        uint8_t bytes[8] = {1, 0x73, 255, 255, 128, 128, 128, 128};
        GCExtendedGamepad* g = port < controllers.count ? controllers[port].extendedGamepad : nil;
        auto button = [&](unsigned bit, bool down) {
            if (down)
                buttons |= 1u << bit;
        };
        if (g && window.isKeyWindow) {
            button(0, g.buttonOptions.pressed);
            button(1, g.leftThumbstickButton.pressed);
            button(2, g.rightThumbstickButton.pressed);
            button(3, g.buttonMenu.pressed);
            button(4, g.dpad.up.pressed);
            button(5, g.dpad.right.pressed);
            button(6, g.dpad.down.pressed);
            button(7, g.dpad.left.pressed);
            button(8, g.leftTrigger.pressed);
            button(9, g.rightTrigger.pressed);
            button(10, g.leftShoulder.pressed);
            button(11, g.rightShoulder.pressed);
            button(12, g.buttonY.pressed);
            button(13, g.buttonB.pressed);
            button(14, g.buttonA.pressed);
            button(15, g.buttonX.pressed);
            auto axis = [](float x) { return uint8_t(128 + 127 * std::clamp(x, -1.f, 1.f)); };
            bytes[4] = axis(g.rightThumbstick.xAxis.value);
            bytes[5] = axis(-g.rightThumbstick.yAxis.value);
            bytes[6] = axis(g.leftThumbstick.xAxis.value);
            bytes[7] = axis(-g.leftThumbstick.yAxis.value);
        } else if (!port && window.isKeyWindow) {
            const bool* k = view->keys;
            button(0, k[48]);
            button(3, k[36] || k[76]);
            button(4, k[126] || k[13]);
            button(5, k[124] || k[2]);
            button(6, k[125] || k[1]);
            button(7, k[123] || k[0]);
            button(8, k[56]);
            button(9, k[60]);
            button(10, k[12]);
            button(11, k[14]);
            button(12, k[9] || k[83]);
            button(13, k[8] || k[53]);
            button(14, k[7] || k[49]);
            button(15, k[6] || k[82]);
        }
        bytes[2] = uint8_t(~buttons);
        bytes[3] = uint8_t(~buttons >> 8);
        memcpy(&pads[port], bytes, 8);
        if (!port)
            playerPad.store(pads[0], std::memory_order_relaxed);
    }
}
} // namespace
uint64_t readLocalPad() {
    return session::worker() ? session::pad() : playerPad.load(std::memory_order_relaxed);
}
uint64_t applePad(int port) { return online::visible() ? 0x80808080ffff7300ull : pads[port]; }

void openAppleHost() {
    if (session::worker())
        return;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSMenu* bar = [NSMenu new];
        NSMenuItem* appItem = [bar addItemWithTitle:@"Melvine" action:nil keyEquivalent:@""];
        NSMenu* menu = [[NSMenu alloc] initWithTitle:@"Melvine"];
        [menu addItemWithTitle:@"Masquer Melvine" action:@selector(hide:) keyEquivalent:@"h"];
        [menu addItemWithTitle:@"Quitter Melvine" action:@selector(performClose:) keyEquivalent:@"q"];
        appItem.submenu = menu;
        NSApp.mainMenu = bar;
        [NSApp finishLaunching];
        auto device = MTLCreateSystemDefaultDevice();
        displayQueue = [device newCommandQueue];
        if (!displayQueue)
            throw std::runtime_error("Metal indisponible");
        NSError* err = nil;
        NSString* file = [NSBundle.mainBundle pathForResource:@"Display" ofType:@"metal"];
        NSString* code = [NSString stringWithContentsOfFile:file encoding:NSUTF8StringEncoding error:&err];
        if (!code)
            throw std::runtime_error(err.localizedDescription.UTF8String);
        auto lib = [device newLibraryWithSource:code options:nil error:&err];
        if (!lib)
            throw std::runtime_error(err.localizedDescription.UTF8String);
        auto desc = [MTLRenderPipelineDescriptor new];
        desc.vertexFunction = [lib newFunctionWithName:@"displayVertex"];
        desc.fragmentFunction = [lib newFunctionWithName:@"displayPixel"];
        desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        displayPipeline = [device newRenderPipelineStateWithDescriptor:desc error:&err];
        if (!displayPipeline)
            throw std::runtime_error(err.localizedDescription.UTF8String);
        lightingPipeline = [device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"lightWorld"]
                                                                 error:&err];
        if (!lightingPipeline)
            throw std::runtime_error(err.localizedDescription.UTF8String);
        auto map = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
                                                                      width:512
                                                                     height:448
                                                                  mipmapped:NO];
        map.storageMode = MTLStorageModePrivate;
        map.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        lighting = [device newTextureWithDescriptor:map];
        if (!lighting)
            throw std::runtime_error("Mémoire d’éclairage indisponible");
        for (auto& sem : available)
            sem = dispatch_semaphore_create(1);
        auto visible = NSScreen.mainScreen.visibleFrame.size;
        double width = std::min(1280.0, visible.width * 0.9);
        NSRect bounds = NSMakeRect(0, 0, width, width * visible.height / visible.width);
        presentation::original.store(std::getenv("MELVINE_ORIGINAL") != nullptr);
        window =
            [[NSWindow alloc] initWithContentRect:bounds
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                  NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
        window.title = @"Melvine";
        NSMenuItem* viewItem = [bar addItemWithTitle:@"Affichage" action:nil keyEquivalent:@""];
        NSMenu* viewMenu = [[NSMenu alloc] initWithTitle:@"Affichage"];
        auto fullscreen = [viewMenu addItemWithTitle:@"Plein écran"
                                              action:@selector(toggleFullScreen:)
                                       keyEquivalent:@"f"];
        fullscreen.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
        viewItem.submenu = viewMenu;
        window.releasedWhenClosed = NO;
        window.contentMinSize = NSMakeSize(384, 288);
        window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
        view = [[MelvineView alloc] initWithFrame:bounds];
        layer = [CAMetalLayer layer];
        layer.device = device;
        layer.colorspace = NSColorSpace.sRGBColorSpace.CGColorSpace;
        if (captureTicks)
            layer.framebufferOnly = NO;
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        layer.displaySyncEnabled = YES;
        layer.maximumDrawableCount = 3;
        layer.allowsNextDrawableTimeout = YES;
        view.layer = layer;
        view.wantsLayer = YES;
        view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        window.contentView = view;
        window.delegate = view;
        [window center];
        [window makeKeyAndOrderFront:nil];
        [window makeFirstResponder:view];
        [view updateLayerSize];
        online::mount();
        [NSApp activate];
        if (!std::getenv("MELVINE_WINDOWED"))
            [window toggleFullScreen:nil];
        samplePads();
        fprintf(stderr, "[AppKit] CAMetalLayer on %s\n", device.name.UTF8String);
    }
}

static void displayAppleFrame(const void*, unsigned, unsigned, unsigned, uint64_t, MetalSurfacePtr,
                              bool = false);
bool pumpAppleHost() {
    if (session::worker()) {
        @autoreleasepool {
            if (session::pump())
                return true;
            online::cancel();
            return false;
        }
    }
    do {
        @autoreleasepool {
            while (NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                   untilDate:nil
                                                      inMode:NSDefaultRunLoopMode
                                                     dequeue:YES])
                [NSApp sendEvent:e];
            [NSApp updateWindows];
            samplePads();
            if (view->closing || !online::update()) {
                session::stop();
                online::cancel();
                return false;
            }
            if (session::playing()) {
                uint64_t field = 0;
                bool wide = false;
                auto frame = session::next(layer.device, field, wide);
                if (frame) {
                    unsigned w = frame->texture.width, h = frame->texture.height;
                    displayAppleFrame(nullptr, w, h, 0, field, frame, wide);
                } else
                    usleep(2000);
            }
        }
    } while (session::playing());
    return true;
}

static void displayAppleFrame(const void* rgba, unsigned width, unsigned height, unsigned pitch,
                              uint64_t tick, MetalSurfacePtr surface, bool duelWide) {
    @autoreleasepool {
        if (session::worker()) {
            session::publish(std::move(surface), rgba, width, height, pitch, tick);
            return;
        }
        if (!width || !height || window.miniaturized || view->closing)
            return;
        bool progressive = surface && width > 640 && presentation::enhanced();
        const auto size = layer.drawableSize;
        if (progressive && surface == lastProgressive && CGSizeEqualToSize(lastSize, size) &&
            !captureTick(tick)) {
            if (measureFrom && tick >= measureFrom && tick <= measureFrom + 1500)
                ++pairedFields;
            return;
        }
        id<CAMetalDrawable> drawable = layer.nextDrawable;
        if (!drawable)
            return;
        lastProgressive = progressive ? surface : nullptr;
        lastSize = size;
        dispatch_semaphore_t sem = nil;
        id<MTLTexture> image = nil;
        if (surface) {
            if (surface->ready && !surface->resolved) {
                [surface->ready waitUntilCompleted];
                if (surface->ready.error)
                    throw std::runtime_error(surface->ready.error.localizedDescription.UTF8String);
            }
            image = surface->texture;
        } else {
            unsigned index = slot++ % 3;
            sem = available[index];
            dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
            image = images[index];
            if (image.width != width || image.height != height) {
                auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                            width:width
                                                                           height:height
                                                                        mipmapped:NO];
                d.storageMode = MTLStorageModeShared;
                d.usage = MTLTextureUsageShaderRead;
                images[index] = image = [layer.device newTextureWithDescriptor:d];
            }
            [image replaceRegion:MTLRegionMake2D(0, 0, width, height)
                     mipmapLevel:0
                       withBytes:rgba
                     bytesPerRow:pitch];
        }
        auto cmd = [displayQueue commandBuffer];
        cmd.label = @"Melvine PAL";
        if (surface && surface->ready && surface->resolved)
            [cmd encodeWaitForEvent:surface->resolved value:surface->generation];
        bool wide = session::playing() ? duelWide : presentation::inScene.load(std::memory_order_relaxed);
        bool lit = progressive && wide && worldLighting;
        if (lit) {
            auto light = [cmd computeCommandEncoder];
            light.label = @"Relief, lumière indirecte et diffusion";
            [light setComputePipelineState:lightingPipeline];
            [light setTexture:image atIndex:0];
            [light setTexture:lighting atIndex:1];
            [light dispatchThreads:MTLSizeMake(512, 448, 1) threadsPerThreadgroup:MTLSizeMake(16, 8, 1)];
            [light endEncoding];
        }
        auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = drawable.texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
        auto enc = [cmd renderCommandEncoderWithDescriptor:pass];
        double w = drawable.texture.width, h = drawable.texture.height;
        bool improved = presentation::enhanced();
        double scale = std::min(w / 4, h / 3);
        if (!improved)
            [enc setViewport:MTLViewport{(w - 4 * scale) * .5, (h - 3 * scale) * .5, 4 * scale, 3 * scale, 0,
                                         1}];
        float adjustment = wide ? 0.f : std::clamp(float((0.75 * w / h - 1) * 0.27), -0.08f, 0.12f);
        float mode[] = {improved ? 1.f : 0.f, adjustment, lit ? 1.f : 0.f, wide ? 0.f : 1.f};
        [enc setFragmentBytes:mode length:sizeof(mode) atIndex:0];
        [enc setRenderPipelineState:displayPipeline];
        [enc setFragmentTexture:image atIndex:0];
        [enc setFragmentTexture:lighting atIndex:1];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [enc endEncoding];
        id<MTLBuffer> readback = nil;
        NSUInteger pitchBytes = NSUInteger(w) * 4;
        if (captureTick(tick)) {
            readback = [layer.device newBufferWithLength:pitchBytes * NSUInteger(h)
                                                 options:MTLResourceStorageModeShared];
            auto blit = [cmd blitCommandEncoder];
            [blit copyFromTexture:drawable.texture
                             sourceSlice:0
                             sourceLevel:0
                            sourceOrigin:MTLOriginMake(0, 0, 0)
                              sourceSize:MTLSizeMake(w, h, 1)
                                toBuffer:readback
                       destinationOffset:0
                  destinationBytesPerRow:pitchBytes
                destinationBytesPerImage:pitchBytes * NSUInteger(h)];
            [blit endEncoding];
        }
        static PalPresentationClock clock;
        if (measureFrom && tick >= measureFrom && tick <= measureFrom + 1500) {
            unsigned sample = unsigned(tick - measureFrom);
            if (!(window.occlusionState & NSWindowOcclusionStateVisible))
                ++hiddenFields;
            if (surface)
                ++directFields;
            else
                ++uploadedFields;
            [drawable addPresentedHandler:^(id<MTLDrawable> image) {
                displayed[sample].store(int64_t(image.presentedTime * 1e9), std::memory_order_relaxed);
            }];
        }
        [cmd presentDrawable:drawable atTime:clock.schedule(tick, CACurrentMediaTime())];
        [cmd addCompletedHandler:^(id<MTLCommandBuffer> finished) {
            if (finished.error)
                fprintf(stderr, "[Display] %s\n", finished.error.localizedDescription.UTF8String);
            // The GPU still reads this slot after commit returns.
            if (!surface)
                dispatch_semaphore_signal(sem);
        }];
        [cmd commit];
        if (readback) {
            [cmd waitUntilCompleted];
            char path[80];
            std::snprintf(path, sizeof(path), "final-%llu.ppm", tick);
            if (auto* file = std::fopen(path, "wb")) {
                std::fprintf(file, "P6\n%u %u\n255\n", unsigned(w), unsigned(h));
                auto src = static_cast<uint8_t*>(readback.contents);
                std::vector<uint8_t> rgb(size_t(w) * 3);
                for (unsigned y = 0; y < unsigned(h); ++y) {
                    for (unsigned x = 0; x < unsigned(w); ++x)
                        for (unsigned c = 0; c < 3; ++c)
                            rgb[3 * x + c] = src[4 * x + 2 - c];
                    std::fwrite(rgb.data(), 1, rgb.size(), file);
                    src += pitchBytes;
                }
                std::fclose(file);
                std::fprintf(stderr, "[Display] %s input %ux%u output %.0fx%.0f wide=%d scale=%.3f\n", path,
                             width, height, w, h, wide, presentation::scale());
            }
        }
    }
}
void presentAppleFrame(const void* rgba, unsigned width, unsigned height, unsigned pitch, uint64_t tick) {
    displayAppleFrame(rgba, width, height, pitch, tick, {});
}
void presentAppleSurface(MetalSurfacePtr surface, uint64_t tick, uint32_t& width, uint32_t& height) {
    width = surface->texture.width;
    height = surface->texture.height;
    displayAppleFrame(nullptr, width, height, 0, tick, std::move(surface));
}
void closeAppleHost() {
    @autoreleasepool {
        if (measureFrom) {
            std::fprintf(stderr, "[Display] measured submissions, direct=%u uploaded=%u hidden=%u paired=%u\n",
                         directFields, uploadedFields, hiddenFields, pairedFields);
            if (auto* file = std::fopen("presented.ns", "wb")) {
                for (auto& value : displayed) {
                    int64_t n = value.load(std::memory_order_relaxed);
                    std::fwrite(&n, sizeof(n), 1, file);
                }
                std::fclose(file);
            }
        }
        lastProgressive.reset();
        [window close];
        window = nil;
    }
}
