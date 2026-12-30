#pragma once
#include <cstddef>
#include <cstdint>

namespace AppleAudio {
bool open();
void close();
bool ready();
int queuedBytes();
bool starved();
void submit(const float* stereo, unsigned frames);
void pause(bool paused);
void clear();
void rate(float ratio);
void playSample(uint32_t key, const int16_t* mono, size_t count, unsigned hz, float pitch, float gain,
                bool exclusive);
void stopSamples();
} // namespace AppleAudio
