// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// Part of AlderLakeAudio. See LICENSE and NOTICE at the repository root.
// real trace; DmicHardwareProfile.hpp) and of the per-profile values Capture.cpp
// writes with it (CaptureProfile.hpp): message structure and order, the
// DAI_CONFIG / PCM_PARAMS / SET_VALUE contents, the runtime PCM_PARAMS patch,
// the SD_FMT word, the stop/sleep/start time bounds, and the pending path of a
// profile without a script. No hardware, no kernel headers:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_capture_script.cpp -o /tmp/host_capture_script
#include "CaptureProfile.hpp"
#include "EnhancedChecks.hpp"
#include "FailureIsolation.hpp"
#include "Lifecycle.hpp"
#include "SleepWake.hpp"
#include "Sha256.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>
#ifdef NDEBUG
#error "host_capture_script relies on assert(); build without NDEBUG"
#endif
using namespace CaptureProfile;

namespace {

constexpr uint32_t kPipeNew = 0x30100000, kCompNew = 0x30010000, kDaiConfig = 0x80010000,
                   kBufferNew = 0x30200000, kSetData = 0x50030000, kSetValue = 0x50010000,
                   kConnect = 0x30030000, kPipeComplete = 0x30130000, kPcmParams = 0x60010000,
                   kTrigStart = 0x60040000, kTrigStop = 0x60050000, kPcmFree = 0x60030000,
                   kCompFree = 0x30020000, kBufferFree = 0x30210000, kPipeFree = 0x30110000;

template <uint32_t N> void checkList(const IpcMsg (&list)[N], unsigned &patched) {
    for (const IpcMsg &m : list) {
        assert(m.data && m.name && m.words >= 3 && m.words <= 64);
        assert(Enhanced::ipcRequest(m.words, m.data[0]));      // the check ipcSend/replay run
        assert(m.data[0] == m.words * 4u && m.data[1] == m.cmd);
        assert((m.patch == kPatchPcmParams) == (m.cmd == kPcmParams));
        assert(m.patch == kPatchNone || m.patch == kPatchPcmParams);
        if (m.patch == kPatchPcmParams) { assert(m.words > kPcmParamPeriod); ++patched; }
    }
}

template <uint32_t N> void hashList(Sha256::Ctx &c, const IpcMsg (&list)[N], uint32_t &words) {
    for (const IpcMsg &m : list)
        for (uint32_t i = 0; i < m.words; ++i) {
            const uint32_t w = m.data[i];
            const uint8_t le[4] = {uint8_t(w), uint8_t(w >> 8), uint8_t(w >> 16), uint8_t(w >> 24)};
            Sha256::update(c, le, 4);
            ++words;
        }
}


// Structure: counts, first/last commands, phase contents, digest.
void testStructure() {
    static_assert(DmicHardware::ipc3ScriptAvailable, "the shipped DMIC hardware profile carries the trace script");
    static_assert(kCaptureScript.available(), "capture service script wired");
    static_assert(count(DmicHardware::setup) == 20 && count(DmicHardware::start) == 1 &&
                  count(DmicHardware::stop) == 2 && count(DmicHardware::teardown) == 8, "31 messages");
    assert(kCaptureScript.setup == DmicHardware::setup && kCaptureScript.start == DmicHardware::start &&
           kCaptureScript.stop == DmicHardware::stop && kCaptureScript.teardown == DmicHardware::teardown);
    assert(kCaptureScript.setupCount == 20 && kCaptureScript.startCount == 1 && kCaptureScript.stopCount == 2 &&
           kCaptureScript.teardownCount == 8 && std::strcmp(kCaptureScript.tag, "capture") == 0);

    unsigned patched = 0;
    checkList(DmicHardware::setup, patched); checkList(DmicHardware::start, patched);
    checkList(DmicHardware::stop, patched); checkList(DmicHardware::teardown, patched);
    assert(patched == 1);                                         // only PCM_PARAMS is patched

    // First and last command of every phase.
    assert(DmicHardware::setup[0].cmd == kPipeNew && std::strcmp(DmicHardware::setup[0].name, "PIPE_NEW") == 0);
    assert(DmicHardware::setup[19].cmd == kPcmParams && DmicHardware::setup[19].patch == kPatchPcmParams);
    assert(DmicHardware::setup[18].cmd == kPipeComplete);
    assert(DmicHardware::start[0].cmd == kTrigStart);
    assert(DmicHardware::stop[0].cmd == kTrigStop && DmicHardware::stop[1].cmd == kPcmFree);
    assert(DmicHardware::teardown[0].cmd == kCompFree && DmicHardware::teardown[7].cmd == kPipeFree);
    const uint32_t order[20] = {kPipeNew, kCompNew, kDaiConfig, kBufferNew, kCompNew, kSetData, kBufferNew,
                                kCompNew, kSetValue, kSetValue, kBufferNew, kCompNew, kConnect, kConnect,
                                kConnect, kConnect, kConnect, kConnect, kPipeComplete, kPcmParams};
    for (uint32_t i = 0; i < 20; ++i) assert(DmicHardware::setup[i].cmd == order[i]);
    for (uint32_t i = 0; i < 8; ++i) assert(DmicHardware::teardown[i].cmd == (i == 7 ? kPipeFree : i % 2 ? kBufferFree : kCompFree));

    // Normalized digest recorded when the trace was converted (LE words of
    // setup, start, stop, teardown; DMA address zeroed). It is also the digest
    // of the upstream TGLDmic-Enhanced Acer Aspire 5 trace: the words are
    // identical (same SOF 2.2 image, same v2.2 topology, same kernel-assigned IDs).
    Sha256::Ctx c; Sha256::init(c);
    uint32_t words = 0;
    hashList(c, DmicHardware::setup, words); hashList(c, DmicHardware::start, words);
    hashList(c, DmicHardware::stop, words); hashList(c, DmicHardware::teardown, words);
    uint8_t d[32]; Sha256::final(c, d);
    assert(words == 416);
    assert(Sha256::equalsHex(d, "50ea7e22e2033c6ddf25bc561972e2497854476281c6b9af63599cf013355527"));

}

// Pipeline graph: every CONNECT end, trigger and free refers to an object the
// setup created, and teardown frees exactly those objects.
void testGraph() {
    using namespace DmicHardware::Script;
    std::set<uint32_t> comps, buffers, connected;
    uint32_t pipe = 0, sched = 0;
    for (const IpcMsg &m : DmicHardware::setup) {
        if (m.cmd == kPipeNew) { pipe = m.data[2]; assert(m.data[3] == pipelineId); sched = m.data[4]; }
        if (m.cmd == kCompNew) { assert(m.data[4] == pipelineId); comps.insert(m.data[2]); }
        if (m.cmd == kBufferNew) { assert(m.data[4] == pipelineId); buffers.insert(m.data[2]); }
        if (m.cmd == kConnect) {
            for (uint32_t id : {m.data[2], m.data[3]}) { assert(comps.count(id) || buffers.count(id)); connected.insert(id); }
        }
        if (m.cmd == kPipeComplete) assert(m.data[2] == pipe);
    }
    assert(pipe == pipelineCompId && sched == daiCompId);
    assert((comps == std::set<uint32_t>{daiCompId, eqIirCompId, volumeCompId, hostCompId}));
    assert((buffers == std::set<uint32_t>{0x35, 0x36, 0x37}) && connected.size() == 7);
    // Component types: DAI 2, EQ_IIR 13, VOLUME 5, HOST 1.
    assert(DmicHardware::setup[1].data[2] == daiCompId && DmicHardware::setup[1].data[3] == 2);
    assert(DmicHardware::setup[4].data[2] == eqIirCompId && DmicHardware::setup[4].data[3] == 13);
    assert(DmicHardware::setup[7].data[2] == volumeCompId && DmicHardware::setup[7].data[3] == 5);
    assert(DmicHardware::setup[11].data[2] == hostCompId && DmicHardware::setup[11].data[3] == 1);
    // Triggers and PCM_PARAMS address the host component.
    assert(DmicHardware::setup[19].data[2] == hostCompId && DmicHardware::start[0].data[2] == hostCompId &&
           DmicHardware::stop[0].data[2] == hostCompId && DmicHardware::stop[1].data[2] == hostCompId);
    std::set<uint32_t> freedComps, freedBuffers;
    for (const IpcMsg &m : DmicHardware::teardown) {
        if (m.cmd == kCompFree) freedComps.insert(m.data[2]);
        if (m.cmd == kBufferFree) freedBuffers.insert(m.data[2]);
        if (m.cmd == kPipeFree) assert(m.data[2] == pipe);
    }
    assert(freedComps == comps && freedBuffers == buffers);
}

// DAI_CONFIG: the DMIC DAI image (type 2, 216 bytes), num_pdm_active 1, one
// stereo PDM controller (mic A + B), the topology/NHLT-derived values.
void testDaiConfig() {
    using namespace DmicHardware::Dai;
    const IpcMsg &m = DmicHardware::setup[2];
    const uint32_t *d = m.data;
    assert(m.cmd == kDaiConfig && m.words == 54 && d[0] == 216);
    assert(d[2] == 2 && d[3] == 0 && (d[4] >> 24) == 1);         // SOF_DAI_INTEL_DMIC, index 0, flags 1
    assert(d[14] == driverVersion && d[15] == pdmClkMinHz && d[16] == pdmClkMaxHz && d[17] == sampleRate);
    assert((d[19] & 0xFFFF) == fifoWordLength && (d[19] >> 16) == fifoWordLength);   // fifo_bits / fifo_bits_b
    assert(d[20] == ((dutyMaxPercent << 16) | dutyMinPercent));
    assert(d[21] == numPdmActiveIpc3 && numPdmActiveIpc3 == 1);
    assert(d[24] == unmuteRampMs);
    assert(d[31] == 0x00010000 && (d[32] & 0xFFFF) == 1);        // pdm[0]: id 0, mic A and mic B enabled
    for (uint32_t i = 33; i < 54; ++i) assert(d[i] == 0);        // no second PDM controller
    static_assert(DmicHardware::channels == 2, "one stereo PDM controller -> 2 channels");
}

// PCM_PARAMS template and the runtime patch Capture.cpp applies.
void testPcmParams() {
    const IpcMsg &m = DmicHardware::setup[19];
    const uint32_t *t = m.data;
    assert(m.words == 27 && t[0] == 0x6c);
    assert(t[2] == DmicHardware::Script::hostCompId);
    assert(t[kPcmParamPhy] == 0);                                   // DMA address zeroed in the profile
    assert(t[kPcmParamPages] == DmicHardware::ringBytes / 4096 && t[kPcmParamSize] == DmicHardware::ringBytes);
    assert(t[14] == 1 && t[15] == 2 && t[17] == DmicHardware::rate);    // capture, S32_LE, 48000
    assert(t[kPcmParamTagCh] == ((DmicHardware::channels << 16) | 1u)); // Linux used stream tag 1
    assert(t[19] == 0x00040004);                                    // valid / container bytes 4 / 4
    assert(t[kPcmParamPeriod] == DmicHardware::periodBytes);

    // The capture geometry patches 2 channels into a 64 KiB ring of 16 KiB periods.
    const Geometry g = kCaptureGeometry;
    assert(g.channels == DmicHardware::channels && g.frameBytes == DmicHardware::frameBytes &&
           g.ringBytes == DmicHardware::ringBytes && g.periodBytes == DmicHardware::periodBytes && pages(g) == 16);
    for (uint32_t tag = 1; tag <= 15; ++tag) {
        for (uint32_t pt : {0x00001000u, 0x7FFFF000u, 0xFFFFF000u}) {
            uint32_t buf[64] = {};
            std::memcpy(buf, t, m.words * 4);
            assert(patchPcmParams(buf, m.words, g, pt, tag));
            assert(buf[kPcmParamPhy] == pt && buf[kPcmParamPages] == 16 && buf[kPcmParamSize] == 65536);
            assert(buf[kPcmParamTagCh] == ((2u << 16) | tag) && buf[kPcmParamPeriod] == 16384);
            for (uint32_t i = 0; i < m.words; ++i) {
                const bool field = i == kPcmParamPhy || i == kPcmParamPages || i == kPcmParamSize ||
                                   i == kPcmParamTagCh || i == kPcmParamPeriod;
                if (!field) assert(buf[i] == t[i]);
            }
            // Patching the captured template reproduces it except for the DMA address.
            if (tag == 1) { buf[kPcmParamPhy] = 0; assert(std::memcmp(buf, t, m.words * 4) == 0); }
        }
    }
    // Refused, buffer unchanged: no tag, a tag above 15, a message too short.
    uint32_t buf[64] = {};
    std::memcpy(buf, t, m.words * 4);
    assert(!patchPcmParams(buf, m.words, g, 0x1000, 0) && !patchPcmParams(buf, m.words, g, 0x1000, 16));
    assert(!patchPcmParams(buf, kPcmParamPeriod, g, 0x1000, 1) && !patchPcmParams(nullptr, m.words, g, 0x1000, 1));
    assert(std::memcmp(buf, t, m.words * 4) == 0);
}

void testSdFmt() {
    static_assert(sdFmt48k(kFmtBits32, 2) == 0x0041 && sdFmt48k(kFmtBits32, 4) == 0x0043, "AC_FMT 48k/32-bit");
    assert(kCaptureGeometry.hdaFormat == DmicHardware::hdaFormat && DmicHardware::hdaFormat == 0x0041);
    const uint16_t f = DmicHardware::hdaFormat;
    assert(((f >> 14) & 1) == 0 && ((f >> 11) & 7) == 0 && ((f >> 8) & 7) == 0);   // 48 kHz, x1, /1
    assert(((f >> 4) & 7) == 4 && (f & 0xF) + 1 == DmicHardware::channels);              // 32-bit, 2 channels
}

// SET_VALUE / SET_DATA the script sends (recorded for the HAL DSP-gain step).
void testControls() {
    using namespace DmicHardware::Script;
    const uint32_t *sw = DmicHardware::setup[8].data, *vol = DmicHardware::setup[9].data, *eq = DmicHardware::setup[5].data;
    assert(DmicHardware::setup[8].cmd == kSetValue && sw[3] == volumeCompId && sw[4] == 1 && sw[5] == 2 && sw[6] == 1);
    assert(sw[14] == 2 && sw[23] == 0 && sw[24] == switchOn && sw[25] == 1 && sw[26] == switchOn);   // both channels on
    assert(DmicHardware::setup[9].cmd == kSetValue && vol[3] == volumeCompId && vol[4] == 1 && vol[5] == 0 && vol[6] == 0);
    assert(vol[14] == 2 && vol[23] == 0 && vol[24] == volumeQ16 && vol[25] == 1 && vol[26] == volumeQ16);
    // 0xE428 = -1.0 dB: kcontrol default 49 on 0..70 at -50 dB + 1 dB/step.
    assert(volumeMinDb + int32_t(volumeDefault) == volumeDb && volumeDefault <= volumeSteps);
    assert(volumeQ16 * 1000ull / 65536 == 891);                    // 10^(-1/20) = 0.8913
    assert(DmicHardware::setup[5].cmd == kSetData && eq[3] == eqIirCompId && eq[4] == 5 && eq[5] == 3 &&
           eq[23] == 0x00464F53);                                  // DATA_SET, BINARY, "SOF" blob
}

// attempt with the capture script stay within their budgets.
void testBounds() {
    using namespace Lifecycle;
    const uint32_t stopN = count(DmicHardware::stop), tearN = count(DmicHardware::teardown);
    assert(stopFitsBudget(kTriggerStopMsgs));
    assert(SleepWake::quiesceWorstUs(stopN, tearN) == 520900u + (stopN - 1 + tearN) * 500000u + 3u * 50000u);
    assert(SleepWake::quiesceWorstUs(stopN, tearN) == 5170900u);
    assert(kPollOverheadFactor * SleepWake::quiesceWorstUs(stopN, tearN) <= SleepWake::kQuiesceBudgetUs);
    static_assert(SleepWake::quiesceFitsBudget(count(DmicHardware::stop), count(DmicHardware::teardown)), "capture sleep quiesce");
    assert(FailureIsolation::startWorstUs(count(DmicHardware::setup), count(DmicHardware::start), stopN, tearN) == 23938700u);
    static_assert(FailureIsolation::startFitsBudget(count(DmicHardware::setup), count(DmicHardware::start),
                                                    count(DmicHardware::stop), count(DmicHardware::teardown)), "capture start");
}

// The shipped capture service proceeds; a profile without a script stays pending
// (refused before any access) for the start gate and for sleep.
void testGate() {
    using Lifecycle::Gate;
    constexpr DmicServiceScript kNoScript = {"none", nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0,
                                             "s", "st", "sp", "f", "t"};
    static_assert(!kNoScript.available(), "no arrays: not available");
    const Lifecycle::GateIn shipped {true, true, DmicHardware::ipc3ScriptAvailable, false, true, true};
    const Lifecycle::GateIn noScript {true, true, kNoScript.available(), false, true, true};
    assert(Lifecycle::startGate(shipped, 0) == Gate::Proceed && Lifecycle::startGate(shipped, 1) == Gate::Busy);
    assert(SleepWake::mode(shipped) == SleepWake::Mode::Service);
    assert(Lifecycle::startGate(noScript, 0) == Gate::PendingIpc3 && Lifecycle::startGate(noScript, 1) == Gate::PendingIpc3);
    assert(SleepWake::mode(noScript) == SleepWake::Mode::PendingIpc3);
}

}  // namespace

int main() {
    testStructure();
    testGraph();
    testDaiConfig();
    testPcmParams();
    testSdFmt();
    testControls();
    testBounds();
    testGate();
    std::printf("host_capture_script: OK (31 messages, normalized SHA-256 50ea7e22, DAI_CONFIG num_pdm_active 1 / 2ch, "
                "PCM_PARAMS patch 15 tags x 3 addresses, SD_FMT 0x%04x, quiesce %u us)\n",
                DmicHardware::hdaFormat, SleepWake::quiesceWorstUs(2, 8));
    return 0;
}
