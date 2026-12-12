// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Pure, hardware-free sleep/wake transitions for every TGLDmic profile (legacy
// TGL/CML, Acer A515-57, MSI Modern 14 C12MO). Task 10.3, Requirements 9.6, 9.7.
//
// How the kext reaches this code (Capture.cpp, TGLDmic.cpp):
//   * TGLDmic is an IOPM child of the HDA driver object (AppleHDAController on
//     the MSI target), which is itself the IOPM child of the HDEF IOPCIDevice.
//     IOKit lowers a child's power before its parent's setPowerState runs and
//     waits for the child's acknowledgement. When system sleep takes the HDA
//     driver's power away while TGLDmic holds state 1, TGLDmic::setPowerState(0)
//     runs first, sets the "power loss pending" flag, and runs powerLost() below
//     on the TGLDmic command gate. It returns kIOPMAckImplied only after that.
//     So capture DMA is stopped and the DSP is off before AppleHDAController
//     changes the controller's power state, and before the PCI function leaves D0.
//   * Wake needs no hardware action. TGLDmic releases its power hold while
//     quiescing, so it gets no setPowerState call at wake. The next client start
//     asks for power again, and the first grant after a loss is counted by
//     powerGranted() (no hardware access). Because powerLost() marked the
//     firmware as lost, that start goes through the full DSP boot (bootDsp,
//     with the MSI SHA-256, GPROCEN and DEVC checks).
//   * Guard<Ops> wraps the Lifecycle.hpp start/stop adapter, so
//     Lifecycle::clientStart / clientStop honour the sleep state.
//
// tests/host_sleepwake.cpp drives the same templates with a recording backend.
// Only <stdint.h> and Lifecycle.hpp; compiles in the kernel and on the host.
#pragma once
#include <stdint.h>
#include "Lifecycle.hpp"

namespace SleepWake {

// --- Which configurations take part ----------------------------------------
// Inactive: no CoreAudio service (MSI read-only observer, PCI-only observer,
//   boot-only experiments). Never joins the power tree, so it gets no callback.
// PendingIpc3: MSI service whose IPC3 script is pending (task 13.3). It never
//   powers the DSP or holds power. Sleep and wake leave it untouched.
// Service: Acer service, MSI service with the script, legacy service.
enum class Mode : uint8_t { Inactive, PendingIpc3, Service };

constexpr Mode mode(const Lifecycle::GateIn &in) {
    return (!in.serviceMode || (in.alderLake && !in.acerService && !in.msiService)) ? Mode::Inactive
         : (in.msiService && !Lifecycle::msiStartAllowed(in.ipc3ScriptAvailable)) ? Mode::PendingIpc3
         : Mode::Service;
}

// --- Sleep state kept by the kext (TGLDmic::sleepState) ---------------------
struct State {
    bool firmwareLost {false};       // the next start must boot the DSP again
    bool streamInvalidated {false};  // a stream was torn down by sleep and not restarted yet
    bool awaitingPower {false};      // power was taken away; cleared by the next grant
    uint32_t clientsAtSleep {0};     // kernel clients that were started at the last sleep
    uint32_t powerLosses {0};        // sleeps handled (power taken while held)
    uint32_t grantsAfterLoss {0};    // first power grants after a loss (wakes seen by a start)
};

// --- Sleep: power is being taken away while TGLDmic holds it ----------------
// Ops must provide:
//   bool captureActive()     pipeline set up or capture DMA owned/running
//   bool dspPowered()        DSP core powered or owned by this driver
//   void stopCapture()       bounded trigger-stop, DMA stop, descriptor release
//   void powerDownDsp()      core 0 off, gating restored (lowest power state)
//   void releasePower()      drop the controller power hold
//   void invalidateStream()  streaming off, stream generation bumped
// Order: stop capture (ignoring the client refcount), then the DSP, then the
// power hold. The client count is remembered, nothing is restarted.
enum class SleepResult : uint8_t {
    Ignored,    // Inactive / PendingIpc3: no access, state unchanged
    Idle,       // nothing was capturing; DSP and power hold released if held
    Quiesced,   // capture was stopped and the stream invalidated
};

template <class Ops>
SleepResult powerLost(Ops &ops, State &s, Mode m, uint32_t clients) {
    if (m != Mode::Service) return SleepResult::Ignored;
    ++s.powerLosses;
    s.awaitingPower = true;
    const bool capturing = ops.captureActive();
    if (capturing) ops.stopCapture();
    if (ops.dspPowered()) ops.powerDownDsp();
    ops.releasePower();
    s.firmwareLost = true;       // the DSP loses its firmware with the controller
    if (capturing || clients) {
        s.streamInvalidated = true;
        s.clientsAtSleep = clients;
        ops.invalidateStream();
    }
    return capturing ? SleepResult::Quiesced : SleepResult::Idle;
}

// --- Wake: the first power grant after a loss --------------------------------
// Called when a start sees its power request granted. No hardware access.
// True once per sleep.
inline bool powerGranted(State &s) {
    if (!s.awaitingPower) return false;
    s.awaitingPower = false;
    ++s.grantsAfterLoss;
    return true;
}

// --- Lifecycle adapter that honours the sleep state -------------------------
// Wraps a Lifecycle.hpp Ops, which must also provide:
//   bool powerLossPending()  setPowerState(0) is waiting for the command gate
//   bool captureActive(), bool dspPowered()  as above
// * A start that is running when a sleep request arrives stops before its next
//   step and rolls back, so the waiting sleep handler finds nothing to undo.
// * firmwareRunning() is false after a sleep until bootFirmware() succeeds, so
//   the first start after wake always boots the DSP again (Requirement 9.7).
// * The last stop of a session that sleep already tore down only drops the
//   power request. It makes no controller or DSP access.
template <class Ops>
struct Guard {
    Ops &ops;
    State &s;
    bool streaming() { return ops.streaming(); }
    bool powerUp() { return !ops.powerLossPending() && ops.powerUp(); }
    void releasePower() { ops.releasePower(); }
    bool firmwareRunning() { return !s.firmwareLost && ops.firmwareRunning(); }
    bool bootFirmware() {
        if (ops.powerLossPending() || !ops.bootFirmware()) return false;
        s.firmwareLost = false;
        return true;
    }
    void abandonBoot() { ops.abandonBoot(); }
    void claimDsp() { ops.claimDsp(); }
    bool startPipeline() {
        if (ops.powerLossPending() || !ops.startPipeline()) return false;
        s.streamInvalidated = false;
        s.clientsAtSleep = 0;
        return true;
    }
    void rollback() { ops.rollback(); }
    void finish() {
        if (ops.captureActive() || ops.dspPowered()) ops.finish();
        else ops.releasePower();
        s.streamInvalidated = false;
        s.clientsAtSleep = 0;
    }
};

template <class Ops>
Guard<Ops> guard(Ops &ops, State &s) { return Guard<Ops>{ops, s}; }

// --- Bounded quiesce --------------------------------------------------------
// The sleep handler runs on the PM thread's call into setPowerState. Every
// step is a bounded poll. The constants are the ones the kext uses:
// ipcSend (Lifecycle::kIpcReplyTimeoutUs per message; replay stops at the
// first failure), streamStopReset (Lifecycle::dmaStopWorstUs), and the 50 ms
// DSP polls in corePowerDown (CRST set, CPA clear) plus the CPA re-check in the
// sleep adapter.
constexpr uint32_t kDspPowerPollUs = 50000;
constexpr uint32_t kDspPowerPolls = 3;
constexpr uint32_t kQuiesceBudgetUs = 15000000;   // this driver's budget for one sleep handler

// stopMsgs = the profile's stop list (TRIG_STOP, PCM_FREE); teardownMsgs = its
// COMP/BUFFER/PIPE_FREE list.
constexpr uint32_t quiesceWorstUs(uint32_t stopMsgs, uint32_t teardownMsgs) {
    return Lifecycle::pipelineStopWorstUs(Lifecycle::kTriggerStopMsgs) +
           (stopMsgs - Lifecycle::kTriggerStopMsgs + teardownMsgs) * Lifecycle::kIpcReplyTimeoutUs +
           kDspPowerPolls * kDspPowerPollUs;
}
constexpr bool quiesceFitsBudget(uint32_t stopMsgs, uint32_t teardownMsgs) {
    return stopMsgs >= Lifecycle::kTriggerStopMsgs &&
           Lifecycle::kPollOverheadFactor * quiesceWorstUs(stopMsgs, teardownMsgs) <= kQuiesceBudgetUs;
}

}  // namespace SleepWake
