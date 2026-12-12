// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for sleep/wake coordination (task 10.3, Requirements 9.6, 9.7).
// Drives the SleepWake.hpp templates that TGLDmic::gatedSleep / gatedStart /
// gatedStop run in the kext (SleepWake::powerLost, SleepWake::Guard around
// Lifecycle::clientStart / clientStop), with a recording backend in place of
// the hardware helpers. The harness models the IOKit side the kext relies on:
//   * a sleep reaches the driver (setPowerState(0)) only while it holds power;
//   * the handler runs after any start/stop that holds the command gate;
//   * IOKit grants no power while the domain is going down or asleep.
// No hardware, no kernel headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_sleepwake.cpp -o /tmp/host_sleepwake
#include "SleepWake.hpp"
#include "MsiDmicProfile.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#ifdef NDEBUG
#error "host_sleepwake relies on assert(); build without NDEBUG"
#endif
using namespace Lifecycle;

namespace {

enum class Ev {
    PowerUp, ReleasePower, FwRunning, Boot, AbandonBoot, Claim, Pipeline, Rollback, Finish,
    StopCapture, PowerDownDsp, Invalidate,
};
enum class Step { None, PowerUp, Boot, Pipeline, Finish };

// Recording backend for TGLDmic::ServiceOps. Every method except the queries
// stands for a controller, DSP, firmware or PM access in the kext.
struct Rig {
    SleepWake::State *sw = nullptr;
    // injected failures
    bool failPower = false, failBoot = false, failPipeline = false, fwAlreadyRunning = false;
    // modelled hardware / PM state
    bool powerHeld = false, dspOn = false, dspOwned = false, dma = false;
    bool domainDown = false;       // system sleep started: IOKit grants no power
    bool lossPending = false;      // setPowerState(0) is waiting for the gate
    Step sleepAt = Step::None;     // a sleep request arrives during this step
    std::vector<Ev> ev;
    unsigned bringUps = 0, tearDowns = 0, sleepStops = 0, boots = 0;
    uint64_t generation = 0;

    // The PM thread starts system sleep while a gated call is running.
    void sleepArrives(Step s) {
        if (sleepAt != s) return;
        sleepAt = Step::None;
        domainDown = true;
        if (powerHeld) lossPending = true;   // setPowerState(0) is only called while we hold power
    }
    // ---- Lifecycle.hpp Ops ----
    bool streaming() const { return dma; }
    bool powerUp() {
        ev.push_back(Ev::PowerUp);
        sleepArrives(Step::PowerUp);
        if (lossPending || domainDown) return false;   // holdPower: no grant / sleep pending
        powerHeld = true;
        SleepWake::powerGranted(*sw);
        return !failPower;
    }
    void releasePower() { ev.push_back(Ev::ReleasePower); powerHeld = false; }
    bool firmwareRunning() { ev.push_back(Ev::FwRunning); return dspOn || fwAlreadyRunning; }
    bool bootFirmware() {
        ev.push_back(Ev::Boot);
        sleepArrives(Step::Boot);                      // bootDsp runs to its own end
        if (failBoot) return false;
        dspOn = true; ++boots; return true;
    }
    void abandonBoot() { ev.push_back(Ev::AbandonBoot); dspOn = false; powerHeld = false; }
    void claimDsp() { ev.push_back(Ev::Claim); dspOwned = true; dspOn = true; }
    bool startPipeline() {
        ev.push_back(Ev::Pipeline);
        sleepArrives(Step::Pipeline);
        if (lossPending || failPipeline) return false;   // replay stops between messages
        dma = true; ++bringUps; return true;
    }
    void idle() { dma = false; dspOn = false; dspOwned = false; powerHeld = false; }
    void rollback() { ev.push_back(Ev::Rollback); idle(); }
    void finish() { ev.push_back(Ev::Finish); sleepArrives(Step::Finish); idle(); ++tearDowns; }
    // ---- SleepWake.hpp Ops ----
    bool powerLossPending() const { return lossPending; }
    bool captureActive() const { return dma; }
    bool dspPowered() const { return dspOn || dspOwned; }
    void stopCapture() { ev.push_back(Ev::StopCapture); dma = false; ++sleepStops; }
    void powerDownDsp() { ev.push_back(Ev::PowerDownDsp); dspOn = false; dspOwned = false; }
    void invalidateStream() { ev.push_back(Ev::Invalidate); ++generation; }

    bool isIdle() const { return !dma && !dspOn && !dspOwned && !powerHeld; }
};

enum class Prof { Legacy, Acer, MsiReady, MsiPending, Observer };

GateIn gateFor(Prof p) {
    GateIn in {};
    in.serviceMode = p != Prof::Observer;
    in.alderLake = p != Prof::Legacy;
    in.acerService = p == Prof::Acer;
    in.msiService = p == Prof::MsiReady || p == Prof::MsiPending;
    in.ipc3ScriptAvailable = p == Prof::MsiReady;
    in.quarantined = false;
    in.controllerReady = true;
    in.observedEnough = true;
    return in;
}
bool onDemand(Prof p) { return p == Prof::Acer || p == Prof::MsiReady; }

// One driver instance plus its user clients (TGLDmicUserClient::started).
struct Driver {
    Prof prof;
    GateIn in;
    SleepWake::Mode mode;
    Rig rig;
    SleepWake::State sw;
    uint32_t clients = 0;
    std::vector<bool> started;
    bool asleep = false;
    unsigned handlerRuns = 0;

    explicit Driver(Prof p, unsigned userClients = 4)
        : prof(p), in(gateFor(p)), mode(SleepWake::mode(gateFor(p))), started(userClients, false) {
        rig.sw = &sw;
    }
    // The PM thread was waiting on the gate: run the sleep handler now.
    void runPendingSleep() {
        if (!rig.lossPending) return;
        SleepWake::powerLost(rig, sw, mode, clients);
        rig.lossPending = false;
        ++handlerRuns;
    }
    void settle() {
        runPendingSleep();
        if (rig.domainDown) asleep = true;
    }
    StartOutcome start(unsigned uc) {
        if (started[uc]) return {Gate::Proceed, StartResult::Joined};   // sStart: already started
        auto g = SleepWake::guard(rig, sw);
        const StartOutcome o = clientStart(g, in, clients);
        if (o.result == StartResult::Streaming || o.result == StartResult::Joined) started[uc] = true;
        settle();
        return o;
    }
    void stop(unsigned uc) {
        if (!started[uc]) return;                                       // sStop: not started
        started[uc] = false;
        auto g = SleepWake::guard(rig, sw);
        clientStop(g, clients);
        settle();
    }
    void sleep() {
        if (asleep) return;
        rig.domainDown = true;
        if (rig.powerHeld) rig.lossPending = true;   // forced drop of the held state 1
        settle();
    }
    void wake() {
        asleep = false;
        rig.domainDown = false;                       // nothing is called on the driver
    }
    unsigned startedCount() const {
        unsigned n = 0;
        for (bool b : started) n += b;
        return n;
    }
    // Invariants after every operation.
    void check() const {
        if (asleep) assert(rig.isIdle());             // Req 9.6: no DMA, DSP off, no hold
        assert(rig.streaming() || rig.isIdle());      // never left half up
        assert(clients == startedCount());
        if (clients == 0) assert(rig.isIdle());
        if (rig.streaming()) assert(clients > 0);
        if (clients > 0 && !rig.streaming()) assert(sw.streamInvalidated);
        if (onDemand(prof)) assert(clients <= 1);
        if (mode != SleepWake::Mode::Service) {
            assert(rig.ev.empty() && sw.powerLosses == 0 && !sw.firmwareLost);
        }
        assert(!rig.lossPending);
    }
};

bool same(const std::vector<Ev> &a, std::initializer_list<Ev> b) { return a == std::vector<Ev>(b); }

void testMode() {
    using SleepWake::Mode;
    assert(SleepWake::mode(gateFor(Prof::Legacy)) == Mode::Service);
    assert(SleepWake::mode(gateFor(Prof::Acer)) == Mode::Service);
    assert(SleepWake::mode(gateFor(Prof::MsiReady)) == Mode::Service);
    assert(SleepWake::mode(gateFor(Prof::MsiPending)) == Mode::PendingIpc3);
    assert(SleepWake::mode(gateFor(Prof::Observer)) == Mode::Inactive);
    GateIn adlObserver = gateFor(Prof::Acer); adlObserver.acerService = false;
    assert(SleepWake::mode(adlObserver) == Mode::Inactive);
    // Task 8.5: the shipped MSI profile has its IPC3 script, so its service
    // takes part in sleep/wake. MsiPending stands for a profile without one.
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script");
    GateIn shipped = gateFor(Prof::MsiPending);
    shipped.ipc3ScriptAvailable = MsiDmic::ipc3ScriptAvailable;
    assert(SleepWake::mode(shipped) == Mode::Service);
}

// Observer and an MSI profile without a script: no access on sleep or wake, state unchanged.
void testInactiveModes() {
    for (Prof p : {Prof::MsiPending, Prof::Observer}) {
        Driver d(p);
        for (int i = 0; i < 20; ++i) {
            d.start(0); d.check();
            d.sleep(); d.check();
            d.start(1); d.check();        // refused, no grant asked
            d.wake(); d.check();
            d.stop(0); d.check();
        }
        // Even a forced drop (never happens: no power is held) is ignored.
        Rig rig; SleepWake::State s; rig.sw = &s;
        assert(SleepWake::powerLost(rig, s, d.mode, 0) == SleepWake::SleepResult::Ignored);
        assert(rig.ev.empty() && s.powerLosses == 0 && !s.firmwareLost && !s.awaitingPower);
        d.check();
    }
}

// Sleep while idle: IOKit does not call a child that holds no power. The
// handler itself, if run, only drops the (absent) hold.
void testSleepIdle() {
    for (Prof p : {Prof::Legacy, Prof::Acer, Prof::MsiReady}) {
        Driver d(p);
        d.sleep(); d.check();
        assert(d.handlerRuns == 0 && d.rig.ev.empty());
        d.wake(); d.check();
        assert(d.rig.ev.empty());

        Rig rig; SleepWake::State s; rig.sw = &s;
        assert(SleepWake::powerLost(rig, s, SleepWake::Mode::Service, 0) == SleepWake::SleepResult::Idle);
        assert(same(rig.ev, {Ev::ReleasePower}) && rig.generation == 0);
        assert(s.firmwareLost && !s.streamInvalidated && s.awaitingPower && s.powerLosses == 1);
    }
}

// Sleep while capturing with 1..N clients: stop capture (refcount ignored),
// DSP off, hold released, stream invalidated, clients remembered, no restart.
void testSleepWhileCapturing() {
    for (Prof p : {Prof::Legacy, Prof::Acer, Prof::MsiReady}) {
        const uint32_t maxN = onDemand(p) ? 1 : 8;
        for (uint32_t n = 1; n <= maxN; ++n) {
            Driver d(p, 8);
            for (uint32_t i = 0; i < n; ++i) {
                const StartOutcome o = d.start(i);
                assert(o.result == (i == 0 ? StartResult::Streaming : StartResult::Joined));
            }
            assert(d.rig.streaming() && d.clients == n);
            d.rig.ev.clear();
            const uint64_t gen = d.rig.generation;
            d.sleep(); d.check();
            assert(d.handlerRuns == 1);
            assert(same(d.rig.ev, {Ev::StopCapture, Ev::PowerDownDsp, Ev::ReleasePower, Ev::Invalidate}));
            assert(d.rig.isIdle() && d.clients == n && d.startedCount() == n);
            assert(d.sw.streamInvalidated && d.sw.clientsAtSleep == n && d.sw.firmwareLost);
            assert(d.rig.generation == gen + 1 && d.rig.bringUps == 1);
            // A second sleep request while asleep changes nothing.
            d.rig.ev.clear(); d.sleep(); d.check();
            assert(d.rig.ev.empty() && d.handlerRuns == 1);
        }
    }
}

// Wake then the first start boots the DSP again, even if it reads as alive.
// Wake with no client starts nothing; the old clients' stops touch nothing.
void testWake() {
    for (Prof p : {Prof::Legacy, Prof::Acer, Prof::MsiReady}) {
        {
            Driver d(p);
            d.start(0);
            d.sleep(); d.wake(); d.check();
            d.rig.ev.clear();
            // nothing happens on wake by itself
            assert(d.rig.ev.empty() && d.sw.awaitingPower && d.sw.grantsAfterLoss == 0);
            // the old client goes away (HAL StopIO): power request dropped, no DSP/HDA access
            d.stop(0); d.check();
            assert(same(d.rig.ev, {Ev::ReleasePower}) && d.rig.tearDowns == 0);
            assert(!d.sw.streamInvalidated && d.sw.clientsAtSleep == 0);
            // HAL restart: full bring-up with a DSP boot, even though the DSP "reads alive"
            d.rig.fwAlreadyRunning = true; d.rig.ev.clear();
            const unsigned boots = d.rig.boots;
            assert(d.start(1).result == StartResult::Streaming); d.check();
            assert(same(d.rig.ev, {Ev::PowerUp, Ev::Boot, Ev::Claim, Ev::Pipeline}));
            assert(d.rig.boots == boots + 1 && !d.sw.firmwareLost && d.sw.grantsAfterLoss == 1);
            // a later start/stop cycle without sleep does not boot again
            d.stop(1); d.rig.fwAlreadyRunning = false; d.rig.ev.clear();
            assert(d.start(1).result == StartResult::Streaming);
            assert(same(d.rig.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Boot, Ev::Claim, Ev::Pipeline}));
            d.stop(1); d.check();
        }
        if (!onDemand(p)) {
            // Legacy: a new client after wake restarts while the old ones are still counted.
            Driver d(p);
            d.start(0); d.start(1);
            d.sleep(); d.wake();
            d.rig.ev.clear();
            assert(d.start(2).result == StartResult::Streaming); d.check();
            assert(same(d.rig.ev, {Ev::PowerUp, Ev::Boot, Ev::Claim, Ev::Pipeline}) && d.clients == 3);
            d.stop(0); d.stop(1); assert(d.rig.streaming());
            d.stop(2); d.check(); assert(d.rig.isIdle() && d.rig.tearDowns == 1);
            // A failed restart with retained clients rolls back (Lifecycle::start).
            Driver f(p);
            f.start(0); f.start(1); f.sleep(); f.wake();
            f.rig.failBoot = true;
            assert(f.start(2).result == StartResult::BootFailed); f.check();
            assert(f.clients == 2 && f.rig.isIdle() && f.rig.ev.back() == Ev::AbandonBoot);
            f.rig.failBoot = false; f.rig.failPipeline = true;
            assert(f.start(2).result == StartResult::PipelineFailed); f.check();
            assert(f.clients == 2 && f.rig.isIdle() && f.rig.ev.back() == Ev::Rollback);
        } else {
            // On-demand: the old client still owns the service until it stops.
            Driver d(p);
            d.start(0); d.sleep(); d.wake();
            d.rig.ev.clear();
            assert(d.start(1).gate == Gate::Busy && d.rig.ev.empty()); d.check();
        }
        {
            // A start while still asleep gets no power grant and touches nothing else.
            Driver d(p);
            d.start(0); d.sleep(); d.stop(0);
            d.rig.ev.clear();
            assert(d.start(1).result == StartResult::PowerFailed); d.check();
            assert(same(d.rig.ev, {Ev::PowerUp, Ev::ReleasePower}) && d.sw.firmwareLost);
        }
    }
}

// A sleep request that arrives while a start or stop holds the command gate.
void testSleepDuringStartStop() {
    for (Prof p : {Prof::Legacy, Prof::Acer, Prof::MsiReady}) {
        {
            // During powerUp of the first client: no power held yet, so no
            // callback; the grant never comes; nothing else is touched.
            Driver d(p); d.rig.sleepAt = Step::PowerUp;
            assert(d.start(0).result == StartResult::PowerFailed); d.check();
            assert(d.asleep && d.handlerRuns == 0 && same(d.rig.ev, {Ev::PowerUp, Ev::ReleasePower}));
        }
        {
            // During the DSP boot: the boot ends, the pipeline is not started,
            // the start rolls back, then the handler finds the DSP already idle.
            Driver d(p); d.rig.sleepAt = Step::Boot;
            assert(d.start(0).result == StartResult::PipelineFailed); d.check();
            assert(d.asleep && d.handlerRuns == 1);
            assert(same(d.rig.ev, {Ev::PowerUp, Ev::FwRunning, Ev::Boot, Ev::Claim, Ev::Rollback,
                                   Ev::ReleasePower}));
            assert(d.sw.firmwareLost && d.rig.bringUps == 0);   // a successful boot is still "lost"
            d.wake(); d.rig.ev.clear();
            assert(d.start(0).result == StartResult::Streaming); d.check();
            assert(same(d.rig.ev, {Ev::PowerUp, Ev::Boot, Ev::Claim, Ev::Pipeline}));
        }
        {
            // During the pipeline setup replay: replay stops, rollback, idle.
            Driver d(p); d.rig.sleepAt = Step::Pipeline;
            assert(d.start(0).result == StartResult::PipelineFailed); d.check();
            assert(d.asleep && d.handlerRuns == 1 && d.rig.bringUps == 0 && d.clients == 0);
        }
        {
            // During the last stop: the stop completes, then the handler runs idle.
            Driver d(p); d.start(0); d.rig.sleepAt = Step::Finish; d.rig.ev.clear();
            d.stop(0); d.check();
            assert(d.asleep && d.handlerRuns == 1);
            assert(same(d.rig.ev, {Ev::Finish, Ev::ReleasePower}) && !d.sw.streamInvalidated);
        }
        if (!onDemand(p)) {
            // A non-last stop never reaches finish, so it cannot be the call a sleep interrupts.
            Driver d(p); d.start(0);
            d.sleep(); d.wake(); d.start(1);   // restarted after wake: clients 2, streaming
            assert(d.rig.streaming() && d.clients == 2);
            d.rig.sleepAt = Step::Finish;       // not reached by a non-last stop
            d.stop(0); d.check(); assert(!d.asleep && d.rig.streaming());
            d.rig.sleepAt = Step::None;
        }
    }
}

// Repeated sleep/wake cycles: one boot per cycle, counters consistent.
void testRepeatedCycles() {
    for (Prof p : {Prof::Legacy, Prof::Acer, Prof::MsiReady}) {
        Driver d(p);
        const unsigned cycles = 50;
        for (unsigned c = 0; c < cycles; ++c) {
            const unsigned boots = d.rig.boots;
            assert(d.start(c % 2).result == StartResult::Streaming); d.check();
            assert(d.rig.boots == boots + 1);
            d.sleep(); d.check();
            d.wake(); d.check();
            d.stop(c % 2); d.check();
        }
        assert(d.sw.powerLosses == cycles && d.handlerRuns == cycles);
        assert(d.sw.grantsAfterLoss == cycles - 1);   // the first start had no earlier sleep
        assert(d.rig.sleepStops == cycles && d.rig.bringUps == cycles && d.rig.tearDowns == 0);
        assert(d.rig.generation == cycles && d.rig.isIdle());
        // Idle cycles: no handler call, no access.
        d.rig.ev.clear();
        for (unsigned c = 0; c < cycles; ++c) { d.sleep(); d.check(); d.wake(); d.check(); }
        assert(d.rig.ev.empty() && d.handlerRuns == cycles);
    }
}

void testBounds() {
    using namespace SleepWake;
    // Acer, MSI (task 8.5 trace) and legacy: stop list 2 (TRIG_STOP, PCM_FREE), teardown 8.
    static_assert(sizeof(MsiDmic::stop) / sizeof(MsiDmic::stop[0]) == 2 &&
                  sizeof(MsiDmic::teardown) / sizeof(MsiDmic::teardown[0]) == 8, "MSI stop/teardown sizes");
    static_assert(quiesceFitsBudget(sizeof(MsiDmic::stop) / sizeof(MsiDmic::stop[0]),
                                    sizeof(MsiDmic::teardown) / sizeof(MsiDmic::teardown[0])), "MSI sleep quiesce budget");
    assert(quiesceWorstUs(2, 8) == 520900u + 9u * 500000u + 3u * 50000u);
    assert(quiesceWorstUs(2, 8) == 5170900u);
    assert(quiesceFitsBudget(2, 8));
    static_assert(quiesceFitsBudget(2, 8), "sleep quiesce budget");
    // The check has teeth: a longer teardown script would not fit.
    assert(quiesceFitsBudget(2, 12) && !quiesceFitsBudget(2, 13));
    assert(!quiesceFitsBudget(0, 8));          // the trigger stop must be in the stop list
    assert(kQuiesceBudgetUs == 15000000u);
}

// Fuzz: random interleavings of start, stop, sleep and wake with random
// failures and random sleep requests during a gated call, per profile.
// Driver::check asserts, after every step, that whenever the system is asleep
// no DMA runs, the DSP is off and no power is held (Req 9.6), plus the
// refcount/half-state invariants. In addition: the first successful bring-up
// after a sleep always boots the DSP (Req 9.7), and a wake alone never causes
// an access.
void testFuzz() {
    uint64_t seed = 0x10C3A5EEDULL;
    auto next = [&seed]() { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return (uint32_t)(seed >> 33); };
    const Prof profs[] = {Prof::Legacy, Prof::Acer, Prof::MsiReady, Prof::MsiPending, Prof::Observer};
    unsigned steps = 0, sleepsWhileStreaming = 0, rebootsAfterWake = 0, midCallSleeps = 0;
    for (Prof p : profs) {
        for (int trial = 0; trial < 400; ++trial) {
            Driver d(p, 1 + next() % 4);
            for (int step = 0; step < 80; ++step) {
                d.rig.failPower = next() % 11 == 0;
                d.rig.failBoot = next() % 11 == 0;
                d.rig.failPipeline = next() % 11 == 0;
                d.rig.fwAlreadyRunning = next() % 3 == 0;
                const uint32_t pick = next() % 10;
                const unsigned uc = next() % d.started.size();
                if (pick < 4) {
                    if (next() % 6 == 0) d.rig.sleepAt = (next() % 2) ? Step::Boot : ((next() % 2) ? Step::Pipeline : Step::PowerUp);
                    const bool lost = d.sw.firmwareLost;
                    const unsigned boots = d.rig.boots, runs = d.handlerRuns;
                    const StartOutcome o = d.start(uc);
                    if (o.result == StartResult::Streaming && lost) {
                        assert(d.rig.boots == boots + 1);
                        ++rebootsAfterWake;
                    }
                    if (d.handlerRuns != runs) ++midCallSleeps;
                } else if (pick < 7) {
                    if (next() % 6 == 0) d.rig.sleepAt = Step::Finish;
                    d.stop(uc);
                } else if (pick < 9) {
                    if (d.rig.streaming() && !d.asleep) ++sleepsWhileStreaming;
                    d.sleep();
                } else {
                    const size_t before = d.rig.ev.size();
                    d.wake();
                    assert(d.rig.ev.size() == before);
                }
                d.rig.sleepAt = Step::None;
                d.check();
                ++steps;
            }
        }
    }
    assert(steps == 5u * 400u * 80u);
    assert(sleepsWhileStreaming > 1000 && rebootsAfterWake > 1000 && midCallSleeps > 100);
    std::printf("host_sleepwake: fuzz %u steps (%u sleeps while streaming, %u re-boots after a sleep, "
                "%u sleeps during a start/stop)\n", steps, sleepsWhileStreaming, rebootsAfterWake, midCallSleeps);
}

}  // namespace

int main() {
    testMode();
    testInactiveModes();
    testSleepIdle();
    testSleepWhileCapturing();
    testWake();
    testSleepDuringStartStop();
    testRepeatedCycles();
    testBounds();
    testFuzz();
    std::printf("host_sleepwake: all sleep/wake checks passed (modes, idle, 1..8 clients, wake re-boot, "
                "no-client wake, sleep during start/stop, 50 cycles, quiesce bound, fuzz)\n");
    return 0;
}
