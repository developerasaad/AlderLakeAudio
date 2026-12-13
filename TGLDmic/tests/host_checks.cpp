// Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
// TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
// Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
// See LICENSE and NOTICE at the repository root.
#include "EnhancedChecks.hpp"
#include "IpcReplay.hpp"
#include "MsiDmicProfile.hpp"
#include <cassert>
#include <cstdio>
using namespace Enhanced;
int main() {
    // The MSI gate: exact PCI word, exact subsystem, pinned firmware size, opt-in.
    assert(msiBootCandidate(0x51c88086, 0x13FE1462, 525056, true));
    assert(!msiBootCandidate(0x51c88086, 0x13FE1462, 525056, false));
    assert(!msiBootCandidate(0x51c88086, 0x16161025, 525056, true));   // Acer Aspire 5 subsystem
    assert(!msiBootCandidate(0x51c88086, 0x13FF1462, 525056, true));
    assert(!msiBootCandidate(0x51c88086, 0x13FE1462, 0, true));
    assert(!msiBootCandidate(0x43c88086, 0x13FE1462, 525056, true));   // Tiger Lake-H
    assert(!msiBootCandidate(0xa0c88086, 0x13FE1462, 525056, true));   // Tiger Lake-LP
    assert(!msiBootCandidate(0x02c88086, 0x13FE1462, 525056, true));   // Comet Lake
    assert(msiNhltEp0Match(2, 0x8086, 0xAE20, 1, 2, 48000));
    assert(!msiNhltEp0Match(2, 0x8086, 0xAE20, 1, 4, 48000));
    assert(!msiNhltEp0Match(2, 0x8086, 0xAE21, 1, 2, 48000));
    assert(!msiNhltEp0Match(1, 0x8086, 0xAE20, 1, 2, 48000));
    assert(!msiNhltEp0Match(2, 0x8086, 0xAE20, 0, 2, 48000));
    assert(idleStream(0, 0, 0, 7));
    assert(!idleStream(2, 0, 0, 7));
    assert(!idleStream(1u << 20, 0, 0, 7));
    assert(!idleStream(0, 1u << 7, 0, 7));
    assert(!idleStream(0, 0, 1u << 7, 7));
    assert(!idleStream(UINT32_MAX, 0, 0, 7));
    assert(range32(0x1000, 4096));
    assert(!range32(0, 4096));
    assert(!range32(0xfffff000ULL, 8192));
    assert(!range32(0x1000, UINT64_MAX));
    assert(validPageRange(0xfffff000ULL, 4096));
    assert(!validPageRange(0x1001, 4096));
    assert(!validPageRange(0x1000, 1));
    assert(ipcRequest(2, 8));
    assert(ipcRequest(64, 256));
    assert(!ipcRequest(65, 260));
    assert(!ipcRequest(2, 12));
    assert(!ipcReply(8, 256));
    assert(!ipcReply(13, 256));
    assert(!ipcReply(260, 256));
    assert(ipcReply(12, 256));
    assert(validStream(8, 9, 9));
    assert(!validStream(9, 9, 10));
    assert(!validStream(0, 1, 0));
    assert(!validStream(30, 31, 1));
    const auto check = [](const IpcMsg &msg) {
        assert(ipcRequest(msg.words, msg.data[0]));
        assert(msg.cmd == msg.data[1]);
    };
    for (auto &m : MsiDmic::setup) check(m);
    for (auto &m : MsiDmic::start) check(m);
    for (auto &m : MsiDmic::stop) check(m);
    for (auto &m : MsiDmic::teardown) check(m);
    assert(MsiDmic::msg19[kPcmParamPhy] == 0);
    assert(MsiDmic::msg19[kPcmParamTagCh] == 0x00020001);
    assert(MsiDmic::msg19[kPcmParamPeriod] == 16384);
    assert(MsiDmic::msg19[17] == 48000);
    assert(MsiDmic::hdaFormat == 0x41);
    std::printf("host_checks: OK\n");
}
