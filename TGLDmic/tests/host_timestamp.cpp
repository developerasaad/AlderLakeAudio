// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host check for the DMIC_HAL zero time stamps (task 9.2, Requirement 8.7).
// Drives EnhancedAudio::DmaClock (hal/DmaClock.hpp) with simulated kernel
// position reports: a DMA running at nominal 48 kHz times (1 + offset), DPIB
// quantized to 48-frame DSP chunks, an 8192-frame ring (65536 B / 8 B frames)
// that wraps every 170 ms, IO-thread wake jitter, a delay between the DPIB read
// and the host-time read, and rare 0.5 ms preemptions there. Checks:
//   - +/-0.5 % rate offset: stamps track the DMA, host-time error under one IO
//     buffer period (512 frames) and under 1 ms once the fit is full, per-period
//     sample/host ratio within 0.5 % of the DMA's, not flagged;
//   - +/-2 % rate offset: stamps still follow the DMA (corrected) and the clock
//     flags the rate as outside the tolerance;
//   - ring wraps counted exactly; a backwards report ignored; a gap of 3/4 ring
//     and a generation change re-anchor with a new seed;
//   - 50 start/stop cycles: each restart reseeds, clears the fit and the rate
//     statistics, and the error does not grow across cycles.
// Build and run:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_timestamp.cpp -o /tmp/host_timestamp && /tmp/host_timestamp
#include "../hal/DmaClock.hpp"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#ifdef NDEBUG
#error "host_timestamp relies on assert(); build without NDEBUG"
#endif
using EnhancedAudio::DmaClock;
using Update = DmaClock::Update;

static uint64_t rngState = 0x9E3779B97F4A7C15ull;
static uint64_t rnd() { rngState ^= rngState << 13; rngState ^= rngState >> 7; rngState ^= rngState << 17; return rngState; }
static double uni(double lo, double hi) { return lo + (hi - lo) * (double)(rnd() >> 11) / 9007199254740992.0; }

constexpr uint32_t kRing = 65536 / 8, kFrameBytes = 8, kChunk = 48, kIoFrames = 512;

// DMA: frames(t) = f0 + rate * (t - t0), DPIB = start of the current 48-frame chunk.
struct Dma {
    double tpf, rate, f0; uint64_t t0;
    double frames(uint64_t t) const { return f0 + rate * (double)(t - t0); }
    uint64_t chunkFrames(uint64_t t) const { return (uint64_t)(frames(t) / kChunk) * kChunk; }
    uint64_t dpibBytes(uint64_t t) const { return (chunkFrames(t) % kRing) * kFrameBytes; }
    double hostOf(double f) const { return (double)t0 + (f - f0) / rate; }
};

struct Result {
    double maxErrFrames = 0;        // all stamps
    double maxErrWarmFrames = 0;    // stamps after the fit window filled
    double maxPairRatioErr = 0;     // per-period sample/host ratio vs the DMA's
    uint64_t stamps = 0, wraps = 0;
};

// One reader session from `t` for `seconds`: two position reads per IO cycle
// (GetZeroTimeStamp, then ReadInput), as the HAL does. Returns at the end time.
struct Session {
    DmaClock &clk; Dma dma; uint64_t t; uint64_t K = 0; bool haveK = false;
    double lastS = -1; uint64_t lastH = 0; uint64_t lastSeed = 0;
    uint64_t reads = 0;            // reports since the current anchor
    Update read(uint64_t tRead, bool clean = false) {
        const double ticksPerSecond = dma.tpf * 48000.0;
        // The kext reads DPIB, then mach_absolute_time: 0..20 us apart, 0.5 ms when preempted.
        uint64_t delay = clean ? 0 : (uint64_t)(uni(0, 20e-6) * ticksPerSecond);
        if (!clean && rnd() % 200 == 0) delay = (uint64_t)(0.5e-3 * ticksPerSecond);
        const Update u = clk.update(dma.dpibBytes(tRead), tRead + delay, 7);
        if (u == Update::Reseeded) {
            const uint64_t q = dma.chunkFrames(tRead);
            K = q - q % kRing; haveK = true;   // clock total = DPIB frames - K
            lastS = -1; reads = 0;
        }
        ++reads;
        return u;
    }
    void run(double seconds, Result &r) {
        const uint64_t end = t + (uint64_t)(seconds * 48000.0 * dma.tpf);
        const uint64_t cycle = (uint64_t)(kIoFrames * dma.tpf);
        while (t < end) {
            t += cycle + (uint64_t)(uni(-200e-6, 200e-6) * 48000.0 * dma.tpf);   // wake jitter +/-200 us
            read(t);
            double s; uint64_t h, seed;
            assert(clk.zeroTimeStamp(&s, &h, &seed));
            assert(std::fmod(s, kRing) == 0.0);                  // period = ring: each stamp is ring index 0
            if (seed != lastSeed) { lastSeed = seed; lastS = -1; }
            if (s != lastS) {
                assert(haveK);
                const double truth = dma.hostOf(s + (double)K);
                const double errFrames = std::fabs((double)h - truth) / dma.tpf;
                if (errFrames > r.maxErrFrames) r.maxErrFrames = errFrames;
                if (reads > (uint64_t)DmaClock::kFitN && errFrames > r.maxErrWarmFrames) r.maxErrWarmFrames = errFrames;
                if (lastS >= 0 && reads > (uint64_t)DmaClock::kFitN) {
                    const double ratio = (s - lastS) / ((double)(h - lastH) / dma.tpf);   // frames per nominal frame
                    const double want = dma.rate * dma.tpf;
                    const double e = std::fabs(ratio / want - 1.0);
                    if (e > r.maxPairRatioErr) r.maxPairRatioErr = e;
                }
                lastS = s; lastH = h; ++r.stamps;
            }
            // Repeated calls in one period return the same pair.
            double s2; uint64_t h2, seed2;
            assert(clk.zeroTimeStamp(&s2, &h2, &seed2) && s2 == s && h2 == h && seed2 == seed);
            t += (uint64_t)(50e-6 * 48000.0 * dma.tpf);
            read(t);
        }
        // Wraps are counted exactly: total = DPIB frames since the anchor.
        t += (uint64_t)(kIoFrames * dma.tpf);
        assert(read(t, true) == Update::Ok);
        assert(clk.totalFrames() == dma.chunkFrames(t) - K);
        r.wraps = clk.totalFrames() / kRing;
    }
};

static Result runRate(double offset, double tpf, double seconds, DmaClock &clk) {
    clk.configure(kRing, kFrameBytes, tpf);
    Dma dma{tpf, (1.0 + offset) / tpf, uni(0, 1e7), (uint64_t)uni(1e9, 1e12)};
    Session s{clk, dma, dma.t0 + (uint64_t)uni(0, 1e6)};
    Result r;
    s.run(seconds, r);
    return r;
}

static void checkTracking(const Result &r) {
    assert(r.maxErrFrames < kIoFrames);         // host-time jitter under one buffer period
    assert(r.maxErrWarmFrames < kChunk);        // < 1 ms once the fit window is full
    assert(r.maxPairRatioErr < 0.005);          // sample/host ratio within the 0.5 % tolerance
}

int main() {
    const double tpfIntel = 1e9 / 48000.0;      // mach ticks are ns on x86_64
    const double tpfArm = 24e6 / 48000.0;       // 24 MHz timebase

    // --- period = ring ------------------------------------------------------------
    static_assert(EnhancedAudio::zeroTimeStampPeriod(65536 / 8) == 8192, "MSI/Acer ring: 8192 frames");
    static_assert(EnhancedAudio::zeroTimeStampPeriod(65536 / 16) == 4096, "legacy 4ch ring: 4096 frames");

    // --- rejected input / not anchored ---------------------------------------------
    {
        DmaClock c; double s; uint64_t h, seed;
        assert(c.update(0, 1000, 1) == Update::Rejected);                 // not configured
        c.configure(kRing, kFrameBytes, tpfIntel);
        assert(!c.zeroTimeStamp(&s, &h, &seed));
        assert(c.update((uint64_t)kRing * kFrameBytes, 1000, 1) == Update::Rejected);   // outside the ring
        assert(c.update(0, 0, 1) == Update::Rejected);                    // no host time
        assert(!c.anchored());
    }

    // --- within tolerance: 0, +/-0.5 % (must pass, not flagged) -------------------
    std::printf("rate      tpf     stamps wraps  maxErr(fr) warmErr(fr) pairRatioErr  measured(ppm) flagged\n");
    for (double tpf : {tpfIntel, tpfArm}) {
        for (double off : {0.0, 0.005, -0.005}) {
            DmaClock c;
            const Result r = runRate(off, tpf, 30.0, c);
            checkTracking(r);
            assert(c.rateMeasured());
            assert(std::fabs(c.rateDeviationPpm() - off * 1e6) < 200);
            assert(!c.rateOutOfTolerance());
            std::printf("%+6.2f%% %8.2f %7llu %5llu %10.2f %11.2f %12.6f %14d %7d\n", off * 100, tpf,
                        (unsigned long long)r.stamps, (unsigned long long)r.wraps, r.maxErrFrames, r.maxErrWarmFrames,
                        r.maxPairRatioErr, c.rateDeviationPpm(), (int)c.rateOutOfTolerance());
        }
    }
    // --- outside tolerance: +/-2 % (corrected: stamps follow the DMA; and flagged) --
    for (double off : {0.02, -0.02}) {
        DmaClock c;
        const Result r = runRate(off, tpfIntel, 30.0, c);
        checkTracking(r);
        assert(c.rateMeasured() && std::fabs(c.rateDeviationPpm() - off * 1e6) < 200);
        assert(c.rateOutOfTolerance() && c.maxRateDeviationPpm() > EnhancedAudio::kRateFlagPpm);
        std::printf("%+6.2f%% %8.2f %7llu %5llu %10.2f %11.2f %12.6f %14d %7d\n", off * 100, tpfIntel,
                    (unsigned long long)r.stamps, (unsigned long long)r.wraps, r.maxErrFrames, r.maxErrWarmFrames,
                    r.maxPairRatioErr, c.rateDeviationPpm(), (int)c.rateOutOfTolerance());
    }
    // --- randomized offsets inside the tolerance never flag; outside always flag ----
    for (int i = 0; i < 40; i++) {
        const bool inside = i % 2 == 0;
        const double off = inside ? uni(-0.005, 0.005) : (rnd() % 2 ? 1 : -1) * uni(0.007, 0.04);
        DmaClock c;
        const Result r = runRate(off, tpfIntel, 4.0, c);
        checkTracking(r);
        assert(c.rateMeasured() && c.rateOutOfTolerance() == !inside);
    }

    // --- backwards report ignored; gap and generation change re-anchor -------------
    {
        DmaClock c; c.configure(kRing, kFrameBytes, tpfIntel);
        const uint64_t t0 = 5000000000ull, step = (uint64_t)(kIoFrames * tpfIntel);
        assert(c.update(1000 * kFrameBytes, t0, 4) == Update::Reseeded && c.seed() == 1);
        assert(c.update(1480 * kFrameBytes, t0 + step, 4) == Update::Ok && c.totalFrames() == 1480);
        assert(c.update(1464 * kFrameBytes, t0 + step + 1000, 4) == Update::Rejected);   // 16 frames behind
        assert(c.totalFrames() == 1480);
        // A wrap inside one cycle: 7900 -> 220 is 512 frames forward.
        assert(c.update(7900 * kFrameBytes, t0 + 12 * step, 4) == Update::Ok && c.totalFrames() == 7900);
        assert(c.update(220 * kFrameBytes, t0 + 13 * step, 4) == Update::Ok && c.totalFrames() == 8192 + 220);
        // Reader stalled for 3/4 ring (128 ms): re-anchor, new seed, sample time restarts at the ring index.
        const uint64_t gap = (uint64_t)(0.75 * kRing * tpfIntel) + 1;
        assert(c.update(4000 * kFrameBytes, t0 + 13 * step + gap, 4) == Update::Reseeded);
        assert(c.seed() == 2 && c.totalFrames() == 4000);
        // Generation change (kext restarted the stream): re-anchor.
        assert(c.update(100 * kFrameBytes, t0 + 14 * step + gap, 5) == Update::Reseeded && c.seed() == 3);
        double s; uint64_t h, seed;
        assert(c.zeroTimeStamp(&s, &h, &seed) && s == 0 && seed == 3);
        assert(h == t0 + 14 * step + gap - (uint64_t)((100 + EnhancedAudio::kDpibBiasFrames) * tpfIntel));
    }
    // A stall inside a running session: the clock re-anchors and keeps tracking.
    {
        DmaClock c; c.configure(kRing, kFrameBytes, tpfIntel);
        Dma dma{tpfIntel, 1.003 / tpfIntel, 12345, 7000000000ull};
        Session s{c, dma, dma.t0 + 1};
        Result r; s.run(3.0, r);
        const uint64_t seedBefore = c.seed();
        s.t += (uint64_t)(0.2 * 48000.0 * tpfIntel);   // 200 ms with no position read
        Result r2; s.run(3.0, r2);
        assert(c.seed() == seedBefore + 1);
        checkTracking(r); checkTracking(r2);
        assert(!c.rateOutOfTolerance());
    }

    // --- restart reseeding: 50 start/stop cycles ------------------------------------
    {
        DmaClock c;
        uint64_t prevSeed = 0, t = 3000000000ull;
        double worstFirst = 0, worstLast = 0;
        for (int cycle = 0; cycle < 50; cycle++) {
            // StartIO: configure (restart) and the first report.
            c.configure(kRing, kFrameBytes, tpfIntel);
            double s; uint64_t h, seed;
            assert(!c.anchored() && !c.zeroTimeStamp(&s, &h, &seed));
            assert(c.maxRateDeviationPpm() == 0 && !c.rateMeasured());
            // Each session: a new DMA phase, a rate inside the tolerance, the kext's
            // generation bumped (or, for odd cycles, unchanged: restart alone reseeds).
            const double off = uni(-0.004, 0.004);
            Dma dma{tpfIntel, (1.0 + off) / tpfIntel, uni(0, 8192.0 * 100), t};
            Session sess{c, dma, t + (uint64_t)uni(0, 1e6)};
            Result r; sess.run(3.0, r);
            assert(c.seed() == prevSeed + 1);   // exactly one reseed per start
            prevSeed = c.seed();
            checkTracking(r);
            assert(c.rateMeasured() && std::fabs(c.rateDeviationPpm() - off * 1e6) < 300);
            if (cycle < 5 && r.maxErrWarmFrames > worstFirst) worstFirst = r.maxErrWarmFrames;
            if (cycle >= 45 && r.maxErrWarmFrames > worstLast) worstLast = r.maxErrWarmFrames;
            t = sess.t + (uint64_t)uni(1e7, 2e9);   // StopIO, idle
        }
        // No drift across cycles: the last cycles are as accurate as the first.
        assert(worstLast < kChunk && worstFirst < kChunk);
        std::printf("restart: 50 cycles, seeds 1..%llu, warm error first5 %.2f / last5 %.2f frames\n",
                    (unsigned long long)prevSeed, worstFirst, worstLast);
    }
    std::printf("host_timestamp: OK\n");
    return 0;
}
