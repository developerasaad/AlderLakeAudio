// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// DMA-position clock behind the DMIC_HAL zero time stamps (task 9.2, Requirement 8.7).
//
// Input: the kernel's position reports (kTGLDmicMethodGetPosition, filled by
// TGLDmic::gatedPosition): the DPIB write offset in the 64 KB ring (bytes,
// frame-aligned), the mach_absolute_time read right after it, and the stream
// generation the kext bumps on every start. Output: CoreAudio zero time stamps,
// one per ring (kAudioDevicePropertyZeroTimeStampPeriod = ring frames), whose host
// time comes from a least-squares fit of frames against host time. The HAL clock
// therefore follows the DSP's DMA, not a free-running host clock.
//
// Design tolerance (design.md, DMIC_HAL): +/-0.5 % rate drift, host-time jitter
// under one buffer period. The fit tracks any DMA rate within +/-10 % of
// nominal. A long-baseline rate measurement (>= 2 s of fitted stamps) flags a
// DMA clock that runs outside the tolerance (a misconfigured DMIC clock, for
// example); the time stamps still follow the DMA, and TGLDmicDriver.cpp logs the
// flag at StopIO, off the IO thread.
//
// Real-time use: fixed-size arrays, no allocation, no locks, no system calls,
// no logging. TGLDmicDriver.cpp calls update/zeroTimeStamp on the IO thread
// under a try-locked mutex and configure/restart from StartIO.
// tests/host_timestamp.cpp drives it with simulated position sequences.
#pragma once
#include <stdint.h>

namespace EnhancedAudio {

// One zero time stamp per ring: zero sample times are multiples of the ring
// size, so each marks ring index 0. 65536 B / 8 B = 8192 frames (MSI, Acer),
// 65536 B / 16 B = 4096 frames (legacy 4ch).
constexpr uint32_t zeroTimeStampPeriod(uint32_t ringFrames) { return ringFrames; }

constexpr int32_t  kRateTolerancePpm   = 5000;    // design: +/-0.5 %
constexpr int32_t  kRateMeasurePpm     = 500;     // allowance for measurement noise
constexpr int32_t  kRateFlagPpm        = kRateTolerancePpm + kRateMeasurePpm;
constexpr double   kRatePlausible      = 0.10;    // fits beyond +/-10 % are discarded
constexpr uint64_t kRateBaselineFrames = 96000;   // 2 s at 48 kHz before a rate is reported
// DPIB advances in 48-frame (1 ms) DSP chunks and reports the start of the
// chunk being written, so the true position is on average half a chunk ahead.
constexpr double   kDpibBiasFrames     = 24.0;

class DmaClock {
public:
    enum class Update { Ok, Reseeded, Rejected };
    static constexpr int kFitN = 128;     // ~0.7 s at two reads per 512-frame IO cycle
    static constexpr int kFitMin = 16;

    // StartIO, before the first update: ring geometry and the host timebase
    // (mach ticks per frame at the nominal rate). Also restarts.
    void configure(uint32_t ringFrames, uint32_t frameBytes, double ticksPerFrame) {
        ringFrames_ = ringFrames; frameBytes_ = frameBytes; ticksPerFrame_ = ticksPerFrame;
        restart();
    }
    // StartIO of a new IO session: the next update reseeds (new seed, new anchor,
    // empty fit) and the rate statistics start over, so start/stop cycles never
    // carry an anchor or a fit from a previous session.
    void restart() { anchored_ = false; ratePpm_ = 0; maxAbsPpm_ = 0; rateMeasured_ = false; }

    // One kernel position report.
    Update update(uint64_t posBytes, uint64_t host, uint64_t generation) {
        if (!ringFrames_ || !frameBytes_ || !(ticksPerFrame_ > 0) || host == 0 ||
            posBytes >= (uint64_t)ringFrames_ * frameBytes_) return Update::Rejected;
        const uint32_t pos = (uint32_t)(posBytes / frameBytes_);
        if (!anchored_ || generation != generation_) { reseed(pos, host, generation); return Update::Reseeded; }
        if (host < lastHost_) return Update::Rejected;
        const double expected = (double)(host - lastHost_) / ticksPerFrame_;
        // A gap of 3/4 ring or more cannot be unwrapped: a stalled reader and a
        // stalled DMA look the same. Re-anchor at the current position instead
        // of guessing the number of wraps.
        if (expected >= ringFrames_ * 0.75) { reseed(pos, host, generation); return Update::Reseeded; }
        const uint64_t delta = ((uint64_t)pos + ringFrames_ - lastPos_) % ringFrames_;
        // Far more progress than the elapsed time allows means the position is
        // behind the previous report (not a forward wrap): ignore the report.
        if ((double)delta > expected + ringFrames_ / 4.0) return Update::Rejected;
        total_ += delta; lastPos_ = pos; lastHost_ = host;
        fitAdd(host, (double)total_ + kDpibBiasFrames);
        return Update::Ok;
    }

    // The current zero time stamp: the latest ring start the DMA has passed and
    // the host time it passed it. Constant for a whole period, so repeated calls
    // in one period return the same pair. False before the first report.
    bool zeroTimeStamp(double *outSample, uint64_t *outHost, uint64_t *outSeed) {
        if (!anchored_) return false;
        const uint64_t period = zeroTimeStampPeriod(ringFrames_);
        const uint64_t zero = total_ / period * period;
        if (!zeroValid_ || zero != zeroSample_) {
            uint64_t h = 0;
            bool fitted = fitHost((double)zero, &h);
            if (!fitted) {   // fit not ready: anchor to the latest report at the nominal rate
                const double back = ((double)(total_ - zero) + kDpibBiasFrames) * ticksPerFrame_;
                h = (double)lastHost_ > back ? lastHost_ - (uint64_t)back : 0;
            }
            if (zeroValid_ && zero > zeroSample_ && h <= zeroHost_) {   // keep host time monotonic
                h = zeroHost_ + (uint64_t)((double)(zero - zeroSample_) * ticksPerFrame_);
                fitted = false;
            }
            if (h == 0) return false;
            zeroSample_ = zero; zeroHost_ = h; zeroValid_ = true;
            if (fitted) measureRate(zero, h);
        }
        *outSample = (double)zeroSample_; *outHost = zeroHost_; *outSeed = seed_;
        return true;
    }

    bool     anchored() const { return anchored_; }
    uint64_t totalFrames() const { return total_; }   // DMA frames since the anchor (ring index = total % ring)
    uint64_t seed() const { return seed_; }
    // DMA rate against the host clock, ppm from nominal, over the fitted stamps
    // since the anchor (rateMeasured once the baseline reaches 2 s).
    bool     rateMeasured() const { return rateMeasured_; }
    int32_t  rateDeviationPpm() const { return ratePpm_; }
    int32_t  maxRateDeviationPpm() const { return maxAbsPpm_; }   // largest |ppm| this IO session
    bool     rateOutOfTolerance() const { return maxAbsPpm_ > kRateFlagPpm; }

private:
    void reseed(uint32_t pos, uint64_t host, uint64_t generation) {
        anchored_ = true; generation_ = generation; ++seed_;
        total_ = pos; lastPos_ = pos; lastHost_ = host;
        fitCount_ = 0; fitHead_ = 0; zeroValid_ = false; baseValid_ = false;
        fitAdd(host, (double)total_ + kDpibBiasFrames);
    }
    void fitAdd(uint64_t host, double frames) {
        fitHost_[fitHead_] = host; fitFrames_[fitHead_] = frames;
        fitHead_ = (fitHead_ + 1) % kFitN;
        if (fitCount_ < kFitN) fitCount_++;
    }
    // Host time at which the fitted DMA position equals `sample`.
    bool fitHost(double sample, uint64_t *out) const {
        if (fitCount_ < kFitMin) return false;
        const int first = (fitHead_ - fitCount_ + kFitN) % kFitN;
        const uint64_t h0 = fitHost_[first];
        double mx = 0, my = 0;
        for (int i = 0; i < fitCount_; i++) {
            const int k = (first + i) % kFitN;
            mx += (double)(fitHost_[k] - h0); my += fitFrames_[k];
        }
        mx /= fitCount_; my /= fitCount_;
        double sxx = 0, sxy = 0;
        for (int i = 0; i < fitCount_; i++) {
            const int k = (first + i) % kFitN;
            const double dx = (double)(fitHost_[k] - h0) - mx;
            sxx += dx * dx; sxy += dx * (fitFrames_[k] - my);
        }
        if (!(sxx > 0)) return false;
        const double b = sxy / sxx, nominal = 1.0 / ticksPerFrame_;   // frames per tick
        if (!(b > nominal * (1 - kRatePlausible) && b < nominal * (1 + kRatePlausible))) return false;
        const double h = (double)h0 + mx + (sample - my) / b;
        if (!(h > 0)) return false;
        *out = (uint64_t)h;
        return true;
    }
    void measureRate(uint64_t sample, uint64_t host) {
        if (!baseValid_) { baseSample_ = sample; baseHost_ = host; baseValid_ = true; return; }
        if (sample - baseSample_ < kRateBaselineFrames || host <= baseHost_) return;
        const double nominalFrames = (double)(host - baseHost_) / ticksPerFrame_;
        const double ppm = ((double)(sample - baseSample_) / nominalFrames - 1.0) * 1e6;
        ratePpm_ = ppm > 1e9 ? 1000000000 : ppm < -1e9 ? -1000000000 : (int32_t)(ppm < 0 ? ppm - 0.5 : ppm + 0.5);
        const int32_t a = ratePpm_ < 0 ? -ratePpm_ : ratePpm_;
        if (a > maxAbsPpm_) maxAbsPpm_ = a;
        rateMeasured_ = true;
    }

    uint32_t ringFrames_ = 0, frameBytes_ = 0;
    double   ticksPerFrame_ = 0;
    bool     anchored_ = false;
    uint64_t generation_ = 0, seed_ = 0;
    uint64_t total_ = 0, lastHost_ = 0;
    uint32_t lastPos_ = 0;
    uint64_t fitHost_[kFitN] = {};
    double   fitFrames_[kFitN] = {};
    int      fitCount_ = 0, fitHead_ = 0;
    bool     zeroValid_ = false;
    uint64_t zeroSample_ = 0, zeroHost_ = 0;
    bool     baseValid_ = false, rateMeasured_ = false;
    uint64_t baseSample_ = 0, baseHost_ = 0;
    int32_t  ratePpm_ = 0, maxAbsPpm_ = 0;
};
}
