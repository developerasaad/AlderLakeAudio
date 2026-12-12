// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host check for the kext<->HAL interface contract (task 8.7, Requirement 8.10).
// Compiles the shared header, the kext's getInfo field derivation
// (InterfaceInfo.hpp, the code TGLDmic::profileId / capabilityBits /
// captureChannels / captureFrameBytes run) and the HAL-side reader
// (EnhancedAudio::checkInfo, the code TGLDmicDriver openKernel runs). No
// kernel or CoreAudio headers, so it builds under the Command Line Tools:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_interface.cpp -o /tmp/host_interface
#include "TGLDmicShared.h"
#include "InterfaceInfo.hpp"
#include "MsiDmicProfile.hpp"
#include "AcerDmicProfile.hpp"
#include "../hal/EnhancedAudio.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#ifdef NDEBUG
#error "host_interface relies on assert(); build without NDEBUG"
#endif
using namespace EnhancedAudio;
using InterfaceInfo::Family;
using InterfaceInfo::Inputs;

// The kext's TGLDmicUserClient::sGetInfo, minus the IOKit plumbing: fills the
// reply by name from the same functions the kext calls.
static void fillInfo(const Inputs &in, uint32_t stateBits, uint64_t out[kTGLDmicInfoCount]) {
    out[kTGLDmicInfoVersion]    = kTGLDmicInterfaceVersion;
    out[kTGLDmicInfoState]      = stateBits;
    out[kTGLDmicInfoRate]       = 48000;      // TGLDmic::kRate (Capture.cpp static_asserts the profiles agree)
    out[kTGLDmicInfoChannels]   = InterfaceInfo::channels(in);
    out[kTGLDmicInfoRingBytes]  = 65536;      // TGLDmic::kRingBytes
    out[kTGLDmicInfoFrameBytes] = InterfaceInfo::frameBytes(in);
    out[kTGLDmicInfoProfile]    = InterfaceInfo::profileId(in);
    out[kTGLDmicInfoCaps]       = InterfaceInfo::capabilityBits(in);
}

int main() {
    // --- one constant, version 3 (task 10.4 added kTGLDmicStateFailed) -------
    static_assert(kTGLDmicInterfaceVersion == 3, "MSI getInfo ABI is interface version 3");
    static_assert(versionCompatible(kTGLDmicInterfaceVersion), "HAL accepts its own version");
    static_assert(!versionCompatible(1) && !versionCompatible(2) && !versionCompatible(4) && !versionCompatible(0),
                  "HAL rejects any other version");

    // --- getInfo layout --------------------------------------------------------
    static_assert(kTGLDmicInfoCount == 8, "getInfo reply has 8 scalars at versions 2 and 3");
    static_assert(kTGLDmicInfoVersion == 0 && kTGLDmicInfoState == 1 && kTGLDmicInfoRate == 2 &&
                  kTGLDmicInfoChannels == 3 && kTGLDmicInfoRingBytes == 4 && kTGLDmicInfoFrameBytes == 5,
                  "the six version-1 fields keep their positions");
    static_assert(kTGLDmicInfoProfile == 6 && kTGLDmicInfoCaps == 7, "profile and caps appended at version 2");
    static_assert(kTGLDmicStateDspUp == 1u && kTGLDmicStateStreaming == 2u && kTGLDmicStateService == 4u &&
                  kTGLDmicStatePending == 8u && kTGLDmicStateFailed == 16u, "state bits");
    static_assert(kTGLDmicProfileNone == 0 && kTGLDmicProfileLegacy == 1 && kTGLDmicProfileAcer == 2 &&
                  kTGLDmicProfileMsi == 3, "profile ids");
    static_assert(kTGLDmicCapCaptureReady == 1u && kTGLDmicCapPendingIpc3 == 2u &&
                  kTGLDmicCapFirmwareOk == 4u && kTGLDmicCapFirmwareFail == 8u, "cap bits");

    // --- field values per profile -----------------------------------------------
    // Shipped MSI profile (task 8.5: IPC3 script built in), before the firmware
    // check, after a match, after a mismatch.
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script (task 8.5)");
    const Inputs msi    {Family::AlderLake, true,  MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwUnchecked};
    const Inputs msiOk  {Family::AlderLake, true,  MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwVerified};
    const Inputs msiBad {Family::AlderLake, true,  MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwRejected};
    // A profile without an IPC3 script (msiCaptureReady false): pending.
    const Inputs noScr   {Family::AlderLake, true, false, false, false, InterfaceInfo::kFwUnchecked};
    const Inputs noScrOk {Family::AlderLake, true, false, false, false, InterfaceInfo::kFwVerified};
    const Inputs noScrBad{Family::AlderLake, true, false, false, false, InterfaceInfo::kFwRejected};
    const Inputs acer   {Family::AlderLake, false, false, true,  true,  InterfaceInfo::kFwUnchecked};
    const Inputs legacy {Family::Legacy,    false, false, false, false, InterfaceInfo::kFwUnchecked};
    const Inputs adlObs {Family::AlderLake, false, false, false, false, InterfaceInfo::kFwUnchecked};

    // MSI: 2ch / 8-byte S32_LE frames from MsiDmicProfile.hpp, not the legacy 4ch / 16.
    assert(InterfaceInfo::profileId(msi) == kTGLDmicProfileMsi);
    assert(InterfaceInfo::channels(msi) == MsiDmic::channels && MsiDmic::channels == 2);
    assert(InterfaceInfo::frameBytes(msi) == MsiDmic::frameBytes && MsiDmic::frameBytes == 8);
    // Capture-ready only after the pinned firmware SHA-256 matched (the MSI
    // service checks it before registerService); pending-IPC3 never set.
    assert(InterfaceInfo::capabilityBits(msi) == 0);
    assert(InterfaceInfo::capabilityBits(msiOk) == (kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareOk));
    assert(InterfaceInfo::capabilityBits(msiBad) == kTGLDmicCapFirmwareFail);
    assert(InterfaceInfo::capabilityBits(noScr) == kTGLDmicCapPendingIpc3);
    assert(InterfaceInfo::capabilityBits(noScrOk) == (kTGLDmicCapPendingIpc3 | kTGLDmicCapFirmwareOk));
    assert(InterfaceInfo::capabilityBits(noScrBad) == (kTGLDmicCapPendingIpc3 | kTGLDmicCapFirmwareFail));
    for (const Inputs *in : {&msi, &msiOk, &msiBad, &noScr, &noScrOk, &noScrBad}) {
        const uint32_t c = InterfaceInfo::capabilityBits(*in);
        assert(!((c & kTGLDmicCapCaptureReady) && (c & kTGLDmicCapPendingIpc3)));
        assert(!((c & kTGLDmicCapFirmwareOk) && (c & kTGLDmicCapFirmwareFail)));
        assert(!(c & kTGLDmicCapCaptureReady) || (c & kTGLDmicCapFirmwareOk));
    }

    // Acer: unchanged from version 1 (2ch / 8 bytes, capture ready, no SHA check).
    assert(InterfaceInfo::profileId(acer) == kTGLDmicProfileAcer);
    assert(InterfaceInfo::channels(acer) == AcerDmic::channels && AcerDmic::channels == 2);
    assert(InterfaceInfo::frameBytes(acer) == AcerDmic::frameBytes && AcerDmic::frameBytes == 8);
    assert(InterfaceInfo::capabilityBits(acer) == kTGLDmicCapCaptureReady);

    // Legacy TGL/CML: unchanged (4ch / 16 bytes). ADL with no profile: nothing usable.
    assert(InterfaceInfo::profileId(legacy) == kTGLDmicProfileLegacy);
    assert(InterfaceInfo::channels(legacy) == 4 && InterfaceInfo::frameBytes(legacy) == 16);
    assert(InterfaceInfo::capabilityBits(legacy) == kTGLDmicCapCaptureReady);
    assert(InterfaceInfo::profileId(adlObs) == kTGLDmicProfileNone);
    assert(InterfaceInfo::capabilityBits(adlObs) == 0);

    // --- HAL reader over the replies the kext would send ------------------------
    uint64_t info[kTGLDmicInfoCount];
    fillInfo(msiOk, kTGLDmicStateService, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);       // matching version: MSI compatible
    fillInfo(noScr, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);
    fillInfo(acer, kTGLDmicStateService, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);       // matching version: Acer compatible
    fillInfo(legacy, kTGLDmicStateService | kTGLDmicStateDspUp, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);

    // Mismatched version is rejected as a version mismatch, for both profiles,
    // even when every other field is valid.
    for (const Inputs *in : {&msi, &acer}) {
        for (uint64_t v : {uint64_t(0), uint64_t(1), uint64_t(2), uint64_t(kTGLDmicInterfaceVersion) + 1,
                           uint64_t(kTGLDmicInterfaceVersion) + 100}) {
            fillInfo(*in, kTGLDmicStateService, info);
            info[kTGLDmicInfoVersion] = v;
            assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::VersionMismatch);
        }
    }
    // The version is checked before the reply size: a version-1 reply (6
    // scalars) is reported as a version mismatch, not as malformed data.
    fillInfo(acer, kTGLDmicStateService, info);
    info[kTGLDmicInfoVersion] = 1;
    assert(checkInfo(info, 6) == InfoStatus::VersionMismatch);
    info[kTGLDmicInfoVersion] = kTGLDmicInterfaceVersion;
    assert(checkInfo(info, 6) == InfoStatus::BadCount);
    assert(checkInfo(info, 0) == InfoStatus::BadCount);
    assert(checkInfo(nullptr, kTGLDmicInfoCount) == InfoStatus::BadCount);

    // Other fields still gate the device.
    fillInfo(msi, 0, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::NotService);
    fillInfo(msi, kTGLDmicStateService, info);
    info[kTGLDmicInfoRate] = 44100;
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::BadRate);
    fillInfo(msi, kTGLDmicStateService, info);
    info[kTGLDmicInfoFrameBytes] = 16;                                   // the pre-8.7 MSI bug: 2ch with 16-byte frames
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::BadGeometry);

    std::printf("host_interface: OK (interface v%d, %d getInfo scalars)\n",
                kTGLDmicInterfaceVersion, (int)kTGLDmicInfoCount);
    return 0;
}
