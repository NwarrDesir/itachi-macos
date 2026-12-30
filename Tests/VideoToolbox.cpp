#include "../Sources/Runtime/AppleMPEG.h"
struct Frame {
    int width, height, repeatPict;
    int64_t pts90k;
    std::vector<uint8_t> yuv;
};
int main() {
    AppleMPEG<Frame> decoder;
    std::deque<Frame> frames;
    uint8_t buf[1973];
    size_t count = 0;
    while (true) {
        size_t n = fread(buf, 1, sizeof buf, stdin);
        if (n ? !decoder.feed(buf, n, frames) : !decoder.flush(frames))
            return 1;
        for (auto& f : frames) {
            if (fwrite(f.yuv.data(), 1, f.yuv.size(), stdout) != f.yuv.size())
                return 2;
            ++count;
        }
        frames.clear();
        if (!n)
            break;
    }
    std::fprintf(stderr, "[VideoToolbox] %zu frames\n", count);
    return !count;
}
