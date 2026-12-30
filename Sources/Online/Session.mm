#import <Foundation/Foundation.h>
#include "Session.h"
#include "Online.h"
#include "Duel.h"
#include "../Runtime/Presentation.h"
#include "../Runtime/AppleAudio.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <atomic>
#include <memory>
#include <stdexcept>

namespace session {
namespace {
constexpr uint64_t busy = UINT64_MAX, neutral = 0x80808080ffff7300ull;
constexpr size_t capacity = 1536 * 1344 * 4; // Maximum 3x Metal scene, aligned to 16 KiB.
static_assert(std::atomic<uint64_t>::is_always_lock_free);
static_assert(std::atomic<unsigned>::is_always_lock_free);
struct Slot {
    std::atomic<uint64_t> tick{0};
    unsigned width, height, stride;
    bool wide;
    alignas(16384) uint8_t bytes[capacity];
};
struct Bridge {
    std::atomic<uint64_t> buttons{neutral};
    std::atomic<unsigned> stop{0}, progress{0}, hasCode{0}, hasOpponent{0}, failed{0};
    char invitation[64]{}, opponent[32]{}, error[192]{};
    Slot frames[3];
};
using Mapping = std::shared_ptr<Bridge>;
Mapping mapFile(int fd) {
    auto p = mmap(nullptr, sizeof(Bridge), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED)
        return {};
    return Mapping(static_cast<Bridge*>(p), [](Bridge* b) { munmap(b, sizeof(Bridge)); });
}
Mapping channel;
NSTask* task;
pid_t owner = 0;
std::atomic<bool> inMatch = false;
uint64_t displayed = 0;
id<MTLBuffer> buffers[3];
id<MTLCommandQueue> queue;
MetalSurfacePtr previous;

id<MTLBuffer> buffer(id<MTLDevice> gpu, unsigned i) {
    if (!buffers[i]) {
        auto pin = channel;
        buffers[i] = [gpu newBufferWithBytesNoCopy:pin->frames[i].bytes
                                            length:capacity
                                           options:MTLResourceStorageModeShared
                                       deallocator:^(void*, NSUInteger) {
                                           (void)pin;
                                       }];
    }
    return buffers[i];
}
void announce(std::atomic<unsigned>& ready, char* out, size_t n, const std::string& s) {
    if (s.empty() || ready.load())
        return;
    snprintf(out, n, "%s", s.c_str());
    ready.store(1, std::memory_order_release);
}
} // namespace

bool worker() { return owner != 0; }
void attach() {
    if (!getenv("MELVINE_DUEL_CORE"))
        return;
    struct stat s{};
    if (fstat(STDIN_FILENO, &s) || s.st_size != sizeof(Bridge) || !(channel = mapFile(STDIN_FILENO)))
        throw std::runtime_error("Canal du duel indisponible");
    owner = getppid();
    presentation::cameraScale.store(.837f);
}
bool launch(const char* mode, const std::string& name, const std::string& code) {
    if (task || worker())
        return false;
    char path[32];
    snprintf(path, sizeof path, "/mv-%08x%08x", arc4random(), arc4random());
    int fd = shm_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return false;
    shm_unlink(path);
    if (ftruncate(fd, sizeof(Bridge)) || !(channel = mapFile(fd))) {
        close(fd);
        return false;
    }
    new (channel.get()) Bridge;
    displayed = 0;
    auto input = [[NSFileHandle alloc] initWithFileDescriptor:fd closeOnDealloc:YES];
    NSMutableDictionary* env = [NSProcessInfo.processInfo.environment mutableCopy];
    env[@"MELVINE_MODE"] = @(mode);
    env[@"MELVINE_NAME"] = @(name.c_str());
    env[@"MELVINE_INVITE"] = @(code.c_str());
    env[@"MELVINE_DUEL_CORE"] = @"1";
    for (NSString* key in @[ @"MELVINE_FINAL_FRAMES", @"MELVINE_TIMING_FROM", @"MELVINE_TEST_MENU" ])
        [env removeObjectForKey:key];
    task = [NSTask new];
    task.executableURL = NSBundle.mainBundle.executableURL;
    task.standardInput = input;
    task.environment = env;
    task.qualityOfService = NSQualityOfServiceUserInteractive;
    NSError* error = nil;
    bool ok = [task launchAndReturnError:&error];
    [input closeFile];
    if (!ok) {
        channel.reset();
        task = nil;
    }
    return ok;
}
bool running() { return task != nil; }
bool playing() { return inMatch.load(std::memory_order_acquire); }
void play(bool active) {
    if (inMatch.exchange(active) == active)
        return;
    AppleAudio::pause(active);
    if (active)
        AppleAudio::stopSamples();
    else
        inMatch.notify_all();
}
void waitWhilePlaying() {
    if (playing())
        inMatch.wait(true);
}
void stop() {
    play(false);
    if (!task)
        return;
    channel->stop = 1;
    auto old = task;
    // Give the core time to close its sockets without blocking AppKit.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if (old.running)
            [old terminate];
    });
    task = nil;
    for (auto& b : buffers)
        b = nil;
    channel.reset();
}
Status poll(uint64_t buttons) {
    Status s;
    if (!task)
        return s;
    auto& b = *channel;
    b.buttons.store(buttons, std::memory_order_relaxed);
    s.progress = b.progress.load();
    if (b.hasCode.load())
        s.invitation = b.invitation;
    if (b.hasOpponent.load())
        s.opponent = b.opponent;
    if (b.failed.load())
        s.error = b.error;
    else if (!task.running)
        s.error = "Le duel est terminé.";
    return s;
}
uint64_t pad() { return channel->buttons.load(std::memory_order_relaxed); }
bool pump() {
    auto& b = *channel;
    if (b.stop || owner == 1 || getppid() != owner)
        return false;
    if (online::failed()) {
        announce(b.failed, b.error, sizeof b.error, online::status());
        return false;
    }
    if (!b.hasCode)
        announce(b.hasCode, b.invitation, sizeof b.invitation, online::invitation());
    auto n = online::progress();
    if (n && !b.hasOpponent)
        announce(b.hasOpponent, b.opponent, sizeof b.opponent, online::status());
    b.progress = n;
    return true;
}

// A busy slot can still be on the other GPU queue. Drop an old frame instead.
void publish(MetalSurfacePtr surface, const void* rgba, unsigned w, unsigned h, unsigned pitch,
             uint64_t tick) {
    if (tick < duel::entry || !w || !h || w > 1536 || h > 1344)
        return;
    if (surface && w > 640 && previous == surface)
        return;
    previous = w > 640 ? surface : nullptr;
    unsigned stride = (w * 4 + 255) & ~255u;
    unsigned index = 0;
    uint64_t oldest = busy;
    for (unsigned i = 0; i < 3; i++) {
        auto t = channel->frames[i].tick.load();
        if (t < oldest) {
            oldest = t;
            index = i;
        }
    }
    auto& slot = channel->frames[index];
    if (oldest == busy || !slot.tick.compare_exchange_strong(oldest, busy))
        return;
    slot.width = w;
    slot.height = h;
    slot.stride = stride;
    slot.wide = presentation::inScene.load();
    if (surface) {
        [surface->ready waitUntilCompleted];
        auto gpu = surface->texture.device;
        auto dest = buffer(gpu, index);
        if (dest) {
            if (!queue)
                queue = [gpu newCommandQueue];
            auto cmd = [queue commandBuffer];
            auto copy = [cmd blitCommandEncoder];
            [copy copyFromTexture:surface->texture
                             sourceSlice:0
                             sourceLevel:0
                            sourceOrigin:MTLOriginMake(0, 0, 0)
                              sourceSize:MTLSizeMake(w, h, 1)
                                toBuffer:dest
                       destinationOffset:0
                  destinationBytesPerRow:stride
                destinationBytesPerImage:stride * h];
            [copy endEncoding];
            [cmd commit];
            [cmd waitUntilCompleted];
            if (cmd && !cmd.error) {
                slot.tick = tick;
                return;
            }
        }
        [surface->texture getBytes:slot.bytes
                       bytesPerRow:stride
                        fromRegion:MTLRegionMake2D(0, 0, w, h)
                       mipmapLevel:0];
    } else {
        for (unsigned y = 0; y < h; y++)
            memcpy(slot.bytes + y * stride, (const char*)rgba + y * pitch, w * 4);
    }
    slot.tick = tick;
}
MetalSurfacePtr next(id<MTLDevice> gpu, uint64_t& tick, bool& wide) {
    if (!task)
        return {};
    unsigned index = 0;
    tick = displayed;
    for (unsigned i = 0; i < 3; i++) {
        auto t = channel->frames[i].tick.load();
        if (t != busy && t > tick) {
            tick = t;
            index = i;
        }
    }
    auto& slot = channel->frames[index];
    if (tick == displayed || !slot.tick.compare_exchange_strong(tick, busy))
        return {};
    auto result = MetalSurfacePtr(new MetalSurface, [pin = channel, index](MetalSurface* s) {
        delete s;
        pin->frames[index].tick = 0;
    });
    result->buffer = buffer(gpu, index);
    auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                width:slot.width
                                                               height:slot.height
                                                            mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    d.usage = MTLTextureUsageShaderRead;
    if (result->buffer)
        result->texture = [result->buffer newTextureWithDescriptor:d offset:0 bytesPerRow:slot.stride];
    if (!result->texture) {
        result->texture = [gpu newTextureWithDescriptor:d];
        [result->texture replaceRegion:MTLRegionMake2D(0, 0, slot.width, slot.height)
                           mipmapLevel:0
                             withBytes:slot.bytes
                           bytesPerRow:slot.stride];
    }
    if (!result->texture)
        return {};
    displayed = tick;
    wide = slot.wide;
    return result;
}
} // namespace session
