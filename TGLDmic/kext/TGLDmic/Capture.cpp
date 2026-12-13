// Phase 3: replay the Linux SOF IPC3 sequence for PCM 6 "DMIC" (pipeline 10) and capture 1 s
// of 4-channel 48 kHz S32_LE audio from the internal mic array into an OSData snapshot.
// Host side mirrors Linux hda_dsp_stream_hw_params() + hda_dsp_pcm_trigger(); all polled.
#include "TGLDmic.hpp"
#include "Regs.hpp"
#include "IpcReplay.hpp"
#include "AcerDmicProfile.hpp"
#include "MsiDmicProfile.hpp"
#include "CaptureProfile.hpp"
#include "EnhancedChecks.hpp"
#include "Lifecycle.hpp"
#include "InterfaceInfo.hpp"
#include "TGLDmicShared.h"
#include <IOKit/IOLib.h>
#include <kern/clock.h>

#define LOG(fmt, ...) logLine(fmt, ##__VA_ARGS__)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

namespace {
constexpr uint32_t SD_CTL_INT_MASK = 0x1C;
constexpr uint32_t VS_DPIB_BASE = 0x1084, VS_DPIB_STRIDE = 0x20;
constexpr uint32_t RING_BYTES = 0x10000, PERIOD_BYTES = 0x4000, PAGES = RING_BYTES / 4096;
constexpr uint16_t FMT_48K_32BIT_4CH = 0x0043;       // BASE 48k, BITS=100 (32), CHAN=3
constexpr uint32_t FRAME_BYTES = 16;                  // 4 ch x 4 bytes
constexpr uint32_t SNAPSHOT_BYTES = 48000 * FRAME_BYTES; // 1 s
constexpr uint32_t CAPTURE_SECONDS = 8, ENV_STEP_BYTES = 4800 * FRAME_BYTES; // envelope: 100 ms steps
}

void TGLDmic::capFail(const char *what, uint32_t value) {
    snprintf(captureResult, sizeof(captureResult), "FAIL %s (0x%08x)", what, value);
    LOG("cap: %s", captureResult);
    captureState = 2;
}

void TGLDmic::ackDspNotification() {
    uint32_t tdr = d32(DSP::HIPCTDR);
    if (tdr == 0xFFFFFFFF || !(tdr & DSP::IPC_BUSY)) return;
    LOG("cap: DSP notification 0x%08x (mbox hdr size %u cmd 0x%08x)", tdr & 0x7FFFFFFF,
        d32(DSP::MBOX_UP), d32(DSP::MBOX_UP + 4));
    dw32(DSP::HIPCTDR, tdr | DSP::IPC_BUSY);                  // W1C
    dw32(DSP::HIPCTDA, d32(DSP::HIPCTDA) | DSP::IPC_DONE);
}

// IPC3 on cAVS 2.5: message in host_box (0xA0000), HIPCIDR = BUSY; DSP sets HIPCIDA.DONE and
// writes the reply {size, cmd, error, ...} back into host_box.
bool TGLDmic::ipcSend(const uint32_t *msg, uint32_t words, uint32_t *reply, uint32_t replyWords) {
    if (!msg || words < 2 || !Enhanced::ipcRequest(words, msg[0]) ||
        replyWords > 64 || (replyWords && !reply) || !dsp || !bar4 ||
        bar4->getLength() < DSP::MBOX_DOWN + 256u) {
        LOG("cap: invalid IPC request or mailbox"); return false;
    }
    if (d32(DSP::HIPCIDR) & DSP::IPC_BUSY) { LOG("cap: IPC channel busy before send"); return false; }
    for (uint32_t i = 0; i < words; i++) dw32(DSP::MBOX_DOWN + 4 * i, msg[i]);
    dw32(DSP::HIPCIDR, DSP::IPC_BUSY);
    uint32_t a = 0;
    for (uint32_t t = 0; t < Lifecycle::kIpcReplyTimeoutUs; t += 10) {   // 500 ms (stop budget, Req 8.3)
        a = d32(DSP::HIPCIDA);
        if (a == 0xFFFFFFFF) return false;
        if (a & DSP::IPC_DONE) break;
        ackDspNotification();
        IODelay(10);
    }
    if (!(a & DSP::IPC_DONE)) { LOG("cap: IPC 0x%08x timeout, HIPCIDR 0x%08x", msg[1], d32(DSP::HIPCIDR)); return false; }
    uint32_t rsize = d32(DSP::MBOX_DOWN), rcmd = d32(DSP::MBOX_DOWN + 4);
    int32_t err = (int32_t)d32(DSP::MBOX_DOWN + 8);
    const bool valid = Enhanced::ipcReply(rsize, bar4->getLength() - DSP::MBOX_DOWN) &&
                       rsize <= 256;
    for (uint32_t i = 0; reply && i < replyWords; i++)
        reply[i] = valid && i < rsize / 4 ? d32(DSP::MBOX_DOWN + 4 * i) : 0;
    dw32(DSP::HIPCIDA, a | DSP::IPC_DONE);                    // W1C
    if (!valid) { LOG("cap: malformed IPC reply size %u", rsize); return false; }
    if (err < 0) { LOG("cap: IPC 0x%08x -> error %d (reply size %u cmd 0x%08x)", msg[1], err, rsize, rcmd); return false; }
    return true;
}

bool TGLDmic::replay(const IpcMsg *list, uint32_t count, const char *phase) {
    for (uint32_t i = 0; i < count; i++) {
        // Task 10.3: a start that is replaying its setup/start script stops
        // between messages when system sleep is waiting for the gate. The
        // caller then rolls back, and the sleep handler finds nothing to undo.
        if (startInFlight && powerLossPending) { capFail("system sleep requested during start", i); return false; }
        const IpcMsg &m = list[i];
        uint32_t buf[64];
        if (!m.data || m.words < 2 || m.words > COUNT(buf) || !Enhanced::ipcRequest(m.words, m.data[0]) || m.data[1] != m.cmd || (m.patch == kPatchPcmParams && m.words <= kPcmParamPeriod)) { capFail("IPC message too large", m.words); return false; }
        memcpy(buf, m.data, m.words * 4);
        uint32_t reply[5] {};
        // Runtime fields of STREAM_PCM_PARAMS from the active profile's geometry
        // (CaptureProfile::patchPcmParams, host-tested): page table (below 4 GB,
        // checked in prepareCaptureStream), pages, ring, tag | channels, period.
        if (m.patch == kPatchPcmParams &&
            !CaptureProfile::patchPcmParams(buf, m.words, CaptureProfile::geometry(CaptureProfile::kind(adlCapture, msiService)),
                                            (uint32_t)ptBuf.iova, capStreamTag)) {
            capFail("PCM_PARAMS patch refused (stream tag)", capStreamTag); return false;
        }
        if (!ipcSend(buf, m.words, reply, 5)) {
            char what[48]; snprintf(what, sizeof(what), "%s[%u] %s", phase, i, m.name);
            capFail(what, m.cmd); return false;
        }
        if (m.patch == kPatchPcmParams) LOG("cap: PCM_PARAMS ok, comp %u posn_offset 0x%x", reply[3], reply[4]);
    }
    LOG("cap: %s: %u IPC messages ok", phase, count);
    return true;
}

bool TGLDmic::prepareCaptureStream(uint32_t idx, uint32_t tag) {
    if (!Enhanced::validStream(idx, numIn, tag) ||
        !ringBuf.virt || !ptBuf.virt || !capBdl.virt ||
        !Enhanced::validPageRange(ptBuf.iova, 4096) ||
        !Enhanced::validPageRange(capBdl.iova, DmaSg::kBdlBytes) ||
        ringBuf.size < RING_BYTES || ptBuf.size < 4096 || capBdl.size < DmaSg::kBdlBytes) {
        capFail("invalid DMA range or stream", idx); return false;
    }
    uint32_t sd = sdOffset(idx);
    // Task 8.6 hardware fix: the ring is scatter-gather below 4 GB (Linux SOF
    // PCM buffers are SNDRV_DMA_TYPE_DEV_SG). Page table for the DSP host
    // component: one 20-bit PFN per ring page, packed 2.5 bytes each
    // (snd_sof_create_page_table); BDL: one entry per contiguous run within each
    // 16 KiB period (hda_setup_bdle), so a contiguous ring gives the base's 4
    // entries and a fully scattered one 16. DmaSg checks every page is aligned
    // and below 4 GB, and every entry 128-byte aligned, below 4 GB, 2..256.
    const DmaSg::Error pte = DmaSg::pageTable(ringBuf.list, RING_BYTES, ptBuf.virt, ptBuf.size);
    if (pte != DmaSg::Error::None) {
        LOG("cap: ring page table refused: %s (%u segments)", DmaSg::errorText(pte), ringBuf.segments());
        capFail("ring page table refused", (uint32_t)pte); return false;
    }
    const DmaSg::Built cb = DmaSg::build(ringBuf.list, RING_BYTES, PERIOD_BYTES,
                                         reinterpret_cast<DmaSg::Bdle *>(capBdl.virt), DmaSg::kMaxEntries);
    if (cb.error != DmaSg::Error::None) {
        LOG("cap: ring BDL refused: %s (%u segments)", DmaSg::errorText(cb.error), ringBuf.segments());
        capFail("ring BDL refused", (uint32_t)cb.error); return false;
    }
    ptBuf.sync(); capBdl.sync();

    // FailureIsolation::claimCapture, same register order as the base: PROCEN
    // (decouple -> DSP), SPIBE off for capture, stop/reset, then the ring BDL.
    // The claim records each change; FailureIsolation::releaseBits restores it.
    // Format: the active profile's SD_FMT (CaptureProfile::geometry): Acer and
    // MSI 2ch S32_LE 0x0041 (MsiDmic::hdaFormat), legacy 4ch S32_LE 0x0043.
    const uint16_t fmt = CaptureProfile::geometry(CaptureProfile::kind(adlCapture, msiService)).hdaFormat;
    HdaRegs r = regs();
    if (!FailureIsolation::claimCapture(r, hdaCaps(), capClaim, idx, tag, RING_BYTES, fmt,
                                        (uint16_t)(cb.entries - 1), capBdl.iova)) {
        capFail("capture stream reset", r32(sd)); return false;
    }
    LOG("cap: stream %u (sd 0x%x) tag %u ring %u B in %u segment(s) from @iova 0x%llx, page table @0x%llx, bdl @0x%llx LVI %u",
        idx, sd, tag, RING_BYTES, ringBuf.segments(), (unsigned long long)ringBuf.iova, (unsigned long long)ptBuf.iova,
        (unsigned long long)capBdl.iova, cb.entries - 1);
    return true;
}

// The ring lives while a user client is open: the HAL maps it (ringMemory)
// before each kernel start and unmaps it after the kernel stop, then closes its
// client; the last close releases it (task 13.2, clientClosed). The page table
// and the BDL are per session: released when a session ends or a start fails
// (task 10.4) and allocated again by the next start. A failed allocation keeps
// nothing but the ring.
// Task 8.6 hardware fix: the ring is scatter-gather (at most one segment per
// page), the page table and the BDL are one page each; nothing needs a
// multi-page physically contiguous run, so a fragmented low memory no longer
// refuses a start. The HAL's mapping of the ring is unchanged (same
// IOBufferMemoryDescriptor type, size and read-only map).
static_assert(DmaSg::worstEntries(RING_BYTES, PERIOD_BYTES) <= DmaSg::kMaxEntries &&
              PAGES <= DmaSg::kMaxSegments, "a fully scattered ring fits one BDL");
bool TGLDmic::ensureCaptureBuffers() {
    if ((ringBuf.mem || ringBuf.alloc(pci, RING_BYTES, PAGES)) && (ptBuf.mem || ptBuf.alloc(pci, 4096)) &&
        (capBdl.mem || capBdl.alloc(pci, DmaSg::kBdlBytes))) return true;
    releaseSessionBuffers();
    return false;
}

void TGLDmic::releaseSessionBuffers() {
    ptBuf.release(); capBdl.release();
}

void TGLDmic::releaseCaptureBuffers() {
    ringBuf.release(); releaseSessionBuffers();
}

// DSP still running SOF? (an HDA driver reset or D3 would have powered the core off). Logs the reason.
bool TGLDmic::dspAlive(bool logReason) {
    const char *why = nullptr;
    uint32_t cs = 0;
    if (!dsp) why = "BAR4 not mapped";
    else if (bootState != 1) why = "never booted";
    else if (!memoryDecoded()) why = "PCI memory decoding off";
    else if (!inD0()) why = "controller not in D0";
    else {
        cs = d32(DSP::ADSPCS);
        if (cs == 0xFFFFFFFF) why = "ADSPCS reads all-ones";
        else if (!(cs & (1u << 24))) why = "core0 not powered (CPA=0)";
        else if (cs & (1u << 8)) why = "core0 stalled";
        else if (cs & 1u) why = "core0 in reset";
    }
    if (why && logReason) LOG("svc: DSP not alive: %s (ADSPCS 0x%08x, GCTL 0x%08x)", why, cs, hda ? r32(HDA::GCTL) : 0);
    return !why;
}

// Host stream prepare + IPC setup + host DMA run + IPC trigger start (hda_dsp_pcm_hw_params/trigger order)
bool TGLDmic::pipelineStart() {
    if (platformFamily == kPlatformAlderLake) {
        if (adlService) return startAcerService();
        if (msiService) return startMsiService();
        return false;
    }
    if (streaming) return true;
    if (captureQuarantined || loaderQuarantined) { capFail("capture or loader quarantined earlier; reboot required", 0); return false; }
    const uint32_t idx = capInIndex, sd = sdOffset(idx);
    // Refuse only if the HDA driver itself is running this descriptor right now (RUN set while it is
    // still coupled to the link). A past observation is not enough: it may have been our own stream.
    if ((r32(sd) & HDA::SD_CTL_RUN) && !(r32(ppOffset + HDA::PP_PPCTL) & (1u << idx))) {
        char failMsg[64];
        snprintf(failMsg, sizeof(failMsg), "input stream %u in use by HDA driver", idx);
        capFail(failMsg, idx); return false;
    }
    everRunning &= ~(1u << idx);
    if (!ensureCaptureBuffers()) { capFail("DMA alloc", 0); return false; }
    bzero(ringBuf.virt, ringBuf.size);
    if (!prepareCaptureStream(idx, capStreamTag)) { pipelineStop(); return false; }   // releases a partial claim
    if (!replay(kIpc_setup, COUNT(kIpc_setup), "setup")) { pipelineStop(); return false; }
    setupDone = true;
    w32(sd, r32(sd) | HDA::SD_CTL_RUN | SD_CTL_INT_MASK);
    uint32_t v;
    bool fifoReady = pollHda(sd, 0x20000000, 0x20000000, 5000, &v);
    LOG("cap: host DMA running, CTL 0x%08x (FIFORDY %s)", v, fifoReady ? "yes" : "no");
    if (!replay(kIpc_start, COUNT(kIpc_start), "start")) { pipelineStop(); return false; }
    triggered = true;
    streaming = true;
    generation++;
    return true;
}

// IPC trigger stop, host DMA stop, PCM free, free widgets, release the descriptor (hda_dsp_pcm_trigger/hw_free)
void TGLDmic::pipelineStop() {
    if (adlService) { stopAcerService(); return; }
    if (msiService) { stopMsiService(); return; }
    // Task 10.4: only a descriptor this driver claimed is stopped and released
    // (the base also wrote the configured descriptor when nothing was claimed).
    if (!capClaim.active() || capClaim.stuck) { triggered = setupDone = streaming = false; return; }
    const uint32_t idx = capClaim.index, sd = sdOffset(idx);
    if (triggered && dsp) replay(kIpc_stop, 1, "stop");
    w32(sd, r32(sd) & ~(HDA::SD_CTL_RUN | SD_CTL_INT_MASK));
    pollHda(sd, HDA::SD_CTL_RUN, 0, 5000);
    if (setupDone && dsp) {
        if (triggered) replay(kIpc_stop + 1, COUNT(kIpc_stop) - 1, "pcm-free");
        replay(kIpc_teardown, COUNT(kIpc_teardown), "teardown");
    }
    if (streamStopReset(sd)) {
        HdaRegs r = regs();
        FailureIsolation::releaseBits(r, hdaCaps(), capClaim);    // BDL, tag, SPIBE, PROCEN back (own bits)
    } else {
        // The engine did not stop: keep its programming and memory (quarantine, until reboot).
        capClaim.stuck = true;
        captureQuarantined = true;
        capFail("capture DMA stop/reset failed; reboot required, DMA retained", idx);
    }
    triggered = setupDone = streaming = false;
}

// ---------------- Phase 4 service API ----------------
// Lifecycle.hpp adapter: each Ops step is the hardware helper the gated entry
// points always used, dispatched by profile (Acer service, MSI service, legacy).
// The ordering, refcount and rollback live in Lifecycle::start / clientStop and
// are host-tested (tests/host_lifecycle.cpp).
struct TGLDmic::ServiceOps {
    TGLDmic *self;
    bool powered {false};
    bool streaming() const { return self->streaming; }
    // Hold power first: this wakes the HDA driver, which takes the controller out of reset.
    // First step of an attempt: the result texts describe this attempt only (task 10.4).
    bool powerUp() {
        self->captureResult[0] = 0;
        self->bootResult[0] = 0;
        powered = self->holdPower();
        return powered && self->tryInit();
    }
    void releasePower() { self->releasePower(); }
    bool firmwareRunning() { return self->dspAlive(true); }
    bool bootFirmware() {
        self->LOG("svc: DSP not running - booting");
        self->keepRunning = true;
        return self->bootDsp();                 // MSI: firmware SHA-256 gate (task 8.4) inside
    }
    // bootDsp already powered the DSP down and restored the gating bits, also
    // after a loader quarantine. Task 10.4: the power request is dropped in
    // every case, so a failed boot never keeps AppleHDAController from idling
    // (the base kept it when the loader was quarantined).
    void abandonBoot() { self->keepRunning = false; self->releasePower(); }
    void claimDsp() {
        if (self->adlService) self->adlDspOwned = true;
        if (self->msiService) self->msiDspOwned = true;
    }
    // The setup/start replay stops between IPC messages if system sleep is
    // waiting (Capture.cpp replay). Only here: rollback and teardown run in full.
    bool startPipeline() {
        self->startInFlight = true;
        const bool ok = self->pipelineStart();
        self->startInFlight = false;
        return ok;
    }

    // ---- SleepWake.hpp (task 10.3) -------------------------------------
    bool powerLossPending() const { return self->powerLossPending; }
    bool captureActive() const { return self->captureActive(); }
    bool dspPowered() const {
        return self->adlDspOwned || self->msiDspOwned || self->keepRunning || self->gatingState.off;
    }
    // Ignores the client refcount. Acer/MSI: stopService (trigger-stop, DMA
    // stop/reset, PCM_FREE + teardown, descriptor/PROCEN/SPIB release).
    // Legacy: pipelineStop (same order). Every wait is a bounded poll
    // (SleepWake::quiesceWorstUs). A quarantined DMA is left alone, as in
    // gatedShutdown: the base never touches suspect DMA again.
    void stopCapture() {
        if (self->captureQuarantined || self->loaderQuarantined) {
            self->LOG("sleep: capture DMA quarantined earlier - not touched");
        } else if (self->adlService) {
            self->stopAcerService();
        } else if (self->msiService) {
            self->stopMsiService();
        } else if (self->streaming || self->setupDone) {
            self->pipelineStop();
        }
        if (self->captureQuarantined || self->loaderQuarantined) FailureIsolation::recordLatch(self->failState);
        self->streaming = false;
    }
    // Lowest DSP power state the base supports: core 0 stalled, reset and
    // unpowered (CPA clear), gating bits restored, DEVC handed back.
    // Task 10.4: also after a quarantine (only the stuck DMA is left alone),
    // and the gating bits go back in every case (PCI config is reachable in
    // D3hot; EM2 is skipped when it reads all-ones).
    void powerDownDsp() {
        if (self->dsp && self->controllerReachable()) {
            self->corePowerDown();                                 // 2 x 50 ms polls
            if (!self->pollDsp(DSP::ADSPCS, 1u << 24, 0, SleepWake::kDspPowerPollUs)) {
                if (!self->captureQuarantined) self->capFail("DSP power down failed at sleep", self->d32(DSP::ADSPCS));
                self->captureQuarantined = true;
                FailureIsolation::recordLatch(self->failState);
            }
        } else {
            self->LOG("sleep: DSP not reachable (unmapped or controller not in D0) - left to the power loss");
        }
        self->gating(true);
        self->setNoSnoop(false);
        self->adlDspOwned = self->msiDspOwned = false;
        self->keepRunning = false;
        if (self->adlService || self->msiService) self->bootState = 0;
    }
    void invalidateStream() {
        self->streaming = false;
        self->generation++;                      // no position of the old stream is reported again
        if (self->ringBuf.virt) { bzero(self->ringBuf.virt, self->ringBuf.size); self->ringBuf.sync(); }
    }
    void rollback() {
        if (self->adlService) self->finishAcerService();
        else if (self->msiService) self->finishMsiService();
        else { self->corePowerDown(); self->gating(true); self->keepRunning = false; self->releasePower(); }
    }
    // Last client: stop the pipeline and DMA (bounded, Req 8.3), power the DSP
    // down to its idle state and let the controller idle again (Req 8.4).
    void finish() {
        if (self->adlService) { self->finishAcerService(); return; }
        if (self->msiService) { self->finishMsiService(); return; }
        if (self->streaming || self->setupDone) self->pipelineStop();
        self->corePowerDown();
        self->gating(true);
        self->keepRunning = false;
        self->releasePower();
    }
};

Lifecycle::GateIn TGLDmic::lifecycleGate() const {
    return Lifecycle::GateIn{
        serviceMode, platformFamily == kPlatformAlderLake, adlService, msiService,
        MsiDmic::ipc3ScriptAvailable, captureQuarantined || loaderQuarantined, ready,
        samples >= Lifecycle::kMinObservedSamples,
    };
}

IOReturn TGLDmic::gatedStart(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    if (!self) return kIOReturnBadArgument;
    const Lifecycle::GateIn in = self->lifecycleGate();
    ServiceOps ops {self};
    auto guarded = SleepWake::guard(ops, self->sleepState);   // sleep/wake rules (task 10.3)
    const Lifecycle::StartOutcome out = Lifecycle::clientStart(guarded, in, self->startCount);
    if (out.gate == Lifecycle::Gate::Proceed && out.result == Lifecycle::StartResult::PowerFailed)
        self->capFail(ops.powered ? "start: controller registers not readable after the power grant"
                                  : "start: power state 1 not granted or controller not usable within 3 s",
                      (uint32_t)self->pmState);
    self->noteStart(out);                                     // terminal state (task 10.4)
    switch (out.gate) {
        case Lifecycle::Gate::Unsupported: return kIOReturnUnsupported;
        // A build without the MSI IPC3 script (MsiDmic::ipc3ScriptAvailable
        // false). Refused BEFORE any power hold or DSP/HDA/firmware access,
        // refcount untouched; the pending state is published (Req 8.1, 8.12).
        case Lifecycle::Gate::PendingIpc3: self->reportMsiPending(); return kIOReturnUnsupported;
        case Lifecycle::Gate::NotReady: if (self->failureLatched()) self->publish(); return kIOReturnNotReady;
        case Lifecycle::Gate::Busy: return kIOReturnExclusiveAccess;
        case Lifecycle::Gate::Proceed: break;
    }
    switch (out.result) {
        case Lifecycle::StartResult::Joined: return kIOReturnSuccess;
        case Lifecycle::StartResult::PowerFailed:
            self->LOG("svc: start refused (%s)", ops.powered ? "controller registers not readable" : "controller did not come out of reset/D3");
            self->publish();
            return kIOReturnNotReady;
        case Lifecycle::StartResult::BootFailed:
            self->publish();
            return kIOReturnNoDevice;
        case Lifecycle::StartResult::NotStarted:
        case Lifecycle::StartResult::Streaming:
        case Lifecycle::StartResult::PipelineFailed:
            break;
    }
    const bool ok = out.result == Lifecycle::StartResult::Streaming;
    self->LOG("svc: start (clients %u) -> %s", self->startCount, ok ? "streaming" : self->captureResult);
    self->publish();
    return ok ? kIOReturnSuccess : kIOReturnIOError;
}

IOReturn TGLDmic::gatedStop(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    if (!self) return kIOReturnBadArgument;
    ServiceOps ops {self};
    auto guarded = SleepWake::guard(ops, self->sleepState);
    if (Lifecycle::clientStop(guarded, self->startCount) != Lifecycle::StopResult::TornDown) return kIOReturnSuccess;
    if (self->adlService || self->msiService) {
        self->publish();
        return self->captureQuarantined ? kIOReturnIOError : kIOReturnSuccess;
    }
    self->LOG("svc: stopped (no clients), DSP powered down, power released");
    self->publish();
    return kIOReturnSuccess;
}

// System sleep (task 10.3, Requirements 9.6, 9.7). setPowerState(0) runs this
// on the command gate when IOKit takes away the power TGLDmic holds. IOKit
// does that to a power child before its parent (the HDA driver object) changes
// state, and waits for this call to return. So the capture DMA is stopped and
// the DSP is off before AppleHDAController lowers the controller's power, and
// before the PCI function leaves D0. A start or stop that held the gate has
// finished first; a start stops early because powerLossPending is set.
// Order and state rules: SleepWake::powerLost (host-tested). Wake: nothing
// here; the next client start boots the DSP again (SleepWake::Guard).
IOReturn TGLDmic::gatedSleep(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    if (!self) return kIOReturnBadArgument;
    ServiceOps ops {self};
    const uint32_t clients = self->startCount;
    const SleepWake::SleepResult r =
        SleepWake::powerLost(ops, self->sleepState, SleepWake::mode(self->lifecycleGate()), clients);
    self->powerLossPending = false;
    if (r == SleepWake::SleepResult::Ignored) return kIOReturnSuccess;
    self->LOG("sleep: power removed by the HDA driver's power domain: %s (clients %u kept, not restarted); "
              "DSP off, power hold released, firmware will be booted again on the next start",
              r == SleepWake::SleepResult::Quiesced ? "capture stopped, stream invalidated" : "not capturing",
              clients);
    self->publish();
    return kIOReturnSuccess;
}

// The hold counts only once IOKit has granted state 1 (setPowerState(1)), not
// merely when the registers look usable: during a system sleep transition the
// registers can still read fine while the HDA driver is about to power down,
// and IOKit grants no power to a child until the domain is up again (wake).
bool TGLDmic::holdPower() {
    if (pmJoined) { pmWanted = true; if (pmState != 1) changePowerStateTo(1); }
    for (uint32_t t = 0; t < FailureIsolation::kPowerGrantUs / 1000; t += 10) {
        if (powerLossPending) { LOG("svc: system sleep in progress - start refused"); return false; }
        const bool granted = !pmJoined || pmState == 1;
        if (granted && pmJoined && SleepWake::powerGranted(sleepState))
            LOG("svc: first power grant since sleep (no hardware action); DSP will be booted again");
        if (granted && memoryDecoded() && inD0() && r32(HDA::GCTL) != 0xFFFFFFFF && (r32(HDA::GCTL) & 1)) {
            if (t) LOG("svc: controller usable after %u ms (HDA driver power state %u)", t, pmParent ? (unsigned)pmParent->getPowerState() : 0u);
            return true;
        }
        IOSleep(10);
    }
    LOG("svc: controller still not usable after 3 s (CMD 0x%04x D0 %d GCTL 0x%08x, HDA driver power state %u, ours %lu%s)",
        pci->configRead16(kIOPCIConfigCommand), inD0(), memoryDecoded() ? r32(HDA::GCTL) : 0,
        pmParent ? (unsigned)pmParent->getPowerState() : 0u, (unsigned long)pmState,
        pmJoined && pmState != 1 ? ", power state 1 not granted" : "");
    return false;
}

void TGLDmic::releasePower() {
    if (pmJoined) { pmWanted = false; changePowerStateTo(0); }
}

IOReturn TGLDmic::gatedEnsureBuffers(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    return (self && self->ensureCaptureBuffers()) ? kIOReturnSuccess : kIOReturnNoMemory;
}

// ---- User-client accounting (task 13.2, Requirements 8.11, 12.5) ----------
uint32_t TGLDmic::dmaBuffersHeld() const {
    const DmaBuffer *all[] = { &ringBuf, &ptBuf, &capBdl, &clBuf, &bdlBuf };
    uint32_t n = 0;
    for (const DmaBuffer *b : all) n += b->mem ? 1u : 0u;
    return n;
}

IOReturn TGLDmic::gatedClientOpened(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    if (!self) return kIOReturnBadArgument;
    self->openClients++;
    return kIOReturnSuccess;
}

// The last close with nothing started releases the ring and the session
// buffers (Lifecycle::releaseBuffersOnClose). A quarantined DMA keeps its
// memory until reboot, as in gatedShutdown.
IOReturn TGLDmic::gatedClientClosed(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    if (!self) return kIOReturnBadArgument;
    if (self->openClients) self->openClients--;
    if (Lifecycle::releaseBuffersOnClose(self->openClients, self->startCount,
                                         self->captureQuarantined || self->loaderQuarantined) &&
        self->ringBuf.mem) {
        self->releaseCaptureBuffers();
        self->publish();
    }
    return kIOReturnSuccess;
}

void TGLDmic::clientOpened() { if (gate) gate->runAction(gatedClientOpened); }
void TGLDmic::clientClosed() { if (gate) gate->runAction(gatedClientClosed); }

IOReturn TGLDmic::clientStart() { return gate ? gate->runAction(gatedStart) : kIOReturnNotReady; }
IOReturn TGLDmic::clientStop()  { return gate ? gate->runAction(gatedStop) : kIOReturnNotReady; }

IOReturn TGLDmic::readPosition(uint64_t *dpibBytes, uint64_t *hostTime, uint64_t *gen) {
    if (adlService || msiService) return gate ? gate->runAction(gatedPosition, dpibBytes, hostTime, gen) : kIOReturnNotReady;
    if (!streaming || !hda || !memoryDecoded() || !inD0()) return kIOReturnNotReady;
    uint32_t d = r32(VS_DPIB_BASE + VS_DPIB_STRIDE * capInIndex);
    *hostTime = mach_absolute_time();
    if (d == 0xFFFFFFFF) return kIOReturnNoDevice;
    *dpibBytes = d % RING_BYTES;
    *gen = generation;
    return kIOReturnSuccess;
}

IOMemoryDescriptor *TGLDmic::ringMemory() {
    if (!serviceMode || (platformFamily == kPlatformAlderLake && !adlService && !msiService)) return nullptr;
    // No capture DMA allocation for an MSI service that cannot start (task 8.6).
    if (msiStartPending()) return nullptr;
    if (!gate || gate->runAction(gatedEnsureBuffers) != kIOReturnSuccess) return nullptr;
    if (!ringBuf.mem) return nullptr;
    ringBuf.mem->retain();
    return ringBuf.mem;
}

uint32_t TGLDmic::stateBits() {
    return (dspAlive() ? kTGLDmicStateDspUp : 0u) | (streaming ? kTGLDmicStateStreaming : 0u) |
           (serviceMode ? kTGLDmicStateService : 0u) |
           (msiStartPending() ? kTGLDmicStatePending : 0u) |
           (FailureIsolation::failedBit(failState, failureLatched()) ? kTGLDmicStateFailed : 0u);
}

// ---- Failure isolation (task 10.4, Requirements 9.8, 9.9, 12.3) ------------
bool TGLDmic::controllerReachable() {
    return pci && hda && memoryDecoded() && inD0();
}

// Failed until reboot: a DMA was quarantined (its descriptor and memory are
// kept because the engine may still address them), or the MSI access guard
// refused a write (guardRejects is never reset; bootDsp and startService
// refuse while it is non-zero). The base already behaved this way; the bit
// makes it visible through getInfo.
bool TGLDmic::failureLatched() const {
    return captureQuarantined || loaderQuarantined || (msiService && guardRejects);
}

// One explicit client start = one attempt (FailureIsolation::kAttemptsPerStart):
// nothing retries a failed bring-up by itself. Records the terminal phase and
// keeps the reason text of the step that failed.
void TGLDmic::noteStart(const Lifecycle::StartOutcome &o) {
    const uint32_t failuresBefore = failState.failures;
    FailureIsolation::recordStart(failState, o, failureLatched());
    if (failState.failures != failuresBefore) {
        // The text of the step that failed: bootDsp's for a boot failure, the
        // capture/power text otherwise (a latch keeps the step's own text).
        const char *why = o.result == Lifecycle::StartResult::BootFailed ? bootResult : captureResult;
        snprintf(failReason, sizeof(failReason), "%s", why[0] ? why : FailureIsolation::phaseName(failState.phase));
        LOG("svc: start attempt %u failed (%s): %s%s", failState.attempts, FailureIsolation::phaseName(failState.phase),
            failReason, failState.latched ? " - failed until reboot" : " - stays failed until the next client start");
    } else if (failState.latched && !failReason[0]) {
        snprintf(failReason, sizeof(failReason), "%s", captureQuarantined ? captureResult : loaderQuarantined ? bootResult
                                                      : "MSI access guard refused a write; reboot required");
    }
    if (!failState.failed) failReason[0] = 0;
}

// --- getInfo contract fields (task 8.7, Requirement 8.10) -------------------
// profileId / capabilityBits / captureChannels / captureFrameBytes fill the
// getInfo reply (indices kTGLDmicInfo* in TGLDmicShared.h). The values come
// from the pure InterfaceInfo functions, which tests/host_interface.cpp checks
// for the MSI, Acer and legacy profiles. The active profile selects the ring
// geometry (MSI and the Acer service: 2ch / 8-byte frames; legacy: 4ch /
// 16-byte frames). The capability bits say whether capture is usable now; MSI
// reports CaptureReady once its service has verified the firmware image against
// the pinned SHA-256 (start(), before registerService), and PendingIpc3 only in
// a build without the IPC3 script (task 8.5).
static_assert(InterfaceInfo::legacyChannels == TGLDmic::kChannels &&
              InterfaceInfo::legacyFrameBytes == TGLDmic::kFrameBytes,
              "legacy getInfo geometry must match the kext ring format");
static_assert(MsiDmic::rate == TGLDmic::kRate && AcerDmic::rate == TGLDmic::kRate,
              "getInfo reports one rate (TGLDmic::kRate) for every profile");
static_assert(MsiDmic::ringBytes == TGLDmic::kRingBytes && AcerDmic::ringBytes == TGLDmic::kRingBytes,
              "getInfo reports one ring size (TGLDmic::kRingBytes) for every profile");

InterfaceInfo::Inputs TGLDmic::interfaceInputs() const {
    InterfaceInfo::Inputs in {};
    in.family = platformFamily == kPlatformAlderLake ? InterfaceInfo::Family::AlderLake
              : (platformFamily == kPlatformTigerLake || platformFamily == kPlatformCometLake)
                    ? InterfaceInfo::Family::Legacy : InterfaceInfo::Family::Unknown;
    in.msiCandidate = msiCandidate;
    in.msiCaptureReady = MsiDmic::ipc3ScriptAvailable;
    in.adlBootOnly = adlBootOnly;
    in.adlService = adlService;
    in.fwIntegrity = fwIntegrityState;
    return in;
}
uint32_t TGLDmic::profileId() const { return InterfaceInfo::profileId(interfaceInputs()); }
uint32_t TGLDmic::capabilityBits() const { return InterfaceInfo::capabilityBits(interfaceInputs()); }
uint32_t TGLDmic::captureChannels() const { return InterfaceInfo::channels(interfaceInputs()); }
uint32_t TGLDmic::captureFrameBytes() const { return InterfaceInfo::frameBytes(interfaceInputs()); }

bool TGLDmic::captureTest() {
    captureState = 0;
    LOG("cap: === phase 3 DMIC capture test ===");
    const uint32_t idx = capInIndex, dpib = VS_DPIB_BASE + VS_DPIB_STRIDE * idx;
    OSSafeReleaseNULL(capSnap);
    capSnap = OSData::withCapacity(SNAPSHOT_BYTES);
    bool ok = false;
    do {
        if (!capSnap) { capFail("snapshot alloc", 0); break; }
        if (!pipelineStart()) break;

        // Stream CAPTURE_SECONDS s (after 0.25 s warm-up). Keep the loudest 1-s block as the snapshot
        // and a per-100 ms mean |x| envelope (ch0) for the whole run.
        uint8_t *block = static_cast<uint8_t *>(IOMalloc(SNAPSHOT_BYTES));
        if (!block) { capFail("block alloc", 0); break; }
        capSnap->appendByte(0, SNAPSHOT_BYTES);                 // fixed-size, overwritten with the loudest block
        uint8_t *snapBytes = static_cast<uint8_t *>(const_cast<void *>(capSnap->getBytesNoCopy()));
        uint32_t blockLen = 0;
        uint64_t bestEnergy = 0, blockEnergy = 0, envAcc = 0, total = 0;
        uint32_t envFrames = 0, envCount = 0, blocks = 0, bestBlock = 0;
        uint32_t readPos = r32(dpib) % RING_BYTES, skip = 12000 * FRAME_BYTES, waited = 0;
        const uint32_t limitMs = CAPTURE_SECONDS * 1000 + 2000;
        while (blocks < CAPTURE_SECONDS && waited < limitMs) {
            IOSleep(10); waited += 10;
            uint32_t pos = r32(dpib) % RING_BYTES;
            ringBuf.invalidate();
            uint32_t avail = (pos + RING_BYTES - readPos) % RING_BYTES;
            avail -= avail % FRAME_BYTES;
            total += avail;
            while (avail && blocks < CAPTURE_SECONDS) {
                uint32_t chunk = min(avail, RING_BYTES - readPos);
                if (skip) { uint32_t s = min(chunk, skip); skip -= s; readPos = (readPos + s) % RING_BYTES; avail -= s; continue; }
                uint32_t take = min(chunk, SNAPSHOT_BYTES - blockLen);
                const int32_t *smp = reinterpret_cast<const int32_t *>(ringBuf.virt + readPos);
                for (uint32_t f = 0; f < take / FRAME_BYTES; f++) {
                    int64_t x = smp[f * 4]; uint64_t a = (uint64_t)(x < 0 ? -x : x);
                    blockEnergy += a >> 8; envAcc += a;
                    if (++envFrames == ENV_STEP_BYTES / FRAME_BYTES) {
                        if (envCount < kEnvMax) env[envCount++] = (uint32_t)(envAcc / envFrames);
                        envAcc = 0; envFrames = 0;
                    }
                }
                memcpy(block + blockLen, ringBuf.virt + readPos, take);
                blockLen += take;
                readPos = (readPos + take) % RING_BYTES; avail -= take;
                if (blockLen == SNAPSHOT_BYTES) {
                    if (blockEnergy > bestEnergy || blocks == 0) {
                        bestEnergy = blockEnergy; bestBlock = blocks;
                        memcpy(snapBytes, block, SNAPSHOT_BYTES);
                    }
                    blocks++; blockEnergy = 0; blockLen = 0;
                }
            }
        }
        IOFree(block, SNAPSHOT_BYTES);
        envLen = envCount;
        capBytes = total;
        LOG("cap: streamed %llu bytes in %u ms (expect ~768 B/ms), %u x 1 s blocks, loudest = block %u",
            (unsigned long long)total, waited, blocks, bestBlock);
        for (uint32_t i = 0; i + 10 <= envCount; i += 10)
            LOG("cap: env %us: %u %u %u %u %u %u %u %u %u %u", i / 10, env[i], env[i+1], env[i+2], env[i+3], env[i+4],
                env[i+5], env[i+6], env[i+7], env[i+8], env[i+9]);
        if (blocks < 1) { capFail("DMA position did not advance", r32(dpib)); break; }

        // per-channel peak and mean |x| over the snapshot (S32_LE, 4 ch interleaved)
        auto s = static_cast<const int32_t *>(capSnap->getBytesNoCopy());
        uint32_t frames = capSnap->getLength() / FRAME_BYTES;
        uint64_t sum[4] {};
        for (uint32_t f = 0; f < frames; f++)
            for (uint32_t c = 0; c < 4; c++) {
                int64_t x = s[f * 4 + c]; uint32_t a = (uint32_t)(x < 0 ? -x : x);
                if (a > chPeak[c]) chPeak[c] = a;
                sum[c] += a;
            }
        for (uint32_t c = 0; c < 4; c++) chMeanAbs[c] = frames ? (uint32_t)(sum[c] / frames) : 0;
        LOG("cap: peak |x| ch0 %u ch1 %u ch2 %u ch3 %u (full scale 2147483647)", chPeak[0], chPeak[1], chPeak[2], chPeak[3]);
        LOG("cap: mean |x| ch0 %u ch1 %u ch2 %u ch3 %u", chMeanAbs[0], chMeanAbs[1], chMeanAbs[2], chMeanAbs[3]);
        bool signal = chMeanAbs[0] || chMeanAbs[1] || chMeanAbs[2] || chMeanAbs[3];
        snprintf(captureResult, sizeof(captureResult), signal ? "OK %u frames, signal present" : "DMA OK but all-zero samples",
                 frames);
        captureState = signal ? 1 : 2;
        ok = signal;
    } while (false);

    pipelineStop();
    if (!serviceMode) releaseCaptureBuffers();
    LOG("cap: done: %s", captureResult);
    return ok;
}

// Native Acer validation path. No HAL service or raw audio in IORegistry on this RC.
bool TGLDmic::captureAcer() {
    if (!adlCapture || !dspAlive() || !hda || !bar0 || !ppOffset) return false;
    captureState = 0; capBytes = 0;
    bzero(chPeak, sizeof(chPeak)); bzero(chMeanAbs, sizeof(chMeanAbs));
    uint32_t idx = UINT32_MAX;
    for (uint32_t n = numIn; n > 0; --n) {
        uint32_t candidate = n - 1;
        if (VS_DPIB_BASE + VS_DPIB_STRIDE * candidate + 4 > bar0->getLength()) continue;
        if (Enhanced::idleStream(r32(sdOffset(candidate)), r32(ppOffset + HDA::PP_PPCTL), everRunning, candidate)) {
            bool tagUsed = false;
            for (uint32_t j=0; j<numIn; ++j)
                if (j != candidate && ((r32(sdOffset(j)) >> HDA::SD_CTL_TAG_SHIFT) & 15u) == n) tagUsed = true;
            if (!tagUsed) { idx = candidate; capStreamTag = n; break; }
        }
    }
    if (idx == UINT32_MAX) { capFail("no idle capture descriptor", 0); return false; }
    capInIndex = idx;
    const uint32_t sd = sdOffset(idx), dpib = VS_DPIB_BASE + VS_DPIB_STRIDE * idx;
    if (!ensureCaptureBuffers()) { capFail("capture DMA alloc", 0); return false; }
    if (!memoryDecoded() || !inD0() ||
        !Enhanced::idleStream(r32(sd), r32(ppOffset + HDA::PP_PPCTL), everRunning, idx)) {
        releaseCaptureBuffers(); capFail("capture descriptor changed", idx); return false;
    }
    captureOwned = true;
    bool complete = false, started = false, ok = false;
    uint64_t sums[2] {}, frames = 0;
    do {
        bzero(ringBuf.virt, ringBuf.size); ringBuf.sync();
        bzero(ptBuf.virt, ptBuf.size);
        if (!prepareCaptureStream(idx, capStreamTag)) break;
        if (!replay(AcerDmic::setup, COUNT(AcerDmic::setup), "acer-setup")) break;
        complete = true;
        w32(sd, r32(sd) | HDA::SD_CTL_RUN);
        if (!pollHda(sd, HDA::SD_CTL_RUN, HDA::SD_CTL_RUN, 5000)) { capFail("capture RUN", idx); break; }
        if (!replay(AcerDmic::start, COUNT(AcerDmic::start), "acer-start")) break;
        started = true;
        LOG("acer: capturing 8 seconds, speak near microphone; metrics only");
        uint32_t raw = r32(dpib);
        if (raw == UINT32_MAX) { capFail("DPIB unavailable", raw); break; }
        uint32_t prev = (raw % RING_BYTES) & ~7u;
        uint32_t idle=0;
        for (uint32_t i=0; i<800; ++i) {
            IOSleep(10);
            if (!memoryDecoded() || !inD0()) { capFail("power lost", idx); break; }
            raw=r32(dpib);
            if (raw == UINT32_MAX) { capFail("DPIB unavailable", raw); break; }
            uint32_t pos=(raw % RING_BYTES) & ~7u;
            uint32_t available=(pos+RING_BYTES-prev)%RING_BYTES;
            if (!available) { if (++idle>=100) { capFail("DMA stalled", pos); break; } continue; }
            idle=0;
            ringBuf.invalidate();
            for (uint32_t off=0; off<available; off+=8) {
                const int32_t *v=reinterpret_cast<const int32_t *>(ringBuf.virt+(prev+off)%RING_BYTES);
                for(uint32_t c=0;c<2;++c) {
                    int64_t x=v[c]; uint32_t a=(uint32_t)(x<0?-x:x);
                    if(a>chPeak[c]) chPeak[c]=a;
                    sums[c]+=a;
                }
                ++frames;
            }
            prev=pos; capBytes+=available;
        }
        if (captureState==2) break;
        if (frames < 48000 || (!sums[0] && !sums[1])) { capFail("insufficient PCM signal", (uint32_t)frames); break; }
        for(uint32_t c=0;c<2;++c) chMeanAbs[c]=(uint32_t)(sums[c]/frames);
        ok=true;
    } while(false);
    if (!memoryDecoded() || !inD0()) {
        captureQuarantined=true; capFail("power lost; DMA retained", idx); return false;
    }
    if (started) replay(AcerDmic::stop, 1, "acer-stop");
    if (!streamStopReset(sd)) {
        capClaim.stuck=true; captureQuarantined=true; capFail("DMA stop/reset failed; buffers retained", idx); return false;
    }
    if (complete) {
        replay(AcerDmic::stop+1, 1, "acer-free");
        replay(AcerDmic::teardown, COUNT(AcerDmic::teardown), "acer-teardown");
    }
    { HdaRegs r = regs(); FailureIsolation::releaseBits(r, hdaCaps(), capClaim); }   // own bits back (task 10.4)
    captureOwned=false;
    releaseCaptureBuffers();
    if (ok && captureState!=2) {
        captureState=1;
        snprintf(captureResult,sizeof(captureResult),"OK %llu stereo frames",(unsigned long long)frames);
        LOG("acer: %s, peak %u/%u, mean abs %u/%u",captureResult,chPeak[0],chPeak[1],chMeanAbs[0],chMeanAbs[1]);
        return true;
    }
    return false;
}

 
// ---------------- On-demand capture service, parameterized by profile (task 8.6) ----
// One implementation for the Acer and MSI services; each passes its IPC3 script
// (CaptureProfile::kAcerScript / kMsiScript). Acer: the hardware-proven RC1
// sequence. MSI: the owner's Linux trace (task 8.5, MsiDmicProfile.hpp).
namespace {
using CaptureProfile::kAcerScript;
using CaptureProfile::kMsiScript;
static_assert(kMsiScript.setup == MsiDmic::setup && kMsiScript.teardown == MsiDmic::teardown,
              "the MSI service replays the MSI arrays");
// The ring, page table and BDL above use one geometry; every profile must agree.
static_assert(CaptureProfile::kLegacy.hdaFormat == FMT_48K_32BIT_4CH && CaptureProfile::kLegacy.frameBytes == FRAME_BYTES &&
              CaptureProfile::kMsi.ringBytes == RING_BYTES && CaptureProfile::kMsi.periodBytes == PERIOD_BYTES &&
              CaptureProfile::pages(CaptureProfile::kMsi) == PAGES && CaptureProfile::pages(CaptureProfile::kAcer) == PAGES,
              "profile geometry must match the capture buffers");
// Requirement 8.3: trigger-stop + DMA stop/reset fit the 2 s stop budget.
static_assert(Lifecycle::stopFitsBudget(Lifecycle::kTriggerStopMsgs), "pipeline stop exceeds 2 s budget");
// The MSI stop list is TRIG_STOP, PCM_FREE: stopService sends [0] before the
// DMA stop and [1] after it (commands checked in tests/host_msi_script.cpp).
static_assert(COUNT(MsiDmic::stop) == Lifecycle::kTriggerStopMsgs + 1, "MSI stop list must be TRIG_STOP, PCM_FREE");
// Task 10.3: the whole sleep quiesce (stop list + teardown + DSP power-down) is bounded.
static_assert(SleepWake::quiesceFitsBudget(COUNT(AcerDmic::stop), COUNT(AcerDmic::teardown)),
              "Acer sleep quiesce exceeds its budget");
// Task 10.3 / 8.5: MSI worst case 2 stop + 8 teardown messages: 5.17 s nominal,
// 10.34 s with the poll-overhead factor, within the 15 s sleep budget.
static_assert(SleepWake::quiesceFitsBudget(COUNT(MsiDmic::stop), COUNT(MsiDmic::teardown)),
              "MSI sleep quiesce exceeds its budget");
static_assert(FailureIsolation::startFitsBudget(COUNT(MsiDmic::setup), COUNT(MsiDmic::start),
                                                COUNT(MsiDmic::stop), COUNT(MsiDmic::teardown)),
              "MSI start attempt exceeds its budget");
static_assert(SleepWake::quiesceFitsBudget(COUNT(kIpc_stop), COUNT(kIpc_teardown)),
              "legacy sleep quiesce exceeds its budget");
// Task 10.4 (Req 12.3): one start attempt, including its rollback, is bounded.
static_assert(FailureIsolation::startFitsBudget(COUNT(AcerDmic::setup), COUNT(AcerDmic::start),
                                                COUNT(AcerDmic::stop), COUNT(AcerDmic::teardown)),
              "Acer start attempt exceeds its budget");
static_assert(FailureIsolation::startFitsBudget(COUNT(kIpc_setup), COUNT(kIpc_start),
                                                COUNT(kIpc_stop), COUNT(kIpc_teardown)),
              "legacy start attempt exceeds its budget");
}

// RC2: reuse the hardware-proven RC1 IPC sequence, retain the mapped ring across sessions.
bool TGLDmic::startAcerService() {
    if (streaming) return true;
    return adlService && startService(kAcerScript, adlDspOwned);
}
bool TGLDmic::stopAcerService() { return stopService(kAcerScript); }
void TGLDmic::finishAcerService() { finishService(kAcerScript, adlDspOwned); }

bool TGLDmic::msiStartPending() const {
    return msiService && !Lifecycle::msiStartAllowed(MsiDmic::ipc3ScriptAvailable);
}

// Publish the "pending IPC3 script" state without touching the DSP or HDA.
// Logged once so repeated client starts do not spam the log.
void TGLDmic::reportMsiPending() {
    captureState = 0;
    snprintf(captureResult, sizeof(captureResult),
             "PENDING MSI IPC3 capture script (not in this build); no DSP/HDA write");
    setProperty("MsiCaptureReady", false);
    setProperty("MsiCapturePending", true);
    if (!msiPendingLogged) {
        LOG("msi: capture requested but this build has no MSI IPC3 script - "
            "refusing before any DSP/HDA write (service stays idle, DSP not powered)");
        msiPendingLogged = true;
    }
    publish();
}

// MSI service = the shared service with the MSI script. gatedStart refuses a
// pending MSI start before any power hold; the checks here are defense in depth
// so no caller can reach a DSP/HDA write without the script (Req 8.1, 8.12).
bool TGLDmic::startMsiService() {
    if (!msiService) return false;
    if (msiStartPending() || !kMsiScript.available()) { reportMsiPending(); return false; }
    return startService(kMsiScript, msiDspOwned);
}
bool TGLDmic::stopMsiService() { return stopService(kMsiScript); }
void TGLDmic::finishMsiService() { finishService(kMsiScript, msiDspOwned); }

// First client: select an idle descriptor, run the profile's IPC3 setup, start
// capture DMA, trigger, and require DPIB progress before reporting streaming.
bool TGLDmic::startService(const DmicServiceScript &s, bool dspOwned) {
    if (streaming) return true;
    if (!s.available() || !dspOwned || !dspAlive() || !memoryDecoded() || !inD0() ||
        !hda || !bar0 || !ppOffset || captureQuarantined || loaderQuarantined) {
        capFail("capture service preconditions not met (script, DSP alive, controller in D0, not quarantined)", 0);
        return false;
    }
    uint32_t idx = UINT32_MAX;
    if (msiService) {
        // MSI (task 10.2, audit K5/K8): only SD[ISS-1] with tag ISS, computed
        // from GCAP; idle, tag unused by any other input, PPCTL.GPROCEN = 1.
        // Never a lower descriptor: if it is not free, refuse with the reason.
        if (guardRejects) { capFail("MSI: access guard refused a write earlier",guardRejects); return false; }
        const HdaAccess::Selection sel=msiSelect(false);
        if (!sel.ok()) {
            char what[80];
            snprintf(what,sizeof(what),"MSI capture SD[ISS-1] refused: %s",HdaAccess::refusalText(sel.why));
            capFail(what,HdaAccess::captureIndex(gcapRaw)); return false;
        }
        if (VS_DPIB_BASE+VS_DPIB_STRIDE*sel.index+4>bar0->getLength()) { capFail("MSI capture DPIB outside BAR0",sel.index); return false; }
        idx=sel.index; capStreamTag=sel.tag;
    } else {
        // Acer: unchanged scan from the highest input down.
        for (uint32_t n=numIn; n>0; --n) {
            uint32_t candidate=n-1;
            if (VS_DPIB_BASE+VS_DPIB_STRIDE*candidate+4>bar0->getLength()) continue;
            if (!Enhanced::idleStream(r32(sdOffset(candidate)),r32(ppOffset+HDA::PP_PPCTL),everRunning,candidate)) continue;
            bool tagUsed=false;
            for (uint32_t j=0;j<numIn;++j)
                if (j!=candidate && ((r32(sdOffset(j))>>HDA::SD_CTL_TAG_SHIFT)&15u)==n) tagUsed=true;
            if (!tagUsed) { idx=candidate; capStreamTag=n; break; }
        }
    }
    if (idx==UINT32_MAX) { capFail("no idle capture descriptor",0); return false; }
    if (!ensureCaptureBuffers()) { capFail("capture DMA alloc",0); return false; }
    const uint32_t sd=sdOffset(idx);
    if (!memoryDecoded() || !inD0() || !Enhanced::idleStream(r32(sd),r32(ppOffset+HDA::PP_PPCTL),everRunning,idx) ||
        (msiService && msiSelect(false).index!=idx)) {
        capFail("capture descriptor changed",idx); return false;
    }
    capInIndex=idx; captureState=0;
    bzero(ringBuf.virt,ringBuf.size); ringBuf.sync(); bzero(ptBuf.virt,ptBuf.size);
    captureOwned=true;
    if (!prepareCaptureStream(idx,capStreamTag)) return false;
    if (!replay(s.setup,s.setupCount,s.phaseSetup)) return false;
    setupDone=true;
    w32(sd,r32(sd)|HDA::SD_CTL_RUN);
    if (!pollHda(sd,HDA::SD_CTL_RUN,HDA::SD_CTL_RUN,FailureIsolation::kCaptureRunUs)) { capFail("capture RUN",idx); return false; }
    if (!replay(s.start,s.startCount,s.phaseStart)) return false;
    triggered=true;
    // Require actual DMA progress before publishing streaming.
    uint32_t dpib=VS_DPIB_BASE+VS_DPIB_STRIDE*idx, initial=r32(dpib);
    bool moved=false;
    for (uint32_t i=0;i<FailureIsolation::kDpibProgressUs/2000 && initial!=UINT32_MAX;++i) {
        IOSleep(2);
        if (!memoryDecoded() || !inD0()) break;
        uint32_t now=r32(dpib);
        if (now==UINT32_MAX) break;
        if (now!=initial) { moved=true; break; }
    }
    if (!moved) { capFail("DMA did not start",idx); return false; }
    // Task 10.4: a write the MSI guard dropped during this start means the
    // sequence did not run as written. Refuse (rollback); latched until reboot.
    if (msiService && guardRejects) { capFail("MSI: access guard refused a write during the start",guardRejects); return false; }
    generation++; streaming=true; captureState=1;
    snprintf(captureResult,sizeof(captureResult),"OK continuous stereo DMA");
    LOG("%s: continuous capture started, stream %u tag %u",s.tag,idx,capStreamTag);
    return true;
}

// Last client: IPC trigger-stop, then stop/reset capture DMA. Both steps are
// bounded polls that fit the 2 s budget (Lifecycle::stopFitsBudget, Req 8.3);
// a DSP that does not answer the trigger-stop cannot delay the DMA stop past
// one IPC timeout. Resource release (PCM_FREE + teardown) follows the stop.
bool TGLDmic::stopService(const DmicServiceScript &s) {
    streaming=false;
    if (!captureOwned) return !captureQuarantined;
    if (!capClaim.active()) {                 // refused before the claim: nothing of ours on the descriptor
        captureOwned=setupDone=triggered=false;
        return !captureQuarantined;
    }
    const uint32_t idx=capClaim.index, sd=sdOffset(idx);
    if (!s.available() || !memoryDecoded() || !inD0() || !(r32(HDA::GCTL)&1) || r32(sd)==UINT32_MAX) {
        capClaim.stuck=true;
        captureQuarantined=true; capFail("HDA unavailable; DMA retained",idx); return false;
    }
    if (triggered && dspAlive()) replay(s.stop,Lifecycle::kTriggerStopMsgs,s.phaseStop);
    if (!streamStopReset(sd)) {
        capClaim.stuck=true;
        captureQuarantined=true; capFail("DMA stop failed; reboot required",idx); return false;
    }
    if (setupDone && dspAlive()) {
        replay(s.stop+Lifecycle::kTriggerStopMsgs,1,s.phaseFree);
        replay(s.teardown,s.teardownCount,s.phaseTeardown);
    }
    // FailureIsolation::releaseBits: BDL pointers and tag cleared, SPIBE and
    // PROCEN put back to their values before the claim (own bits, fresh reads).
    HdaRegs r = regs();
    FailureIsolation::releaseBits(r, hdaCaps(), capClaim);
    captureOwned=setupDone=triggered=false;
    return true;
}

// FailureIsolation::unwind adapter for the on-demand services (task 10.4).
struct TGLDmic::ServiceUnwind {
    TGLDmic *self;
    const DmicServiceScript &s;
    bool stopCapture() { return self->stopService(s); }   // bounded (Req 8.3); false = quarantined
    bool stopLoader() { return true; }                     // the loader never outlives bootDsp
    FailureIsolation::DspOff dspOff() {
        if (!self->controllerReachable()) return FailureIsolation::DspOff::Lost;
        const bool alive = self->dspAlive();
        self->corePowerDown();
        if (!self->pollDsp(DSP::ADSPCS, 1u << 24, 0, FailureIsolation::kCorePollUs)) return FailureIsolation::DspOff::Stuck;
        return alive ? FailureIsolation::DspOff::Off : FailureIsolation::DspOff::Lost;
    }
    void restoreGating() { self->gating(true); self->setNoSnoop(false); }
    void releaseCaptureDma() { self->releaseSessionBuffers(); }
    void releaseLoaderDma() {}
    void releasePower() { self->releasePower(); }
};

// Last client / failed start / shutdown: stop the pipeline and DMA, put the
// DSP in the lowest power state the base supports (core 0 off, CPA clear),
// put the gating bits back and drop the controller power request so the HDA
// driver may idle the controller (Req 8.4). Order and rules:
// FailureIsolation::unwind (host-tested). Task 10.4: after a quarantine (now or
// earlier) only the stuck descriptor and its memory are left as they are; the
// DSP power-down, the gating restore and the power release still happen (the
// base returned early and kept all three).
void TGLDmic::finishService(const DmicServiceScript &s, bool &dspOwned) {
    ServiceUnwind ops {this, s};
    FailureIsolation::Held h {};
    h.quarantined = captureQuarantined || loaderQuarantined;
    h.capture = captureOwned;
    h.captureDma = ptBuf.mem || capBdl.mem;
    h.dsp = dspOwned;
    h.gating = gatingState.off;
    h.power = true;
    const FailureIsolation::Unwound u = FailureIsolation::unwind(ops, h);
    if (u.dsp != FailureIsolation::DspOff::Off && !captureQuarantined && !loaderQuarantined)
        capFail(u.dsp == FailureIsolation::DspOff::Stuck ? "DSP power down failed; reboot required"
                                                          : "DSP ownership lost; reboot required",
                dsp && controllerReachable() ? d32(DSP::ADSPCS) : 0);
    if (u.dsp != FailureIsolation::DspOff::Off) captureQuarantined = true;
    dspOwned=false;
    if (ringBuf.virt && !captureQuarantined) { bzero(ringBuf.virt,ringBuf.size); ringBuf.sync(); }
    keepRunning=false; bootState=0;
    if (captureQuarantined || loaderQuarantined) FailureIsolation::recordLatch(failState);
}

IOReturn TGLDmic::gatedPosition(OSObject *o, void *p, void *h, void *g, void *) {
    auto self=OSDynamicCast(TGLDmic,o);
    if (!self || !p || !h || !g || !self->streaming || !self->dspAlive() ||
        !self->captureOwned || self->captureQuarantined) return kIOReturnNotReady;
    uint32_t sd=self->sdOffset(self->capInIndex);
    uint32_t ctl=self->r32(sd);
    if (ctl==UINT32_MAX || !(ctl&HDA::SD_CTL_RUN) ||
        ((ctl>>HDA::SD_CTL_TAG_SHIFT)&15u)!=self->capStreamTag ||
        !(self->r32(self->ppOffset+HDA::PP_PPCTL)&(1u<<self->capInIndex))) return kIOReturnNotReady;
    uint32_t d=self->r32(VS_DPIB_BASE+VS_DPIB_STRIDE*self->capInIndex);
    if(d==UINT32_MAX) return kIOReturnNoDevice;
    self->ringBuf.invalidate();
    *static_cast<uint64_t*>(p)=(d%RING_BYTES)&~7u;
    *static_cast<uint64_t*>(h)=mach_absolute_time();
    *static_cast<uint64_t*>(g)=self->generation;
    return kIOReturnSuccess;
}
