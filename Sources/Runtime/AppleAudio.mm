#import <AVFoundation/AVFoundation.h>
#include "AppleAudio.h"
#include "AudioStream.h"
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace AppleAudio {
namespace {
Stream stream;
struct AudioTiming {
    double next = 0;
    uint64_t callbacks = 0, jumps = 0;
} timing;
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
        const bool measure = std::getenv("MELVINE_TIMING_FROM") != nullptr;
        source = [[AVAudioSourceNode alloc]
            initWithFormat:format
               renderBlock:^OSStatus(BOOL*, const AudioTimeStamp* time, AVAudioFrameCount n,
                                     AudioBufferList* buffers) {
                   if (buffers->mNumberBuffers != 2)
                       return kAudio_ParamError;
                   if (measure && (time->mFlags & kAudioTimeStampSampleTimeValid)) {
                       if (timing.callbacks && std::abs(time->mSampleTime - timing.next) > 0.5)
                           ++timing.jumps;
                       timing.next = time->mSampleTime + n;
                       ++timing.callbacks;
                   }
                   stream.render(static_cast<float*>(buffers->mBuffers[0].mData),
                                 static_cast<float*>(buffers->mBuffers[1].mData), n);
                   return noErr;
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
    if (timing.callbacks) {
        fprintf(stderr, "[Core Audio] callbacks=%llu jumps=%llu\n", timing.callbacks, timing.jumps);
        timing = {};
    }
    stream.paused = true;
    stream.starved = false;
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
bool starved() { return stream.starved.load(std::memory_order_relaxed); }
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
