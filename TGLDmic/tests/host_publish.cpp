// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// Part of AlderLakeAudio. See LICENSE and NOTICE at the repository root.
// Covers the pure parts in hal/EnhancedAudio.hpp: the device UID per profile,
// the device format derived from the getInfo fields, the publish decision from
// the capability flags, and the S32 frame copy ReadInput uses. Replies are built
// from the kext's own field functions (InterfaceInfo.hpp), as in
// tests/host_interface.cpp. No kernel or CoreAudio headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_publish.cpp -o /tmp/host_publish
// The CoreAudio side (properties of the published device) is tests/hal_source_contract.cpp.
#include "TGLDmicShared.h"
#include "InterfaceInfo.hpp"
#include "DmicHardwareProfile.hpp"
#include "../hal/EnhancedAudio.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#ifdef NDEBUG
#error "host_publish relies on assert(); build without NDEBUG"
#endif
using namespace EnhancedAudio;
using InterfaceInfo::Inputs;
static void fillInfo(const Inputs &in, uint32_t stateBits, uint64_t out[kTGLDmicInfoCount]) {
    out[kTGLDmicInfoVersion]    = kTGLDmicInterfaceVersion;
    out[kTGLDmicInfoState]      = stateBits;
    out[kTGLDmicInfoRate]       = 48000;
    out[kTGLDmicInfoChannels]   = InterfaceInfo::channels(in);
    out[kTGLDmicInfoRingBytes]  = 65536;
    out[kTGLDmicInfoFrameBytes] = InterfaceInfo::frameBytes(in);
    out[kTGLDmicInfoProfile]    = InterfaceInfo::profileId(in);
    out[kTGLDmicInfoCaps]       = InterfaceInfo::capabilityBits(in);
}
static Publish decide(const uint64_t *info) { return publishDecision(info, kTGLDmicInfoCount).result; }
int main() {
    // Only the DMIC hardware profile has a device; the reserved upstream profile ids do not.
    assert(!deviceUID(kTGLDmicProfileLegacy) && !deviceUID(kTGLDmicProfileAcer));
    assert(!deviceModelUID(kTGLDmicProfileLegacy) && !deviceModelUID(kTGLDmicProfileAcer));
    const std::string expectedUid = "TGLDmic_InternalMic_P" + std::to_string(kTGLDmicProfileDmicHardware) + "_UID";
    assert(expectedUid == deviceUID(kTGLDmicProfileDmicHardware) && expectedUid == "TGLDmic_InternalMic_P3_UID");
    assert(std::string(deviceModelUID(kTGLDmicProfileDmicHardware)) == "TGLDmic_InternalMic_P3_ModelUID");
    assert(!deviceUID(kTGLDmicProfileNone) && !deviceUID(4) && !deviceModelUID(kTGLDmicProfileNone));

    // --- replies the kext sends --------------------------------------------------
    // The capture service before the firmware check, after a match (the state a
    // registered capture service reports), after a mismatch. noScr/noScrOk: a build
    // without an IPC3 script.
    static_assert(DmicHardware::ipc3ScriptAvailable, "shipped DMIC hardware profile carries the IPC3 script");
    const Inputs serviceUnchecked {true, DmicHardware::ipc3ScriptAvailable, InterfaceInfo::kFwUnchecked};
    const Inputs serviceVerified  {true,  DmicHardware::ipc3ScriptAvailable, InterfaceInfo::kFwVerified};
    const Inputs serviceRejected  {true,  DmicHardware::ipc3ScriptAvailable, InterfaceInfo::kFwRejected};
    const Inputs noScr            {true,  false, InterfaceInfo::kFwUnchecked};   // no script
    const Inputs noScrOk          {true,  false, InterfaceInfo::kFwVerified};    // no script
    const Inputs adlObs           {false, false, InterfaceInfo::kFwUnchecked};
    uint64_t info[kTGLDmicInfoCount];

    fillInfo(serviceVerified, kTGLDmicStateService, info);
    DeviceFormat f = deviceFormat(info, kTGLDmicInfoCount);
    assert(f.valid && f.rate == 48000 && f.channels == 2 && f.bitsPerChannel == 32 && f.bytesPerFrame == 8);
    assert(f.sourceChannels == DmicHardware::channels && f.sourceFrameBytes == DmicHardware::frameBytes && f.ringFrames == 8192);
    fillInfo(noScr, kTGLDmicStateService | kTGLDmicStatePending, info);       // pending: same geometry, not published
    assert(sameFormat(deviceFormat(info, kTGLDmicInfoCount), f));
    // The fields drive the result: any other channel count or frame size is
    // rejected, including the upstream 4ch / 16-byte and 1ch / 4-byte rings.
    for (uint64_t ch : {uint64_t(1), uint64_t(3), uint64_t(4)}) {
        fillInfo(serviceVerified, kTGLDmicStateService, info);
        info[kTGLDmicInfoChannels] = ch; info[kTGLDmicInfoFrameBytes] = ch * 4;
        assert(!deviceFormat(info, kTGLDmicInfoCount).valid);
        assert(decide(info) == Publish::InfoInvalid && publishDecision(info, kTGLDmicInfoCount).info == InfoStatus::BadGeometry);
    }
    fillInfo(serviceVerified, kTGLDmicStateService, info);
    info[kTGLDmicInfoRate] = 44100;
    assert(!deviceFormat(info, kTGLDmicInfoCount).valid);
    fillInfo(serviceVerified, kTGLDmicStateService, info);
    info[kTGLDmicInfoFrameBytes] = 16;                                       // 2ch with 16-byte frames
    assert(!deviceFormat(info, kTGLDmicInfoCount).valid);
    assert(!deviceFormat(nullptr, kTGLDmicInfoCount).valid && !deviceFormat(info, 6).valid);
    fillInfo(noScr, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(decide(info) == Publish::PendingIpc3);                           // no script: no device
    fillInfo(noScrOk, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(decide(info) == Publish::PendingIpc3);
    fillInfo(serviceVerified, kTGLDmicStateService, info);                           // shipped capture service, firmware matched
    assert(decide(info) == Publish::Yes);
    assert(!(info[kTGLDmicInfoCaps] & kTGLDmicCapPendingIpc3) && (info[kTGLDmicInfoCaps] & kTGLDmicCapCaptureReady));
    fillInfo(serviceUnchecked, kTGLDmicStateService, info);                     // before the check: no device yet
    assert(decide(info) == Publish::NotCaptureReady);
    fillInfo(serviceRejected, kTGLDmicStateService, info);
    assert(decide(info) == Publish::FirmwareFailed);
    fillInfo(serviceVerified, 0, info);                                               // not in service mode
    assert(decide(info) == Publish::InfoInvalid && publishDecision(info, kTGLDmicInfoCount).info == InfoStatus::NotService);
    // A reply with a reserved upstream profile id never publishes.
    for (uint64_t reserved : {uint64_t(kTGLDmicProfileLegacy), uint64_t(kTGLDmicProfileAcer)}) {
        fillInfo(serviceVerified, kTGLDmicStateService, info);
        info[kTGLDmicInfoProfile] = reserved;
        assert(decide(info) == Publish::NoProfile);
    }
    fillInfo(adlObs, kTGLDmicStateService, info);
    assert(decide(info) == Publish::NoProfile);
    fillInfo(serviceVerified, kTGLDmicStateService, info);
    info[kTGLDmicInfoCaps] = 0;
    assert(decide(info) == Publish::NotCaptureReady);
    fillInfo(serviceVerified, kTGLDmicStateService, info);
    info[kTGLDmicInfoVersion] = 1;
    assert(decide(info) == Publish::InfoInvalid &&
           publishDecision(info, kTGLDmicInfoCount).info == InfoStatus::VersionMismatch);
    assert(publishDecision(nullptr, 0).result == Publish::InfoInvalid);

    // Every profile id x every caps word x service/pending state: a device is
    // published exactly for the DMIC hardware profile with capture-ready set and neither
    // pending-IPC3 nor firmware-fail, and then with a valid 2ch/48k/S32 format
    // and the device UID.
    unsigned published = 0;
    for (uint64_t profile = 0; profile <= 4; ++profile)
        for (uint64_t caps = 0; caps < 16; ++caps)
            for (uint64_t state : {uint64_t(kTGLDmicStateService), uint64_t(kTGLDmicStateService | kTGLDmicStatePending),
                                   uint64_t(kTGLDmicStateService | kTGLDmicStateDspUp | kTGLDmicStateStreaming)}) {
                fillInfo(serviceVerified, (uint32_t)state, info);
                info[kTGLDmicInfoProfile] = profile; info[kTGLDmicInfoCaps] = caps;
                const bool expect = profile == kTGLDmicProfileDmicHardware && (caps & kTGLDmicCapCaptureReady) &&
                                    !(caps & kTGLDmicCapPendingIpc3) && !(caps & kTGLDmicCapFirmwareFail);
                const Publish p = decide(info);
                assert((p == Publish::Yes) == expect);
                if (!expect) continue;
                ++published;
                f = deviceFormat(info, kTGLDmicInfoCount);
                assert(f.valid && f.rate == 48000 && f.channels == 2 && f.bitsPerChannel == 32);
                assert(std::strcmp(deviceUID(info[kTGLDmicInfoProfile]), "TGLDmic_InternalMic_P3_UID") == 0);
            }
    // Caps words with CaptureReady set and PendingIpc3 / FirmwareFail clear: 0x1 and 0x5 (FirmwareOk).
    assert(published == 1 * 2 * 3);   // 1 profile x 2 caps words x 3 states

    // --- S32 frame copy (ReadInput) -------------------------------------------------
    int32_t o[2];
    const int32_t dual[] = {INT32_MAX, INT32_MIN};
    stereoS32(dual, 1.0, o); assert(o[0] == INT32_MAX && o[1] == INT32_MIN);   // gain 1: unchanged
    const int32_t mid[] = {123456789, -987654};
    stereoS32(mid, 1.0, o); assert(o[0] == 123456789 && o[1] == -987654);
    stereoS32(mid, 4.0, o); assert(o[0] == 493827156 && o[1] == -3950616);
    stereoS32(dual, 4.0, o); assert(o[0] == INT32_MAX && o[1] == INT32_MIN);   // saturates
    stereoS32(mid, 0.0, o); assert(o[0] == 0 && o[1] == 0);                    // muted
    std::printf("host_publish: OK (device UID %s, %u published combinations)\n", deviceUID(kTGLDmicProfileDmicHardware), published);
    return 0;
}
