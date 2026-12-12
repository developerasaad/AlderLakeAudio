// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host check for the DMIC_HAL interface-version guard and log limits (task 9.3,
// Requirements 8.10, 12.4). Drives hal/VersionGuard.hpp with simulated TGLDmic
// services (registry entry ID, "TGLDmicInterface" property, getInfo reply built
// from the kext's InterfaceInfo.hpp) and a simulated clock. No IOKit or CoreAudio:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_version_guard.cpp -o /tmp/host_version_guard
// The CoreAudio side (applyPublication with the guard) is tests/hal_source_contract.cpp.
#include "TGLDmicShared.h"
#include "InterfaceInfo.hpp"
#include "MsiDmicProfile.hpp"
#include "../hal/VersionGuard.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <random>
#ifdef NDEBUG
#error "host_version_guard relies on assert(); build without NDEBUG"
#endif
using namespace EnhancedAudio;
using InterfaceInfo::Family;
using InterfaceInfo::Inputs;

static void fillInfo(const Inputs &in, uint32_t stateBits, uint64_t out[kTGLDmicInfoCount]) {
    out[kTGLDmicInfoVersion]    = kTGLDmicInterfaceVersion;
    out[kTGLDmicInfoState]      = stateBits;
    out[kTGLDmicInfoRate]       = 48000;
    out[kTGLDmicInfoChannels]   = InterfaceInfo::channels(in);
    out[kTGLDmicInfoRingBytes]  = 65536;
    out[kTGLDmicInfoFrameBytes] = InterfaceInfo::frameBytes(in);
    out[kTGLDmicInfoProfile]    = InterfaceInfo::profileId(in);
    out[kTGLDmicInfoCaps]       = InterfaceInfo::capabilityBits(in);
}

// A TGLDmic service as the HAL sees it before and after IOServiceOpen.
struct Service {
    uint64_t id;                          // IORegistry entry ID
    bool     haveProperty;                // "TGLDmicInterface" present and a number
    uint64_t property;                    // its value
    uint64_t reply[kTGLDmicInfoCount];    // what getInfo would return
};
// What one probe did, counted per HAL instance.
struct Hal {
    ServiceGuard guard;
    unsigned opens = 0, terminalLogs = 0, errorLogs = 0, otherRefusals = 0;
    bool published = false;
};
// The steps of TGLDmicDriver.cpp probeService over the pure parts: guard and
// registry before any open, then getInfo, then the decision. A terminal refusal
// is logged only when guard.refuse() says so (refuseOnceLocked).
static Publish probe(Hal &h, const Service &s) {
    const ProbePlan plan = planProbe(h.guard, s.id, s.haveProperty, s.property);
    if (plan.step == ProbeStep::Skip) return Publish::NoService;          // nothing happens
    PublishDecision d = plan.decision;
    if (plan.step == ProbeStep::Open) {
        ++h.opens;                                                         // IOServiceOpen + getInfo
        d = publishDecision(s.reply, kTGLDmicInfoCount);
    }
    h.published = d.result == Publish::Yes;
    const Refusal r = terminalRefusal(d);
    if (r != Refusal::None) {
        if (h.guard.refuse(s.id, r)) { ++h.terminalLogs; h.errorLogs += refusalIsError(r); }
    } else if (!h.published) {
        ++h.otherRefusals;
    }
    return d.result;
}

int main() {
    // msiPending: a profile without an IPC3 script. msiCap / msiBadFw: the
    // shipped MSI profile (task 8.5 script built in) after the firmware check.
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script (task 8.5)");
    const Inputs msiPending {Family::AlderLake, true, false, false, false, InterfaceInfo::kFwVerified};
    const Inputs msiCap     {Family::AlderLake, true, MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwVerified};
    const Inputs msiBadFw   {Family::AlderLake, true, MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwRejected};
    const Inputs acer       {Family::AlderLake, false, false, true, true,  InterfaceInfo::kFwUnchecked};
    const Inputs adlObs     {Family::AlderLake, false, false, false, false, InterfaceInfo::kFwUnchecked};
    // Task 10.4 added kTGLDmicStateFailed: interface version 3. A v2 kext or
    // HAL (the task 9.4 build) is a mixed install and is refused below.
    static_assert(kTGLDmicInterfaceVersion == 3, "HAL guard expects interface version 3");
    const uint64_t v = kTGLDmicInterfaceVersion;

    // --- terminal classification ----------------------------------------------------
    assert(terminalRefusal({Publish::InfoInvalid, InfoStatus::VersionMismatch}) == Refusal::VersionMismatch);
    assert(terminalRefusal({Publish::NoInterfaceVersion, InfoStatus::Ok}) == Refusal::NoInterfaceVersion);
    assert(terminalRefusal({Publish::NoProfile, InfoStatus::Ok}) == Refusal::NoProfile);
    assert(terminalRefusal({Publish::FirmwareFailed, InfoStatus::Ok}) == Refusal::FirmwareFailed);
    assert(terminalRefusal({Publish::PendingIpc3, InfoStatus::Ok}) == Refusal::PendingIpc3);
    for (Publish p : {Publish::Yes, Publish::NoService, Publish::OpenFailed, Publish::InfoCallFailed,
                      Publish::NotCaptureReady, Publish::BadFormat})
        assert(terminalRefusal({p, InfoStatus::Ok}) == Refusal::None);         // may change: re-probed
    for (InfoStatus st : {InfoStatus::BadCount, InfoStatus::NotService, InfoStatus::BadRate, InfoStatus::BadGeometry})
        assert(terminalRefusal({Publish::InfoInvalid, st}) == Refusal::None);
    // Pending-IPC3 (a build without the MSI script): default level. The other terminal refusals are errors.
    assert(!refusalIsError(Refusal::PendingIpc3) && !refusalIsError(Refusal::None));
    for (Refusal r : {Refusal::NoInterfaceVersion, Refusal::VersionMismatch, Refusal::NoProfile, Refusal::FirmwareFailed})
        assert(refusalIsError(r));

    // --- registry check: before any open ---------------------------------------------
    assert(checkRegistry(true, v).open && checkRegistry(true, v).decision.result == Publish::Yes);
    for (uint64_t other : {uint64_t(0), uint64_t(1), uint64_t(2), v + 1, uint64_t(0xffffffff)}) {
        const RegistryCheck rc = checkRegistry(true, other);
        assert(!rc.open && rc.decision.result == Publish::InfoInvalid && rc.decision.info == InfoStatus::VersionMismatch);
    }
    assert(!checkRegistry(false, v).open && checkRegistry(false, v).decision.result == Publish::NoInterfaceVersion);

    // --- 1. repeated mismatch from the same service: one log, never opened ------------
    {
        Hal h;
        Service old {0x100000a01, true, 1, {}};
        fillInfo(acer, kTGLDmicStateService, old.reply);
        assert(probe(h, old) == Publish::InfoInvalid && h.terminalLogs == 1 && h.errorLogs == 1);
        assert(h.guard.refused(old.id) == Refusal::VersionMismatch);
        for (int i = 0; i < 100; ++i) {
            assert(planProbe(h.guard, old.id, true, 1).step == ProbeStep::Skip);
            probe(h, old);
        }
        assert(h.terminalLogs == 1 && h.opens == 0 && !h.published);
        // Even a later correct-looking read of the same service stays refused (terminal per instance).
        assert(planProbe(h.guard, old.id, true, v).step == ProbeStep::Skip);
    }
    // --- 2. a new service is re-evaluated; it logs at most once too -------------------
    {
        Hal h;
        Service a {0x1001, true, v + 1, {}}, b {0x1002, true, 1, {}}, c {0x1003, true, v, {}};   // newer, older, matching
        fillInfo(acer, kTGLDmicStateService, a.reply);
        fillInfo(acer, kTGLDmicStateService, b.reply);
        fillInfo(msiCap, kTGLDmicStateService, c.reply);
        probe(h, a); probe(h, a);
        assert(h.terminalLogs == 1);
        assert(planProbe(h.guard, b.id, true, 1).step == ProbeStep::Refuse);   // new service: evaluated
        probe(h, b); probe(h, b); probe(h, a);
        assert(h.terminalLogs == 2 && h.opens == 0 && !h.published);
        // Kext update + reboot: a new service with the matching version is opened and published.
        assert(planProbe(h.guard, c.id, true, v).step == ProbeStep::Open);
        assert(probe(h, c) == Publish::Yes && h.published && h.opens == 1 && h.terminalLogs == 2);
        assert(h.guard.refused(c.id) == Refusal::None);
    }
    // --- 3. matching version publishes (Acer, MSI after 13.3) and records nothing -----
    {
        Hal h;
        Service s {0x2001, true, v, {}};
        fillInfo(acer, kTGLDmicStateService, s.reply);
        assert(probe(h, s) == Publish::Yes && h.published && h.opens == 1 && h.terminalLogs == 0);
        assert(probe(h, s) == Publish::Yes && h.opens == 2);                   // re-probe allowed
        assert(h.guard.refused(s.id) == Refusal::None);
        // Registry matches but getInfo reports another version: terminal mismatch after the open.
        Service t {0x2002, true, v, {}};
        fillInfo(acer, kTGLDmicStateService, t.reply);
        t.reply[kTGLDmicInfoVersion] = v + 1;
        assert(probe(h, t) == Publish::InfoInvalid && h.guard.refused(t.id) == Refusal::VersionMismatch);
        assert(h.terminalLogs == 1 && h.opens == 3);
        probe(h, t);
        assert(h.terminalLogs == 1 && h.opens == 3);                           // not opened again
    }
    // --- 4. missing property (old kext): no device, logged once, never opened ---------
    {
        Hal h;
        Service s {0x3001, false, 0, {}};
        fillInfo(acer, kTGLDmicStateService, s.reply);                         // would publish if opened
        assert(planProbe(h.guard, s.id, false, 0).step == ProbeStep::Refuse);
        assert(probe(h, s) == Publish::NoInterfaceVersion && !h.published);
        for (int i = 0; i < 10; ++i) probe(h, s);
        assert(h.opens == 0 && h.terminalLogs == 1 && h.errorLogs == 1);
        assert(h.guard.refused(s.id) == Refusal::NoInterfaceVersion);
    }
    // --- other permanent refusals: pending-IPC3 (default level), firmware, no profile --
    {
        Hal h;
        Service pend {0x4001, true, v, {}}, fw {0x4002, true, v, {}}, none {0x4003, true, v, {}};
        fillInfo(msiPending, kTGLDmicStateService | kTGLDmicStatePending, pend.reply);
        fillInfo(msiBadFw, kTGLDmicStateService, fw.reply);
        fillInfo(adlObs, kTGLDmicStateService, none.reply);
        for (int i = 0; i < 5; ++i) { probe(h, pend); probe(h, fw); probe(h, none); }
        assert(h.opens == 3 && h.terminalLogs == 3 && h.errorLogs == 2 && !h.published);   // one open each
        assert(h.guard.refused(pend.id) == Refusal::PendingIpc3 && h.guard.refused(fw.id) == Refusal::FirmwareFailed &&
               h.guard.refused(none.id) == Refusal::NoProfile);
    }
    // --- the shipped MSI service (script built in, firmware matched): published, no refusal ---
    {
        Hal h;
        Service msi {0x4101, true, v, {}};
        fillInfo(msiCap, kTGLDmicStateService, msi.reply);
        assert(!(msi.reply[kTGLDmicInfoCaps] & kTGLDmicCapPendingIpc3));
        assert(probe(h, msi) == Publish::Yes && h.published && h.terminalLogs == 0);
        assert(h.guard.refused(msi.id) == Refusal::None);
    }
    // --- transient refusals are not terminal: re-probed, rate-limited by the caller ---
    {
        Hal h;
        Service s {0x5001, true, v, {}};
        fillInfo(msiCap, kTGLDmicStateService, s.reply);
        s.reply[kTGLDmicInfoCaps] = 0;                                         // not capture-ready
        probe(h, s); probe(h, s);
        assert(h.opens == 2 && h.terminalLogs == 0 && h.otherRefusals == 2 && h.guard.refused(s.id) == Refusal::None);
        s.reply[kTGLDmicInfoCaps] = kTGLDmicCapCaptureReady;                   // later capture-ready: published
        assert(probe(h, s) == Publish::Yes && h.published);
    }
    // --- guard bookkeeping: None records nothing, oldest of kSlots evicted ------------
    {
        ServiceGuard g;
        assert(!g.refuse(7, Refusal::None) && g.refused(7) == Refusal::None);
        assert(g.refuse(7, Refusal::PendingIpc3) && !g.refuse(7, Refusal::VersionMismatch));
        assert(g.refused(7) == Refusal::PendingIpc3);                          // first reason kept
        for (uint64_t id = 100; id < 100 + ServiceGuard::kSlots - 1; ++id) assert(g.refuse(id, Refusal::NoProfile));
        assert(g.refused(7) == Refusal::PendingIpc3);                          // kSlots entries held
        assert(g.refuse(200, Refusal::NoProfile) && g.refused(7) == Refusal::None && g.refused(200) == Refusal::NoProfile);
    }
    // --- random probe sequences: per service at most one terminal log, no open of a ---
    // --- service whose property is missing or mismatched, a refused service never  ---
    // --- opened again, and a matching capture-ready service always published.       ---
    {
        std::mt19937_64 rng(93);
        for (int run = 0; run < 2000; ++run) {
            Hal h;
            Service svc[4];
            unsigned opensOf[4] = {}, logsOf[4] = {};
            for (unsigned i = 0; i < 4; ++i) {
                svc[i].id = 0x9000 + i;
                svc[i].haveProperty = rng() % 5 != 0;
                svc[i].property = rng() % 3 == 0 ? rng() % 5 : v;
                const unsigned kind = rng() % 4;
                fillInfo(kind == 0 ? msiPending : kind == 1 ? acer : kind == 2 ? msiCap : msiBadFw,
                         kind == 0 ? kTGLDmicStateService | kTGLDmicStatePending : kTGLDmicStateService, svc[i].reply);
            }
            for (int step = 0; step < 40; ++step) {
                const unsigned i = rng() % 4;
                const bool refusedBefore = h.guard.refused(svc[i].id) != Refusal::None;
                const unsigned o = h.opens, l = h.terminalLogs;
                const Publish p = probe(h, svc[i]);
                opensOf[i] += h.opens - o; logsOf[i] += h.terminalLogs - l;
                const bool admissible = svc[i].haveProperty && svc[i].property == v;
                if (!admissible || refusedBefore) assert(h.opens == o);
                if (refusedBefore) assert(h.terminalLogs == l);
                if (admissible && !refusedBefore) assert(p == publishDecision(svc[i].reply, kTGLDmicInfoCount).result);
                assert(logsOf[i] <= 1);
            }
            for (unsigned i = 0; i < 4; ++i) assert(opensOf[i] <= 1 || h.guard.refused(svc[i].id) == Refusal::None);
        }
    }

    // --- rate limit (Requirement 12.4): one line per key per 60 s, simulated clock ----
    {
        constexpr uint64_t s = 1000000000ull;
        LogLimiter<4> lim;
        assert(lim.allow(0, 0));                                               // first line at t = 0
        assert(!lim.allow(0, 1) && !lim.allow(0, 30 * s) && !lim.allow(0, 60 * s - 1));
        assert(lim.suppressed(0) == 3);
        assert(lim.allow(1, 30 * s) && lim.allow(2, 30 * s));                  // keys are independent
        assert(lim.allow(0, 60 * s) && lim.suppressed(0) == 0);                // 60 s after the last line
        assert(!lim.allow(0, 61 * s) && !lim.allow(0, 119 * s));
        assert(lim.allow(0, 120 * s));
        assert(!lim.allow(1, 89 * s) && lim.allow(1, 90 * s));
        assert(lim.allow(9, 0) && lim.allow(9, 0));                            // unknown key: never dropped
        // Random call times per key: allowed lines are >= 60 s apart, and every call
        // >= 60 s after the last allowed line is allowed.
        std::mt19937_64 rng(124);
        for (int run = 0; run < 200; ++run) {
            LogLimiter<3> l;
            uint64_t now = rng() % (1000 * s), last[3] = {}; bool any[3] = {};
            unsigned allowed = 0;
            for (int i = 0; i < 2000; ++i) {
                now += rng() % (20 * s);
                const unsigned k = rng() % 3;
                const bool expect = !any[k] || now - last[k] >= kLogIntervalNs;
                assert(l.allow(k, now) == expect);
                if (expect) { any[k] = true; last[k] = now; ++allowed; }
            }
            assert(allowed >= 3);
        }
        // A message repeated every second for 10 minutes: 10 lines.
        LogLimiter<1> once;
        unsigned lines = 0;
        for (uint64_t t = 0; t < 600 * s; t += s) lines += once.allow(0, 1000 * s + t);
        assert(lines == 10);
    }

    std::printf("host_version_guard: OK (HAL interface v%d, %u guard slots, %llu s log interval)\n",
                kTGLDmicInterfaceVersion, ServiceGuard::kSlots, (unsigned long long)(kLogIntervalNs / 1000000000ull));
    return 0;
}
