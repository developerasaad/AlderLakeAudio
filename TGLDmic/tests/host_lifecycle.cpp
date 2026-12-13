// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for the capture lifecycle (task 8.6, Requirements 8.1, 8.3, 8.4,
// 8.12). Drives the same Lifecycle::clientStart / clientStop templates that
// TGLDmic::gatedStart / gatedStop run in the kext, with a recording backend in
// place of the hardware helpers. No hardware, no kernel headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_lifecycle.cpp -o /tmp/host_lifecycle
#include "Lifecycle.hpp"
#include "MsiDmicProfile.hpp"
#include "DmaSg.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#ifdef NDEBUG
#error "host_lifecycle relies on assert(); build without NDEBUG"
#endif
using namespace Lifecycle;

namespace {

enum class Ev { PowerUp, ReleasePower, FwRunning, Boot, AbandonBoot, Claim, Pipeline, Rollback, Finish };

// Recording backend. Every method except streaming() stands for a controller,
// DSP or firmware access in the kext adapter (TGLDmic::ServiceOps).
struct Rig {
    // injected failures
    bool failPower = false, failBoot = false, failPipeline = false, fwAlreadyRunning = false;
    // modelled hardware state
    bool powerHeld = false, dspOn = false, dspOwned = false, dma = false;
    std::vector<Ev> ev;
    unsigned bringUps = 0, tearDowns = 0;

    bool streaming() const { return dma; }
    bool powerUp() { ev.push_back(Ev::PowerUp); powerHeld = true; return !failPower; }
    void releasePower() { ev.push_back(Ev::ReleasePower); powerHeld = false; }
    bool firmwareRunning() { ev.push_back(Ev::FwRunning); return dspOn || fwAlreadyRunning; }
    bool bootFirmware() { ev.push_back(Ev::Boot); if (failBoot) return false; dspOn = true; return true; }
    void abandonBoot() { ev.push_back(Ev::AbandonBoot); dspOn = false; powerHeld = false; }
    void claimDsp() { ev.push_back(Ev::Claim); dspOwned = true; dspOn = true; }
    bool startPipeline() {
        ev.push_back(Ev::Pipeline);
        if (failPipeline) return false;
        dma = true; ++bringUps; return true;
    }
    void idle() { dma = false; dspOn = false; dspOwned = false; powerHeld = false; }
    void rollback() { ev.push_back(Ev::Rollback); idle(); }
    void finish() { ev.push_back(Ev::Finish); idle(); ++tearDowns; }
    // Lowest idle power state (Req 8.4): no DMA, DSP core off, no power hold.
    bool isIdle() const { return !dma && !dspOn && !dspOwned && !powerHeld; }
};

enum class Prof { Legacy, Acer, MsiReady, MsiPending };

GateIn gateFor(Prof p) {
    GateIn in {};
    in.serviceMode = true;
    in.alderLake = p != Prof::Legacy;
    in.acerService = p == Prof::Acer;
    in.msiService = p == Prof::MsiReady || p == Prof::MsiPending;
    in.ipc3ScriptAvailable = p == Prof::MsiReady;
    in.quarantined = false;
    in.controllerReady = true;
    in.observedEnough = true;
    return in;
}

bool same(const std::vector<Ev> &a, std::initializer_list<Ev> b) {
    return a == std::vector<Ev>(b);
}

void testGate() {
    assert(kMinObservedSamples == 15);
    GateIn in = gateFor(Prof::Legacy);
    assert(startGate(in, 0) == Gate::Proceed);
    assert(startGate(in, 3) == Gate::Proceed);          // legacy path admits several clients
    in.serviceMode = false;
    assert(startGate(in, 0) == Gate::Unsupported);

    // Alder Lake without an opted-in profile (PCI-only observer).
    in = gateFor(Prof::Acer); in.acerService = false;
    assert(startGate(in, 0) == Gate::Unsupported);

    // Acer service: unchanged rules.
    in = gateFor(Prof::Acer);
    assert(startGate(in, 0) == Gate::Proceed);
    assert(startGate(in, 1) == Gate::Busy);
    in.quarantined = true;      assert(startGate(in, 0) == Gate::NotReady);
    in = gateFor(Prof::Acer); in.controllerReady = false; assert(startGate(in, 0) == Gate::NotReady);
    in = gateFor(Prof::Acer); in.observedEnough = false;  assert(startGate(in, 0) == Gate::NotReady);
    in = gateFor(Prof::Acer); in.ipc3ScriptAvailable = false;   // MSI flag never affects Acer
    assert(startGate(in, 0) == Gate::Proceed);

    // MSI: the pending guard is checked before readiness/busy, so the refusal
    // is always reported as "pending IPC3 script".
    in = gateFor(Prof::MsiPending);
    assert(startGate(in, 0) == Gate::PendingIpc3);
    in.quarantined = true; in.controllerReady = false; in.observedEnough = false;
    assert(startGate(in, 0) == Gate::PendingIpc3);
    assert(startGate(in, 1) == Gate::PendingIpc3);
    in = gateFor(Prof::MsiReady);
    assert(startGate(in, 0) == Gate::Proceed);
    assert(startGate(in, 1) == Gate::Busy);
    in.observedEnough = false;  assert(startGate(in, 0) == Gate::NotReady);
}

// A profile with no IPC3 script (the shape MsiDmicProfile.hpp had before the
// task 8.5 trace): its service must stay pending.
namespace NoScriptProfile { constexpr bool ipc3ScriptAvailable = false; }

// Task 8.5: the shipped MSI profile carries the trace script, so an MSI start
// goes through the full bring-up in the Requirement 8.1 order.
void testShippedMsiProceeds() {
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script (task 8.5)");
    assert(msiStartAllowed(MsiDmic::ipc3ScriptAvailable));
    GateIn in = gateFor(Prof::MsiPending);
    in.ipc3ScriptAvailable = MsiDmic::ipc3ScriptAvailable;
    assert(startGate(in, 0) == Gate::Proceed && startGate(in, 1) == Gate::Busy);
    in.observedEnough = false; assert(startGate(in, 0) == Gate::NotReady);
    in = gateFor(Prof::MsiPending); in.ipc3ScriptAvailable = MsiDmic::ipc3ScriptAvailable;
    Rig rig; uint32_t clients = 0;
    for (int i = 0; i < 50; ++i) {
        StartOutcome o = clientStart(rig, in, clients);
        assert(o.gate == Gate::Proceed && o.result == StartResult::Streaming && clients == 1);
        assert(same(rig.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Boot, Ev::Claim, Ev::Pipeline}));
        rig.ev.clear();
        assert(clientStop(rig, clients) == StopResult::TornDown && same(rig.ev, {Ev::Finish}) && rig.isIdle());
        rig.ev.clear();
    }
    assert(rig.bringUps == 50 && rig.tearDowns == 50 && clients == 0);
}

// Requirements 8.1, 8.12: with no IPC3 script a start makes no controller,
// DSP or firmware access and leaves the refcount at 0.
void testPendingGuard() {
    assert(!msiStartAllowed(NoScriptProfile::ipc3ScriptAvailable));
    assert(msiStartAllowed(true));

    GateIn in = gateFor(Prof::MsiPending);
    in.ipc3ScriptAvailable = NoScriptProfile::ipc3ScriptAvailable;
    Rig rig; uint32_t clients = 0;
    for (int i = 0; i < 50; ++i) {
        StartOutcome o = clientStart(rig, in, clients);
        assert(o.gate == Gate::PendingIpc3 && o.result == StartResult::NotStarted);
        assert(clientStop(rig, clients) == StopResult::NotRunning);
    }
    assert(clients == 0 && rig.ev.empty() && rig.isIdle());
}

// Requirement 8.1: power, firmware, pipeline/DMA, in that order, on first client.
void testBringUpOrder() {
    Rig rig; uint32_t clients = 0;
    StartOutcome o = clientStart(rig, gateFor(Prof::MsiReady), clients);
    assert(o.gate == Gate::Proceed && o.result == StartResult::Streaming && clients == 1);
    assert(same(rig.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Boot, Ev::Claim, Ev::Pipeline}));
    assert(rig.dma && rig.dspOn && rig.powerHeld);

    // Second kernel client on an on-demand service is refused without access.
    rig.ev.clear();
    o = clientStart(rig, gateFor(Prof::MsiReady), clients);
    assert(o.gate == Gate::Busy && clients == 1 && rig.ev.empty());

    // Requirements 8.3/8.4: last stop tears down and idles the DSP.
    assert(clientStop(rig, clients) == StopResult::TornDown);
    assert(clients == 0 && same(rig.ev, {Ev::Finish}) && rig.isIdle());
    assert(clientStop(rig, clients) == StopResult::NotRunning);

    // Firmware already running (e.g. Acer DSP left up): no second boot.
    Rig up; up.fwAlreadyRunning = true; clients = 0;
    assert(clientStart(up, gateFor(Prof::Acer), clients).result == StartResult::Streaming);
    assert(same(up.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Claim, Ev::Pipeline}));
}

// Refcount: start on the first client, stop on the last (legacy multi-client).
void testRefcount() {
    for (uint32_t n = 1; n <= 8; ++n) {
        Rig rig; uint32_t clients = 0;
        for (uint32_t i = 0; i < n; ++i) {
            StartOutcome o = clientStart(rig, gateFor(Prof::Legacy), clients);
            assert(o.result == (i == 0 ? StartResult::Streaming : StartResult::Joined));
        }
        assert(clients == n && rig.bringUps == 1);
        for (uint32_t i = 0; i < n; ++i) {
            StopResult r = clientStop(rig, clients);
            assert(r == (i + 1 == n ? StopResult::TornDown : StopResult::StillShared));
            assert(rig.dma == (i + 1 < n));                 // capture runs until the last stop
        }
        assert(clients == 0 && rig.tearDowns == 1 && rig.isIdle());
    }
}

// Error rollback: every failed first start returns to idle with clients == 0.
void testRollback() {
    {
        Rig rig; rig.failPower = true; uint32_t clients = 0;
        assert(clientStart(rig, gateFor(Prof::Acer), clients).result == StartResult::PowerFailed);
        assert(clients == 0 && same(rig.ev, {Ev::PowerUp, Ev::ReleasePower}) && rig.isIdle());
    }
    {
        Rig rig; rig.failBoot = true; uint32_t clients = 0;
        assert(clientStart(rig, gateFor(Prof::MsiReady), clients).result == StartResult::BootFailed);
        assert(clients == 0 && same(rig.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Boot, Ev::AbandonBoot}));
        assert(rig.isIdle());
    }
    {
        Rig rig; rig.failPipeline = true; uint32_t clients = 0;
        assert(clientStart(rig, gateFor(Prof::MsiReady), clients).result == StartResult::PipelineFailed);
        assert(clients == 0 && rig.ev.back() == Ev::Rollback && rig.isIdle());
        // A failed start leaves nothing to stop.
        assert(clientStop(rig, clients) == StopResult::NotRunning);
    }
    {
        // Recovery: after a rollback the next request performs a clean bring-up.
        Rig rig; rig.failPipeline = true; uint32_t clients = 0;
        clientStart(rig, gateFor(Prof::Acer), clients);
        rig.failPipeline = false; rig.ev.clear();
        assert(clientStart(rig, gateFor(Prof::Acer), clients).result == StartResult::Streaming);
        assert(same(rig.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Boot, Ev::Claim, Ev::Pipeline}));
        assert(clientStop(rig, clients) == StopResult::TornDown && rig.isIdle());
    }
}

// Requirement 8.3: trigger-stop + DMA stop/reset worst case fits the 2 s budget.
void testBoundedStop() {
    assert(kStopBudgetUs == 2000000);
    assert(kIpcReplyTimeoutUs == 500000);
    assert(dmaStopWorstUs() == 300 + 20000 + 2 * 300);
    assert(pipelineStopWorstUs(kTriggerStopMsgs) == 520900);
    assert(kPollOverheadFactor * pipelineStopWorstUs(kTriggerStopMsgs) <= kStopBudgetUs);
    assert(stopFitsBudget(kTriggerStopMsgs));
    // The check has teeth: two blocking IPC replies before the DMA stop would not fit.
    assert(!stopFitsBudget(2));
    static_assert(stopFitsBudget(kTriggerStopMsgs), "stop budget");
}

// Property: random start/stop sequences with random failures, per profile.
// Invariants after every call:
//   * clients == 0  <=> idle (no DMA, DSP off, no power hold)        (8.3, 8.4)
//   * clients > 0   =>  capture streaming                            (8.1)
//   * bring-ups - tear-downs == (clients > 0 ? 1 : 0)               (refcount)
//   * on-demand services hold at most one kernel client
//   * MSI with the script pending: zero accesses, ever               (8.1, 8.12)
void testRandomSequences() {
    uint64_t seed = 0x8A1BDA2ULL;
    auto next = [&seed]() { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return (uint32_t)(seed >> 33); };
    const Prof profs[] = {Prof::Legacy, Prof::Acer, Prof::MsiReady, Prof::MsiPending};
    unsigned runs = 0;
    for (Prof p : profs) {
        for (int trial = 0; trial < 300; ++trial) {
            Rig rig; uint32_t clients = 0;
            const GateIn in = gateFor(p);
            for (int step = 0; step < 60; ++step) {
                rig.failPower = next() % 9 == 0;
                rig.failBoot = next() % 9 == 0;
                rig.failPipeline = next() % 9 == 0;
                const uint32_t before = clients;
                if (next() % 2) {
                    StartOutcome o = clientStart(rig, in, clients);
                    if (o.result == StartResult::Streaming || o.result == StartResult::Joined)
                        assert(clients == before + 1);
                    else
                        assert(clients == before);
                } else {
                    clientStop(rig, clients);
                    assert(clients == (before ? before - 1 : 0));
                }
                assert((clients == 0) == rig.isIdle());
                assert(clients == 0 || rig.streaming());
                assert(rig.bringUps - rig.tearDowns == (clients ? 1u : 0u));
                if (p != Prof::Legacy) assert(clients <= 1);
                if (p == Prof::MsiPending) assert(rig.ev.empty() && clients == 0);
                ++runs;
            }
        }
    }
    assert(runs == 4u * 300u * 60u);
}

// --- Task 13.2 (Requirements 8.11, 12.5): ring release on the last close ----
// Model of the kext's user-client accounting (TGLDmic::gatedClientOpened /
// gatedClientClosed, TGLDmicUserClient::leaveOwner) and of ringMemory's lazy
// allocation, driven through Lifecycle::releaseBuffersOnClose.
struct RingModel {
    uint32_t open = 0, started = 0;
    bool quarantined = false, ring = false;
    unsigned allocs = 0, frees = 0;
    struct Client { bool open = false, mapped = false, started = false; };
    void openClient(Client &c) { assert(!c.open); c.open = true; ++open; }
    void map(Client &c) { assert(c.open); if (!ring) { ring = true; ++allocs; } c.mapped = true; }   // ringMemory
    void start(Client &c) { assert(c.open && !c.started); c.started = true; ++started; }
    void stop(Client &c) { if (c.started) { c.started = false; --started; } }
    void unmap(Client &c) { c.mapped = false; }
    void close(Client &c) {                       // clientClose / stop: stop first, then count out
        assert(c.open);
        stop(c);
        c.mapped = false;                         // the client's mappings go with it
        c.open = false; --open;
        if (releaseBuffersOnClose(open, started, quarantined) && ring) { ring = false; ++frees; }
    }
};

void testBufferReleaseOnClose() {
    static_assert(releaseBuffersOnClose(0, 0, false), "last close, nothing started: release");
    static_assert(!releaseBuffersOnClose(1, 0, false), "another client is open");
    static_assert(!releaseBuffersOnClose(0, 1, false), "a client is still started");
    static_assert(!releaseBuffersOnClose(0, 0, true), "a quarantined DMA keeps its memory");
    // 50 HAL sessions (StartIO: open, map, start; StopIO: stop, unmap, close),
    // each followed by a publication probe (open, getInfo, close; no map).
    RingModel m;
    RingModel::Client hal, probe;
    for (int i = 0; i < 50; i++) {
        m.openClient(hal); m.map(hal); m.start(hal);
        assert(m.ring && m.started == 1);
        m.stop(hal); m.unmap(hal); m.close(hal);
        assert(!m.ring && m.open == 0 && m.started == 0);
        m.openClient(probe); m.close(probe);
        assert(!m.ring);
    }
    assert(m.allocs == 50 && m.frees == 50);
    // A second open client keeps the ring until it closes too.
    RingModel::Client other;
    m.openClient(other); m.map(other);
    m.openClient(hal); m.map(hal); m.start(hal); m.stop(hal); m.close(hal);
    assert(m.ring && other.mapped);
    m.close(other);
    assert(!m.ring && m.allocs == m.frees);
    // A client that dies while started is stopped, then counted out.
    m.openClient(hal); m.map(hal); m.start(hal); m.close(hal);
    assert(!m.ring && m.started == 0 && m.allocs == m.frees);
    // A quarantined DMA keeps its memory after the last close (until reboot).
    m.quarantined = true;
    m.openClient(hal); m.map(hal); m.start(hal); m.stop(hal); m.close(hal);
    assert(m.ring && m.allocs == m.frees + 1);
    // Random sequences over three clients: an open mapped client always has
    // its ring; with every client closed and no quarantine nothing is held.
    uint32_t seed = 0x13025u;
    auto rnd = [&seed](uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; };
    unsigned steps = 0;
    for (int run = 0; run < 200; run++) {
        RingModel r;
        RingModel::Client c[3];
        for (int s = 0; s < 100; s++, steps++) {
            RingModel::Client &k = c[rnd(3)];
            switch (rnd(5)) {
                case 0: if (!k.open) r.openClient(k); break;
                case 1: if (k.open) r.map(k); break;
                case 2: if (k.open && !k.started) r.start(k); break;
                case 3: r.stop(k); if (rnd(2)) r.unmap(k); break;
                default: if (k.open) r.close(k); break;
            }
            for (const auto &x : c) if (x.open && x.mapped) assert(r.ring);
            if (r.open == 0) assert(!r.ring && r.started == 0);
            assert(r.allocs - r.frees == (r.ring ? 1u : 0u));
        }
        for (auto &x : c) if (x.open) r.close(x);
        assert(!r.ring && r.allocs == r.frees);
    }
    assert(steps == 20000);
}

// --- Task 8.6 hardware fix: DMA allocation stays possible across sessions ---
// Every session ends with the DSP off (Req 8.4) and its buffers freed (Req
// 8.11), so every start allocates the 512 KiB firmware buffer again. Model of
// the low memory below 4 GB after some uptime: pages held by other kernel users
// everywhere, no free run of 128 pages (the base's kmem_alloc_contig request,
// "vm_page_find_contiguous(num=128,low=1048575): found 0 pages" on the MSI),
// but plenty of free single pages (what KMA_LOMEM takes). The rig allocates
// like the kext: bootDsp takes the loader buffer + BDL page and frees both at
// the end of the boot; ringMemory/startService take the ring, page table and
// BDL; the last stop frees the page table and BDL; the last close frees the
// ring. Buffers are built with DmaSg exactly as DspBoot.cpp / Capture.cpp do.
struct LowMem {
    static constexpr uint32_t kPages = 8192;            // 32 MiB of low pages modelled
    static constexpr uint64_t kBasePfn = 0x20000;       // from 512 MiB
    static constexpr uint32_t kPinStride = 64;          // a page held every 64: no run >= 64
    std::vector<uint8_t> used = std::vector<uint8_t>(kPages, 0);
    uint32_t seed = 0x86u;
    uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; }
    LowMem() {
        for (uint32_t i = 0; i < kPages; i++) used[i] = (i % kPinStride == 0 || rnd(4) == 0) ? 2 : 0;   // 2 = others
    }
    uint32_t longestFreeRun() const {
        uint32_t best = 0, cur = 0;
        for (uint8_t u : used) { cur = u ? 0 : cur + 1; if (cur > best) best = cur; }
        return best;
    }
    // Other kernel users come and go between sessions; the pinned pages stay.
    void churn() {
        for (int k = 0; k < 200; k++) {
            const uint32_t i = rnd(kPages);
            if (i % kPinStride == 0 || used[i] == 1) continue;
            used[i] = used[i] ? 0 : 2;
        }
    }
    // KMA_LOMEM model: any free low pages, scattered.
    bool takePages(uint32_t n, std::vector<uint32_t> &out) {
        out.clear();
        for (uint32_t k = 0, start = rnd(kPages); k < kPages && out.size() < n; k++) {
            const uint32_t i = (start + k) % kPages;
            if (!used[i]) { used[i] = 1; out.push_back(i); }
        }
        if (out.size() == n) return true;
        give(out);
        return false;
    }
    void give(std::vector<uint32_t> &pages) { for (uint32_t i : pages) used[i] = 0; pages.clear(); }
    uint32_t ours() const { uint32_t n = 0; for (uint8_t u : used) n += u == 1; return n; }
    static uint64_t addr(uint32_t i) { return (kBasePfn + i) * DmaSg::kPageBytes; }
};

struct SgBuf {
    std::vector<uint32_t> pages;
    std::vector<DmaSg::Segment> store;
    DmaSg::List list {nullptr, 0, 0, 0};
    bool held() const { return !pages.empty(); }
    // DmaBuffer::alloc: page-rounded, at most maxSegments discontiguous runs.
    bool alloc(LowMem &m, uint64_t bytes, uint32_t maxSegments) {
        assert(!held());
        const uint32_t n = uint32_t((bytes + DmaSg::kPageBytes - 1) / DmaSg::kPageBytes);
        if (!m.takePages(n, pages)) return false;
        store.assign(maxSegments, DmaSg::Segment{0, 0});
        list = DmaSg::List{store.data(), maxSegments, 0, 0};
        for (uint32_t i : pages)
            if (DmaSg::append(list, LowMem::addr(i), DmaSg::kPageBytes) != DmaSg::Error::None) { release(m); return false; }
        return true;
    }
    void release(LowMem &m) { m.give(pages); list = DmaSg::List{nullptr, 0, 0, 0}; }
};

struct DmaRig {
    static constexpr uint64_t kFw = 525056 - 768, kRing = 0x10000, kPeriod = 0x4000;
    LowMem &m;
    SgBuf loader, ldrBdl, ring, pt, capBdl;
    bool dspOn = false, dma = false, power = false;
    unsigned boots = 0, maxLoaderEntries = 0, maxRingEntries = 0;
    explicit DmaRig(LowMem &mem) : m(mem) {}
    bool streaming() const { return dma; }
    bool powerUp() { power = true; return true; }
    void releasePower() { power = false; }
    bool firmwareRunning() { return dspOn; }
    bool bootFirmware() {                                      // TGLDmic::bootDsp
        if (!loader.alloc(m, kFw, DmaSg::kMaxSegments) || !ldrBdl.alloc(m, DmaSg::kBdlBytes, 1)) {
            if (loader.held()) loader.release(m);
            return false;
        }
        DmaSg::Bdle b[DmaSg::kMaxEntries] {};
        const DmaSg::Built r = DmaSg::build(loader.list, kFw, 0, b, DmaSg::kMaxEntries);
        assert(r.error == DmaSg::Error::None && r.entries >= 2 && r.entries <= 128);
        if (r.entries > maxLoaderEntries) maxLoaderEntries = r.entries;
        loader.release(m); ldrBdl.release(m);                  // the boot's teardown frees both
        dspOn = true; ++boots;
        return true;
    }
    void abandonBoot() { dspOn = false; power = false; }
    void claimDsp() {}
    bool ensureCaptureBuffers() {                              // TGLDmic::ensureCaptureBuffers
        if ((ring.held() || ring.alloc(m, kRing, uint32_t(kRing / DmaSg::kPageBytes))) &&
            (pt.held() || pt.alloc(m, 4096, 1)) && (capBdl.held() || capBdl.alloc(m, DmaSg::kBdlBytes, 1))) return true;
        releaseSession();
        return false;
    }
    void releaseSession() { if (pt.held()) pt.release(m); if (capBdl.held()) capBdl.release(m); }
    void releaseAll() { if (ring.held()) ring.release(m); releaseSession(); }
    bool startPipeline() {                                     // startService + prepareCaptureStream
        if (!ensureCaptureBuffers()) return false;
        uint8_t table[4096] {};
        assert(DmaSg::pageTable(ring.list, kRing, table, sizeof(table)) == DmaSg::Error::None);
        DmaSg::Bdle b[DmaSg::kMaxEntries] {};
        const DmaSg::Built r = DmaSg::build(ring.list, kRing, uint32_t(kPeriod), b, DmaSg::kMaxEntries);
        assert(r.error == DmaSg::Error::None && r.entries >= 4 && r.entries <= 16);
        if (r.entries > maxRingEntries) maxRingEntries = r.entries;
        dma = true;
        return true;
    }
    void idle() { dma = false; dspOn = false; power = false; releaseSession(); }   // finishService
    void rollback() { idle(); }
    void finish() { idle(); }
    uint32_t buffersHeld() const {                             // TGLDmic::dmaBuffersHeld
        return loader.held() + ldrBdl.held() + ring.held() + pt.held() + capBdl.held();
    }
};

void testFragmentedAllocationCycles() {
    LowMem mem;
    DmaRig rig(mem);
    GateIn in = gateFor(Prof::MsiReady);
    uint32_t clients = 0, open = 0;
    for (int cycle = 0; cycle < 50; cycle++) {
        mem.churn();
        // The base's request could not be met in this memory: no 128-page run.
        assert(mem.longestFreeRun() < 128);
        // HAL StartIO: open the user client, map the ring (ringMemory), start.
        ++open;
        assert(rig.ensureCaptureBuffers());
        const StartOutcome o = clientStart(rig, in, clients);
        assert(o.gate == Gate::Proceed && o.result == StartResult::Streaming && clients == 1);
        assert(rig.streaming() && rig.ring.held() && rig.pt.held() && rig.capBdl.held() && !rig.loader.held());
        // HAL StopIO: stop (finishService frees the session buffers), close (the last close frees the ring).
        assert(clientStop(rig, clients) == StopResult::TornDown && clients == 0);
        assert(!rig.pt.held() && !rig.capBdl.held() && rig.ring.held());
        --open;
        if (releaseBuffersOnClose(open, clients, false)) rig.releaseAll();
        // Req 8.11: nothing held after the final stop and close; the DSP is idle.
        assert(rig.buffersHeld() == 0 && mem.ours() == 0 && !rig.dspOn && !rig.power);
    }
    assert(rig.boots == 50);
    // The scattered layouts were really exercised (more entries than the contiguous 2 / 4).
    assert(rig.maxLoaderEntries > 2 && rig.maxRingEntries > 4);
    std::printf("host_lifecycle: 50 start/stop cycles in fragmented low memory (longest free run < 128 pages): "
                "all allocations met, up to %u loader / %u ring BDL entries, nothing held after each close\n",
                rig.maxLoaderEntries, rig.maxRingEntries);
}

}  // namespace

int main() {
    testGate();
    testShippedMsiProceeds();
    testPendingGuard();
    testBringUpOrder();
    testRefcount();
    testRollback();
    testBoundedStop();
    testRandomSequences();
    testBufferReleaseOnClose();
    testFragmentedAllocationCycles();
    std::printf("host_lifecycle: all lifecycle checks passed "
                "(gate, shipped MSI proceeds: 50 sessions, no-script pending guard, order, refcount, rollback, "
                "2 s stop budget, 72000 random steps, "
                "ring release on the last close: 50 sessions + 20000 random steps)\n");
    return 0;
}
