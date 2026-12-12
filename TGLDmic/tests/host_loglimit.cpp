// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for the log rate limit (task 13.2, Requirement 12.4): the table the
// kext's logLine / logKeyed and the HAL's LOG_TEXT use (LogLimit.hpp). No
// hardware, no kernel headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_loglimit.cpp -o /tmp/host_loglimit
#include "LogLimit.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#ifdef NDEBUG
#error "host_loglimit relies on assert(); build without NDEBUG"
#endif

namespace {
constexpr uint64_t kSec = 1000000000ull;

void testHash() {
    // 64-bit FNV-1a reference values.
    assert(LogLimit::hash("") == 0xcbf29ce484222325ull);
    assert(LogLimit::hash(nullptr) == LogLimit::hash(""));
    assert(LogLimit::hash("a") == 0xaf63dc4c8601ec8cull);
    assert(LogLimit::hash("foobar") == 0x85944171f73967e8ull);
}

void testIdenticalLineOncePerMinute() {
    LogLimit::Table<8> t;
    const char *line = "svc: start (clients 1) -> streaming";
    assert(t.checkText(line, 100 * kSec).emit);
    for (uint64_t s = 101; s < 160; s++) assert(!t.checkText(line, s * kSec).emit);    // 59 dropped
    const LogLimit::Decision d = t.checkText(line, 160 * kSec);                         // 60 s later
    assert(d.emit && d.suppressed == 59);
    assert(!t.checkText(line, 160 * kSec + 1).emit);
    // A line with new values is written at once.
    assert(t.checkText("svc: start (clients 2) -> streaming", 161 * kSec).emit);
    // A clock that moves backwards re-allows the key.
    assert(t.checkText(line, 10 * kSec).emit);
}

// The kext timer: every 2 s for 3 minutes, then every 10 s. A line repeated on
// every tick (the old tryInit retry and walk lines) is written at most once per
// 60 s, and every gap between two written lines is at least 60 s.
void testTimerPathRepeats() {
    LogLimit::Table<128> t;
    uint64_t now = 0, last = 0;
    unsigned written = 0, ticks = 0;
    bool first = true;
    for (; now < 3600 * kSec; ticks++) {
        const LogLimit::Decision d = t.checkText("capability list unreadable (LLCH 0x00000000) - retrying", now);
        if (d.emit) {
            assert(first || now - last >= LogLimit::kIntervalNs);
            first = false; last = now; written++;
        }
        now += (now < 180 * kSec ? 2 : 10) * kSec;
    }
    assert(ticks == 90 + 342);
    assert(written == 60);           // one per minute over the hour
}

// The watchdog line carries the uptime, so its text changes every sample; a
// fixed key (logKeyed("wd", ...)) still limits it to one line per 60 s, and
// the next written line reports how many changes were not logged.
void testKeyedLine() {
    LogLimit::Table<16> t;
    const uint64_t key = LogLimit::hash("wd");
    unsigned written = 0, dropped = 0, reported = 0;
    for (uint64_t s = 180; s < 780; s += 10) {        // a D0/D3 flip on every 10 s sample
        const LogLimit::Decision d = t.check(key, s * kSec);
        if (d.emit) { written++; reported += d.suppressed; } else dropped++;
    }
    assert(written == 10 && dropped == 50);
    assert(reported == 45);                           // the last 5 are reported by the next line
}

// With at most N distinct keys inside any 60 s window no key is evicted, so
// no key is ever written twice within 60 s. Pseudo-random times and keys.
void testNoEarlyRepeatWithinCapacity() {
    uint32_t seed = 0x5eed1302u;
    auto rnd = [&seed](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
    for (int run = 0; run < 100; run++) {
        LogLimit::Table<32> t;
        std::map<uint64_t, uint64_t> lastWritten;
        uint64_t now = 0;
        for (int i = 0; i < 2000; i++) {
            now += (uint64_t)rnd(3000) * 1000000ull;  // 0..3 s steps
            const uint64_t key = rnd(32);             // <= 32 distinct keys in all
            if (t.check(key, now).emit) {
                auto it = lastWritten.find(key);
                assert(it == lastWritten.end() || now - it->second >= LogLimit::kIntervalNs);
                lastWritten[key] = now;
            }
        }
        assert(t.evictions() == 0 && t.used() <= 32);
    }
}

// More distinct keys than slots: the slot written longest ago is reused and
// the eviction is counted; a new distinct line is never dropped.
void testEviction() {
    LogLimit::Table<4> t;
    for (unsigned i = 0; i < 4; i++) assert(t.check(i, i * kSec).emit);
    assert(t.used() == 4 && t.evictions() == 0);
    assert(t.check(99, 5 * kSec).emit);               // evicts key 0 (oldest)
    assert(t.evictions() == 1);
    assert(!t.check(1, 6 * kSec).emit);               // key 1 still limited
    assert(t.check(0, 7 * kSec).emit);                // key 0 was evicted: written again early
    assert(t.evictions() == 2);
}
}  // namespace

int main() {
    testHash();
    testIdenticalLineOncePerMinute();
    testTimerPathRepeats();
    testKeyedLine();
    testNoEarlyRepeatWithinCapacity();
    testEviction();
    std::printf("host_loglimit: all log rate-limit checks passed "
                "(identical line once per 60 s, 1 h timer path, keyed watchdog line, 200000 random checks, eviction)\n");
    return 0;
}
