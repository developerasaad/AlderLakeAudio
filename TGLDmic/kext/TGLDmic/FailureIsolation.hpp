// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Pure, hardware-free failure isolation for every TGLDmic profile (legacy
// TGL/CML, Acer A515-57, MSI Modern 14 C12MO). Task 10.4, Requirements 9.8,
// 9.9, 12.3.
//
// What this header fixes in place, so that a failed DMIC bring-up leaves the
// controller as AppleHDA had it:
//   * the register sequences that claim and release the two DMIC descriptors
//     (capture SD[ISS-1], loader SD[ISS+OSS-1] on MSI). A claim records what it
//     changed (PROCEN bit, SPIBE bit, SPIB value, descriptor programming) and
//     the release puts back exactly that, by read-modify-write of the own bit
//     from a fresh read (Claim, claimLoader, claimCapture, releaseClaim);
//   * the DSP clock/power gating change and its bit-only restore (Gating);
//   * the order of a teardown after a failure or a last stop (unwind): a
//     descriptor whose DMA does not stop keeps its programming and its memory
//     (quarantine, until reboot), but the DSP is still powered down, the gating
//     bits still go back and the power request is always dropped;
//   * the terminal failure state reported through getInfo
//     (kTGLDmicStateFailed) and the registry (Status, recordStart);
//   * the time bound of one start attempt (startWorstUs).
//
// The kext calls these templates with a backend whose r32/w32/w16/w8 are
// TGLDmic's guarded accessors (every write still goes through HdaAccess) and
// whose poll is TGLDmic::pollHda. tests/host_failure_isolation.cpp runs the same
// templates against a fake register model of the shared controller.
// Only <stdint.h>, Regs.hpp, HdaAccess.hpp and Lifecycle.hpp; compiles in the
// kernel and on the host.
#pragma once
#include <stdint.h>
#include "Regs.hpp"
#include "HdaAccess.hpp"
#include "Lifecycle.hpp"

namespace FailureIsolation {

// ---- Register backend ------------------------------------------------------
// R must provide:
//   uint32_t r32(uint32_t off)                    BAR0 read
//   void w32/w16/w8(uint32_t off, value)          BAR0 write (guarded, may be dropped)
//   bool poll(uint32_t off, uint32_t mask, uint32_t want, uint32_t timeoutUs)
//   uint32_t cfgRead32(uint32_t off), void cfgWrite32(uint32_t off, uint32_t v)   PCI config (gating only)
constexpr uint32_t kSdSts = 0x03, kSdStsMask = 0x1C;   // BCIS | FIFOE | DESE (W1C)
constexpr uint16_t kLoaderFormat = 0x40;

// RUN off (fast poll, then the stalled-DMA drain), STS cleared, SRST pulse.
// Bounds: Lifecycle::dmaStopWorstUs. False means the engine did not stop or
// did not reset: the descriptor is stuck and may still address its memory.
template <class R> bool stopReset(R &r, uint32_t sd) {
    r.w32(sd, r.r32(sd) & ~(HDA::SD_CTL_RUN | HdaAccess::kSdCtlIntMask));
    if (!r.poll(sd, HDA::SD_CTL_RUN, 0, Lifecycle::kRunClearFastUs) &&
        !r.poll(sd, HDA::SD_CTL_RUN, 0, Lifecycle::kRunClearDrainUs)) return false;
    r.w8(sd + kSdSts, kSdStsMask);
    r.w32(sd, r.r32(sd) | HDA::SD_CTL_SRST);
    if (!r.poll(sd, HDA::SD_CTL_SRST, HDA::SD_CTL_SRST, Lifecycle::kStreamResetUs)) return false;
    r.w32(sd, r.r32(sd) & ~HDA::SD_CTL_SRST);
    return r.poll(sd, HDA::SD_CTL_SRST, 0, Lifecycle::kStreamResetUs);
}

// Capability offsets the claim needs (0 if absent).
struct Caps { uint32_t pp, spb; };

// What one descriptor claim changed.
struct Claim {
    uint32_t index {HdaAccess::kNone};
    bool procenSet {false};      // PPCTL.PROCEN[index] was 0 and we set it
    bool spibeChanged {false};   // SPBFCCTL.SPIBE[index] written by us
    uint32_t spibeSaved {0};     // SPBFCCTL before the change (only bit `index` is used)
    bool spibWritten {false};    // SPIB[index] written by us
    uint32_t spibSaved {0};      // SPIB[index] before the write
    bool programmed {false};     // CTL tag and BDL pointers written
    bool stuck {false};          // release could not stop/reset it: left as is, memory retained
    constexpr bool active() const { return index != HdaAccess::kNone; }
};

namespace detail {
constexpr uint32_t spbFcctl(const Caps &c) { return c.spb + HdaAccess::kSpbFcctl; }
constexpr uint32_t spib(const Caps &c, uint32_t idx) { return c.spb + HdaAccess::kSpibBase + HdaAccess::kSpibStride * idx; }
template <class R> void decouple(R &r, const Caps &c, Claim &cl) {
    const uint32_t ppctl = c.pp + HDA::PP_PPCTL, bit = 1u << cl.index, v = r.r32(ppctl);
    cl.procenSet = !(v & bit);
    if (cl.procenSet) r.w32(ppctl, v | bit);
}
template <class R> void program(R &r, uint32_t sd, uint32_t tag, uint32_t cbl, uint16_t fmt, uint16_t lvi, uint64_t bdl) {
    r.w32(sd, (r.r32(sd) & ~HdaAccess::kSdCtlTagMask) | (tag << HDA::SD_CTL_TAG_SHIFT));
    r.w32(sd + HDA::SD_CBL, cbl);
    r.w16(sd + HDA::SD_FMT, fmt);
    r.w16(sd + HDA::SD_LVI, lvi);
    r.w32(sd + HDA::SD_BDPL, (uint32_t)bdl);
    r.w32(sd + HDA::SD_BDPU, (uint32_t)(bdl >> 32));
}
}

// DSP code loader (hda_cl_stream_prepare): decouple, stop/reset, program the
// loader BDL at `bdl` (lvi = entries - 1; task 8.6 hardware fix: the firmware
// buffer is scatter-gather, DmaSg::build, 2..256 entries), then SPIB enable
// with the full size. Same register order and registers as the base. False if
// the stop/reset failed (the claim stays active, so the caller's release
// decides whether the descriptor is stuck).
template <class R> bool claimLoader(R &r, const Caps &c, Claim &cl, uint32_t idx, uint32_t tag,
                                    uint32_t fwBytes, uint64_t bdl, uint16_t lvi) {
    cl = Claim{};
    cl.index = idx;
    const uint32_t sd = HdaAccess::sdOffset(idx);
    detail::decouple(r, c, cl);
    if (!stopReset(r, sd)) return false;
    r.w32(sd + HDA::SD_BDPL, 0); r.w32(sd + HDA::SD_BDPU, 0);
    cl.programmed = true;
    detail::program(r, sd, tag, fwBytes, kLoaderFormat, lvi, bdl);
    if (c.spb) {
        cl.spibeSaved = r.r32(detail::spbFcctl(c));
        cl.spibSaved = r.r32(detail::spib(c, idx));
        r.w32(detail::spbFcctl(c), cl.spibeSaved | (1u << idx)); cl.spibeChanged = true;
        r.w32(detail::spib(c, idx), fwBytes);                     cl.spibWritten = true;
    }
    return true;
}

// Capture descriptor: decouple, SPIB off, stop/reset, program the ring BDL.
template <class R> bool claimCapture(R &r, const Caps &c, Claim &cl, uint32_t idx, uint32_t tag,
                                     uint32_t ringBytes, uint16_t fmt, uint16_t lvi, uint64_t bdl) {
    cl = Claim{};
    cl.index = idx;
    const uint32_t sd = HdaAccess::sdOffset(idx);
    detail::decouple(r, c, cl);
    if (c.spb) {
        cl.spibeSaved = r.r32(detail::spbFcctl(c));
        r.w32(detail::spbFcctl(c), cl.spibeSaved & ~(1u << idx)); cl.spibeChanged = true;
    }
    if (!stopReset(r, sd)) return false;
    r.w32(sd + HDA::SD_BDPL, 0); r.w32(sd + HDA::SD_BDPU, 0);
    cl.programmed = true;
    detail::program(r, sd, tag, ringBytes, fmt, lvi, bdl);
    return true;
}

// Put back what the claim changed, own bits only, each from a fresh read.
// Call after the descriptor was stopped and reset. Clears the claim.
template <class R> void releaseBits(R &r, const Caps &c, Claim &cl) {
    if (!cl.active()) return;
    const uint32_t idx = cl.index, bit = 1u << idx, sd = HdaAccess::sdOffset(idx);
    if (c.spb && cl.spibWritten) r.w32(detail::spib(c, idx), cl.spibSaved);
    if (c.spb && cl.spibeChanged) {
        const uint32_t v = r.r32(detail::spbFcctl(c));
        r.w32(detail::spbFcctl(c), HdaAccess::restoreBits(v, cl.spibeSaved, bit));
    }
    if (cl.programmed) {
        r.w32(sd + HDA::SD_BDPL, 0); r.w32(sd + HDA::SD_BDPU, 0);
        r.w32(sd, r.r32(sd) & ~HdaAccess::kSdCtlTagMask);
    }
    if (cl.procenSet) {
        const uint32_t ppctl = c.pp + HDA::PP_PPCTL;
        r.w32(ppctl, HdaAccess::clearBits(r.r32(ppctl), bit));
    }
    cl = Claim{};
}

// Stop/reset then releaseBits. A stuck descriptor keeps everything (its
// PROCEN bit too: clearing it would hand a possibly running engine back to the
// HDA link) and is marked stuck; the caller quarantines and keeps the memory.
template <class R> bool releaseClaim(R &r, const Caps &c, Claim &cl) {
    if (!cl.active()) return true;
    if (!stopReset(r, HdaAccess::sdOffset(cl.index))) { cl.stuck = true; return false; }
    releaseBits(r, c, cl);
    return true;
}

// ---- DSP clock/power gating (audit K11) --------------------------------------
struct Gating {
    bool off {false};
    uint32_t savedCgctl {0}, savedPgctl {0}, savedEm2 {0};
};
// Gating off for the DSP session: CGCTL.ADSPDCGE clear, EM2.L1SEN clear,
// PGCTL.ADSPPGD set, each from a fresh read. A second call keeps the first save.
template <class R> bool gatingOff(R &r, Gating &g) {
    if (g.off) return false;
    g.off = true;
    g.savedCgctl = r.cfgRead32(HdaAccess::kPciCgctl);
    g.savedPgctl = r.cfgRead32(HdaAccess::kPciPgctl);
    g.savedEm2 = r.r32(HdaAccess::kEm2);
    r.cfgWrite32(HdaAccess::kPciCgctl, HdaAccess::clearBits(g.savedCgctl, HdaAccess::kPciCgctlAdspdcge));
    r.w32(HdaAccess::kEm2, HdaAccess::clearBits(g.savedEm2, HdaAccess::kEm2L1sen));
    r.cfgWrite32(HdaAccess::kPciPgctl, HdaAccess::setBits(g.savedPgctl, HdaAccess::kPciPgctlAdsppgd));
    return true;
}
// Only the three own bits go back, each from a fresh read; a register that
// reads all-ones (function gone) is skipped instead of being written with ones.
template <class R> bool gatingRestore(R &r, Gating &g) {
    if (!g.off) return false;
    g.off = false;
    const uint32_t pg = r.cfgRead32(HdaAccess::kPciPgctl), em2 = r.r32(HdaAccess::kEm2),
                   cg = r.cfgRead32(HdaAccess::kPciCgctl);
    if (pg != UINT32_MAX) r.cfgWrite32(HdaAccess::kPciPgctl, HdaAccess::restoreBits(pg, g.savedPgctl, HdaAccess::kPciPgctlAdsppgd));
    if (em2 != UINT32_MAX) r.w32(HdaAccess::kEm2, HdaAccess::restoreBits(em2, g.savedEm2, HdaAccess::kEm2L1sen));
    if (cg != UINT32_MAX) r.cfgWrite32(HdaAccess::kPciCgctl, HdaAccess::restoreBits(cg, g.savedCgctl, HdaAccess::kPciCgctlAdspdcge));
    return true;
}

// ---- Teardown after a failure or the last stop -------------------------------
// What the session holds when it ends.
struct Held {
    bool quarantined;   // an earlier failure quarantined a DMA: its descriptor and memory are never touched again
    bool capture;       // capture descriptor claimed (TGLDmic::captureOwned)
    bool loader;        // loader descriptor claimed (inside bootDsp only)
    bool captureDma;    // per-session capture DMA memory allocated (page table, BDL)
    bool loaderDma;     // loader DMA memory allocated (firmware copy, BDL)
    bool dsp;           // DSP core powered or owned by this driver
    bool gating;        // DSP clock/power gating bits changed
    bool power;         // the IOPM power request is held
};
enum class DspOff : uint8_t { Off, Lost, Stuck };   // Lost: unreachable or died under us; Stuck: CPA did not clear
struct Unwound {
    bool captureStuck {false}, loaderStuck {false};
    DspOff dsp {DspOff::Off};
    bool dspTouched {false}, gatingRestored {false}, powerReleased {false};
    constexpr bool quarantine() const { return captureStuck || loaderStuck || dsp != DspOff::Off; }
};
// Ops must provide:
//   bool stopCapture()       bounded: IPC trigger-stop, stop/reset, PCM_FREE + teardown, releaseBits. false = stuck
//   bool stopLoader()        bounded: RUN clear wait, releaseClaim. false = stuck
//   DspOff dspOff()          core 0 stalled, reset, SPA cleared, CPA polled (and DEVC handed back)
//   void restoreGating()     gatingRestore (and DEVC on the Shared policy)
//   void releaseCaptureDma(), void releaseLoaderDma()
//   void releasePower()      drop the IOPM request: AppleHDAController may idle again
// Order: descriptors first (DMA must stop before the DSP and before memory is
// freed), then the DSP, then the shared gating bits, then memory, then power.
// Rules: a quarantined or stuck descriptor and its memory are left alone; the
// DSP, the gating bits and the power request are restored in every case.
template <class Ops> Unwound unwind(Ops &ops, const Held &h) {
    Unwound u {};
    if (!h.quarantined) {
        if (h.capture) u.captureStuck = !ops.stopCapture();
        if (h.loader) u.loaderStuck = !ops.stopLoader();
    }
    if (h.dsp) { u.dsp = ops.dspOff(); u.dspTouched = true; }
    if (h.gating) { ops.restoreGating(); u.gatingRestored = true; }
    if (!h.quarantined) {
        if (h.captureDma && !u.captureStuck) ops.releaseCaptureDma();
        if (h.loaderDma && !u.loaderStuck) ops.releaseLoaderDma();
    }
    if (h.power) { ops.releasePower(); u.powerReleased = true; }
    return u;
}

// ---- Terminal state (Requirement 12.3) ----------------------------------------
// One explicit client start is one attempt: no step retries on its own beyond
// the fixed fallbacks of the base (one core-0-only power-up, one drain poll),
// nothing restarts a failed bring-up from a timer, and every wait is bounded
// (startWorstUs). After a failure the driver stays failed:
//   * until the next explicit client start (kTGLDmicMethodStart from the HAL)
//     for an ordinary failure, which is what the base already did;
//   * until reboot when a DMA was quarantined or the MSI access guard refused a
//     write, which is also what the base already did (the start gate refuses
//     with NotReady, bootDsp and startService refuse on guardRejects);
//   * until reboot when TGLDmic::start could not create the gate or timer of
//     an on-demand service: the service is never registered (recordLatch).
enum class Phase : uint8_t { None, Power, Boot, Pipeline, Stop, Latched };
constexpr const char *phaseName(Phase p) {
    switch (p) {
        case Phase::None:     return "none";
        case Phase::Power:    return "power request not granted / controller not usable";
        case Phase::Boot:     return "DSP boot";
        case Phase::Pipeline: return "capture pipeline";
        case Phase::Stop:     return "stop";
        case Phase::Latched:  return "until reboot: DMA quarantined, access guard refusal or service not registered";
    }
    return "unknown";
}
struct Status {
    bool failed {false};       // the last attempt failed (cleared by the next successful start)
    bool latched {false};      // failed until reboot
    Phase phase {Phase::None};
    uint32_t attempts {0};     // explicit starts that reached the bring-up
    uint32_t failures {0};
    uint32_t refusedLatched {0};   // explicit starts refused because of the latch
};
constexpr uint32_t kAttemptsPerStart = 1;

constexpr Phase phaseOf(Lifecycle::StartResult r) {
    return r == Lifecycle::StartResult::PowerFailed ? Phase::Power
         : r == Lifecycle::StartResult::BootFailed ? Phase::Boot
         : r == Lifecycle::StartResult::PipelineFailed ? Phase::Pipeline : Phase::None;
}
// `latchNow`: a quarantine or an MSI guard rejection exists after this start.
inline void recordStart(Status &s, const Lifecycle::StartOutcome &o, bool latchNow) {
    if (o.gate != Lifecycle::Gate::Proceed) {
        if (latchNow) { s.latched = s.failed = true; s.phase = Phase::Latched; ++s.refusedLatched; }
        return;
    }
    if (o.result == Lifecycle::StartResult::Joined) return;
    ++s.attempts;
    if (o.result == Lifecycle::StartResult::Streaming && !latchNow) {
        s.failed = s.latched;
        if (!s.latched) s.phase = Phase::None;
        return;
    }
    ++s.failures;
    s.failed = true;
    s.phase = latchNow ? Phase::Latched : phaseOf(o.result);
    s.latched = s.latched || latchNow;
}
// A stop or a sleep that quarantined (DMA did not stop, DSP did not power down).
inline void recordLatch(Status &s) { s.latched = s.failed = true; s.phase = Phase::Latched; }
constexpr bool failedBit(const Status &s, bool latchNow) { return s.failed || s.latched || latchNow; }

// ---- Time bound of one attempt ------------------------------------------------
// The polls of holdPower, bootDsp and startService. DspBoot.cpp and Capture.cpp
// use these constants, so the bound is computed from the code that runs.
constexpr uint32_t kPowerGrantUs     = 3000000;   // holdPower: grant + D0 + CRST
constexpr uint32_t kCorePollUs       = 50000;     // corePowerUp/coreRun/corePowerDown polls
constexpr uint32_t kCorePowerUpPolls = 2;         // all cores, then core 0 only (base fallback)
constexpr uint32_t kRomIpcAckUs      = 500000;
constexpr uint32_t kRomInitUs        = 300000;
constexpr uint32_t kFwLoadTraceUs    = 3000000;   // FSR trace until FW_ENTERED or HALTED
constexpr uint32_t kFwEnteredUs      = 1000;
constexpr uint32_t kFwReadyUs        = 1000000;
constexpr uint32_t kLoaderRunClearUs = 20000;
constexpr uint32_t kCaptureRunUs     = 5000;
constexpr uint32_t kDpibProgressUs   = 200000;    // 100 x 2 ms
constexpr uint32_t kStartBudgetUs    = 60000000;  // one start attempt returns to the HAL within 60 s

constexpr uint32_t bootWorstUs() {
    return kCorePowerUpPolls * kCorePollUs + kCorePollUs + kRomIpcAckUs + kRomInitUs + kFwLoadTraceUs +
           kFwEnteredUs + kFwReadyUs + kLoaderRunClearUs + Lifecycle::dmaStopWorstUs() + 2 * kCorePollUs;
}
// setup/start: messages replayed on the way up; stop/teardown: the rollback.
constexpr uint32_t startWorstUs(uint32_t setupMsgs, uint32_t startMsgs, uint32_t stopMsgs, uint32_t teardownMsgs) {
    return kPowerGrantUs + bootWorstUs() + Lifecycle::dmaStopWorstUs() +
           (setupMsgs + startMsgs) * Lifecycle::kIpcReplyTimeoutUs + kCaptureRunUs + kDpibProgressUs +
           (stopMsgs + teardownMsgs) * Lifecycle::kIpcReplyTimeoutUs + Lifecycle::dmaStopWorstUs() +
           2 * kCorePollUs;
}
constexpr bool startFitsBudget(uint32_t setupMsgs, uint32_t startMsgs, uint32_t stopMsgs, uint32_t teardownMsgs) {
    return Lifecycle::kPollOverheadFactor * uint64_t(startWorstUs(setupMsgs, startMsgs, stopMsgs, teardownMsgs)) <=
           kStartBudgetUs;
}

}  // namespace FailureIsolation
