// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// HAL IO-session resource balance against a fake kernel (task 13.2,
// Requirements 8.11, 12.5). The real StartIO / StopIO / openKernel /
// closeKernel code of hal/TGLDmicDriver.cpp runs unchanged; the IOKit calls it
// makes are redirected by the macros below to a counting fake of the TGLDmic
// user client. After 50 StartIO/StopIO cycles (one and two clients, and every
// injected failure: open, getInfo, map, kernel start, DMA position) every
// service reference is released, every connection closed, every ring mapping
// unmapped and every kernel start matched by a kernel stop. Build (CoreAudio SDK):
//   c++ -std=c++17 -Wall -Wextra -Werror -Wno-unused-parameter -Ikext/TGLDmic tests/hal_io_cycles.cpp
//       -framework CoreAudio -framework CoreFoundation -framework IOKit -o /tmp/hal_io_cycles
#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <cassert>
#include <cstdio>
#include <map>
#include <set>
#include "TGLDmicShared.h"
#ifdef NDEBUG
#error "hal_io_cycles relies on assert(); build without NDEBUG"
#endif

namespace fake {
constexpr io_service_t kService = 0x5e5;
constexpr uint64_t kEntryId = 0x13020;
struct Kernel {
    // injected failures (each applies to the next StartIO)
    bool failOpen = false, failInfo = false, failMap = false, failStart = false, failPosition = false;
    int serviceRefs = 0;                 // io_service_t references handed out and not released
    unsigned opens = 0, closes = 0, maps = 0, unmaps = 0, starts = 0, stops = 0, infos = 0;
    std::set<io_connect_t> open;         // live connections
    std::map<io_connect_t, int> mapped;  // live ring mappings per connection
    io_connect_t next = 0x2000;
    uint64_t pos = 0, gen = 0;
    bool running = false;
};
Kernel K;
alignas(16) int32_t ring[65536 / sizeof(int32_t)];

io_service_t getMatchingService(mach_port_t, CFDictionaryRef matching) {
    if (matching) CFRelease(matching);   // the real call consumes the dictionary
    K.serviceRefs++;
    return kService;
}
kern_return_t objectRelease(io_object_t o) {
    if (o == kService) { assert(K.serviceRefs > 0); K.serviceRefs--; }
    return KERN_SUCCESS;
}
kern_return_t registryEntryID(io_registry_entry_t, uint64_t *id) { *id = kEntryId; return KERN_SUCCESS; }
CFTypeRef createCFProperty(io_registry_entry_t, CFStringRef key, CFAllocatorRef, IOOptionBits) {
    if (!CFEqual(key, CFSTR(kTGLDmicInterfaceProperty))) return nullptr;
    SInt64 v = kTGLDmicInterfaceVersion;
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &v);
}
kern_return_t serviceOpen(io_service_t svc, task_port_t, uint32_t type, io_connect_t *c) {
    assert(svc == kService && type == kTGLDmicUserClientType);
    if (K.failOpen) { K.failOpen = false; return kIOReturnNotPermitted; }
    *c = ++K.next;
    K.open.insert(*c);
    K.opens++;
    return KERN_SUCCESS;
}
kern_return_t serviceClose(io_connect_t c) {
    assert(K.open.erase(c) == 1);
    assert(K.mapped[c] == 0);            // the HAL unmaps before it closes
    K.closes++;
    return KERN_SUCCESS;
}
kern_return_t callScalar(mach_port_t c, uint32_t selector, const uint64_t *, uint32_t, uint64_t *out, uint32_t *outCnt) {
    assert(K.open.count(c));
    switch (selector) {
        case kTGLDmicMethodGetInfo:
            K.infos++;
            if (K.failInfo) { K.failInfo = false; return kIOReturnError; }
            assert(*outCnt >= kTGLDmicInfoCount);
            out[kTGLDmicInfoVersion] = kTGLDmicInterfaceVersion; out[kTGLDmicInfoState] = kTGLDmicStateService;
            out[kTGLDmicInfoRate] = 48000; out[kTGLDmicInfoChannels] = 2; out[kTGLDmicInfoRingBytes] = 65536;
            out[kTGLDmicInfoFrameBytes] = 8; out[kTGLDmicInfoProfile] = kTGLDmicProfileMsi;
            out[kTGLDmicInfoCaps] = kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareOk;
            *outCnt = kTGLDmicInfoCount;
            return KERN_SUCCESS;
        case kTGLDmicMethodStart:
            if (K.failStart) { K.failStart = false; return kIOReturnNoDevice; }
            assert(!K.running);
            K.running = true; K.starts++; K.gen++;
            return KERN_SUCCESS;
        case kTGLDmicMethodStop:
            if (K.running) { K.running = false; K.stops++; }
            return KERN_SUCCESS;
        case kTGLDmicMethodGetPosition:
            if (K.failPosition || !K.running) { K.failPosition = false; return kIOReturnNotReady; }
            assert(*outCnt >= 3);
            K.pos = (K.pos + 3840) % 65536;
            out[0] = K.pos; out[1] = mach_absolute_time(); out[2] = K.gen;
            *outCnt = 3;
            return KERN_SUCCESS;
        default:
            assert(false && "unexpected user-client selector");
            return kIOReturnUnsupported;
    }
}
kern_return_t mapMemory(io_connect_t c, uint32_t type, task_port_t, mach_vm_address_t *addr, mach_vm_size_t *size,
                        IOOptionBits) {
    assert(K.open.count(c) && type == kTGLDmicRingMemoryType);
    if (K.failMap) { K.failMap = false; return kIOReturnNoMemory; }
    *addr = (mach_vm_address_t)ring; *size = sizeof(ring);
    K.mapped[c]++; K.maps++;
    return KERN_SUCCESS;
}
kern_return_t unmapMemory(io_connect_t c, uint32_t type, task_port_t, mach_vm_address_t addr) {
    assert(K.open.count(c) && type == kTGLDmicRingMemoryType && addr == (mach_vm_address_t)ring);
    assert(K.mapped[c] == 1);
    K.mapped[c]--; K.unmaps++;
    return KERN_SUCCESS;
}
}  // namespace fake

#define IOServiceGetMatchingService fake::getMatchingService
#define IOObjectRelease fake::objectRelease
#define IORegistryEntryGetRegistryEntryID fake::registryEntryID
#define IORegistryEntryCreateCFProperty fake::createCFProperty
#define IOServiceOpen fake::serviceOpen
#define IOServiceClose fake::serviceClose
#define IOConnectCallScalarMethod fake::callScalar
#define IOConnectMapMemory64 fake::mapMemory
#define IOConnectUnmapMemory64 fake::unmapMemory
#include "../hal/TGLDmicDriver.cpp"

using fake::K;

static bool running() {
    AudioObjectPropertyAddress a = {kAudioDevicePropertyDeviceIsRunning, kAudioObjectPropertyScopeGlobal, 0};
    UInt32 v = 99, used = 0;
    assert(GetPropertyDataImpl(gDriverRef, kObjectID_Device, 0, &a, 0, nullptr, sizeof(v), &used, &v) == 0);
    return v != 0;
}

// Nothing of the kernel side is held: the state after every final StopIO and
// after every failed StartIO.
static void assertReleased() {
    assert(K.serviceRefs == 0);
    assert(K.open.empty() && K.opens == K.closes);
    assert(K.maps == K.unmaps);
    assert(!K.running && K.starts == K.stops);
    assert(gConn == IO_OBJECT_NULL && gRing == nullptr && gRingSize == 0);
    assert(gIORunning == 0 && !running());
}

// While a session runs: one connection, one mapping, one kernel start.
static void assertOneSession() {
    assert(K.open.size() == 1 && K.maps - K.unmaps == 1 && K.starts - K.stops == 1 && K.running);
    assert(gConn != IO_OBJECT_NULL && gRing != nullptr && running());
}

int main() {
    using EnhancedAudio::Publish;
    mach_timebase_info_data_t tb; mach_timebase_info(&tb);
    gTicksPerFrame = (1e9 * (Float64)tb.denom / (Float64)tb.numer) / kSampleRate;
    // Publish the device from a capture-ready MSI reply (as probeService would).
    uint64_t info[kTGLDmicInfoCount] = {};
    info[kTGLDmicInfoVersion] = kTGLDmicInterfaceVersion; info[kTGLDmicInfoState] = kTGLDmicStateService;
    info[kTGLDmicInfoRate] = 48000; info[kTGLDmicInfoChannels] = 2; info[kTGLDmicInfoRingBytes] = 65536;
    info[kTGLDmicInfoFrameBytes] = 8; info[kTGLDmicInfoProfile] = kTGLDmicProfileMsi;
    info[kTGLDmicInfoCaps] = kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareOk;
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount, fake::kEntryId) == Publish::Yes);
    assertReleased();

    // A StopIO with nothing running is a no-op.
    assert(StopIO(gDriverRef, kObjectID_Device, 0) == kAudioHardwareNoError);
    assertReleased();

    unsigned sessions = 0, refused = 0;
    for (int i = 0; i < 50; i++) {
        switch (i % 10) {
            case 3: K.failOpen = true; break;
            case 5: K.failInfo = true; break;
            case 6: K.failMap = true; break;
            case 7: K.failStart = true; break;
            case 8: K.failPosition = true; break;
            default: break;
        }
        const bool inject = K.failOpen || K.failInfo || K.failMap || K.failStart || K.failPosition;
        const OSStatus r = StartIO(gDriverRef, kObjectID_Device, 0);
        if (inject) {
            // A failed start keeps nothing: no connection, mapping, or kernel start left behind.
            assert(r == kAudioHardwareNotRunningError);
            assertReleased();
            refused++;
            continue;
        }
        assert(r == kAudioHardwareNoError);
        assertOneSession();
        if (i % 2) {
            // A second CoreAudio IO client shares the session: no second open, map or start.
            const unsigned opens = K.opens, maps = K.maps, starts = K.starts;
            assert(StartIO(gDriverRef, kObjectID_Device, 0) == kAudioHardwareNoError);
            assert(K.opens == opens && K.maps == maps && K.starts == starts && gIORunning == 2);
            assert(StopIO(gDriverRef, kObjectID_Device, 0) == kAudioHardwareNoError);
            assertOneSession();
        }
        assert(StopIO(gDriverRef, kObjectID_Device, 0) == kAudioHardwareNoError);
        assertReleased();
        sessions++;
    }
    assert(sessions == 25 && refused == 25);
    // Opens: every cycle but the 5 refused opens. Maps: the sessions plus the
    // kernel-start and DMA-position failures (both map before the start).
    // Kernel starts: the sessions plus the position failures, which StartIO
    // stopped again.
    assert(K.opens == K.closes && K.opens == 50 - 5);
    assert(K.maps == K.unmaps && K.maps == 25 + 5 + 5);
    assert(K.starts == K.stops && K.starts == 25 + 5);
    std::printf("hal_io_cycles: 50 StartIO/StopIO cycles (%u sessions, %u injected failures): "
                "%u opens/closes, %u maps/unmaps, %u kernel starts/stops, no service reference left\n",
                sessions, refused, K.opens, K.maps, K.starts);
    return 0;
}
