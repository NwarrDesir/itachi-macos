#pragma once
#include <VideoToolbox/VideoToolbox.h>
#include <deque>
#include <vector>
#include <optional>
#include <cstring>
#include <cstdio>
#include <utility>

// A four-byte MPEG start code can straddle two PES packets.
template <class Frame> class AppleMPEG {
    CMVideoFormatDescriptionRef format = nullptr;
    VTDecompressionSessionRef session = nullptr;
    std::vector<uint8_t> bytes;
    std::deque<std::pair<uint64_t, int64_t>> timestamps;
    uint64_t base = 0;
    size_t cursor = 0;
    int w = 0, h = 0, type = 0, repeat = 0;
    int64_t pts = -1;
    std::optional<Frame> reference;
    struct Result {
        Frame* frame;
        OSStatus status = -1;
    };

    static void receive(void*, void* token, OSStatus status, VTDecodeInfoFlags, CVImageBufferRef image,
                        CMTime, CMTime) {
        auto& r = *static_cast<Result*>(token);
        if (status || !image) {
            r.status = status ? status : -1;
            return;
        }
        auto& f = *r.frame;
        if (CVPixelBufferGetPixelFormatType(image) != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
            CVPixelBufferGetWidth(image) < size_t(f.width) ||
            CVPixelBufferGetHeight(image) < size_t(f.height) ||
            CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly))
            return;
        auto y = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, 0));
        auto uv = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(image, 1));
        size_t pitch = CVPixelBufferGetBytesPerRowOfPlane(image, 0),
               cpitch = CVPixelBufferGetBytesPerRowOfPlane(image, 1);
        auto dst = f.yuv.data();
        for (int i = 0; i < f.height; ++i)
            std::memcpy(dst + i * f.width, y + i * pitch, f.width);
        auto u = dst + f.width * f.height, v = u + f.width * f.height / 4;
        for (int i = 0; i < f.height / 2; ++i) {
            for (int x = 0; x < f.width / 2; ++x) {
                u[x] = uv[2 * x];
                v[x] = uv[2 * x + 1];
            }
            uv += cpitch;
            u += f.width / 2;
            v += f.width / 2;
        }
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        r.status = 0;
    }
    void close() {
        if (session) {
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        if (format) {
            CFRelease(format);
            format = nullptr;
        }
    }
    bool open() {
        if (session)
            return true;
        if (!w || !h || (w & 15) || (h & 1))
            return false;
        OSStatus e =
            CMVideoFormatDescriptionCreate(nullptr, kCMVideoCodecType_MPEG2Video, w, h, nullptr, &format);
        int32_t fmt = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
        auto value = CFNumberCreate(nullptr, kCFNumberSInt32Type, &fmt);
        const void *key = kCVPixelBufferPixelFormatTypeKey, *p = value;
        auto attrs = CFDictionaryCreate(nullptr, &key, &p, 1, &kCFTypeDictionaryKeyCallBacks,
                                        &kCFTypeDictionaryValueCallBacks);
        VTDecompressionOutputCallbackRecord callback{receive, nullptr};
        if (!e)
            e = VTDecompressionSessionCreate(nullptr, format, nullptr, attrs, &callback, &session);
        CFRelease(attrs);
        CFRelease(value);
        if (e) {
            std::fprintf(stderr, "[VideoToolbox] MPEG-2 session %d\n", int(e));
            close();
            return false;
        }
        std::fprintf(stderr, "[VideoToolbox] MPEG-2 %dx%d\n", w, h);
        return true;
    }
    bool decode(size_t n, std::deque<Frame>& frames) {
        if (!open())
            return false;
        Frame frame;
        frame.width = w;
        frame.height = h;
        frame.pts90k = pts;
        frame.repeatPict = repeat;
        frame.yuv.resize(size_t(w) * h * 3 / 2);
        CMBlockBufferRef block = nullptr;
        CMSampleBufferRef sample = nullptr;
        OSStatus e = CMBlockBufferCreateWithMemoryBlock(nullptr, bytes.data(), n, kCFAllocatorNull, nullptr,
                                                        0, n, 0, &block);
        CMSampleTimingInfo timing{kCMTimeInvalid, pts < 0 ? kCMTimeInvalid : CMTimeMake(pts, 90000),
                                  kCMTimeInvalid};
        if (!e)
            e = CMSampleBufferCreateReady(nullptr, block, format, 1, 1, &timing, 1, &n, &sample);
        Result result{&frame};
        // Decode synchronously while the caller owns the packet.
        if (!e)
            e = VTDecompressionSessionDecodeFrame(session, sample, 0, &result, nullptr);
        if (sample)
            CFRelease(sample);
        if (block)
            CFRelease(block);
        if (e || result.status) {
            std::fprintf(stderr, "[VideoToolbox] decode %d callback %d type %d size %zu\n", int(e),
                         int(result.status), type, n);
            return false;
        }
        // Hold the next reference frame until its B pictures have been displayed.
        if (type == 3)
            frames.push_back(std::move(frame));
        else {
            if (reference)
                frames.push_back(std::move(*reference));
            reference = std::move(frame);
        }
        return true;
    }
    bool parse(std::deque<Frame>& frames, bool finish) {
        while (cursor + 4 <= bytes.size()) {
            auto ptr = bytes.data() + cursor;
            if (ptr[0] || ptr[1] || ptr[2] != 1) {
                ++cursor;
                continue;
            }
            unsigned code = ptr[3];
            if (type && (code == 0 || code == 0xb3 || code == 0xb8 || code == 0xb7)) {
                if (!decode(cursor, frames))
                    return false;
                base += cursor;
                bytes.erase(bytes.begin(), bytes.begin() + cursor);
                cursor = 0;
                type = repeat = 0;
                pts = -1;
                continue;
            }
            if ((code == 0 || code == 0xb3 || code == 0xb5) && cursor + 9 > bytes.size())
                break;
            if (code == 0xb3) {
                int width = (int(ptr[4]) << 4) | (ptr[5] >> 4), height = ((ptr[5] & 15) << 8) | ptr[6];
                if (w != width || h != height)
                    close();
                w = width;
                h = height;
            } else if (code == 0) {
                type = (ptr[5] >> 3) & 7;
                while (!timestamps.empty() && timestamps.front().first <= base + cursor) {
                    pts = timestamps.front().second;
                    timestamps.pop_front();
                }
            } else if (code == 0xb5 && (ptr[4] >> 4) == 8 && type) {
                repeat = (ptr[7] & 2) ? 1 : 0;
            }
            cursor += 4;
        }
        if (!finish)
            return bytes.size() <= 4 * 1024 * 1024;
        if (type && !decode(bytes.size(), frames))
            return false;
        if (reference)
            frames.push_back(std::move(*reference));
        reference.reset();
        bytes.clear();
        timestamps.clear();
        cursor = base = type = repeat = 0;
        pts = -1;
        return true;
    }

  public:
    AppleMPEG() = default;
    AppleMPEG(const AppleMPEG&) = delete;
    AppleMPEG& operator=(const AppleMPEG&) = delete;
    ~AppleMPEG() { close(); }
    bool feed(const uint8_t* data, size_t size, std::deque<Frame>& frames, int64_t pts90k = -1,
              int64_t = -1) {
        if (!data || !size)
            return true;
        if (pts90k >= 0)
            timestamps.emplace_back(base + bytes.size(), pts90k);
        bytes.insert(bytes.end(), data, data + size);
        return parse(frames, false);
    }
    bool flush(std::deque<Frame>& frames) { return parse(frames, true); }
};
