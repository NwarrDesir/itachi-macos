#import <AVFoundation/AVFoundation.h>
#include "AppleAudio.h"
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdio>

namespace AppleAudio {
namespace {
constexpr unsigned capacity = 16384;
struct Stereo {
    float l, r;
};
struct Stream {
    Stereo samples[capacity]{};
    alignas(64) std::atomic<uint64_t> in{0};
    alignas(64) std::atomic<uint64_t> out{0}, discard{0};
    std::atomic<bool> paused{true};
    std::atomic<float> speed{1};
    double fraction = 0;
    uint64_t rendered = 0, underflows = 0;

    // One writer on the IOP thread. Only the Core Audio callback advances out.
    OSStatus render(AudioBufferList* buffers, unsigned frames) {
        if (buffers->mNumberBuffers != 2)
            return kAudio_ParamError;
        auto left = static_cast<float*>(buffers->mBuffers[0].mData);
        auto right = static_cast<float*>(buffers->mBuffers[1].mData);
        uint64_t pos = out.load(std::memory_order_relaxed);
        auto cut = discard.load(std::memory_order_acquire);
        if (cut > pos) {
            pos = cut;
            fraction = 0;
        }
        auto end = in.load(std::memory_order_acquire);
        auto ratio = speed.load(std::memory_order_relaxed);
        unsigned i = 0;
        if (!paused.load(std::memory_order_acquire)) {
            while (i < frames && pos + 1 < end) {
                Stereo a = samples[pos % capacity], b = samples[(pos + 1) % capacity];
                left[i] = a.l + float(fraction) * (b.l - a.l);
                right[i] = a.r + float(fraction) * (b.r - a.r);
                fraction += ratio;
                unsigned consumed = unsigned(fraction);
                fraction -= consumed;
                pos += consumed;
                ++i;
            }
            rendered += i;
            if (i != frames) {
                ++underflows;
                pos = end;
                fraction = 0;
            }
        }
        std::fill(left + i, left + frames, 0.f);
        std::fill(right + i, right + frames, 0.f);
        out.store(pos, std::memory_order_release);
        return noErr;
    }
} stream;
AVAudioEngine* engine;
AVAudioSourceNode* source;
AVAudioFormat* format;
struct Voice {
    AVAudioPlayerNode* node;
    uint32_t key;
    uint64_t age;
    std::atomic<uint64_t> completed{0};
};
Voice voices[4];
uint64_t serial = 0;
} // namespace

bool ready() { return engine != nil; }
bool open() {
    @autoreleasepool {
        if (engine)
            return true;
        engine = [AVAudioEngine new];
        format = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:48000 channels:2];
        source = [[AVAudioSourceNode alloc]
            initWithFormat:format
               renderBlock:^OSStatus(BOOL*, const AudioTimeStamp*, AVAudioFrameCount n,
                                     AudioBufferList* buffers) {
                   return stream.render(buffers, n);
               }];
        NSError* error = nil;
        auto connect = [&](AVAudioNode* node) {
            [engine attachNode:node];
            if ([engine connect:node to:engine.mainMixerNode format:format error:&error])
                return true;
            fprintf(stderr, "[Core Audio] %s\n", error.localizedDescription.UTF8String);
            close();
            return false;
        };
        if (!connect(source))
            return false;
        for (auto& voice : voices) {
            voice.node = [AVAudioPlayerNode new];
            if (!connect(voice.node))
                return false;
        }
        [engine prepare];
        if (![engine startAndReturnError:&error]) {
            fprintf(stderr, "[Core Audio] %s\n", error.localizedDescription.UTF8String);
            close();
            return false;
        }
        fprintf(stderr, "[Core Audio] AVAudioEngine stereo 48000 Hz, device %.0f Hz\n",
                [engine.outputNode outputFormatForBus:0].sampleRate);
        return true;
    }
}
void close() {
    if (!engine)
        return;
    [engine stop];
    stopSamples();
    for (auto& voice : voices)
        voice.node = nil;
    source = nil;
    format = nil;
    engine = nil;
    fprintf(stderr, "[Core Audio] SPU2 frames=%llu partial buffers=%llu\n", stream.rendered,
            stream.underflows);
    stream.paused = true;
    stream.in = 0;
    stream.out = 0;
    stream.discard = 0;
    stream.fraction = 0;
    stream.rendered = stream.underflows = 0;
    stream.speed = 1;
}
void pause(bool p) { stream.paused.store(p, std::memory_order_release); }
void clear() { stream.discard.store(stream.in.load(std::memory_order_acquire), std::memory_order_release); }
void rate(float ratio) { stream.speed.store(std::clamp(ratio, 0.99f, 1.01f), std::memory_order_relaxed); }
int queuedBytes() {
    auto start = stream.out.load(std::memory_order_acquire);
    auto end = stream.in.load(std::memory_order_acquire);
    return int((end - start) * sizeof(Stereo));
}
void submit(const float* stereo, unsigned frames) {
    auto end = stream.in.load(std::memory_order_relaxed);
    if (end - stream.out.load(std::memory_order_acquire) + frames > capacity)
        return;
    for (unsigned i = 0; i < frames; i++)
        stream.samples[(end + i) % capacity] = {stereo[2 * i], stereo[2 * i + 1]};
    stream.in.store(end + frames, std::memory_order_release);
}
void stopSamples() {
    for (auto& voice : voices) {
        [voice.node stop];
        voice.age = 0;
    }
}
void playSample(uint32_t key, const int16_t* mono, size_t count, unsigned hz, float pitch, float gain,
                bool exclusive) {
    if (!engine || !count || !hz || !(pitch > 0))
        return;
    @autoreleasepool {
        Voice* slot = &voices[0];
        for (auto& voice : voices) {
            if (voice.completed.load() == voice.age)
                voice.age = 0;
            if (voice.age && voice.key == key)
                return;
            if (voice.age < slot->age)
                slot = &voice;
        }
        if (exclusive)
            stopSamples();
        double step = double(hz) * pitch / 48000.;
        double length = std::ceil(count / step);
        if (!(length >= 1 && length <= UINT32_MAX))
            return;
        auto n = AVAudioFrameCount(length);
        auto pcm = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:n];
        if (!pcm)
            return;
        pcm.frameLength = n;
        auto channels = pcm.floatChannelData;
        for (unsigned i = 0; i < n; ++i) {
            double at = i * step;
            auto a = std::min(size_t(at), count - 1), b = std::min(a + 1, count - 1);
            channels[0][i] = channels[1][i] = float(mono[a] + (at - a) * (mono[b] - mono[a])) / 32768.f;
        }
        [slot->node stop];
        slot->key = key;
        uint64_t token = slot->age = ++serial;
        slot->node.volume = std::clamp(gain, 0.f, 1.f);
        [slot->node scheduleBuffer:pcm
            completionCallbackType:AVAudioPlayerNodeCompletionDataPlayedBack
                 completionHandler:^(AVAudioPlayerNodeCompletionCallbackType) {
                     slot->completed.store(token);
                 }];
        NSError* error = nil;
        if (![slot->node playAndReturnError:&error]) {
            slot->age = 0;
            fprintf(stderr, "[Core Audio] %s\n", error.localizedDescription.UTF8String);
        }
    }
}
} // namespace AppleAudio
