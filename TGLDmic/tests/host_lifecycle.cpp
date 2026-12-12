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
    std::printf("host_lifecycle: all lifecycle checks passed "
                "(gate, shipped MSI proceeds: 50 sessions, no-script pending guard, order, refcount, rollback, "
                "2 s stop budget, 72000 random steps, "
                "ring release on the last close: 50 sessions + 20000 random steps)\n");
    return 0;
}
