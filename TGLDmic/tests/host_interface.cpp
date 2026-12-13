// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// Part of AlderLakeAudio. See LICENSE and NOTICE at the repository root.
// Compiles the shared header, the kext's getInfo field derivation
// (InterfaceInfo.hpp, the code TGLDmic::profileId / capabilityBits /
// captureChannels / captureFrameBytes run) and the HAL-side reader
// (EnhancedAudio::checkInfo, the code TGLDmicDriver openKernel runs). No
// kernel or CoreAudio headers, so it builds under the Command Line Tools:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_interface.cpp -o /tmp/host_interface
#include "TGLDmicShared.h"
#include "InterfaceInfo.hpp"
#include "MsiDmicProfile.hpp"
#include "../hal/EnhancedAudio.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#ifdef NDEBUG
#error "host_interface relies on assert(); build without NDEBUG"
#endif
using namespace EnhancedAudio;
using InterfaceInfo::Inputs;

// The kext's TGLDmicUserClient::sGetInfo, minus the IOKit plumbing: fills the
// reply by name from the same functions the kext calls.
static void fillInfo(const Inputs &in, uint32_t stateBits, uint64_t out[kTGLDmicInfoCount]) {
    out[kTGLDmicInfoVersion]    = kTGLDmicInterfaceVersion;
    out[kTGLDmicInfoState]      = stateBits;
    out[kTGLDmicInfoRate]       = 48000;      // TGLDmic::kRate (Capture.cpp static_asserts MsiDmic::rate)
    out[kTGLDmicInfoChannels]   = InterfaceInfo::channels(in);
    out[kTGLDmicInfoRingBytes]  = 65536;      // TGLDmic::kRingBytes
    out[kTGLDmicInfoFrameBytes] = InterfaceInfo::frameBytes(in);
    out[kTGLDmicInfoProfile]    = InterfaceInfo::profileId(in);
    out[kTGLDmicInfoCaps]       = InterfaceInfo::capabilityBits(in);
}

int main() {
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
    // Profile ids are interface values: 1 and 2 stay reserved, MSI stays 3.
    static_assert(kTGLDmicProfileNone == 0 && kTGLDmicProfileLegacy == 1 && kTGLDmicProfileAcer == 2 &&
                  kTGLDmicProfileMsi == 3, "profile ids");
    static_assert(kTGLDmicCapCaptureReady == 1u && kTGLDmicCapPendingIpc3 == 2u &&
                  kTGLDmicCapFirmwareOk == 4u && kTGLDmicCapFirmwareFail == 8u, "cap bits");

    // --- field values ----------------------------------------------------------
    // The MSI service before the firmware check, after a match, after a mismatch.
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script");
    const Inputs msi    {true,  MsiDmic::ipc3ScriptAvailable, InterfaceInfo::kFwUnchecked};
    const Inputs msiOk  {true,  MsiDmic::ipc3ScriptAvailable, InterfaceInfo::kFwVerified};
    const Inputs msiBad {true,  MsiDmic::ipc3ScriptAvailable, InterfaceInfo::kFwRejected};
    // A build without an IPC3 script (msiCaptureReady false): pending.
    const Inputs noScr   {true, false, InterfaceInfo::kFwUnchecked};
    const Inputs noScrOk {true, false, InterfaceInfo::kFwVerified};
    const Inputs noScrBad{true, false, InterfaceInfo::kFwRejected};
    // An unmatched board (PCI-only observer).
    const Inputs adlObs {false, false, InterfaceInfo::kFwUnchecked};
    // MSI: 2ch / 8-byte S32_LE frames from MsiDmicProfile.hpp.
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

    // An unmatched board reports no profile and no capability, and never one of
    // the reserved profile ids.
    assert(InterfaceInfo::profileId(adlObs) == kTGLDmicProfileNone);
    assert(InterfaceInfo::capabilityBits(adlObs) == 0);
    for (const Inputs *in : {&msi, &msiOk, &msiBad, &noScr, &noScrOk, &noScrBad, &adlObs}) {
        const uint32_t p = InterfaceInfo::profileId(*in);
        assert(p != kTGLDmicProfileLegacy && p != kTGLDmicProfileAcer);
        assert(InterfaceInfo::channels(*in) == 2 && InterfaceInfo::frameBytes(*in) == 8);
    }
    // --- HAL reader over the replies the kext would send ------------------------
    uint64_t info[kTGLDmicInfoCount];
    fillInfo(msiOk, kTGLDmicStateService, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);       // matching version: MSI compatible
    fillInfo(noScr, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);
    fillInfo(msiOk, kTGLDmicStateService | kTGLDmicStateDspUp | kTGLDmicStateStreaming, info);
    assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::Ok);
    // A mismatched version is rejected as a version mismatch, even when every
    // other field is valid.
    for (const Inputs *in : {&msi, &msiOk}) {
        for (uint64_t v : {uint64_t(0), uint64_t(1), uint64_t(2), uint64_t(kTGLDmicInterfaceVersion) + 1,
                           uint64_t(kTGLDmicInterfaceVersion) + 100}) {
            fillInfo(*in, kTGLDmicStateService, info);
            info[kTGLDmicInfoVersion] = v;
            assert(checkInfo(info, kTGLDmicInfoCount) == InfoStatus::VersionMismatch);
        }
    }
    // The version is checked before the reply size: a version-1 reply (6
    // scalars) is reported as a version mismatch, not as malformed data.
    fillInfo(msiOk, kTGLDmicStateService, info);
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
