#pragma once
#include <atomic>
#include <cstdlib>
#include <cstring>

namespace presentation {
inline std::atomic<float> cameraScale{1.f};
inline std::atomic<bool> inScene{false};
inline std::atomic<bool> original{false};
inline bool validation() {
    static const bool check = std::getenv("MELVINE_VERIFY_METAL") || std::getenv("MELVINE_TEST_GIF") ||
                              (std::getenv("MELVINE_GS") && !std::strcmp(std::getenv("MELVINE_GS"), "cpu"));
    return check;
}
inline bool enhanced() { return !validation() && !original.load(std::memory_order_relaxed); }
inline unsigned detail() {
    static const unsigned samples = [] {
        const char* v = std::getenv("MELVINE_SCALE");
        if (v && v[0] == '1')
            return 1u;
        return v && v[0] == '3' ? 3u : 2u;
    }();
    // Menus and fights use the same 512x448 target before the PAL field copy.
    return enhanced() ? samples : 1u;
}
inline float scale() { return enhanced() ? cameraScale.load(std::memory_order_relaxed) : 1.f; }
} // namespace presentation
