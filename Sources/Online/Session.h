#pragma once
#include <string>
#include <cstdint>
#include "../Metal/MetalSurface.h"

// One shared memory region per duel.
namespace session {
struct Status {
    std::string invitation, opponent, error;
    unsigned progress = 0;
};
bool worker();
void attach();
bool pump();
uint64_t pad();
void publish(MetalSurfacePtr surface, const void* rgba, unsigned width, unsigned height, unsigned pitch,
             uint64_t tick);
bool launch(const char* mode, const std::string& name, const std::string& code);
void stop();
bool running();
bool playing();
void play(bool active);
void waitWhilePlaying();
Status poll(uint64_t pad);
#ifdef __OBJC__
MetalSurfacePtr next(id<MTLDevice> gpu, uint64_t& tick, bool& wide);
#endif
} // namespace session
