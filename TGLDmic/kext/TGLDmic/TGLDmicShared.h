// Interface shared by TGLDmic.kext (TGLDmicUserClient) and TGLDmic.driver (HAL plug-in).
//
// This header is the single source of truth for the kext<->HAL contract: the
// interface version, the getInfo reply layout, the runtime state bits, the
// active-profile ids and the capability / firmware-integrity flags. The kext
// (TGLDmicUserClient::sGetInfo, TGLDmic::publish) and the HAL (TGLDmicDriver
// openKernel, EnhancedAudio::checkInfo) include this file and index the getInfo
// reply through the named constants below. Neither side hard-codes an offset or
// repeats the version literal. Plain C (also included by hal/tgldmic-probe.c).
//
// How the HAL reads the driver version (Requirement 8.10):
//   1. Before opening the user client, from the registry property
//      kTGLDmicInterfaceProperty that the kext publishes on its service. This
//      works for every kext version, including one whose getInfo layout differs.
//      (IOUserClient rejects a call whose scalar output count differs from the
//      dispatch table with kIOReturnBadArgument before sGetInfo runs, so after a
//      layout change getInfo alone cannot tell the HAL which version it found.)
//   2. From getInfo scalarOutput[kTGLDmicInfoVersion], together with the fields.
// Both must equal the kTGLDmicInterfaceVersion the HAL was compiled with. On a
// difference the HAL refuses the driver; task 9.3 turns that into "publish no
// device, log the mismatch once".
#pragma once

#define kTGLDmicServiceClass   "TGLDmic"
#define kTGLDmicUserClientType 0          // IOServiceOpen type
#define kTGLDmicRingMemoryType 0          // IOConnectMapMemory64 type: the 64 KB capture ring (read-only)
#define kTGLDmicInterfaceProperty "TGLDmicInterface"   // registry key: kTGLDmicInterfaceVersion (32-bit number)

enum {
    kTGLDmicMethodGetInfo     = 0,   // out: kTGLDmicInfoCount scalars (see kTGLDmicInfo* below)
    kTGLDmicMethodStart       = 1,   // out: none. Boots the DSP if needed and starts the DMIC pipeline
    kTGLDmicMethodStop        = 2,   // out: none
    kTGLDmicMethodGetPosition = 3,   // out: DMA write position in ring (bytes), mach_absolute_time, generation
    kTGLDmicMethodCount
};

// Runtime state bits — getInfo scalarOutput[kTGLDmicInfoState].
enum {
    kTGLDmicStateDspUp     = 1u << 0,
    kTGLDmicStateStreaming = 1u << 1,
    kTGLDmicStateService   = 1u << 2,
    // Informational: the service is up but capture bring-up is pending the MSI
    // live-trace IPC3 script (task 13.3). No DSP/HDA write occurs in this state.
    // Added in interface version 2 (with the getInfo profile/caps fields); the
    // same condition is reported as kTGLDmicCapPendingIpc3 in the caps word.
    kTGLDmicStatePending   = 1u << 3,
    // The driver is in a reported failure state (task 10.4, Requirement 12.3):
    // the last bring-up failed (DSP boot, pipeline, power request) and stays
    // failed until the next explicit client start, or a DMA was quarantined /
    // the MSI access guard refused a write, which stays failed until reboot.
    // The reason is in the registry (FailureReason, FailurePhase). Added in
    // interface version 3.
    kTGLDmicStateFailed    = 1u << 4,
};

// getInfo contract (kTGLDmicMethodGetInfo): no inputs, exactly kTGLDmicInfoCount
// uint64_t scalar outputs in this order. The caller must pass
// scalarOutputCount == kTGLDmicInfoCount; any other count fails with
// kIOReturnBadArgument. Adding, removing or reordering a field, or changing a
// field's meaning, is an interface change and MUST bump kTGLDmicInterfaceVersion.
// Adding a new state/caps bit is also bumped (as kTGLDmicStatePending was in v2).
enum {
    kTGLDmicInfoVersion    = 0,   // kTGLDmicInterfaceVersion the kext was built with
    kTGLDmicInfoState      = 1,   // kTGLDmicState* runtime bits (DSP up, streaming, service, pending, failed)
    kTGLDmicInfoRate       = 2,   // sample rate in Hz (48000 for every profile)
    kTGLDmicInfoChannels   = 3,   // interleaved S32_LE channels in the ring: MSI 2, Acer 2, legacy 4
    kTGLDmicInfoRingBytes  = 4,   // capture ring size in bytes (65536); map type kTGLDmicRingMemoryType
    kTGLDmicInfoFrameBytes = 5,   // bytes per interleaved frame = channels * 4: MSI 8, Acer 8, legacy 16
    kTGLDmicInfoProfile    = 6,   // kTGLDmicProfile* active hardware profile
    kTGLDmicInfoCaps       = 7,   // kTGLDmicCap* capture-ready / pending-IPC3 / firmware-integrity flags
    kTGLDmicInfoCount      = 8,   // number of scalars (the dispatch-table scalarOutputCount)
};

// Active hardware profile — getInfo scalarOutput[kTGLDmicInfoProfile].
enum {
    kTGLDmicProfileNone   = 0,   // no capture profile: PCI-only observer or unmatched hardware
    kTGLDmicProfileLegacy = 1,   // original Tiger Lake / Comet Lake 4ch path
    kTGLDmicProfileAcer   = 2,   // Acer Aspire 5 A515-57 (Enhanced base profile, 2ch)
    kTGLDmicProfileMsi    = 3,   // MSI Modern 14 C12MO (2ch)
};

// Capability + firmware-integrity flags — getInfo scalarOutput[kTGLDmicInfoCaps].
// For the MSI profile exactly one of CaptureReady / PendingIpc3 is set. At most
// one of FirmwareOk / FirmwareFail is set; neither means no check has run yet
// (only the MSI profile runs the SHA-256 check; Acer and legacy report neither).
enum {
    kTGLDmicCapCaptureReady = 1u << 0,   // the profile's capture script is wired: a client start can capture
    kTGLDmicCapPendingIpc3  = 1u << 1,   // MSI matched but the IPC3 script is pending (task 13.3): starts are refused
    kTGLDmicCapFirmwareOk   = 1u << 2,   // last firmware load: SHA-256 matched the profile-pinned hash
    kTGLDmicCapFirmwareFail = 1u << 3,   // last firmware load: integrity check failed, DSP boot refused
};

// The interface version. The only definition: the kext reports it (getInfo and
// kTGLDmicInterfaceProperty) and the HAL compares against it.
#define kTGLDmicInterfaceVersion 3
#define kTGLDmicVersionString    "0.5.2"   // kept in sync with Info.plist by tools/set-version.sh
// Ring format: S32_LE, 2 (Acer/MSI) or 4 (legacy) interleaved channels, 48 kHz.
// ch0/ch1 = mic pair A; ch2 == ch3 = mic B on the legacy 4ch path.
//
// Interface version history:
//   1 - TGLDmic / TGLDmic-Enhanced Acer release. getInfo returned 6 scalars:
//       version, state, rate, channels, ringBytes, frameBytes.
//   2 - MSI Modern 14 C12MO port. getInfo extended to kTGLDmicInfoCount (8)
//       scalars, appending the active profile id (kTGLDmicProfile*) and the
//       capability / firmware-integrity flags (kTGLDmicCap*); added state bit
//       kTGLDmicStatePending; channels/frameBytes now follow the active profile
//       (MSI 2ch/8). The version is per build, not per profile: a matching
//       version is compatible for both the Acer and the MSI profile. Any
//       difference means a mixed install (old HAL + new kext or the reverse)
//       and the HAL refuses the driver (Requirement 8.10, task 9.3).
//   3 - Failure isolation (task 10.4). Added state bit kTGLDmicStateFailed.
//       The getInfo layout (8 scalars) and every other field are unchanged.
