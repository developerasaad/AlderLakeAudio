// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Pure, hardware-free per-profile capture parameters (task 8.5, real trace).
//
// Capture.cpp takes everything profile-specific that it writes to the
// controller or the DSP from here:
//   * the SD_FMT word prepareCaptureStream programs (geometry().hdaFormat);
//   * the STREAM_PCM_PARAMS fields replay() patches at runtime
//     (patchPcmParams: host page-table address, pages, ring bytes, stream tag
//     and channels, host period bytes);
//   * the IPC3 script of each on-demand service (kAcerScript, kMsiScript).
// tests/host_msi_script.cpp checks the MSI values here without a kernel build.
// Only <stdint.h> and the profile headers; compiles in the kernel and on the host.
#pragma once
#include <stdint.h>
#include "IpcReplay.hpp"
#include "AcerDmicProfile.hpp"
#include "MsiDmicProfile.hpp"

// IPC3 message script of one on-demand capture profile (task 8.6). The Acer and
// MSI services share one start/stop/finish implementation parameterized by this
// descriptor. A profile without a captured script has null arrays: available()
// is false and the service refuses before any DSP/HDA write.
struct DmicServiceScript {
    const char *tag;                                  // log prefix ("acer", "msi")
    const IpcMsg *setup;    uint32_t setupCount;      // pipeline/DAI/PCM_PARAMS
    const IpcMsg *start;    uint32_t startCount;      // STREAM_TRIG_START
    const IpcMsg *stop;     uint32_t stopCount;       // [0] TRIG_STOP, [1] PCM_FREE
    const IpcMsg *teardown; uint32_t teardownCount;   // COMP/BUFFER/PIPE_FREE
    const char *phaseSetup, *phaseStart, *phaseStop, *phaseFree, *phaseTeardown;
    constexpr bool available() const {
        return setup && setupCount && start && startCount && stop && stopCount >= 2 &&
               teardown && teardownCount;
    }
};

namespace CaptureProfile {

template <class T, uint32_t N> constexpr uint32_t count(const T (&)[N]) { return N; }

// --- Which profile a capture runs with ---------------------------------------
// Same precedence as the kext flags: adlCapture (Acer one-shot or service),
// then msiService, else the legacy TGL/CML path. The one-profile rule
// (Requirement 7.3) keeps adlCapture and msiService from both being true.
enum class Kind : uint8_t { Legacy, Acer, Msi };
constexpr Kind kind(bool adlCapture, bool msiService) {
    return adlCapture ? Kind::Acer : msiService ? Kind::Msi : Kind::Legacy;
}

// --- HDA stream format word (SD_FMT) -----------------------------------------
// HDA spec stream format layout (Linux include/sound/hda_verbs.h AC_FMT_*):
// bit 14 BASE (0 = 48 kHz), 13:11 MULT, 10:8 DIV, 6:4 BITS, 3:0 CHAN = n - 1.
constexpr uint16_t kFmtBits32 = 4;                 // AC_FMT_BITS_32 >> 4
constexpr uint16_t sdFmt48k(uint16_t bitsCode, uint32_t channels) {
    return uint16_t((uint32_t(bitsCode) << 4) | ((channels - 1u) & 0xFu));
}

// --- Host stream geometry ----------------------------------------------------
struct Geometry {
    uint32_t channels, frameBytes, ringBytes, periodBytes;
    uint16_t hdaFormat;
};
constexpr uint32_t kPageBytes = 4096;
constexpr uint32_t pages(const Geometry &g) { return g.ringBytes / kPageBytes; }

// Legacy TGL/CML (HP EliteBook trace, IpcReplay.hpp): S32_LE 4ch.
constexpr Geometry kLegacy {4, 16, 65536, 16384, sdFmt48k(kFmtBits32, 4)};
constexpr Geometry kAcer {AcerDmic::channels, AcerDmic::frameBytes, AcerDmic::ringBytes,
                          AcerDmic::periodBytes, AcerDmic::hdaFormat};
constexpr Geometry kMsi {MsiDmic::channels, MsiDmic::frameBytes, MsiDmic::ringBytes,
                         MsiDmic::periodBytes, MsiDmic::hdaFormat};
constexpr Geometry geometry(Kind k) {
    return k == Kind::Msi ? kMsi : k == Kind::Acer ? kAcer : kLegacy;
}
static_assert(kLegacy.hdaFormat == 0x0043, "legacy 48k / 32-bit / 4ch");
static_assert(kMsi.hdaFormat == sdFmt48k(kFmtBits32, MsiDmic::channels) && kMsi.hdaFormat == 0x0041,
              "MSI SD_FMT must be 48k / 32-bit / 2ch");
static_assert(kAcer.hdaFormat == sdFmt48k(kFmtBits32, AcerDmic::channels), "Acer SD_FMT 48k / 32-bit / 2ch");
static_assert(kMsi.frameBytes == kMsi.channels * 4 && kAcer.frameBytes == kAcer.channels * 4 &&
              kLegacy.frameBytes == kLegacy.channels * 4, "S32_LE containers");
// Capture.cpp allocates one ring, one page table page and one BDL for every
// profile, and its BDL has ringBytes / periodBytes entries.
static_assert(kMsi.ringBytes == kLegacy.ringBytes && kAcer.ringBytes == kLegacy.ringBytes &&
              kMsi.periodBytes == kLegacy.periodBytes && kAcer.periodBytes == kLegacy.periodBytes,
              "one ring/period geometry for every profile");
static_assert(pages(kMsi) * 5 / 2 <= kPageBytes, "page table fits one page");

// --- STREAM_PCM_PARAMS runtime patch -------------------------------------------
// The fields Linux fills from the host stream at hw_params time
// (sof_pcm_hw_params / hda_dsp_stream_hw_params): the host page table address
// (32-bit, checked below 4 GB by the caller), its page count, the ring size,
// the stream tag with the channel count, and the host period. Every other word
// is sent as captured. Returns false (buf unchanged) for a message too short to
// carry the fields.
inline bool patchPcmParams(uint32_t *buf, uint32_t words, const Geometry &g,
                           uint32_t pageTableAddr, uint32_t streamTag) {
    if (!buf || words <= kPcmParamPeriod || streamTag == 0 || streamTag > 15) return false;
    buf[kPcmParamPhy] = pageTableAddr;
    buf[kPcmParamPages] = pages(g);
    buf[kPcmParamSize] = g.ringBytes;
    buf[kPcmParamTagCh] = (g.channels << 16) | streamTag;
    buf[kPcmParamPeriod] = g.periodBytes;
    return true;
}

// --- Service scripts -------------------------------------------------------------
constexpr DmicServiceScript kAcerScript = {
    "acer",
    AcerDmic::setup, count(AcerDmic::setup), AcerDmic::start, count(AcerDmic::start),
    AcerDmic::stop, count(AcerDmic::stop), AcerDmic::teardown, count(AcerDmic::teardown),
    "acer-service-setup", "acer-service-start", "acer-service-stop", "acer-service-free", "acer-service-teardown",
};
// MSI: the arrays from the owner's Linux trace (MsiDmicProfile.hpp), never the
// Acer ones, even though the words are the same.
constexpr DmicServiceScript kMsiScript = {
    "msi",
    MsiDmic::setup, count(MsiDmic::setup), MsiDmic::start, count(MsiDmic::start),
    MsiDmic::stop, count(MsiDmic::stop), MsiDmic::teardown, count(MsiDmic::teardown),
    "msi-service-setup", "msi-service-start", "msi-service-stop", "msi-service-free", "msi-service-teardown",
};
static_assert(kAcerScript.available(), "Acer service script must be complete");
static_assert(kMsiScript.available() == MsiDmic::ipc3ScriptAvailable,
              "MsiDmic::ipc3ScriptAvailable must match the wired MSI service script");

}  // namespace CaptureProfile
