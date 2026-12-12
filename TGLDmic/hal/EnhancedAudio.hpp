#pragma once
#include <stdint.h>
#include "../kext/TGLDmic/TGLDmicShared.h"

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

// --- Driver interface check (task 8.7, Requirement 8.10) ---------------------
// HAL-side reader of the driver's interface version and getInfo reply. Indexes
// the reply only through the kTGLDmicInfo* names in TGLDmicShared.h and compares
// against the kTGLDmicInterfaceVersion this HAL was compiled with. A matching
// version is compatible for every profile (Acer, MSI, legacy). Task 9.3 uses
// VersionMismatch to publish no device and log once.
enum class InfoStatus { Ok, VersionMismatch, BadCount, NotService, BadRate, BadGeometry };
constexpr bool versionCompatible(uint64_t driverVersion) {
    return driverVersion == (uint64_t)kTGLDmicInterfaceVersion;
}
constexpr const char *infoStatusName(InfoStatus s) {
    return s == InfoStatus::Ok ? "ok" : s == InfoStatus::VersionMismatch ? "version mismatch"
         : s == InfoStatus::BadCount ? "reply size mismatch" : s == InfoStatus::NotService ? "not in service mode"
         : s == InfoStatus::BadRate ? "unsupported rate" : "unsupported ring geometry";
}
// `count` is the scalar count the driver returned. The version is checked first
// so a driver speaking another interface is reported as such, not as bad data.
constexpr InfoStatus checkInfo(const uint64_t *info, uint32_t count) {
    return !info || count <= (uint32_t)kTGLDmicInfoVersion        ? InfoStatus::BadCount
         : !versionCompatible(info[kTGLDmicInfoVersion])          ? InfoStatus::VersionMismatch
         : count != kTGLDmicInfoCount                             ? InfoStatus::BadCount
         : !(info[kTGLDmicInfoState] & kTGLDmicStateService)      ? InfoStatus::NotService
         : info[kTGLDmicInfoRate] != 48000                        ? InfoStatus::BadRate
         : !validGeometry(info[kTGLDmicInfoChannels], info[kTGLDmicInfoRingBytes],
                          info[kTGLDmicInfoFrameBytes])           ? InfoStatus::BadGeometry
         : InfoStatus::Ok;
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
