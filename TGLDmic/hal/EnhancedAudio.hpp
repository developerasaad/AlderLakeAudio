#pragma once
#include <stdint.h>

// User-space audio conversion; no allocations, locks or floating point in the kext.
namespace EnhancedAudio {
constexpr bool validGeometry(uint64_t channels, uint64_t bytes, uint64_t frameBytes) {
    return (channels == 1 || channels == 2 || channels == 4) &&
           bytes == 65536 && frameBytes == channels * 4 && bytes % frameBytes == 0;
}
constexpr bool readableWindow(uint64_t start, uint64_t count, uint64_t produced, uint64_t capacity, uint64_t guard) {
    return count <= capacity && guard < capacity && start <= produced && count <= produced-start &&
           produced-start <= capacity-guard;
}
inline float clip(float v) { return v > 1.f ? 1.f : v < -1.f ? -1.f : v; }
inline void stereo(const int32_t *f, uint32_t channels, int mode, float gain, float *out) {
    const float scale = gain / 2147483648.f;
    float l = float(f[0]), r = float(f[channels == 1 ? 0 : 1]);
    if (channels == 4 && mode == 1) { l = float(f[2]); r = float(f[3]); }
    else if (channels == 4 && mode == 2) {
        l = (l + float(f[2])) * .5f; r = (r + float(f[3])) * .5f;
    }
    out[0] = clip(l * scale); out[1] = clip(r * scale);
}
}
