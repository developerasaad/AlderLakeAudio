// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// Part of AlderLakeAudio. See LICENSE and NOTICE at the repository root.
// Pure getInfo field derivation for the kext-to-HAL interface. The field layout
// and the flag values live in TGLDmicShared.h; this header only decides which
// values a given driver state reports.
//
// The kext's TGLDmic::profileId / capabilityBits / captureChannels /
// captureFrameBytes (Capture.cpp) build an InterfaceInfo::Inputs from their
// member state and return exactly these functions, so tests/host_interface.cpp
// checks the values the user client will report without a kernel build. Only
// <stdint.h> and the profile header; compiles in the kernel and on the host.
#pragma once
#include <stdint.h>
#include "TGLDmicShared.h"
#include "DmicHardwareProfile.hpp"
namespace InterfaceInfo {
// Result of the last firmware integrity check (TGLDmic::fwIntegrityState,
// set by verifyFirmwareIntegrity in DspBoot.cpp).
enum FwIntegrity : uint32_t {
    kFwUnchecked = 0,   // no check has run (before the first check, or no matched board)
    kFwVerified  = 1,   // SHA-256 matched the profile-pinned hash
    kFwRejected  = 2,   // missing image/pin, size or SHA-256 mismatch: boot refused
};
struct Inputs {
    bool hardwareMatched;       // the full hardware identity gate matched
    bool ipc3ScriptAvailable;   // DmicHardware::ipc3ScriptAvailable
    uint32_t fwIntegrity;       // FwIntegrity
};
constexpr uint32_t profileId(const Inputs &in) {
    return in.hardwareMatched ? kTGLDmicProfileDmicHardware : kTGLDmicProfileNone;
}
// DMIC hardware profile: PendingIpc3 when the build has no IPC3 script; otherwise
// CaptureReady only once the firmware image matched the pinned SHA-256 (the
// capture service runs that check in start(), before registerService, and again in
// every bootDsp). Before the check neither bit is set (the HAL publishes
// nothing); after a mismatch FirmwareFail is set. At most one of
// CaptureReady / PendingIpc3, and at most one of FirmwareOk / FirmwareFail, is
// set. An unmatched board reports no capability.
constexpr uint32_t capabilityBits(const Inputs &in) {
    uint32_t caps = 0;
    if (in.hardwareMatched)
        caps |= !in.ipc3ScriptAvailable ? kTGLDmicCapPendingIpc3
              : in.fwIntegrity == kFwVerified ? kTGLDmicCapCaptureReady : 0u;
    if (in.fwIntegrity == kFwVerified) caps |= kTGLDmicCapFirmwareOk;
    else if (in.fwIntegrity == kFwRejected) caps |= kTGLDmicCapFirmwareFail;
    return caps;
}
// Ring geometry the HAL must use: S32_LE 2ch, 8-byte frames. The kext has no
// other ring format.
constexpr uint32_t channels(const Inputs &) { return DmicHardware::channels; }
constexpr uint32_t frameBytes(const Inputs &) { return DmicHardware::frameBytes; }
} // namespace InterfaceInfo
