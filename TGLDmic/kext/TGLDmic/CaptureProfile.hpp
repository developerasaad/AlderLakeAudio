// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// Part of AlderLakeAudio. See LICENSE and NOTICE at the repository root.
//
// Capture.cpp takes everything profile-specific that it writes to the
// controller or the DSP from here:
//   * the SD_FMT word prepareCaptureStream programs (kCaptureGeometry.hdaFormat);
//   * the STREAM_PCM_PARAMS fields replay() patches at runtime
//     (patchPcmParams: host page-table address, pages, ring bytes, stream tag
//     and channels, host period bytes);
//   * the IPC3 script of the on-demand service (kCaptureScript).
// tests/host_capture_script.cpp checks the values here without a kernel build.
// Only <stdint.h> and the profile headers; compiles in the kernel and on the host.
#pragma once
#include <stdint.h>
#include "IpcReplay.hpp"
#include "DmicHardwareProfile.hpp"
// The service start/stop/finish implementation is parameterized by this
// descriptor. A profile without a captured script has null arrays: available()
// is false and the service refuses before any DSP/HDA write.
struct DmicServiceScript {
    const char *tag;                                  // log prefix ("capture")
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
constexpr Geometry kCaptureGeometry {DmicHardware::channels, DmicHardware::frameBytes, DmicHardware::ringBytes,
                         DmicHardware::periodBytes, DmicHardware::hdaFormat};
static_assert(kCaptureGeometry.hdaFormat == sdFmt48k(kFmtBits32, DmicHardware::channels) && kCaptureGeometry.hdaFormat == 0x0041,
              "capture SD_FMT must be 48k / 32-bit / 2ch");
static_assert(kCaptureGeometry.frameBytes == kCaptureGeometry.channels * 4, "S32_LE containers");
// Capture.cpp allocates one ring, one page table page and one BDL, and its BDL
// has ringBytes / periodBytes entries.
static_assert(kCaptureGeometry.ringBytes == 65536 && kCaptureGeometry.periodBytes == 16384, "64 KiB ring of four 16 KiB periods");
static_assert(pages(kCaptureGeometry) * 5 / 2 <= kPageBytes, "page table fits one page");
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

// --- Service script ----------------------------------------------------------
// The arrays from the owner's Linux trace (DmicHardwareProfile.hpp).
constexpr DmicServiceScript kCaptureScript = {
    "capture",
    DmicHardware::setup, count(DmicHardware::setup), DmicHardware::start, count(DmicHardware::start),
    DmicHardware::stop, count(DmicHardware::stop), DmicHardware::teardown, count(DmicHardware::teardown),
    "capture-service-setup", "capture-service-start", "capture-service-stop", "capture-service-free",
    "capture-service-teardown",
};
static_assert(kCaptureScript.available() == DmicHardware::ipc3ScriptAvailable,
              "DmicHardware::ipc3ScriptAvailable must match the wired capture service script");
}  // namespace CaptureProfile
