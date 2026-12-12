// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Pure, hardware-free capture lifecycle shared by every TGLDmic profile (legacy
// TGL/CML, Acer A515-57, MSI Modern 14 C12MO). Task 8.6, Requirements 8.1, 8.3,
// 8.4, 8.12.
//
// The kext's gated entry points (TGLDmic::gatedStart / gatedStop in Capture.cpp)
// run exactly this code: they build a GateIn, call Lifecycle::clientStart /
// clientStop with an adapter whose methods call the real hardware helpers
// (holdPower, bootDsp, pipelineStart, finish*Service, ...). The host test
// tests/host_lifecycle.cpp drives the same templates with a recording backend,
// so refcount, ordering, rollback and the MSI pending-IPC3 guard are verified
// without a DSP. Only <stdint.h>; compiles in the kernel and on the host.
//
// Reference counting is two-level:
//   * the HAL (TGLDmicDriver StartIO/StopIO) counts CoreAudio IO clients and
//     calls the kernel start on the first and the kernel stop on the last;
//   * the kext counts user-client starts here (`clients`). The Acer and MSI
//     on-demand services own one capture descriptor, so they admit one kernel
//     client at a time (Gate::Busy); the legacy path admits several.
// Either way the pipeline is brought up on the first start and torn down on the
// last stop, and every failed bring-up rolls back to the idle state.
#pragma once
#include <stdint.h>

namespace Lifecycle {

// --- MSI IPC3-script guard (Requirements 8.1, 8.12) -------------------------
// The MSI capture bring-up depends on the live-trace IPC3 message script (task
// 13.3). Until it exists the lifecycle must not power or program the DSP: no
// partial or fabricated bring-up.
constexpr bool msiStartAllowed(bool ipc3ScriptAvailable) { return ipc3ScriptAvailable; }

// --- Start gate: decided before any power hold, DSP, HDA or firmware access --
enum class Gate : uint8_t {
    Unsupported,   // not a service, or an Alder Lake board without an opted-in profile
    PendingIpc3,   // MSI service matched but its IPC3 script is pending (task 13.3)
    NotReady,      // quarantined, controller not ready, or stream observation incomplete
    Busy,          // on-demand service already owned by another kernel client
    Proceed,       // go on to the reference-counted bring-up
};

struct GateIn {
    bool serviceMode;            // a CoreAudio service is configured at all
    bool alderLake;              // platformFamily == kPlatformAlderLake
    bool acerService;            // Acer on-demand service (-tgldmicadlsvc)
    bool msiService;             // MSI on-demand service (-tgldmicmsisvc)
    bool ipc3ScriptAvailable;    // MsiDmic::ipc3ScriptAvailable
    bool quarantined;            // captureQuarantined || loaderQuarantined
    bool controllerReady;        // HDA capabilities walked (TGLDmic::ready)
    bool observedEnough;         // stream-usage observation window elapsed
};

// Observation samples required before an on-demand service may claim a stream.
constexpr uint32_t kMinObservedSamples = 15;

constexpr Gate startGate(const GateIn &in, uint32_t clients) {
    if (!in.serviceMode || (in.alderLake && !in.acerService && !in.msiService)) return Gate::Unsupported;
    if (in.msiService && !msiStartAllowed(in.ipc3ScriptAvailable)) return Gate::PendingIpc3;
    const bool onDemand = in.acerService || in.msiService;
    if (onDemand && (in.quarantined || !in.controllerReady || !in.observedEnough)) return Gate::NotReady;
    if (onDemand && clients) return Gate::Busy;
    return Gate::Proceed;
}

// --- Reference-counted bring-up (Requirement 8.1) ---------------------------
// Ops must provide:
//   bool streaming()        capture DMA currently running
//   bool powerUp()          hold controller power, controller registers usable
//   void releasePower()     drop the power hold (rollback of powerUp)
//   bool firmwareRunning()  DSP core up and firmware alive
//   bool bootFirmware()     power the DSP and boot firmware (integrity-gated)
//   void abandonBoot()      rollback of a failed boot (idle DSP, drop power)
//   void claimDsp()         record DSP ownership for the later power-down
//   bool startPipeline()    IPC3 pipeline setup + capture DMA start + trigger
//   void rollback()         rollback of a failed pipeline start (stop + idle)
//   void finish()           last-client teardown: stop pipeline/DMA, idle DSP
// The kext passes SleepWake::Guard<ServiceOps> (SleepWake.hpp), which adds the
// system sleep/wake rules (task 10.3) around these steps.
enum class StartResult : uint8_t {
    NotStarted,      // refused by the gate; nothing touched
    Joined,          // pipeline already streaming; refcount raised only
    Streaming,       // first client: full bring-up succeeded
    PowerFailed,     // controller power/registers unavailable; rolled back
    BootFailed,      // DSP power-up / firmware boot failed; rolled back
    PipelineFailed,  // pipeline or DMA start failed; rolled back
};

// A failed bring-up always rolls back. Every failure branch is reached only
// when no stream is running: either this is the first client, or earlier
// clients are still counted but their stream was torn down by a power loss
// (system sleep, task 10.3). In both cases the idle state is the right one.
template <class Ops>
StartResult start(Ops &ops, uint32_t &clients) {
    if (clients++ > 0 && ops.streaming()) return StartResult::Joined;
    if (!ops.powerUp()) {
        --clients; ops.releasePower();
        return StartResult::PowerFailed;
    }
    if (!ops.firmwareRunning() && !ops.bootFirmware()) {
        --clients; ops.abandonBoot();
        return StartResult::BootFailed;
    }
    ops.claimDsp();
    if (!ops.startPipeline()) {
        --clients; ops.rollback();
        return StartResult::PipelineFailed;
    }
    return StartResult::Streaming;
}

struct StartOutcome { Gate gate; StartResult result; };

// Gate first; on refusal no Ops method is called, so a pending MSI start makes
// no DSP, HDA or firmware access (Requirements 8.1, 8.12).
template <class Ops>
StartOutcome clientStart(Ops &ops, const GateIn &in, uint32_t &clients) {
    const Gate g = startGate(in, clients);
    if (g != Gate::Proceed) return {g, StartResult::NotStarted};
    return {g, start(ops, clients)};
}

// --- Reference-counted teardown (Requirements 8.3, 8.4) ---------------------
enum class StopResult : uint8_t {
    NotRunning,   // no client had started; nothing to do
    StillShared,  // other clients remain; capture keeps running
    TornDown,     // last client: pipeline + DMA stopped, DSP idled, power released
};

template <class Ops>
StopResult clientStop(Ops &ops, uint32_t &clients) {
    if (clients == 0) return StopResult::NotRunning;
    if (--clients != 0) return StopResult::StillShared;
    ops.finish();
    return StopResult::TornDown;
}

// --- 2-second bounded stop (Requirement 8.3) --------------------------------
// The last-client stop issues the IPC trigger-stop, then stops and resets the
// capture DMA descriptor. Each step is a bounded poll; these constants ARE the
// bounds used by TGLDmic::ipcSend and TGLDmic::streamStopReset, so the budget
// below is computed from the code that runs, not from a copy.
constexpr uint32_t kStopBudgetUs      = 2000000;  // Requirement 8.3: 2 s
constexpr uint32_t kIpcReplyTimeoutUs = 500000;   // ipcSend: wait for HIPCIDA.DONE
constexpr uint32_t kRunClearFastUs    = 300;      // streamStopReset: RUN clear, fast path
constexpr uint32_t kRunClearDrainUs   = 20000;    // streamStopReset: stalled-DMA drain
constexpr uint32_t kStreamResetUs     = 300;      // streamStopReset: SRST set, then SRST clear
constexpr uint32_t kTriggerStopMsgs   = 1;        // STREAM_TRIG_STOP before the DMA stop
// Poll loops count nominal delay only; register reads add per-iteration time.
// Require the nominal worst case to fit in half the budget.
constexpr uint32_t kPollOverheadFactor = 2;

constexpr uint32_t dmaStopWorstUs() {
    return kRunClearFastUs + kRunClearDrainUs + 2 * kStreamResetUs;
}
constexpr uint32_t pipelineStopWorstUs(uint32_t triggerStopMsgs) {
    return triggerStopMsgs * kIpcReplyTimeoutUs + dmaStopWorstUs();
}
constexpr bool stopFitsBudget(uint32_t triggerStopMsgs) {
    return kPollOverheadFactor * pipelineStopWorstUs(triggerStopMsgs) <= kStopBudgetUs;
}

// --- Buffer release on the last close (task 13.2, Requirements 8.11, 12.5) ---
// The HAL maps the capture ring through its user client before the kernel
// start, and unmaps it and closes the client after the kernel stop (StopIO,
// closeKernel). So the ring stays allocated while any user client is open (an
// open client may hold the mapping). It is released, with the session
// buffers, when the last client closes, no client is started and no DMA is
// quarantined (a quarantined engine may still address its memory). The next
// mapping allocates a fresh ring (ensureCaptureBuffers).
constexpr bool releaseBuffersOnClose(uint32_t openClients, uint32_t startedClients, bool quarantined) {
    return openClients == 0 && startedClients == 0 && !quarantined;
}

}  // namespace Lifecycle
