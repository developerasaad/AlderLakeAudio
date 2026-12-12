// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Interface-version guard and log limits of the DMIC_HAL (task 9.3,
// Requirements 8.10, 12.4).
//
// Pure state, no IOKit, CoreAudio, locks or clock: TGLDmicDriver.cpp owns one
// ServiceGuard and one LogLimiter, serializes them with its mutexes and passes
// in the IORegistry entry ID of the TGLDmic service and the current time.
// tests/host_version_guard.cpp drives them with simulated services and a
// simulated clock.
//
// Terminal refusals. Some reasons a driver service cannot get a device do not
// change for the life of that service (one kext instance, one registry entry):
//   NoInterfaceVersion  no readable kTGLDmicInterfaceProperty (kext older than v2)
//   VersionMismatch     registry or getInfo version != kTGLDmicInterfaceVersion
//   NoProfile           the hardware gate selected no capture profile
//   FirmwareFailed      the firmware failed its SHA-256 check (kext refuses it)
//   PendingIpc3         MSI capture waits for the IPC3 script (compiled into the kext)
// For these the HAL publishes no device, logs once with the service's registry
// entry ID, and never opens, maps or starts that service again. The only
// re-evaluation is a new service (a new IOKit match notification, for example
// after a kext update and reboot), which gets its own single log line.
// PendingIpc3 (an MSI kext built without its IPC3 script; the task 8.5 kext
// carries it) is logged at default level; the others at error level.
//
// Every other repeated HAL log line goes through LogLimiter: at most one line
// per message key per kLogIntervalNs (60 s, Requirement 12.4).
#pragma once
#include <stdint.h>
#include "EnhancedAudio.hpp"

namespace EnhancedAudio {

enum class Refusal : uint8_t { None, NoInterfaceVersion, VersionMismatch, NoProfile, FirmwareFailed, PendingIpc3 };

constexpr const char *refusalName(Refusal r) {
    return r == Refusal::None ? "none"
         : r == Refusal::NoInterfaceVersion ? "no interface version"
         : r == Refusal::VersionMismatch ? "interface version mismatch"
         : r == Refusal::NoProfile ? "no capture profile"
         : r == Refusal::FirmwareFailed ? "firmware integrity check failed"
         : "capture pending the MSI IPC3 script";
}
// Logged with os_log_error; PendingIpc3 (a kext without the MSI script) with os_log.
constexpr bool refusalIsError(Refusal r) { return r != Refusal::None && r != Refusal::PendingIpc3; }

// The terminal refusal behind a publish decision, or None when the reason may
// change for the same service (open failed, getInfo failed, bad reply fields,
// not capture-ready, bad format) or the device is published.
constexpr Refusal terminalRefusal(PublishDecision d) {
    return d.result == Publish::NoInterfaceVersion ? Refusal::NoInterfaceVersion
         : d.result == Publish::InfoInvalid && d.info == InfoStatus::VersionMismatch ? Refusal::VersionMismatch
         : d.result == Publish::NoProfile ? Refusal::NoProfile
         : d.result == Publish::FirmwareFailed ? Refusal::FirmwareFailed
         : d.result == Publish::PendingIpc3 ? Refusal::PendingIpc3
         : Refusal::None;
}

// Step 1 of a probe, before IOServiceOpen: the registry property. `have` is
// false when the property is missing or not a non-negative number. Only `open`
// lets the caller open the user client; otherwise `decision` is the refusal.
struct RegistryCheck { bool open; PublishDecision decision; };
constexpr RegistryCheck checkRegistry(bool have, uint64_t version) {
    return !have ? RegistryCheck{false, {Publish::NoInterfaceVersion, InfoStatus::Ok}}
         : !versionCompatible(version) ? RegistryCheck{false, {Publish::InfoInvalid, InfoStatus::VersionMismatch}}
         : RegistryCheck{true, {Publish::Yes, InfoStatus::Ok}};
}

// Terminal refusals by IORegistry entry ID. Entry IDs are not reused within a
// boot. kSlots entries, oldest replaced first; one TGLDmic service exists per
// DSP, so more than one entry means kext reloads within a boot.
class ServiceGuard {
public:
    static constexpr unsigned kSlots = 4;
    // The recorded refusal of `service`, or None: the caller then probes it.
    Refusal refused(uint64_t service) const {
        for (unsigned i = 0; i < used_; ++i)
            if (slot_[i].service == service) return slot_[i].reason;
        return Refusal::None;
    }
    // Records a terminal refusal. True only the first time for `service`: the
    // caller logs then and never again for that service. None records nothing.
    bool refuse(uint64_t service, Refusal r) {
        if (r == Refusal::None || refused(service) != Refusal::None) return false;
        slot_[next_] = Slot{service, r};
        next_ = (next_ + 1) % kSlots;
        if (used_ < kSlots) ++used_;
        return true;
    }
private:
    struct Slot { uint64_t service; Refusal reason; };
    Slot slot_[kSlots] {};
    unsigned used_ = 0, next_ = 0;
};

// What a probe of one service does (TGLDmicDriver.cpp probeService):
//   Skip   the service already has a terminal refusal: no open, no getInfo, no
//          publication change, no log.
//   Refuse the registry check failed: no open; apply `decision` (logged once).
//   Open   open a short-lived user client and call getInfo.
enum class ProbeStep { Skip, Refuse, Open };
struct ProbePlan { ProbeStep step; PublishDecision decision; };
inline ProbePlan planProbe(const ServiceGuard &g, uint64_t service, bool haveVersion, uint64_t version) {
    if (g.refused(service) != Refusal::None) return {ProbeStep::Skip, {Publish::NoService, InfoStatus::Ok}};
    const RegistryCheck rc = checkRegistry(haveVersion, version);
    return rc.open ? ProbePlan{ProbeStep::Open, rc.decision} : ProbePlan{ProbeStep::Refuse, rc.decision};
}

// Rate limit for repeated log lines (Requirement 12.4): key k is allowed when it
// was never logged or when its last allowed line is kLogIntervalNs or more ago.
// Suppressed lines are counted; the count restarts with each allowed line. A
// clock that moves backwards re-allows the key (the host uses a monotonic clock).
constexpr uint64_t kLogIntervalNs = 60ull * 1000000000ull;
template <unsigned N>
class LogLimiter {
public:
    bool allow(unsigned key, uint64_t nowNs) {
        if (key >= N) return true;                 // unknown key: never drop a line
        Entry &e = e_[key];
        if (e.seen && nowNs >= e.last && nowNs - e.last < kLogIntervalNs) { ++e.suppressed; return false; }
        e.seen = true; e.last = nowNs; e.suppressed = 0;
        return true;
    }
    uint32_t suppressed(unsigned key) const { return key < N ? e_[key].suppressed : 0; }
private:
    struct Entry { bool seen; uint64_t last; uint32_t suppressed; };
    Entry e_[N] {};
};

}
