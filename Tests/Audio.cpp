#include "../Sources/Runtime/AudioStream.h"
#include <cassert>

int main() {
    using namespace AppleAudio;
    Stream s;
    float left[256], right[256];
    s.paused = false;
    s.out = capacity - 128;
    s.in = s.out + 256;
    for (unsigned i = 0; i < 256; ++i)
        s.samples[(capacity - 128 + i) % capacity] = {float(i + 1), -float(i + 1)};
    s.render(left, right, 256);
    assert(s.rendered == 256 && s.out == s.in && !s.starved && !s.underflows);
    for (unsigned i = 0; i < 256; ++i)
        assert(left[i] == float(i + 1) && right[i] == -float(i + 1));

    s.render(left, right, 256);
    assert(s.starved && s.underflows == 1 && left[0] == 0 && right[255] == 0);
    s.samples[128] = {1, -1};
    s.samples[129] = {3, -3};
    s.in += 2;
    s.fraction = 0.5;
    s.render(left, right, 1);
    assert(left[0] == 2 && right[0] == -2 && !s.starved);
    s.render(left, right, 1);
    assert(s.starved && s.underflows == 2 && s.out == s.in);
    s.paused = true;
    s.render(left, right, 256);
    assert(s.underflows == 2 && left[255] == 0);
}
