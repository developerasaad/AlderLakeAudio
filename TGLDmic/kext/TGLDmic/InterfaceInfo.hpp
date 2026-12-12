// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Pure, hardware-free derivation of the getInfo contract fields (task 8.7,
// Requirement 8.10). The layout, the interface version and the flag values
// live in TGLDmicShared.h; this header only decides which values a given
// driver state reports.
//
// The kext's TGLDmic::profileId / capabilityBits / captureChannels /
// captureFrameBytes (Capture.cpp) build an InterfaceInfo::Inputs from their
// member state and return exactly these functions, so tests/host_interface.cpp
// checks the MSI, Acer and legacy values the user client will report without
// a kernel build. Only <stdint.h> and the profile headers; compiles in the
// kernel and on the host.
#pragma once
#include <stdint.h>
#include "TGLDmicShared.h"
#include "AcerDmicProfile.hpp"
#include "MsiDmicProfile.hpp"

namespace InterfaceInfo {

// Legacy Tiger Lake / Comet Lake path: S32_LE 4ch (TGLDmic::kChannels /
// kFrameBytes; Capture.cpp static_asserts the two stay equal).
constexpr uint32_t legacyChannels = 4, legacyFrameBytes = 16;

// Result of the last firmware integrity check (TGLDmic::fwIntegrityState,
// set by verifyFirmwareIntegrity in DspBoot.cpp).
enum FwIntegrity : uint32_t {
    kFwUnchecked = 0,   // no check has run (Acer/legacy paths, or MSI before first boot)
    kFwVerified  = 1,   // SHA-256 matched the profile-pinned hash
    kFwRejected  = 2,   // missing image/pin, size or SHA-256 mismatch: boot refused
};

enum class Family : uint32_t { Unknown, Legacy /* TGL or CML */, AlderLake };

struct Inputs {
    Family family;
    bool msiCandidate;          // MSI PCI + NHLT EP0 identity matched (task 8.3)
    bool msiCaptureReady;       // MsiDmic::ipc3ScriptAvailable (task 8.5)
    bool adlBootOnly;           // Acer A515-57 experimental profile selected
    bool adlService;            // Acer on-demand CoreAudio service (-tgldmicadlsvc)
    uint32_t fwIntegrity;       // FwIntegrity
};

constexpr uint32_t profileId(const Inputs &in) {
    if (in.msiCandidate) return kTGLDmicProfileMsi;
    if (in.family == Family::AlderLake) return in.adlBootOnly ? kTGLDmicProfileAcer : kTGLDmicProfileNone;
    if (in.family == Family::Legacy) return kTGLDmicProfileLegacy;
    return kTGLDmicProfileNone;
}

// MSI profile: PendingIpc3 when the build has no IPC3 script; otherwise
// CaptureReady only once the firmware image matched the pinned SHA-256 (the
// MSI service runs that check in start(), before registerService, and again in
// every bootDsp). Before the check neither bit is set (the HAL publishes
// nothing); after a mismatch FirmwareFail is set. At most one of
// CaptureReady / PendingIpc3, and at most one of FirmwareOk / FirmwareFail, is
// set for any profile.
constexpr uint32_t capabilityBits(const Inputs &in) {
    uint32_t caps = 0;
    if (in.msiCandidate)
        caps |= !in.msiCaptureReady ? kTGLDmicCapPendingIpc3
              : in.fwIntegrity == kFwVerified ? kTGLDmicCapCaptureReady : 0u;
    else if (in.family == Family::AlderLake)
        caps |= in.adlService ? kTGLDmicCapCaptureReady : 0u;   // Acer service: hardware-proven script
    else if (in.family == Family::Legacy)
        caps |= kTGLDmicCapCaptureReady;                         // legacy 4ch capture path
    if (in.fwIntegrity == kFwVerified) caps |= kTGLDmicCapFirmwareOk;
    else if (in.fwIntegrity == kFwRejected) caps |= kTGLDmicCapFirmwareFail;
    return caps;
}

// Ring geometry the HAL must use. MSI and the Acer service deliver S32_LE 2ch
// (8-byte frames); everything else is the legacy S32_LE 4ch (16-byte frames).
constexpr uint32_t channels(const Inputs &in) {
    if (in.msiCandidate) return MsiDmic::channels;
    if (in.adlService) return AcerDmic::channels;
    return legacyChannels;
}
constexpr uint32_t frameBytes(const Inputs &in) {
    if (in.msiCandidate) return MsiDmic::frameBytes;
    if (in.adlService) return AcerDmic::frameBytes;
    return legacyFrameBytes;
}

} // namespace InterfaceInfo
