// Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
// TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
// Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
// See LICENSE and NOTICE at the repository root.
#include "../hal/EnhancedAudio.hpp"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
using namespace EnhancedAudio;
int main() {
    assert(EnhancedAudio::readableWindow(100,128,300,8192,256));
    assert(!EnhancedAudio::readableWindow(299,128,300,8192,256));
    assert(!EnhancedAudio::readableWindow(1,128,9000,8192,256));
    assert(!EnhancedAudio::readableWindow(UINT64_MAX,1,100,8192,256));
    assert(validGeometry(1,65536,4));
    assert(validGeometry(2,65536,8));
    assert(validGeometry(4,65536,16));
    assert(!validGeometry(3,65536,12));
    assert(!validGeometry(2,65536,16));
    float o[2];
    int32_t mono[] = {1073741824};
    stereo(mono,1,1,1,o); assert(o[0]==.5f && o[1]==.5f);
    int32_t dual[] = {1073741824,-1073741824};
    stereo(dual,2,2,1,o); assert(o[0]==.5f && o[1]==-.5f);
    int32_t quad[] = {0,0,1073741824,-1073741824};
    stereo(quad,4,1,1,o); assert(o[0]==.5f && o[1]==-.5f);
    stereo(quad,4,2,1,o); assert(o[0]==.25f && o[1]==-.25f);
    stereo(dual,2,0,4,o); assert(o[0]==1.f && o[1]==-1.f);

    // Range 0..+36 dB, default +12 dB, scalar linear in dB.
    assert(kVolumeMinDB == 0.f && kVolumeMaxDB == 36.f && kVolumeDefaultDB == 12.f);
    assert(dbToScalar(0.f) == 0.f && dbToScalar(36.f) == 1.f && std::fabs(dbToScalar(12.f) - 1.f / 3.f) < 1e-6f);
    assert(scalarToDb(0.f) == 0.f && scalarToDb(1.f) == 36.f && scalarToDb(0.5f) == 18.f);
    assert(scalarToDb(-3.f) == 0.f && scalarToDb(7.f) == 36.f);           // scalar clamped to 0..1
    assert(dbToScalar(-20.f) == 0.f && dbToScalar(99.f) == 1.f);           // dB clamped to the range
    assert(dbToGain(0.f) == 1.0 && std::fabs(dbToGain(20.f) - 10.0) < 1e-12 && std::fabs(dbToGain(36.f) - 63.0957344) < 1e-6);
    assert(!finiteValue(NAN) && !finiteValue(INFINITY) && !finiteValue(-INFINITY) && finiteValue(0.f));
    // Restored values: missing or non-finite -> default; out of range -> clamped.
    assert(restoredVolumeDb(false, 30.f) == kVolumeDefaultDB && restoredVolumeDb(true, NAN) == kVolumeDefaultDB);
    assert(restoredVolumeDb(true, INFINITY) == kVolumeDefaultDB && restoredVolumeDb(true, 99.f) == 36.f);
    assert(restoredVolumeDb(true, -5.f) == 0.f && restoredVolumeDb(true, 20.f) == 20.f);
    // HAL path (no DSP gain control): mute -> gain 0, else 10^(dB/20).
    static_assert(!kDspGainControl, "DSP gain waits for the MSI IPC3 script");
    GainPlan p = planGain(12.f, false, kDspGainControl);
    assert(!p.dsp && std::fabs(p.halGain - 3.98107170553497) < 1e-12);
    p = planGain(12.f, true, kDspGainControl);
    assert(!p.dsp && p.halGain == 0.0);
    // DSP hook: unity HAL gain, volume and mute handed to the DSP (never applied twice).
    p = planGain(50.f, true, true);
    assert(p.dsp && p.halGain == 1.0 && p.dspDb == 36.f && p.dspMute);
    p = planGain(6.f, false, true);
    assert(p.dsp && p.halGain == 1.0 && p.dspDb == 6.f && !p.dspMute);
    // Muted HAL gain silences the S32 copy; 0 dB passes samples unchanged.
    int32_t s32[2];
    int32_t loud[] = {INT32_MAX, INT32_MIN};
    stereoS32(loud, 2, 0, planGain(30.f, true, false).halGain, s32); assert(s32[0] == 0 && s32[1] == 0);
    stereoS32(loud, 2, 0, planGain(0.f, false, false).halGain, s32); assert(s32[0] == INT32_MAX && s32[1] == INT32_MIN);
    // Randomized: scalar <-> dB round trip, monotonic, gain finite and within 1..63.1 for every finite input.
    uint32_t x = 12345;
    float prevDb = -1.f;
    for (int i = 0; i <= 10000; i++) {
        const float s = i / 10000.f;
        const float db = scalarToDb(s);
        assert(db >= prevDb && db >= kVolumeMinDB && db <= kVolumeMaxDB);
        assert(std::fabs(dbToScalar(db) - s) < 1e-6f);
        prevDb = db;
        x = x * 1664525u + 1013904223u;
        float any; std::memcpy(&any, &x, sizeof(any));            // arbitrary bit pattern
        if (finiteValue(any)) {
            const double g = dbToGain(clampDb(any));
            assert(g >= 1.0 && g <= 63.1 && std::isfinite(g));
            assert(planGain(any, false, false).halGain == g);
        }
    }
    std::printf("host_audio: OK\n");
}
