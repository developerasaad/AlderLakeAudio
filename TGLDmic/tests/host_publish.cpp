// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host check for the HAL device publication (task 9.1, Requirements 8.2, 8.8, 8.9).
// Covers the pure parts in hal/EnhancedAudio.hpp: the device UID per profile,
// the device format derived from the getInfo fields, the publish decision from
// the capability flags, and the S32 frame copy ReadInput uses. Replies are built
// from the kext's own field functions (InterfaceInfo.hpp), as in
// tests/host_interface.cpp. No kernel or CoreAudio headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_publish.cpp -o /tmp/host_publish
// The CoreAudio side (properties of the published device) is tests/hal_source_contract.cpp.
#include "TGLDmicShared.h"
#include "InterfaceInfo.hpp"
#include "MsiDmicProfile.hpp"
#include "AcerDmicProfile.hpp"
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
using InterfaceInfo::Family;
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
    // --- UID (Req 8.8): fixed per profile ---------------------------------------
    assert(std::strcmp(deviceUID(kTGLDmicProfileLegacy), "TGLDmic_InternalMic_UID") == 0);
    assert(std::strcmp(deviceUID(kTGLDmicProfileAcer), "TGLDmic_InternalMic_UID") == 0);       // upstream UID kept
    assert(std::strcmp(deviceModelUID(kTGLDmicProfileAcer), "TGLDmic_InternalMic_ModelUID") == 0);
    const std::string msiUid = "TGLDmic_InternalMic_P" + std::to_string(kTGLDmicProfileMsi) + "_UID";
    assert(msiUid == deviceUID(kTGLDmicProfileMsi) && msiUid == "TGLDmic_InternalMic_P3_UID");
    assert(std::string(deviceModelUID(kTGLDmicProfileMsi)) == "TGLDmic_InternalMic_P3_ModelUID");
    assert(!deviceUID(kTGLDmicProfileNone) && !deviceUID(4) && !deviceModelUID(kTGLDmicProfileNone));
    assert(std::strcmp(deviceUID(kTGLDmicProfileMsi), deviceUID(kTGLDmicProfileAcer)) != 0);

    // --- replies the kext sends --------------------------------------------------
    // Shipped MSI profile (task 8.5: IPC3 script built in): before the firmware
    // check, after a match (the state a registered MSI service reports), after a
    // mismatch. noScript/noScriptOk: a profile without an IPC3 script.
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script (task 8.5)");
    const Inputs msiUnchecked {Family::AlderLake, true, MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwUnchecked};
    const Inputs msiCap {Family::AlderLake, true,  MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwVerified};
    const Inputs msiBad {Family::AlderLake, true,  MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwRejected};
    const Inputs msi    {Family::AlderLake, true,  false, false, false, InterfaceInfo::kFwUnchecked};   // no script
    const Inputs msiOk  {Family::AlderLake, true,  false, false, false, InterfaceInfo::kFwVerified};    // no script
    const Inputs acer   {Family::AlderLake, false, false, true,  true,  InterfaceInfo::kFwUnchecked};
    const Inputs legacy {Family::Legacy,    false, false, false, false, InterfaceInfo::kFwUnchecked};
    const Inputs adlObs {Family::AlderLake, false, false, false, false, InterfaceInfo::kFwUnchecked};
    uint64_t info[kTGLDmicInfoCount];

    // --- format (Req 8.2): taken from the getInfo fields --------------------------
    fillInfo(msiCap, kTGLDmicStateService, info);
    DeviceFormat f = deviceFormat(info, kTGLDmicInfoCount);
    assert(f.valid && f.rate == 48000 && f.channels == 2 && f.bitsPerChannel == 32 && f.bytesPerFrame == 8);
    assert(f.sourceChannels == MsiDmic::channels && f.sourceFrameBytes == MsiDmic::frameBytes && f.ringFrames == 8192);
    fillInfo(msi, kTGLDmicStateService | kTGLDmicStatePending, info);       // pending: same geometry, not published
    assert(sameFormat(deviceFormat(info, kTGLDmicInfoCount), f));
    fillInfo(acer, kTGLDmicStateService, info);                              // Acer geometry unchanged
    f = deviceFormat(info, kTGLDmicInfoCount);
    assert(f.valid && f.channels == 2 && f.bitsPerChannel == 32 && f.bytesPerFrame == 8);
    assert(f.sourceChannels == AcerDmic::channels && f.sourceFrameBytes == AcerDmic::frameBytes && f.ringFrames == 8192);
    fillInfo(legacy, kTGLDmicStateService, info);                            // 4ch ring folded to a 2ch device
    f = deviceFormat(info, kTGLDmicInfoCount);
    assert(f.valid && f.channels == 2 && f.bitsPerChannel == 32 && f.bytesPerFrame == 8);
    assert(f.sourceChannels == 4 && f.sourceFrameBytes == 16 && f.ringFrames == 4096);
    info[kTGLDmicInfoChannels] = 1; info[kTGLDmicInfoFrameBytes] = 4;      // fields drive the result
    f = deviceFormat(info, kTGLDmicInfoCount);
    assert(f.valid && f.channels == 2 && f.sourceChannels == 1 && f.sourceFrameBytes == 4 && f.ringFrames == 16384);
    fillInfo(acer, kTGLDmicStateService, info);
    info[kTGLDmicInfoRate] = 44100;
    assert(!deviceFormat(info, kTGLDmicInfoCount).valid);
    fillInfo(acer, kTGLDmicStateService, info);
    info[kTGLDmicInfoFrameBytes] = 16;                                       // 2ch with 16-byte frames
    assert(!deviceFormat(info, kTGLDmicInfoCount).valid);
    assert(!deviceFormat(nullptr, kTGLDmicInfoCount).valid && !deviceFormat(info, 6).valid);

    // --- publish decision (Req 8.2, 8.9) -------------------------------------------
    fillInfo(msi, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(decide(info) == Publish::PendingIpc3);                           // no script: no device
    fillInfo(msiOk, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(decide(info) == Publish::PendingIpc3);
    fillInfo(msiCap, kTGLDmicStateService, info);                           // shipped MSI service, firmware matched
    assert(decide(info) == Publish::Yes);
    assert(!(info[kTGLDmicInfoCaps] & kTGLDmicCapPendingIpc3) && (info[kTGLDmicInfoCaps] & kTGLDmicCapCaptureReady));
    fillInfo(msiUnchecked, kTGLDmicStateService, info);                     // before the check: no device yet
    assert(decide(info) == Publish::NotCaptureReady);
    fillInfo(msiBad, kTGLDmicStateService, info);
    assert(decide(info) == Publish::FirmwareFailed);
    fillInfo(acer, kTGLDmicStateService, info);
    assert(decide(info) == Publish::Yes);
    fillInfo(legacy, kTGLDmicStateService, info);
    assert(decide(info) == Publish::Yes);
    fillInfo(legacy, 0, info);                                               // legacy without -tgldmic
    assert(decide(info) == Publish::InfoInvalid && publishDecision(info, kTGLDmicInfoCount).info == InfoStatus::NotService);
    fillInfo(adlObs, kTGLDmicStateService, info);
    assert(decide(info) == Publish::NoProfile);
    fillInfo(msiCap, kTGLDmicStateService, info);
    info[kTGLDmicInfoCaps] = 0;
    assert(decide(info) == Publish::NotCaptureReady);
    fillInfo(acer, kTGLDmicStateService, info);
    info[kTGLDmicInfoVersion] = 1;
    assert(decide(info) == Publish::InfoInvalid &&
           publishDecision(info, kTGLDmicInfoCount).info == InfoStatus::VersionMismatch);
    assert(publishDecision(nullptr, 0).result == Publish::InfoInvalid);

    // Every profile id x every caps word x service/pending state: a device is
    // published exactly for a known profile with capture-ready set and neither
    // pending-IPC3 nor firmware-fail, and then with a valid 2ch/48k/S32 format
    // and a UID that depends on the profile id alone.
    unsigned published = 0;
    for (uint64_t profile = 0; profile <= 4; ++profile)
        for (uint64_t caps = 0; caps < 16; ++caps)
            for (uint64_t state : {uint64_t(kTGLDmicStateService), uint64_t(kTGLDmicStateService | kTGLDmicStatePending),
                                   uint64_t(kTGLDmicStateService | kTGLDmicStateDspUp | kTGLDmicStateStreaming)}) {
                fillInfo(acer, (uint32_t)state, info);
                info[kTGLDmicInfoProfile] = profile; info[kTGLDmicInfoCaps] = caps;
                const bool expect = profile >= 1 && profile <= 3 && (caps & kTGLDmicCapCaptureReady) &&
                                    !(caps & kTGLDmicCapPendingIpc3) && !(caps & kTGLDmicCapFirmwareFail);
                const Publish p = decide(info);
                assert((p == Publish::Yes) == expect);
                if (!expect) continue;
                ++published;
                f = deviceFormat(info, kTGLDmicInfoCount);
                assert(f.valid && f.rate == 48000 && f.channels == 2 && f.bitsPerChannel == 32);
                assert(deviceUID(profile) == deviceUID(info[kTGLDmicInfoProfile]));
            }
    // Caps words with CaptureReady set and PendingIpc3 / FirmwareFail clear: 0x1 and 0x5 (FirmwareOk).
    assert(published == 3 * 2 * 3);   // 3 profiles x 2 caps words x 3 states

    // --- S32 frame copy (ReadInput) -------------------------------------------------
    int32_t o[2];
    const int32_t dual[] = {INT32_MAX, INT32_MIN};
    stereoS32(dual, 2, 0, 1.0, o); assert(o[0] == INT32_MAX && o[1] == INT32_MIN);   // gain 1: unchanged
    const int32_t mid[] = {123456789, -987654};
    stereoS32(mid, 2, 0, 1.0, o); assert(o[0] == 123456789 && o[1] == -987654);
    stereoS32(mid, 2, 0, 4.0, o); assert(o[0] == 493827156 && o[1] == -3950616);
    stereoS32(dual, 2, 0, 4.0, o); assert(o[0] == INT32_MAX && o[1] == INT32_MIN);   // saturates
    const int32_t quad[] = {10, 20, 30, 40};
    stereoS32(quad, 4, 0, 1.0, o); assert(o[0] == 10 && o[1] == 20);
    stereoS32(quad, 4, 1, 1.0, o); assert(o[0] == 30 && o[1] == 40);
    stereoS32(quad, 4, 2, 1.0, o); assert(o[0] == 20 && o[1] == 30);
    const int32_t mono[] = {-5};
    stereoS32(mono, 1, 0, 1.0, o); assert(o[0] == -5 && o[1] == -5);

    std::printf("host_publish: OK (MSI UID %s, %u published combinations)\n", deviceUID(kTGLDmicProfileMsi), published);
    return 0;
}
