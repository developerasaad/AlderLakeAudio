#pragma once
#include <stdint.h>
#include <math.h>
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
// version is compatible for every profile (Acer, MSI, legacy). VersionMismatch
// is a terminal refusal (task 9.3, hal/VersionGuard.hpp): no device, logged once
// per driver service.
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

// --- Device publication and format (task 9.1, Requirements 8.2, 8.8, 8.9) -----
// Pure parts of the CoreAudio device the HAL publishes: the device UID, the
// stream format derived from the getInfo reply, and the publish decision taken
// from the capability flags. TGLDmicDriver.cpp turns these into CoreAudio
// properties; tests/host_publish.cpp checks them without CoreAudio.
//
// Device UID (Req 8.8): a fixed string per profile, never derived from an
// IORegistry entry ID, a PID or the time, so it is the same on every boot and
// after every wake. The profiles upstream shipped (legacy, Acer) keep the
// upstream UID, so existing installs keep their CoreAudio settings and the
// upstream tools that look the device up by UID. A profile added by this port
// is the base plus its kTGLDmicProfile* id: MSI (id 3) is
// "TGLDmic_InternalMic_P3_UID". evidence/dmic-hal.md records the values.
#define kTGLDmicDeviceUIDUpstream      "TGLDmic_InternalMic_UID"
#define kTGLDmicDeviceModelUIDUpstream "TGLDmic_InternalMic_ModelUID"
#define kTGLDmicDeviceUIDMsi           "TGLDmic_InternalMic_P3_UID"
#define kTGLDmicDeviceModelUIDMsi      "TGLDmic_InternalMic_P3_ModelUID"
static_assert(kTGLDmicProfileMsi == 3, "kTGLDmicDeviceUIDMsi embeds the MSI profile id 3");
constexpr const char *deviceUID(uint64_t profile) {
    return profile == kTGLDmicProfileLegacy || profile == kTGLDmicProfileAcer ? kTGLDmicDeviceUIDUpstream
         : profile == kTGLDmicProfileMsi ? kTGLDmicDeviceUIDMsi : nullptr;
}
constexpr const char *deviceModelUID(uint64_t profile) {
    return profile == kTGLDmicProfileLegacy || profile == kTGLDmicProfileAcer ? kTGLDmicDeviceModelUIDUpstream
         : profile == kTGLDmicProfileMsi ? kTGLDmicDeviceModelUIDMsi : nullptr;
}

// Stream format (Req 8.2). The device always has kDeviceChannels channels at the
// rate the driver reports (48000 Hz; checkInfo rejects any other). The physical
// sample format is the ring's: signed little-endian integer with
// frameBytes * 8 / channels bits (S32_LE, 32 bits for every profile). Mic pair A
// (ring ch0/ch1) feeds the two device channels; a 4ch legacy ring is folded to
// 2 in the HAL (channel mode), so its device frame is 8 bytes, not 16.
constexpr uint32_t kDeviceChannels = 2;
struct DeviceFormat {
    bool     valid;
    uint32_t rate;               // Hz, from kTGLDmicInfoRate
    uint32_t channels;           // device channels (kDeviceChannels)
    uint32_t bitsPerChannel;     // from kTGLDmicInfoFrameBytes / kTGLDmicInfoChannels
    uint32_t bytesPerFrame;      // device frame: channels * bitsPerChannel / 8
    uint32_t sourceChannels;     // ring channels, from kTGLDmicInfoChannels
    uint32_t sourceFrameBytes;   // ring frame, from kTGLDmicInfoFrameBytes
    uint32_t ringFrames;         // kTGLDmicInfoRingBytes / kTGLDmicInfoFrameBytes
};
constexpr DeviceFormat deviceFormat(const uint64_t *info, uint32_t count) {
    DeviceFormat f {};
    if (checkInfo(info, count) != InfoStatus::Ok) return f;
    f.rate             = (uint32_t)info[kTGLDmicInfoRate];
    f.sourceChannels   = (uint32_t)info[kTGLDmicInfoChannels];
    f.sourceFrameBytes = (uint32_t)info[kTGLDmicInfoFrameBytes];
    f.ringFrames       = (uint32_t)(info[kTGLDmicInfoRingBytes] / info[kTGLDmicInfoFrameBytes]);
    f.bitsPerChannel   = f.sourceFrameBytes * 8 / f.sourceChannels;
    f.channels         = kDeviceChannels;
    f.bytesPerFrame    = f.channels * f.bitsPerChannel / 8;
    f.valid            = f.bitsPerChannel == 32;     // the HAL reads the ring as int32_t
    return f;
}
constexpr bool sameFormat(const DeviceFormat &a, const DeviceFormat &b) {
    return a.valid == b.valid && a.rate == b.rate && a.channels == b.channels &&
           a.bitsPerChannel == b.bitsPerChannel && a.bytesPerFrame == b.bytesPerFrame &&
           a.sourceChannels == b.sourceChannels && a.sourceFrameBytes == b.sourceFrameBytes &&
           a.ringFrames == b.ringFrames;
}

// Publish decision (Req 8.2, 8.9). The HAL publishes its one input device only
// for a driver that can capture: a valid reply (checkInfo), a known profile and
// the capture-ready flag, with neither pending-IPC3 nor a firmware-integrity
// failure. Otherwise it publishes no device, so no client ever records silence
// from a device that cannot capture. The first three reasons come from the
// IOKit probe in TGLDmicDriver.cpp; publishDecision covers the reply.
// NoInterfaceVersion (task 9.3): the service has no readable kTGLDmicInterfaceProperty
// (for example a kext older than interface v2), so the HAL does not open it.
enum class Publish {
    Yes, NoService, OpenFailed, InfoCallFailed,
    InfoInvalid, NoProfile, FirmwareFailed, PendingIpc3, NotCaptureReady, BadFormat,
    NoInterfaceVersion
};
struct PublishDecision { Publish result; InfoStatus info; };
constexpr PublishDecision publishDecision(const uint64_t *info, uint32_t count) {
    const InfoStatus st = checkInfo(info, count);
    if (st != InfoStatus::Ok) return {Publish::InfoInvalid, st};
    const uint64_t caps = info[kTGLDmicInfoCaps];
    return !deviceUID(info[kTGLDmicInfoProfile])   ? PublishDecision{Publish::NoProfile, st}
         : (caps & kTGLDmicCapFirmwareFail)       ? PublishDecision{Publish::FirmwareFailed, st}
         : (caps & kTGLDmicCapPendingIpc3)        ? PublishDecision{Publish::PendingIpc3, st}
         : !(caps & kTGLDmicCapCaptureReady)      ? PublishDecision{Publish::NotCaptureReady, st}
         : !deviceFormat(info, count).valid       ? PublishDecision{Publish::BadFormat, st}
         : PublishDecision{Publish::Yes, st};
}
constexpr const char *publishName(Publish p) {
    return p == Publish::Yes ? "publishing device"
         : p == Publish::NoService ? "driver service not found"
         : p == Publish::OpenFailed ? "user client refused (service not enabled or untrusted caller)"
         : p == Publish::InfoCallFailed ? "getInfo call failed"
         : p == Publish::InfoInvalid ? "getInfo reply rejected"
         : p == Publish::NoProfile ? "no capture profile"
         : p == Publish::FirmwareFailed ? "firmware integrity check failed"
         : p == Publish::PendingIpc3 ? "capture pending the MSI IPC3 script (task 13.3)"
         : p == Publish::NotCaptureReady ? "driver not capture-ready"
         : p == Publish::NoInterfaceVersion ? "driver reports no interface version (" kTGLDmicInterfaceProperty
                                              " property missing or not a number)"
         : "unsupported sample format";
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
// One device frame in the physical format (S32, kDeviceChannels channels) from
// one ring frame: same channel selection as stereo(), gain applied in double
// precision and saturated to the int32_t range. Gain 1 on a 2ch ring copies the
// samples unchanged.
inline int32_t saturate32(double v) {
    return v >= 2147483647.0 ? INT32_MAX : v <= -2147483648.0 ? INT32_MIN : (int32_t)v;
}
inline void stereoS32(const int32_t *f, uint32_t channels, int mode, double gain, int32_t *out) {
    double l = f[0], r = f[channels == 1 ? 0 : 1];
    if (channels == 4 && mode == 1) { l = f[2]; r = f[3]; }
    else if (channels == 4 && mode == 2) {
        l = (l + f[2]) * .5; r = (r + f[3]) * .5;
    }
    out[0] = saturate32(l * gain); out[1] = saturate32(r * gain);
}

// --- Input volume and mute (task 9.2, Requirements 8.5, 8.6) -------------------
// The device's one input volume control (kAudioVolumeControlClassID) and mute
// control (kAudioMuteControlClassID). Range and taper are upstream's: 0 to +36 dB,
// default +12 dB, scalar linear in dB (scalar 0 = 0 dB = the DSP output
// unchanged, scalar 1 = +36 dB). The range only boosts: the SOF DMIC stream is
// quiet at the topology's default gain, and attenuating an S32 stream after the
// DSP cannot undo clipping inside the DSP. Silence is the mute control.
// TGLDmicDriver.cpp keeps these values off the IO thread except for the one
// effective gain (GainPlan::halGain), which it publishes through a lock-free
// std::atomic<double>; the IO thread reads only that atomic.
constexpr float kVolumeMinDB = 0.0f, kVolumeMaxDB = 36.0f, kVolumeDefaultDB = 12.0f;
inline bool finiteValue(float v) { return isfinite(v) != 0; }
// Callers reject non-finite input before mapping (SetPropertyData answers
// kAudioHardwareIllegalOperationError); these helpers clamp finite values only.
inline float clampDb(float db) { return db < kVolumeMinDB ? kVolumeMinDB : db > kVolumeMaxDB ? kVolumeMaxDB : db; }
inline float dbToScalar(float db) { return (clampDb(db) - kVolumeMinDB) / (kVolumeMaxDB - kVolumeMinDB); }
inline float scalarToDb(float s) {
    const float c = s < 0.f ? 0.f : s > 1.f ? 1.f : s;
    return kVolumeMinDB + c * (kVolumeMaxDB - kVolumeMinDB);
}
inline double dbToGain(float db) { return pow(10.0, (double)clampDb(db) / 20.0); }
// A value read back from host storage after a coreaudiod restart: anything that
// is not a finite number falls back to the default; numbers are clamped.
inline float restoredVolumeDb(bool present, float stored) {
    return present && finiteValue(stored) ? clampDb(stored) : kVolumeDefaultDB;
}

// DSP gain hook (Requirement 8.5). The MSI IPC3 topology has a gain (volume)
// component, but its component id and the COMP_SET_VALUE word encoding come
// from the live trace (task 13.3, docs/linux-ipc-capture.md), so the driver has
// no gain method and reports no gain capability yet. Until it does,
// kDspGainControl stays false and the HAL applies volume and mute itself
// (Requirement 8.6). When the trace exists: add a capability bit and a set-gain
// user-client method (an interface change, so kTGLDmicInterfaceVersion goes to
// 3), derive dspGain from the getInfo caps, and send dspDb / dspMute from
// TGLDmicDriver.cpp applyInputGain (SetPropertyData's thread, never the IO
// thread). halGain is then 1, so the gain is never applied twice.
constexpr bool kDspGainControl = false;
struct GainPlan {
    double halGain;   // multiplier the IO thread applies (0 = muted)
    bool   dsp;       // true: volume and mute go to the DSP gain component
    float  dspDb;     // DSP target gain in dB (dsp only)
    bool   dspMute;   // DSP mute switch (dsp only)
};
inline GainPlan planGain(float db, bool muted, bool dspGain) {
    if (dspGain) return GainPlan{1.0, true, clampDb(db), muted};
    return GainPlan{muted ? 0.0 : dbToGain(db), false, 0.f, false};
}
}
