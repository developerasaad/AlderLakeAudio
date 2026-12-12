// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
#pragma once
// Log rate limit for the kext's logLine and the HAL's per-event lines
// (task 13.2, Requirement 12.4): a message key is written at most once per
// kIntervalNs (60 s). The key is the formatted text for ordinary lines, so an
// identical line repeats at most once a minute while a line with new values is
// written at once. A call site whose text varies on every call (the 10 s
// register watchdog, which carries the uptime) passes its own fixed key.
//
// Pure, header-only, no kernel or libc dependency: the kext, the HAL and
// tests/host_loglimit.cpp use the same code. The caller supplies a monotonic
// clock in nanoseconds and serializes calls (the kext under its log lock, the
// HAL under gLogMutex).
//
// The table has N slots. A new key takes a free slot, else the slot written
// longest ago. Evicting a slot whose 60 s window is still open can let that
// key through early; that needs more than N distinct keys within 60 s
// (the kext's whole log ring is 128 lines).
#include <stdint.h>
#include <stddef.h>

namespace LogLimit {

constexpr uint64_t kIntervalNs = 60ull * 1000000000ull;

// 64-bit FNV-1a over a NUL-terminated string (nullptr hashes like "").
inline uint64_t hash(const char *s) {
    uint64_t h = 14695981039346656037ull;   // FNV-1a 64-bit offset basis 0xcbf29ce484222325
    if (s) for (; *s; ++s) { h ^= (uint8_t)*s; h *= 1099511628211ull; }
    return h;
}

struct Decision {
    bool emit;              // write the line now
    uint32_t suppressed;    // lines of this key dropped since its last written line
};

template <unsigned N>
class Table {
    static_assert(N > 0, "at least one slot");
public:
    Decision check(uint64_t key, uint64_t nowNs) {
        Slot *victim = nullptr;
        for (unsigned i = 0; i < N; i++) {
            Slot &s = slots_[i];
            if (s.used && s.key == key) {
                // A clock that moves backwards re-allows the key.
                if (nowNs >= s.lastNs && nowNs - s.lastNs < kIntervalNs) { ++s.suppressed; return {false, 0}; }
                const uint32_t n = s.suppressed;
                s.lastNs = nowNs; s.suppressed = 0;
                return {true, n};
            }
            if (!s.used) { if (!victim || victim->used) victim = &s; }
            else if (!victim || (victim->used && s.lastNs < victim->lastNs)) victim = &s;
        }
        if (victim->used) ++evictions_;
        *victim = Slot{true, key, nowNs, 0};
        return {true, 0};
    }
    Decision checkText(const char *text, uint64_t nowNs) { return check(hash(text), nowNs); }
    uint32_t evictions() const { return evictions_; }
    unsigned used() const {
        unsigned n = 0;
        for (unsigned i = 0; i < N; i++) n += slots_[i].used ? 1u : 0u;
        return n;
    }
private:
    struct Slot { bool used; uint64_t key; uint64_t lastNs; uint32_t suppressed; };
    Slot slots_[N] {};
    uint32_t evictions_ {0};
};

}  // namespace LogLimit
