// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for failure isolation (task 10.4, Requirements 9.8, 9.9, 12.3).
//
// A fake register model of the shared HDA controller (BAR0, PCI config, ADSPCS)
// stands in for the hardware, with GCAP 0x9701 (capture SD6 tag 7, loader SD15
// tag 9) and AppleHDA's state as the baseline. A model of the MSI service
// bring-up (bootDsp, startService, stopService, finishService, in the kext's
// step order) runs the kext's real pure code on it:
//   * FailureIsolation.hpp: descriptor claim/release, stopReset, gating
//     off/restore, the unwind order and rules, the terminal Status, the bound;
//   * HdaAccess.hpp: fixed descriptor selection and the Strict write guard
//     (every model write goes through it, as TGLDmic::w32/cfgWrite32 do);
//   * Lifecycle.hpp / SleepWake.hpp: clientStart/clientStop with the Guard.
// Each failure path is injected at each step of the start and the boot. After
// every attempt: every register outside the DMIC-safe set, and every
// DMIC-safe register the driver changed, is bit-identical to AppleHDA's value
// (AppleHDA's own concurrent changes included); every resource is released
// (power request, DMA memory, descriptor claims, gating); the terminal state
// and reason are set; the attempt stayed inside FailureIsolation::startWorstUs;
// and the next explicit start either refuses with no access (latched) or works.
// An independent check of the audit's DMIC-safe set (section 5) sees every write
// that reaches the model. A random fuzz then mixes failures, AppleHDA activity
// and start/stop sequences.
// No hardware, no kernel headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_failure_isolation.cpp -o /tmp/host_failure_isolation
#include "FailureIsolation.hpp"
#include "SleepWake.hpp"
#include "HdaAccess.hpp"
#include "TGLDmicShared.h"
#include "MsiDmicProfile.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#ifdef NDEBUG
#error "host_failure_isolation relies on assert(); build without NDEBUG"
#endif

namespace {
using FailureIsolation::Phase;
using Lifecycle::Gate;
using Lifecycle::StartResult;

// ---- Controller layout ------------------------------------------------------
constexpr uint16_t kGcap = 0x9701;              // ISS 7, OSS 9, BSS 0: 16 descriptors
constexpr uint32_t kStreams = 16, kCap = 6, kLdr = 15, kCapTag = 7, kLdrTag = 9;
constexpr uint32_t kBarLen = 0x4000, kSpb = 0x700, kPp = 0x800, kMl = 0xC00;
constexpr uint32_t kPpctl = kPp + HDA::PP_PPCTL, kFcctl = kSpb + 0x04;
constexpr uint32_t kSpib6 = kSpb + 0x08 + 0x08 * kCap, kSpib15 = kSpb + 0x08 + 0x08 * kLdr;
constexpr uint32_t kEm2 = 0x1030;
constexpr uint32_t kSd6 = 0x80 + 0x20 * kCap, kSd15 = 0x80 + 0x20 * kLdr;
constexpr uint32_t kFwBytes = 525056 - 768;
// Acer IPC3 script sizes (setup 20, start 1, stop 2, teardown 8) stand in for
// the MSI script, which is pending (task 13.3).
constexpr uint32_t kSetupMsgs = 20, kStartMsgs = 1, kStopMsgs = 2, kTeardownMsgs = 8;
constexpr uint32_t CPA0 = 1u << 24, SPA0 = 1u << 16, CSTALL0 = 1u << 8, CRST0 = 1u;
static_assert(HdaAccess::captureIndex(kGcap) == kCap && HdaAccess::loaderIndex(kGcap) == kLdr &&
              HdaAccess::captureTag(kGcap) == kCapTag && HdaAccess::loaderTag(kGcap) == kLdrTag, "layout");

// Independent statement of the audit's DMIC-safe set (section 5), written with
// literal offsets so it does not reuse the guard it checks.
bool inSafeSet(uint32_t off, uint32_t width, uint32_t before, uint32_t after, bool pci) {
    const uint32_t diff = before ^ after;
    if (pci) {
        if (off == 0x48 && width == 4) return (diff & ~0x2u) == 0;     // CGCTL.ADSPDCGE
        if (off == 0x44 && width == 4) return (diff & ~0x4u) == 0;     // PGCTL.ADSPPGD
        return false;                                                   // DEVC, Command, PMCSR, ...
    }
    if (off >= 0x140 && off + width <= 0x160) {                         // SD6
        if (off == 0x140 && width == 4) return !(after & 0x1C) && ((after >> 20 & 0xF) == 0 || (after >> 20 & 0xF) == 7);
        return off >= 0x143;
    }
    if (off >= 0x260 && off + width <= 0x280) {                         // SD15
        if (off == 0x260 && width == 4) return !(after & 0x1C) && ((after >> 20 & 0xF) == 0 || (after >> 20 & 0xF) == 9);
        return off >= 0x263;
    }
    if (off == 0x804 && width == 4) return (diff & ~((1u << 6) | (1u << 15))) == 0;   // PPCTL PROCEN[6], [15]
    if (off == 0x704 && width == 4) return (diff & ~((1u << 6) | (1u << 15))) == 0;   // SPBFCCTL SPIBE[6], [15]
    if ((off == 0x738 || off == 0x780) && width == 4) return true;                    // SPIB[6], SPIB[15]
    if (off == 0x1030 && width == 4) return (diff & ~(1u << 13)) == 0;                // EM2.L1SEN
    return false;   // GCTL, INTCTL, STATESTS, CORB/RIRB, other descriptors, ML, D0I3C, ...
}

// ---- Fake shared controller -------------------------------------------------
struct Hw {
    uint8_t bar0[kBarLen] {};
    uint32_t cfg[64] {};
    uint32_t adspcs {0x00000F0F};                  // AppleHDA leaves cores in reset, stalled, unpowered
    uint32_t runStuck {0}, runNoSet {0}, srstStuck {0};   // per-descriptor behaviour injections
    bool cpaStuck {false}, cpaNoUp {false}, d3 {false};

    uint32_t raw32(uint32_t o) const { uint32_t v; memcpy(&v, bar0 + o, 4); return v; }
    void put32(uint32_t o, uint32_t v) { memcpy(bar0 + o, &v, 4); }
    uint32_t read(uint32_t o, uint32_t w) const {
        if (d3) return w == 4 ? UINT32_MAX : w == 2 ? 0xFFFFu : 0xFFu;
        uint32_t v = 0; memcpy(&v, bar0 + o, w); return v;
    }
    int sdIndex(uint32_t o) const {
        return (o >= 0x80 && o < 0x80 + 0x20 * kStreams && (o - 0x80) % 0x20 == 0) ? int((o - 0x80) / 0x20) : -1;
    }
    void write(uint32_t o, uint32_t w, uint32_t v) {
        if (d3) return;
        const int sd = sdIndex(o);
        if (sd >= 0 && w == 4) {                   // SD CTL + STS
            const uint32_t old = raw32(o), bit = 1u << sd;
            uint32_t ctl = v & 0x00FFFFFFu;
            if ((runStuck & bit) && (old & HDA::SD_CTL_RUN)) ctl |= HDA::SD_CTL_RUN;
            if ((runNoSet & bit) && !(old & HDA::SD_CTL_RUN)) ctl &= ~HDA::SD_CTL_RUN;
            if (srstStuck & bit) ctl = (ctl & ~HDA::SD_CTL_SRST) | (old & HDA::SD_CTL_SRST);
            const uint32_t sts = (old >> 24) & ~(v >> 24) & 0xFFu;   // RW1C
            put32(o, ctl | sts << 24);
            return;
        }
        if (w == 1 && o >= 0x83 && sdIndex(o - 3) >= 0) { bar0[o] = uint8_t(bar0[o] & ~v); return; }   // STS W1C
        memcpy(bar0 + o, &v, w);
    }
};

void baseline(Hw &h) {
    memset(h.bar0, 0, sizeof(h.bar0));
    memset(h.cfg, 0, sizeof(h.cfg));
    uint16_t g = kGcap; memcpy(h.bar0, &g, 2);
    h.put32(HDA::GCTL, 0x00000001);                // CRST = 1
    h.put32(HDA::INTCTL, 0xC0000003);              // GIE, CIE, SIE[0..1] (AppleHDA's streams)
    for (uint32_t i = 0; i < kStreams; ++i) {     // AppleHDA keeps tags on in0/in1/out0/out1 (TGL observation)
        const uint32_t tag = (i == 0 || i == 1) ? i + 1 : (i == 7 || i == 8) ? i - 6 : 0;
        h.put32(0x80 + 0x20 * i, tag << 20 | (i >= 7 ? 1u << 19 : 0u) /* stripe/dir bits stand-in */);
    }
    h.put32(kPpctl, HDA::PPCTL_GPROCEN);          // 0x40000000
    h.put32(kFcctl, 0);
    h.put32(kEm2, 0x00102040);
    h.put32(0x104A, 0);
    h.cfg[0x04 / 4] = 0x00100006;                  // Command: MEM + BME
    h.cfg[0x44 / 4] = 0x00000000;                  // PGCTL
    h.cfg[0x48 / 4] = 0x00000016;                  // CGCTL (MISCBDCGE etc.)
    h.cfg[0x78 / 4] = 0x00002800;                  // DEVC: NSNPEN set (as on Ventura/AppleHDA)
    h.adspcs = 0x00000F0F;
    h.runStuck = h.runNoSet = h.srstStuck = 0;
    h.cpaStuck = h.cpaNoUp = h.d3 = false;
}

// ---- Failure injections -------------------------------------------------------
enum class Fault : uint8_t {
    None,
    PowerGrant,        // IOKit never grants power state 1 within 3 s
    GuardEarlier,      // an earlier MSI guard rejection (latched)
    Devc,              // DEVC.NSNPEN clear: refused, DEVC never written
    Gprocen,           // PPCTL.GPROCEN = 0: refused
    LoaderBusy,        // SD15 carries a tag (AppleHDA): refused, no fallback
    CaptureBusyAtBoot, // SD6 busy before the boot
    FirmwareSha,       // SHA-256 mismatch
    AdspcsOwned,       // DSP already powered by someone else
    LoaderDma,         // loader DMA allocation fails
    LoaderRace,        // loader descriptor taken between selection and claim
    LoaderSrst,        // SD15 SRST stuck: claim fails, release fails -> loader quarantine
    CoreUp,            // CPA does not set
    CoreRun,           // core 0 does not leave reset
    RomAck, RomInit,   // ROM IPC timeouts
    FwEntered,         // DSP boot timeout (FW_ENTERED never seen)
    FwReady,           // FW_READY timeout
    Abi,               // FW_READY ABI mismatch
    LoaderRunStuck,    // loader RUN does not clear after the load -> loader quarantine
    GuardDuringBoot,   // a write the guard drops during the boot
    BootDspStuck,      // boot fails and core 0 does not power down -> latched
    CaptureBusy,       // SD6 taken after the boot: refused, no fallback
    CaptureDma,        // capture DMA allocation fails
    CaptureSrst,       // SD6 SRST stuck: claim fails, release fails -> capture quarantine
    SetupIpc,          // IPC timeout in the setup script (message k)
    CaptureRun,        // capture RUN does not set
    StartIpc,          // IPC timeout in the trigger-start
    DpibStall,         // DMA did not start
    GuardDuringStart,  // a write the guard drops during the start
    StopRunStuck,      // DMA did not start, and the rollback cannot stop it -> capture quarantine
    DspDownStuck,      // DMA did not start, and core 0 does not power down -> latched
    ControllerGone,    // controller leaves D0 during the pipeline start -> quarantine (HDA unavailable)
    Count
};
constexpr unsigned kFaults = unsigned(Fault::Count);
const char *faultName(Fault f) {
    static const char *n[] = {"none", "power grant", "guard earlier", "DEVC", "GPROCEN", "loader busy",
        "capture busy at boot", "firmware SHA-256", "ADSPCS owned", "loader DMA alloc", "loader race",
        "loader SRST stuck", "core up", "core run", "ROM ack", "ROM init", "FW_ENTERED timeout",
        "FW_READY timeout", "ABI mismatch", "loader RUN stuck", "guard during boot", "boot DSP stuck",
        "capture busy", "capture DMA alloc", "capture SRST stuck", "setup IPC timeout", "capture RUN",
        "start IPC timeout", "DPIB stall", "guard during start", "stop RUN stuck", "DSP down stuck",
        "controller gone"};
    static_assert(sizeof(n) / sizeof(n[0]) == kFaults, "fault names");
    return n[unsigned(f)];
}
struct Expect { StartResult result; bool latch; };
Expect expectFor(Fault f) {
    switch (f) {
        case Fault::None: return {StartResult::Streaming, false};
        case Fault::PowerGrant: return {StartResult::PowerFailed, false};
        case Fault::GuardEarlier: return {StartResult::BootFailed, true};
        case Fault::LoaderSrst: case Fault::LoaderRunStuck: case Fault::BootDspStuck:
            return {StartResult::BootFailed, true};
        case Fault::GuardDuringBoot: return {StartResult::BootFailed, true};
        case Fault::CaptureBusy: case Fault::CaptureDma: case Fault::SetupIpc: case Fault::CaptureRun:
        case Fault::StartIpc: case Fault::DpibStall: return {StartResult::PipelineFailed, false};
        case Fault::CaptureSrst: case Fault::GuardDuringStart: case Fault::StopRunStuck:
        case Fault::DspDownStuck: case Fault::ControllerGone: return {StartResult::PipelineFailed, true};
        default: return {StartResult::BootFailed, false};
    }
}

// ---- Model of the MSI service (TGLDmic, strict policy) -------------------------
struct Dmic {
    Hw &hw;
    Hw *expected {nullptr};          // AppleHDA's view: concurrent AppleHDA writes go to both
    uint32_t rng {1};
    unsigned appleHdaWrites {0};
    bool appleHdaActive {false};
    // driver state (TGLDmic members)
    uint32_t guardRejects {0}, hwWrites {0}, unsafeWrites {0};
    FailureIsolation::Claim ldr {}, cap {};
    FailureIsolation::Gating gating {};
    FailureIsolation::Status st {};
    SleepWake::State sw {};
    bool loaderQuarantined {false}, captureQuarantined {false};
    bool captureOwned {false}, setupDone {false}, triggered {false}, streaming {false};
    bool keepRunning {false}, dspOwned {false}, pmWanted {false};
    uint32_t bootState {0}, clients {0}, boots {0}, bootsThisStart {0};
    int loaderDma {0}, sessionDma {0}, ring {0};
    uint64_t elapsedUs {0};
    std::string bootResult, captureResult, failReason;
    Fault fault {Fault::None};
    uint32_t faultMsg {0};
    bool injected {false};
    bool em2Skipped {false};         // gating restored while BAR0 read all-ones: EM2.L1SEN left (controller gone)

    explicit Dmic(Hw &h) : hw(h) {}
    HdaAccess::Layout layout() const { return {HdaAccess::Policy::Strict, kBarLen, kGcap, kPp, kSpb, kMl}; }

    // AppleHDA runs concurrently: at poll points it may change its own state,
    // which goes to the hardware and to AppleHDA's expected image alike. Bits
    // the DMIC driver owns keep each image's own value.
    void appleHda() {
        if (!appleHdaActive || !expected) return;
        rng = rng * 1103515245u + 12345u;
        if ((rng >> 16) % 5) return;
        const uint32_t k = (rng >> 8) % 6, r = rng >> 4;
        for (Hw *t : {&hw, expected}) {
            switch (k) {
                case 0: t->write(kEm2, 4, (t->raw32(kEm2) & (1u << 13)) | (r & ~(1u << 13) & 0x00FFFFFFu)); break;
                case 1: t->cfg[0x48 / 4] = (t->cfg[0x48 / 4] & 0x2u) | (r & ~0x2u & 0xFFu); break;
                case 2: t->cfg[0x44 / 4] = (t->cfg[0x44 / 4] & 0x4u) | (r & ~0x4u & 0xF0u); break;
                case 3: t->write(HDA::INTCTL, 4, 0xC0000000u | (r & 0x183u)); break;
                case 4: { const uint32_t sd = 0x80 + 0x20 * ((r & 1) ? 7 : 0); t->write(sd, 4, t->raw32(sd) ^ HDA::SD_CTL_RUN); break; }
                default: { const uint32_t sd = 0x80 + 0x20 * ((r & 1) ? 8 : 1); t->write(sd + HDA::SD_CBL, 4, r); break; }
            }
        }
        ++appleHdaWrites;
    }
    // A failure cause on AppleHDA's side (DEVC, GPROCEN, a busy descriptor, an
    // owned DSP): applied to both images and undone when the cause goes away.
    struct Undo { int kind; uint32_t off, hwOld, expOld; };
    Undo undo[8] {};
    unsigned undoCount {0};
    void side(int kind, uint32_t off, uint32_t v) {   // kind 0: BAR0 dword, 1: PCI config, 2: ADSPCS
        Undo &u = undo[undoCount++];
        u.kind = kind; u.off = off;
        auto get = [&](Hw &t) { return kind == 0 ? t.raw32(off) : kind == 1 ? t.cfg[off / 4] : t.adspcs; };
        auto put = [&](Hw &t, uint32_t x) { if (kind == 0) t.put32(off, x); else if (kind == 1) t.cfg[off / 4] = x; else t.adspcs = x; };
        u.hwOld = get(hw); u.expOld = get(*expected);
        put(hw, v); put(*expected, v);
    }
    void undoSide() {
        while (undoCount) {
            const Undo &u = undo[--undoCount];
            auto put = [&](Hw &t, uint32_t x) { if (u.kind == 0) t.put32(u.off, x); else if (u.kind == 1) t.cfg[u.off / 4] = x; else t.adspcs = x; };
            put(hw, u.hwOld); put(*expected, u.expOld);
        }
    }
    // The driver-side hardware misbehaviour ends (as after a reboot of the fault).
    void clearInjections() {
        hw.runStuck = hw.runNoSet = hw.srstStuck = 0;
        hw.cpaNoUp = hw.cpaStuck = hw.d3 = false;
        if (hw.adspcs & CPA0 && !(hw.adspcs & SPA0)) hw.adspcs &= ~CPA0;
    }

    // ---- FailureIsolation register backend (TGLDmic::HdaRegs) ----
    uint32_t r32(uint32_t o) { return hw.read(o, 4); }
    void wr(uint32_t o, uint32_t w, uint32_t v) {
        // TGLDmic::bar0WriteOk: the HdaAccess guard, then the write.
        const HdaAccess::Layout l = layout();
        const uint32_t cur = HdaAccess::bar0NeedsCurrent(l, o, w) ? r32(o) : 0;
        if (!HdaAccess::bar0WriteAllowed(l, o, w, v, cur)) { ++guardRejects; return; }
        uint32_t before = 0; memcpy(&before, hw.bar0 + o, w);      // raw value, also while the model is in D3
        if (!inSafeSet(o, w, before, v, false)) ++unsafeWrites;
        ++hwWrites;
        hw.write(o, w, v);
    }
    void w32(uint32_t o, uint32_t v) { wr(o, 4, v); }
    void w16(uint32_t o, uint16_t v) { wr(o, 2, v); }
    void w8(uint32_t o, uint8_t v) { wr(o, 1, v); }
    bool poll(uint32_t o, uint32_t mask, uint32_t want, uint32_t us) {
        appleHda();
        const uint32_t v = r32(o);
        const bool ok = v != UINT32_MAX && (v & mask) == want;
        elapsedUs += ok ? 10 : us;
        return ok;
    }
    uint32_t cfgRead32(uint32_t o) { return hw.cfg[o / 4]; }
    void cfgWrite32(uint32_t o, uint32_t v) {
        if (!HdaAccess::pciWriteAllowed(HdaAccess::Policy::Strict, o, 4, v, hw.cfg[o / 4])) { ++guardRejects; return; }
        if (!inSafeSet(o, 4, hw.cfg[o / 4], v, true)) ++unsafeWrites;
        ++hwWrites;
        hw.cfg[o / 4] = v;
    }
    void dw32(uint32_t o, uint32_t v) {               // BAR4: only ADSPCS is modelled
        if (!HdaAccess::bar4WriteAllowed(HdaAccess::Policy::Strict, o, 4)) { ++guardRejects; return; }
        if (hw.d3) return;
        ++hwWrites;
        uint32_t cs = v & ~0x0F000000u;
        cs |= hw.adspcs & 0x0F000000u;
        if ((cs & SPA0) && !hw.cpaNoUp) cs |= CPA0;
        if (!(cs & SPA0) && !hw.cpaStuck) cs &= ~CPA0;
        hw.adspcs = cs;
    }
    uint32_t d32() const { return hw.d3 ? UINT32_MAX : hw.adspcs; }

    // ---- TGLDmic helpers ----
    bool reachable() const { return !hw.d3; }
    bool dspAlive() const {
        const uint32_t cs = d32();
        return bootState == 1 && reachable() && cs != UINT32_MAX && (cs & CPA0) && !(cs & (CSTALL0 | CRST0));
    }
    bool latchNow() const { return captureQuarantined || loaderQuarantined || guardRejects; }
    void fail(const char *w) { bootResult = std::string("FAIL ") + w; bootState = 2; }
    void capFail(const char *w) { captureResult = std::string("FAIL ") + w; }
    bool at(Fault f) { if (fault != f) return false; injected = true; return true; }
    void corePowerDown() {
        if (!reachable()) return;
        dw32(DSP::ADSPCS, d32() | CSTALL0);
        dw32(DSP::ADSPCS, d32() | CRST0);
        poll(0, 0, 0, 0);                              // CRST poll (immediate in the model)
        dw32(DSP::ADSPCS, d32() & ~SPA0);
        elapsedUs += (d32() & CPA0) ? FailureIsolation::kCorePollUs : 10;
    }
    HdaAccess::Selection select(bool loader) {
        uint32_t ctl[kStreams];
        for (uint32_t i = 0; i < kStreams; ++i) ctl[i] = r32(0x80 + 0x20 * i);
        return loader ? HdaAccess::selectLoader(kGcap, ctl, kStreams, r32(kPpctl), 0)
                      : HdaAccess::selectCapture(kGcap, ctl, kStreams, r32(kPpctl), 0);
    }
    void badWrite() { w32(0x80 + 0x20 * 5, r32(0x80 + 0x20 * 5) | HDA::SD_CTL_RUN); }   // AppleHDA's in5: refused

    // ---- TGLDmic::BootOps / ServiceUnwind (FailureIsolation::unwind adapters) ----
    struct BootOps {
        Dmic &d; const char *why {nullptr};
        bool stopCapture() { return true; }
        bool stopLoader() {
            if (!d.poll(kSd15, HDA::SD_CTL_RUN, 0, FailureIsolation::kLoaderRunClearUs)) { d.ldr.stuck = true; why = "loader RUN stuck"; return false; }
            if (!FailureIsolation::releaseClaim(d, FailureIsolation::Caps{kPp, kSpb}, d.ldr)) { why = "loader reset failed"; return false; }
            return true;
        }
        FailureIsolation::DspOff dspOff() {
            d.corePowerDown();
            if (!d.reachable()) return FailureIsolation::DspOff::Off;
            return (d.d32() & CPA0) ? FailureIsolation::DspOff::Stuck : FailureIsolation::DspOff::Off;
        }
        void restoreGating() { if (!d.reachable()) d.em2Skipped = true; FailureIsolation::gatingRestore(d, d.gating); }
        void releaseCaptureDma() {}
        void releaseLoaderDma() { d.loaderDma = 0; }
        void releasePower() {}
    };
    struct ServiceUnwind {
        Dmic &d;
        bool stopCapture() { return d.stopService(); }
        bool stopLoader() { return true; }
        FailureIsolation::DspOff dspOff() {
            if (!d.reachable()) return FailureIsolation::DspOff::Lost;
            const bool alive = d.dspAlive();
            d.corePowerDown();
            if (d.d32() & CPA0) return FailureIsolation::DspOff::Stuck;
            return alive ? FailureIsolation::DspOff::Off : FailureIsolation::DspOff::Lost;
        }
        void restoreGating() { if (!d.reachable()) d.em2Skipped = true; FailureIsolation::gatingRestore(d, d.gating); }
        void releaseCaptureDma() { d.sessionDma = 0; }
        void releaseLoaderDma() {}
        void releasePower() { d.pmWanted = false; }
    };

    // ---- bootDsp (MSI path, DspBoot.cpp order) ----
    bool bootDsp() {
        ++bootsThisStart;
        if (loaderQuarantined) { fail("quarantined earlier"); return false; }
        bootState = 0;
        if (at(Fault::GuardEarlier)) guardRejects = 1;
        if (guardRejects) { fail("MSI: access guard refused a write earlier"); return false; }
        if (at(Fault::Devc)) side(1, 0x78, hw.cfg[0x78 / 4] & ~(1u << 11));
        if (!(hw.cfg[0x78 / 4] & (1u << 11))) { fail("MSI: DEVC no-snoop clear; DEVC not written"); return false; }
        if (at(Fault::Gprocen)) side(0, kPpctl, hw.raw32(kPpctl) & ~HDA::PPCTL_GPROCEN);
        if (at(Fault::LoaderBusy)) side(0, kSd15, hw.raw32(kSd15) | 3u << 20);
        if (at(Fault::CaptureBusyAtBoot)) side(0, kSd6, hw.raw32(kSd6) | 5u << 20);
        if (!select(true).ok()) { fail("MSI loader SD[ISS+OSS-1] refused"); return false; }
        if (!select(false).ok()) { fail("MSI capture SD[ISS-1] refused"); return false; }
        const uint32_t rejectsAtEntry = guardRejects;
        if (at(Fault::AdspcsOwned)) side(2, 0, hw.adspcs | SPA0 | CPA0);
        if (d32() & (0x0F000000u | 0x000F0000u)) { fail("DSP already owned or powered"); return false; }
        if (at(Fault::FirmwareSha)) { fail("firmware SHA-256 mismatch"); return false; }
        if (at(Fault::LoaderDma)) { fail("DMA alloc (<4GB scatter-gather)"); return false; }
        loaderDma = 2;
        if (at(Fault::LoaderRace)) {
            side(0, kSd15, hw.raw32(kSd15) | 2u << 20);
            if (!select(true).ok()) { loaderDma = 0; fail("loader no longer idle"); return false; }
        }
        FailureIsolation::gatingOff(*this, gating);
        if (at(Fault::LoaderSrst)) hw.srstStuck |= 1u << kLdr;
        bool ok = false;
        do {
            if (!FailureIsolation::claimLoader(*this, FailureIsolation::Caps{kPp, kSpb}, ldr, kLdr, kLdrTag, kFwBytes, 0x10000000ull, 1)) { fail("loader stream reset"); break; }
            if (at(Fault::BootDspStuck)) hw.cpaStuck = true;
            if (at(Fault::CoreUp)) hw.cpaNoUp = true;
            dw32(DSP::ADSPCS, d32() | SPA0);
            if (!(d32() & CPA0)) { elapsedUs += FailureIsolation::kCorePowerUpPolls * FailureIsolation::kCorePollUs; fail("core0 power up (CPA)"); break; }
            if (at(Fault::CoreRun)) { elapsedUs += FailureIsolation::kCorePollUs; fail("core0 leave reset"); break; }
            dw32(DSP::ADSPCS, d32() & ~CRST0);
            dw32(DSP::ADSPCS, d32() & ~CSTALL0);
            if (at(Fault::RomAck)) { elapsedUs += FailureIsolation::kRomIpcAckUs; fail("ROM IPC ack (HIPCIDA)"); break; }
            if (at(Fault::RomInit)) { elapsedUs += FailureIsolation::kRomInitUs; fail("ROM init done"); break; }
            if (at(Fault::LoaderRunStuck)) hw.runStuck |= 1u << kLdr;
            w32(kSd15, r32(kSd15) | HDA::SD_CTL_RUN);            // MSI: RUN only, no interrupt enables (K4)
            appleHda();
            if (at(Fault::FwEntered) || at(Fault::BootDspStuck)) {
                elapsedUs += FailureIsolation::kFwLoadTraceUs + FailureIsolation::kFwEnteredUs;
                w32(kSd15, r32(kSd15) & ~(HDA::SD_CTL_RUN | HdaAccess::kSdCtlIntMask));
                fail("FW_ENTERED"); break;
            }
            w32(kSd15, r32(kSd15) & ~(HDA::SD_CTL_RUN | HdaAccess::kSdCtlIntMask));
            if (at(Fault::FwReady)) { elapsedUs += FailureIsolation::kFwReadyUs; fail("FW_READY (HIPCTDR)"); break; }
            if (at(Fault::Abi)) { fail("FW_READY ABI mismatch"); break; }
            if (at(Fault::GuardDuringBoot)) badWrite();
            if (guardRejects != rejectsAtEntry) { fail("MSI: access guard refused a write during the boot"); break; }
            ok = true;
        } while (false);
        BootOps bops {*this};
        FailureIsolation::Held lh {};
        lh.loader = true; lh.loaderDma = true;
        if (FailureIsolation::unwind(bops, lh).loaderStuck) { loaderQuarantined = true; fail(bops.why); ok = false; }
        if (ok) { bootResult = "OK FW_READY"; bootState = 1; ++boots; }
        const bool stayUp = ok && keepRunning;
        if (!stayUp) {
            FailureIsolation::Held dh {};
            dh.dsp = true; dh.gating = gating.off;
            if (FailureIsolation::unwind(bops, dh).dsp == FailureIsolation::DspOff::Stuck) {
                if (ok) fail("DSP core 0 did not power down");
                loaderQuarantined = true; ok = false;
            }
        }
        return ok;
    }

    // ---- startService (Capture.cpp order) ----
    bool startService() {
        if (streaming) return true;
        if (!dspOwned || !dspAlive() || captureQuarantined || loaderQuarantined) { capFail("preconditions"); return false; }
        if (guardRejects) { capFail("MSI: access guard refused a write earlier"); return false; }
        if (at(Fault::CaptureBusy)) side(0, kSd6, hw.raw32(kSd6) | HDA::SD_CTL_RUN);
        if (!select(false).ok()) { capFail("MSI capture SD[ISS-1] refused"); return false; }
        if (at(Fault::CaptureDma)) { sessionDma = 0; capFail("capture DMA alloc"); return false; }
        ring = 1; sessionDma = 2;
        captureOwned = true;
        if (at(Fault::CaptureSrst)) hw.srstStuck |= 1u << kCap;
        if (!FailureIsolation::claimCapture(*this, FailureIsolation::Caps{kPp, kSpb}, cap, kCap, kCapTag, 0x10000, MsiDmic::hdaFormat, 3, 0x20000000ull)) {
            capFail("capture stream reset"); return false;
        }
        for (uint32_t i = 0; i < kSetupMsgs; ++i) {
            appleHda();
            if (fault == Fault::SetupIpc && i == faultMsg % kSetupMsgs) { injected = true; elapsedUs += Lifecycle::kIpcReplyTimeoutUs; capFail("setup IPC timeout"); return false; }
        }
        setupDone = true;
        if (at(Fault::CaptureRun)) hw.runNoSet |= 1u << kCap;
        if (at(Fault::StopRunStuck)) hw.runStuck |= 1u << kCap;
        w32(kSd6, r32(kSd6) | HDA::SD_CTL_RUN);
        if (!poll(kSd6, HDA::SD_CTL_RUN, HDA::SD_CTL_RUN, FailureIsolation::kCaptureRunUs)) { capFail("capture RUN"); return false; }
        if (at(Fault::StartIpc)) { elapsedUs += Lifecycle::kIpcReplyTimeoutUs; capFail("start IPC timeout"); return false; }
        triggered = true;
        if (at(Fault::DpibStall) || at(Fault::StopRunStuck) || at(Fault::DspDownStuck) || at(Fault::ControllerGone)) {
            if (fault == Fault::DspDownStuck) hw.cpaStuck = true;
            if (fault == Fault::ControllerGone) hw.d3 = true;
            elapsedUs += FailureIsolation::kDpibProgressUs;
            capFail("DMA did not start"); return false;
        }
        if (at(Fault::GuardDuringStart)) badWrite();
        if (guardRejects) { capFail("MSI: access guard refused a write during the start"); return false; }
        streaming = true;
        captureResult = "OK continuous stereo DMA";
        return true;
    }

    // ---- stopService ----
    bool stopService() {
        streaming = false;
        if (!captureOwned) return !captureQuarantined;
        if (!cap.active()) { captureOwned = setupDone = triggered = false; return !captureQuarantined; }
        if (!reachable() || !(r32(HDA::GCTL) & 1)) { cap.stuck = true; captureQuarantined = true; capFail("HDA unavailable; DMA retained"); return false; }
        if (triggered && dspAlive()) elapsedUs += 10;                  // STREAM_TRIG_STOP
        if (!FailureIsolation::stopReset(*this, kSd6)) { cap.stuck = true; captureQuarantined = true; capFail("DMA stop failed"); return false; }
        if (setupDone && dspAlive()) elapsedUs += 10 * (kStopMsgs - 1 + kTeardownMsgs);
        FailureIsolation::releaseBits(*this, FailureIsolation::Caps{kPp, kSpb}, cap);
        captureOwned = setupDone = triggered = false;
        return true;
    }

    // ---- finishService ----
    void finishService() {
        ServiceUnwind ops {*this};
        FailureIsolation::Held h {};
        h.quarantined = captureQuarantined || loaderQuarantined;
        h.capture = captureOwned;
        h.captureDma = sessionDma != 0;
        h.dsp = dspOwned;
        h.gating = gating.off;
        h.power = true;
        const FailureIsolation::Unwound u = FailureIsolation::unwind(ops, h);
        if (u.dsp != FailureIsolation::DspOff::Off) {
            if (!captureQuarantined && !loaderQuarantined) capFail(u.dsp == FailureIsolation::DspOff::Stuck ? "DSP power down failed" : "DSP ownership lost");
            captureQuarantined = true;
        }
        dspOwned = false; keepRunning = false; bootState = 0;
        if (captureQuarantined || loaderQuarantined) FailureIsolation::recordLatch(st);
    }

    // ---- TGLDmic::ServiceOps (Lifecycle + SleepWake Ops) ----
    struct Ops {
        Dmic &d;
        bool streaming() { return d.streaming; }
        bool powerUp() {
            d.captureResult.clear(); d.bootResult.clear();
            d.pmWanted = true;
            if (d.at(Fault::PowerGrant)) { d.elapsedUs += FailureIsolation::kPowerGrantUs; return false; }
            return true;
        }
        void releasePower() { d.pmWanted = false; }
        bool firmwareRunning() { return d.dspAlive(); }
        bool bootFirmware() { d.keepRunning = true; return d.bootDsp(); }
        void abandonBoot() { d.keepRunning = false; d.pmWanted = false; }
        void claimDsp() { d.dspOwned = true; }
        bool startPipeline() { return d.startService(); }
        void rollback() { d.finishService(); }
        void finish() { d.finishService(); }
        bool powerLossPending() const { return false; }
        bool captureActive() const { return d.streaming || d.setupDone || d.triggered || d.captureOwned; }
        bool dspPowered() const { return d.dspOwned || d.keepRunning || d.gating.off; }
    };
    Lifecycle::GateIn gateIn() const {
        return Lifecycle::GateIn{true, true, false, true, true, captureQuarantined || loaderQuarantined, !hw.d3, true};
    }
    // TGLDmic::gatedStart + noteStart: one explicit client start.
    Lifecycle::StartOutcome start() {
        elapsedUs = 0; bootsThisStart = 0; injected = false;
        Ops ops {*this};
        auto g = SleepWake::guard(ops, sw);
        const Lifecycle::StartOutcome o = Lifecycle::clientStart(g, gateIn(), clients);
        if (o.gate == Gate::Proceed && o.result == StartResult::PowerFailed) capFail("start: power state 1 not granted");
        const uint32_t failuresBefore = st.failures;
        FailureIsolation::recordStart(st, o, latchNow());
        if (st.failures != failuresBefore)                          // TGLDmic::noteStart: the failed step's text
            failReason = o.result == StartResult::BootFailed ? bootResult : captureResult;
        if (!st.failed) failReason.clear();
        return o;
    }
    void stop() { Ops ops {*this}; auto g = SleepWake::guard(ops, sw); Lifecycle::clientStop(g, clients); }
    uint32_t stateBits() const {
        return kTGLDmicStateService | (dspAlive() ? kTGLDmicStateDspUp : 0u) | (streaming ? kTGLDmicStateStreaming : 0u) |
               (FailureIsolation::failedBit(st, latchNow()) ? kTGLDmicStateFailed : 0u);
    }
};


// ---- Checks -------------------------------------------------------------------
// Every register is compared with AppleHDA's value, except the fields of the two
// DMIC descriptors that the DMIC-safe set lets the driver leave programmed
// (LPIB, CBL, LVI, FMT) and, for a stuck (quarantined) descriptor, the
// descriptor itself and its PROCEN/SPIBE/SPIB. EM2.L1SEN is exempt only when
// the controller was unreachable at the restore (it reads all-ones then).
void checkRestored(const Dmic &d, const Hw &exp, bool dspMayStayOn) {
    const Hw &hw = d.hw;
    auto skip = [&](uint32_t o) -> bool {
        for (uint32_t sd : {kSd6, kSd15}) {
            const bool stuck = (sd == kSd6 && d.cap.stuck) || (sd == kSd15 && d.ldr.stuck);
            if (o >= sd && o < sd + 0x20) {
                if (stuck) return true;
                const uint32_t f = o - sd;
                if ((f >= 0x04 && f < 0x10) || (f >= 0x12 && f < 0x14)) return true;   // LPIB, CBL, LVI, FMT
            }
        }
        if (o >= kSpib6 && o < kSpib6 + 4 && d.cap.stuck) return true;
        if (o >= kSpib15 && o < kSpib15 + 4 && d.ldr.stuck) return true;
        if (o >= kPpctl && o < kPpctl + 4) return true;      // checked bit by bit below
        if (o >= kFcctl && o < kFcctl + 4) return true;
        if (o >= kEm2 && o < kEm2 + 4) return true;
        return false;
    };
    for (uint32_t o = 0; o < kBarLen; ++o) {
        if (skip(o) || hw.bar0[o] == exp.bar0[o]) continue;
        std::fprintf(stderr, "BAR0 byte 0x%04x: 0x%02x, AppleHDA 0x%02x\n", o, hw.bar0[o], exp.bar0[o]);
        assert(false);
    }
    const uint32_t stuckBits = (d.cap.stuck ? 1u << kCap : 0u) | (d.ldr.stuck ? 1u << kLdr : 0u);
    assert(((hw.raw32(kPpctl) ^ exp.raw32(kPpctl)) & ~stuckBits) == 0);
    assert(((hw.raw32(kFcctl) ^ exp.raw32(kFcctl)) & ~stuckBits) == 0);
    assert(((hw.raw32(kEm2) ^ exp.raw32(kEm2)) & ~(d.em2Skipped ? 1u << 13 : 0u)) == 0);
    for (uint32_t i = 0; i < 64; ++i) assert(hw.cfg[i] == exp.cfg[i]);   // DEVC, Command, PMCSR, CGCTL, PGCTL
    if (!dspMayStayOn) assert(!(hw.adspcs & (SPA0 | CPA0)) && (hw.adspcs & 0xFFFF) == (exp.adspcs & 0xFFFF));
}

// Resources once no start is streaming.
void checkReleased(const Dmic &d) {
    assert(!d.pmWanted);                                   // no power request: AppleHDAController may idle
    assert(!d.gating.off && !d.dspOwned && !d.keepRunning && !d.streaming);
    assert(d.captureOwned == d.cap.stuck);
    assert(d.ldr.active() == d.ldr.stuck && d.cap.active() == d.cap.stuck);
    assert(d.loaderDma == (d.ldr.stuck ? 2 : 0));          // memory a stuck engine may address is retained
    assert(d.sessionDma == (d.cap.stuck ? 2 : 0));
    assert(d.clients == 0);
    assert(d.st.latched == d.latchNow() || d.st.attempts == 0);
}

bool dspMayStayOn(const Dmic &d, Fault f) {
    return f == Fault::AdspcsOwned || f == Fault::BootDspStuck || f == Fault::DspDownStuck || f == Fault::ControllerGone ||
           (d.hw.adspcs & SPA0);
}

struct Tally { unsigned paths = 0, latched = 0, retried = 0; };

// One injected failure: start, check, then the next explicit start.
void runOne(Fault f, uint32_t msg, Tally &t) {
    Hw hw; baseline(hw);
    Hw exp = hw;
    Dmic d(hw);
    d.expected = &exp;
    d.fault = f; d.faultMsg = msg;
    const Lifecycle::StartOutcome o = d.start();
    const Expect e = expectFor(f);
    if (f != Fault::None) assert(d.injected);
    if (o.result != e.result) std::fprintf(stderr, "%s: result %u\n", faultName(f), unsigned(o.result));
    assert(o.gate == Gate::Proceed && o.result == e.result);
    assert(d.unsafeWrites == 0);                          // nothing outside the DMIC-safe set reached the model
    assert(d.bootsThisStart <= FailureIsolation::kAttemptsPerStart);
    assert(d.elapsedUs <= FailureIsolation::startWorstUs(kSetupMsgs, kStartMsgs, kStopMsgs, kTeardownMsgs));
    if (f == Fault::None) {
        assert(d.streaming && d.clients == 1 && !d.st.failed && d.failReason.empty());
        assert(!(d.stateBits() & kTGLDmicStateFailed) && (d.stateBits() & kTGLDmicStateStreaming));
        d.stop();
        checkReleased(d);
        checkRestored(d, exp, false);
        return;
    }
    ++t.paths;
    checkReleased(d);
    checkRestored(d, exp, dspMayStayOn(d, f));
    // Terminal state: reported through getInfo, with the step's reason.
    assert(d.st.failed && d.st.attempts == 1 && d.st.failures == 1);
    assert(d.stateBits() & kTGLDmicStateFailed);
    if (d.failReason.compare(0, 4, "FAIL") != 0) std::fprintf(stderr, "%s: reason '%s'\n", faultName(f), d.failReason.c_str());
    assert(d.failReason.compare(0, 4, "FAIL") == 0);
    if (d.latchNow() != e.latch) std::fprintf(stderr, "%s: latch %d\n", faultName(f), d.latchNow());
    assert(d.latchNow() == e.latch && d.st.latched == e.latch);
    assert(d.st.phase == (e.latch ? Phase::Latched : FailureIsolation::phaseOf(e.result)));
    // The next explicit start, with the cause gone.
    d.undoSide();
    d.clearInjections();
    d.fault = Fault::None;
    const uint32_t writesBefore = d.hwWrites;
    const Lifecycle::StartOutcome n = d.start();
    if (e.latch) {
        ++t.latched;
        // Failed until reboot: refused, no register access, still reported.
        assert(n.result != StartResult::Streaming && d.hwWrites == writesBefore);
        assert(d.st.latched && (d.stateBits() & kTGLDmicStateFailed) && !d.pmWanted);
        assert(d.bootsThisStart <= 1 && d.st.failures <= 2);
    } else {
        ++t.retried;
        // Failed until the next explicit start: that start is one new attempt and works.
        assert(n.gate == Gate::Proceed && n.result == StartResult::Streaming);
        assert(!d.st.failed && !(d.stateBits() & kTGLDmicStateFailed) && d.st.attempts == 2);
        assert(d.failReason.empty());
        d.stop();
        checkReleased(d);
        checkRestored(d, exp, false);
    }
    assert(d.unsafeWrites == 0);
}

// Every failure path, and the IPC failure at every message of the setup script.
void testEveryPath() {
    Tally t;
    for (unsigned f = 0; f < kFaults; ++f) {
        if (Fault(f) == Fault::SetupIpc) for (uint32_t m = 0; m < kSetupMsgs; ++m) runOne(Fault(f), m, t);
        else runOne(Fault(f), 0, t);
    }
    assert(t.paths == (kFaults - 1) + (kSetupMsgs - 1));
    std::printf("host_failure_isolation: %u injected failure paths (%u latched until reboot, %u cleared by the next start)\n",
                t.paths, t.latched, t.retried);
}

// Before any service exists: probe/start failure, NHLT absent or unparsable,
// profile mismatch. The kext is then a PCI-only observer (BAR0 never mapped)
// or, for a matched MSI board without the service, a ReadOnly observer.
void testPreService() {
    struct NoOps {
        unsigned calls = 0;
        bool streaming() { ++calls; return false; }
        bool powerUp() { ++calls; return false; }
        void releasePower() { ++calls; }
        bool firmwareRunning() { ++calls; return false; }
        bool bootFirmware() { ++calls; return false; }
        void abandonBoot() { ++calls; }
        void claimDsp() { ++calls; }
        bool startPipeline() { ++calls; return false; }
        void rollback() { ++calls; }
        void finish() { ++calls; }
    } none;
    uint32_t clients = 0;
    const Lifecycle::GateIn unmatched {true, true, false, false, false, false, true, true};   // ADL, no profile
    assert(Lifecycle::clientStart(none, unmatched, clients).gate == Gate::Unsupported && none.calls == 0);
    const Lifecycle::GateIn observer {false, true, false, false, false, false, true, true};
    assert(Lifecycle::clientStart(none, observer, clients).gate == Gate::Unsupported && none.calls == 0);
    const Lifecycle::GateIn pending {true, true, false, true, false, false, true, true};    // MSI service, no IPC3 script
    assert(Lifecycle::clientStart(none, pending, clients).gate == Gate::PendingIpc3 && none.calls == 0);
    // Task 8.5: the shipped MSI profile carries its script, so its service
    // passes the gate (and then runs the bring-up tested below).
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script");
    const Lifecycle::GateIn shipped {true, true, false, true, MsiDmic::ipc3ScriptAvailable, false, true, true};
    assert(Lifecycle::startGate(shipped, 0) == Gate::Proceed);
    const HdaAccess::Layout ro {HdaAccess::Policy::ReadOnly, kBarLen, kGcap, kPp, kSpb, kMl};
    for (uint32_t o = 0; o + 4 <= kBarLen; o += 4) assert(!HdaAccess::bar0WriteAllowed(ro, o, 4, 0, 0));
    for (uint32_t o = 0; o < 0x100; o += 4) assert(!HdaAccess::pciWriteAllowed(HdaAccess::Policy::ReadOnly, o, 4, 0, 0));
    assert(!HdaAccess::bar4WriteAllowed(HdaAccess::Policy::ReadOnly, DSP::ADSPCS, 4));
    // A pending or refused start is not a failure of the driver.
    FailureIsolation::Status s;
    FailureIsolation::recordStart(s, {Gate::PendingIpc3, StartResult::NotStarted}, false);
    FailureIsolation::recordStart(s, {Gate::Unsupported, StartResult::NotStarted}, false);
    assert(!s.failed && !s.latched && s.attempts == 0 && !FailureIsolation::failedBit(s, false));
}

// Requirement 9.9: while DMIC capture runs, AppleHDA plays and records on its
// own descriptors; the driver's writes never leave the DMIC-safe set, and
// AppleHDA's registers stay exactly as AppleHDA sets them.
void testAnalogStaysEnabled() {
    Hw hw; baseline(hw);
    Hw exp = hw;
    Dmic d(hw);
    d.expected = &exp; d.appleHdaActive = true; d.rng = 7;
    assert(d.start().result == StartResult::Streaming);
    const uint32_t writes = d.hwWrites;
    // Speaker/headphone (out0/out1) and the headset mic (in0) running, with
    // AppleHDA's interrupt enables, while the DMIC streams on SD6.
    for (uint32_t sd : {0u, 7u, 8u}) {
        const uint32_t off = 0x80 + 0x20 * sd;
        for (Hw *t : {&hw, &exp}) t->write(off, 4, t->raw32(off) | HDA::SD_CTL_RUN | HdaAccess::kSdCtlIntMask);
    }
    for (Hw *t : {&hw, &exp}) t->put32(HDA::INTCTL, 0xC0000181);
    for (int i = 0; i < 400; ++i) d.appleHda();
    // A second client is refused without access; position reads are reads.
    assert(d.start().gate == Gate::Busy && d.hwWrites == writes);
    for (int i = 0; i < 100; ++i) { (void)d.r32(0x1084 + 0x20 * kCap); (void)d.r32(kSd6); }
    assert(d.hwWrites == writes && d.unsafeWrites == 0);
    assert(hw.raw32(HDA::GCTL) == exp.raw32(HDA::GCTL) && (hw.raw32(HDA::GCTL) & 1));   // CRST never touched
    assert(hw.raw32(HDA::INTCTL) == exp.raw32(HDA::INTCTL));
    assert(hw.raw32(kPpctl) & HDA::PPCTL_GPROCEN);
    for (uint32_t i = 0; i < kStreams; ++i)
        if (i != kCap && i != kLdr) assert(hw.raw32(0x80 + 0x20 * i) == exp.raw32(0x80 + 0x20 * i));
    for (uint32_t o : {0x04u, 0x78u}) assert(hw.cfg[o / 4] == exp.cfg[o / 4]);       // Command, DEVC
    // The power request is held (it keeps AppleHDAController's domain up; a
    // power child cannot lower its parent).
    assert(d.pmWanted);
    d.stop();
    checkReleased(d);
    checkRestored(d, exp, false);
    assert(d.unsafeWrites == 0 && d.appleHdaWrites > 20);
}

void testBoundsAndStatus() {
    using namespace FailureIsolation;
    static_assert(startFitsBudget(kSetupMsgs, kStartMsgs, kStopMsgs, kTeardownMsgs), "Acer-size start bound");
    // The MSI script from the task 8.5 trace has the same message counts.
    constexpr uint32_t msiSetup = sizeof(MsiDmic::setup) / sizeof(MsiDmic::setup[0]),
                       msiStart = sizeof(MsiDmic::start) / sizeof(MsiDmic::start[0]),
                       msiStop = sizeof(MsiDmic::stop) / sizeof(MsiDmic::stop[0]),
                       msiTeardown = sizeof(MsiDmic::teardown) / sizeof(MsiDmic::teardown[0]);
    static_assert(startFitsBudget(msiSetup, msiStart, msiStop, msiTeardown), "MSI start bound");
    assert(startWorstUs(msiSetup, msiStart, msiStop, msiTeardown) == 23938700u);
    static_assert(msiSetup == kSetupMsgs && msiStart == kStartMsgs && msiStop == kStopMsgs && msiTeardown == kTeardownMsgs,
                  "the fault model replays the MSI script's message counts");
    assert(bootWorstUs() == 2u * 50000u + 50000u + 500000u + 300000u + 3000000u + 1000u + 1000000u + 20000u +
                            Lifecycle::dmaStopWorstUs() + 100000u);
    assert(startWorstUs(20, 1, 2, 8) == 23938700u);   // 23.9 s nominal, Acer-size script
    assert(startFitsBudget(20, 1, 2, 8) && !startFitsBudget(40, 1, 2, 8));   // the bound has teeth
    static_assert(kAttemptsPerStart == 1, "one attempt per explicit start");
    Status s;
    recordStart(s, {Gate::Proceed, StartResult::BootFailed}, false);
    assert(s.failed && !s.latched && s.phase == Phase::Boot && s.attempts == 1 && failedBit(s, false));
    recordStart(s, {Gate::PendingIpc3, StartResult::NotStarted}, false);   // not an attempt, state kept
    assert(s.failed && s.attempts == 1);
    recordStart(s, {Gate::Proceed, StartResult::Streaming}, false);        // the next explicit start clears it
    assert(!s.failed && s.phase == Phase::None && s.attempts == 2 && !failedBit(s, false));
    recordStart(s, {Gate::Proceed, StartResult::Joined}, false);
    assert(s.attempts == 2);
    recordStart(s, {Gate::Proceed, StartResult::PipelineFailed}, true);    // quarantine: until reboot
    assert(s.failed && s.latched && s.phase == Phase::Latched && s.failures == 2);
    recordStart(s, {Gate::NotReady, StartResult::NotStarted}, true);
    assert(s.failed && s.latched && s.refusedLatched == 1 && s.attempts == 3);
    recordStart(s, {Gate::Proceed, StartResult::Streaming}, false);        // cannot happen once latched; stays failed
    assert(s.failed && s.latched);
    Status q; recordLatch(q);
    assert(q.failed && q.latched && failedBit(q, false));
}

// FailureIsolation::unwind rules, for every combination of what is held and
// what fails: order (descriptors, DSP, gating, memory, power), a quarantined
// or stuck descriptor and its memory are left alone, and the DSP power-down,
// the gating restore and the power release happen in every case.
void testUnwindRules() {
    struct Rec {
        bool capStuck, ldrStuck; FailureIsolation::DspOff dsp;
        std::string log;
        bool stopCapture() { log += 'C'; return !capStuck; }
        bool stopLoader() { log += 'L'; return !ldrStuck; }
        FailureIsolation::DspOff dspOff() { log += 'D'; return dsp; }
        void restoreGating() { log += 'G'; }
        void releaseCaptureDma() { log += 'c'; }
        void releaseLoaderDma() { log += 'l'; }
        void releasePower() { log += 'P'; }
    };
    unsigned cases = 0;
    for (unsigned m = 0; m < (1u << 11); ++m) {
        FailureIsolation::Held h {};
        h.quarantined = m & 1; h.capture = m & 2; h.loader = m & 4; h.captureDma = m & 8;
        h.loaderDma = m & 16; h.dsp = m & 32; h.gating = m & 64; h.power = m & 128;
        Rec r {bool(m & 256), bool(m & 512), (m & 1024) ? FailureIsolation::DspOff::Stuck : FailureIsolation::DspOff::Off, {}};
        const FailureIsolation::Unwound u = FailureIsolation::unwind(r, h);
        std::string want;
        if (!h.quarantined && h.capture) want += 'C';
        if (!h.quarantined && h.loader) want += 'L';
        if (h.dsp) want += 'D';
        if (h.gating) want += 'G';
        if (!h.quarantined && h.captureDma && !(h.capture && r.capStuck)) want += 'c';
        if (!h.quarantined && h.loaderDma && !(h.loader && r.ldrStuck)) want += 'l';
        if (h.power) want += 'P';
        assert(r.log == want);
        assert(u.captureStuck == (!h.quarantined && h.capture && r.capStuck));
        assert(u.loaderStuck == (!h.quarantined && h.loader && r.ldrStuck));
        assert(u.powerReleased == h.power && u.gatingRestored == h.gating && u.dspTouched == h.dsp);
        assert(u.quarantine() == (u.captureStuck || u.loaderStuck || (h.dsp && r.dsp != FailureIsolation::DspOff::Off)));
        ++cases;
    }
    assert(cases == 2048);
}

// Random fuzz: random AppleHDA baselines (EM2, CGCTL, PGCTL, SPBFCCTL bits,
// other PROCEN bits), AppleHDA activity during every poll, random failures at
// random steps, and random start/stop sequences. After every step the
// invariants of runOne hold; a latched driver never writes again.
void testFuzz() {
    uint64_t seed = 0x104F1A5EULL;
    auto next = [&seed]() { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return (uint32_t)(seed >> 33); };
    unsigned hits[kFaults] {}, steps = 0, streams = 0, latchedRefusals = 0;
    for (int trial = 0; trial < 1500; ++trial) {
        Hw hw; baseline(hw);
        hw.put32(kEm2, next() & 0x00FFFFFFu);
        hw.cfg[0x48 / 4] = next() & 0xFFu;
        hw.cfg[0x44 / 4] = next() & 0xF4u;
        hw.put32(kFcctl, next() & 0xFFFFu);                               // includes SPIBE[6] and [15]
        hw.put32(kPpctl, HDA::PPCTL_GPROCEN | (next() & 0x3FFF & ~((1u << kCap) | (1u << kLdr) | 0x3u | (3u << 7))));
        Hw exp = hw;
        Dmic d(hw);
        d.expected = &exp; d.appleHdaActive = true; d.rng = next();
        for (int step = 0; step < 12; ++step, ++steps) {
            const uint32_t pick = next() % 4;
            if (pick < 3) {
                d.fault = (next() % 3) ? Fault(1 + next() % (kFaults - 1)) : Fault::None;
                d.faultMsg = next();
                const bool wasLatched = d.latchNow();
                const uint32_t writesBefore = d.hwWrites;
                const Lifecycle::StartOutcome o = d.start();
                if (d.injected) ++hits[unsigned(d.fault)];
                assert(d.unsafeWrites == 0);
                assert(d.bootsThisStart <= FailureIsolation::kAttemptsPerStart);
                assert(d.elapsedUs <= FailureIsolation::startWorstUs(kSetupMsgs, kStartMsgs, kStopMsgs, kTeardownMsgs));
                if (wasLatched && o.result != StartResult::Joined) {
                    assert(d.hwWrites == writesBefore && o.result != StartResult::Streaming);
                    ++latchedRefusals;
                }
                if (o.result == StartResult::Streaming) {
                    ++streams;
                    assert(!(d.stateBits() & kTGLDmicStateFailed) && d.pmWanted);
                } else if (o.gate == Gate::Proceed && o.result != StartResult::Joined) {
                    assert(d.st.failed && (d.stateBits() & kTGLDmicStateFailed));
                    if (!d.streaming) {
                        checkReleased(d);
                        checkRestored(d, exp, dspMayStayOn(d, d.fault));
                    }
                }
                d.undoSide();
                d.clearInjections();
                d.fault = Fault::None;
            } else {
                d.stop();
                checkReleased(d);
                checkRestored(d, exp, dspMayStayOn(d, Fault::None));
            }
        }
        d.stop();
        checkReleased(d);
        checkRestored(d, exp, dspMayStayOn(d, Fault::None));
    }
    for (unsigned f = 1; f < kFaults; ++f) {
        if (hits[f] < 50) std::fprintf(stderr, "fuzz: fault %s hit only %u times\n", faultName(Fault(f)), hits[f]);
        assert(hits[f] >= 50);
    }
    assert(streams > 1000 && latchedRefusals > 500);
    std::printf("host_failure_isolation: fuzz %u steps, %u streaming starts, %u latched refusals with no access, "
                "every failure kind hit >= 50 times\n", steps, streams, latchedRefusals);
}

}  // namespace

int main() {
    testPreService();
    testBoundsAndStatus();
    testUnwindRules();
    testEveryPath();
    testAnalogStaysEnabled();
    testFuzz();
    std::printf("host_failure_isolation: all failure-isolation checks passed (registers outside the DMIC-safe set "
                "bit-identical, resources released, terminal state reported, retries bounded)\n");
    return 0;
}
