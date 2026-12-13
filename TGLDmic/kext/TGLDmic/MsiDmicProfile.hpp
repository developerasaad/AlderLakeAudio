// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// MSI Modern 14 C12MO (board MS-14J1): Intel Alder Lake-P cAVS 2.5 DSP, PDM DMIC.
// Sibling of AcerDmicProfile.hpp (task 8.3, Requirements 7.1, 7.2, 7.9). The Acer
// profile and its gate stay byte-for-byte unchanged; this is the MSI profile that
// sits beside it. The canonical hardware-identity predicate is tools/msi_gate.py
// (is_msi / is_msi_full); the C++ gate lives in EnhancedChecks.hpp
// (msiBootCandidate / msiNhltEp0Match / msiProfileCandidate) and MUST agree with it.
//
// Verified identity (evidence/ep0/ep0-summary.md, firmware/manifest.json,
// requirements.md): controller 8086:51C8, subsystem 1462:13FE
// (configRead32(0x2C) == 0x13FE1462), NHLT EP0 PDM capture endpoint device
// 0xAE20 / ssid 0x13FE1462, one format of 2ch / 48000 Hz / 16-bit (valid 16),
// block align 4, channel mask 0x3; SOF firmware sof-adl.ri (2.2.0-57864,
// 525056 B).
//
// Sources of the values below (evidence/dmic-params.md):
//   * PDM endpoint format and firmware identity: NHLT EP0, firmware/manifest.json.
//   * Stream geometry, DAI parameters: derived offline in task 8.5 from the NHLT
//     EP0 blob and sof-hda-generic-2ch.tplg, then confirmed by the real trace.
//   * IPC3 message script: the owner's Linux SOF capture on this MSI (task 8.5,
//     real trace; see the "IPC3 message script" section). The driver patches the
//     host DMA fields of STREAM_PCM_PARAMS at runtime (CaptureProfile.hpp).
#pragma once
#include <stdint.h>
#include "IpcReplay.hpp"   // IpcMsg, kPatch*, kPcmParam* word indices
namespace MsiDmic {

// --- PDM endpoint format (verified: evidence/ep0/ep0-summary.md) ------------
constexpr uint32_t channels = 2;        // EP0 format: 2 channels
constexpr uint32_t rate = 48000;        // EP0 format: 48000 Hz
constexpr uint32_t bitsPerSample = 16;  // EP0 format: 16-bit (valid 16)
constexpr uint32_t blockAlign = 4;      // EP0 format: nBlockAlign = 4 (2ch * 16-bit)
constexpr uint32_t channelMask = 0x3;   // EP0 format: dwChannelMask (FL|FR)

// --- Host-delivered stream geometry -----------------------------------------
// The PDM endpoint ADVERTISES 16-bit (bitsPerSample above, NHLT/Windows view),
// but the SOF IPC3 pipeline DELIVERS S32_LE to the host DMA ring. Derived
// offline (topology DMIC DAI FIFO_WORD_LENGTH = 32) and confirmed by the MSI
// trace: STREAM_PCM_PARAMS frame_fmt 2 (S32_LE), channels 2, rate 48000,
// sample container/valid 4/4 bytes, host_period_bytes 16384, buffer 65536 B
// (16 pages); arecord hw:sofhdadsp,6 ran S32_LE 2ch 48k, period 2048 frames,
// buffer 8192 frames.
//
// HDA stream format word (SD_FMT) for 48 kHz / 32-bit / 2ch, per the HDA spec
// stream format layout (Linux include/sound/hda_verbs.h AC_FMT_*): BASE bit 14
// = 0 (48 kHz), MULT 13:11 = 000, DIV 10:8 = 000, BITS 6:4 = 100 (32-bit,
// AC_FMT_BITS_32), CHAN 3:0 = channels - 1 = 1. So 0x0041 (== AcerDmic::hdaFormat).
constexpr uint16_t hdaFormat = 0x0041;        // 32-bit / 2ch / 48 kHz (S32_LE host)
constexpr uint32_t hostFrameFormatS32 = 1;    // host container is S32_LE (not raw 16-bit)
constexpr uint32_t frameBytes = 8;            // 2ch * 4 bytes (S32_LE)
constexpr uint32_t periodBytes = 16384;       // host DMA period (trace host_period_bytes)
constexpr uint32_t ringBytes = 65536;         // host DMA ring = 4 * periodBytes (trace buffer size)

// --- Firmware identity (verified: firmware/manifest.json) -------------------
// sof-adl.ri, SOF 2.2.0-57864, Intel-signed, loaded UNMODIFIED. Task 8.4 keys
// the firmware SHA-256 integrity check off THIS profile's pinned hash/size
// (not a global constant). Same image the board ran under Linux: the trace's
// RUN-BEGIN line and data/firmware-hashes.txt show 294e5a51... MATCH.
constexpr const char *firmwareName = "sof-adl.ri";
constexpr uint32_t firmwareBytes = 525056;      // pinned size (manifest "size")
constexpr const char *firmwareSha256 =          // pinned SHA-256 (manifest "sha256")
    "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30";
// FW_READY ABI. Confirmed on the MSI: the trace logs "Firmware info: version
// 2:2:0-57864" and "Firmware: ABI 3:22:1 Kernel ABI 3:23:1" at FW_READY (and
// "Topology: ABI 3:22:1"). SOF_ABI_VER(3, 22, 1) = 3 << 24 | 22 << 12 | 1.
// DspBoot.cpp compares sof_ipc_fw_ready.version.abi_version with this value.
constexpr uint32_t firmwareAbi = (3u << 24) | (22u << 12) | 1u;   // 0x03016001
static_assert(firmwareAbi == 0x03016001, "SOF ABI 3:22:1");

// --- NHLT EP0 match identity (verified: evidence/ep0/ep0-summary.md) --------
// The gate (EnhancedChecks.hpp msiNhltEp0Match) requires the ACPI NHLT to carry
// a PDM capture endpoint with exactly this identity. Kept here so the profile is
// the single place the MSI EP0 identity is written down for the driver.
constexpr uint32_t nhltLinkType = 2;        // PDM / NHLT_LINK_DMIC
constexpr uint16_t nhltVendorId = 0x8086;   // Intel
constexpr uint16_t nhltDeviceId = 0xAE20;   // MSI EP0 PDM device id
constexpr uint32_t nhltSubsystemId = 0x13FE1462; // EP0 ssid
constexpr uint8_t  nhltDirection = 1;       // capture
// SHA-256 of the MSI NHLT captured on Linux (/sys/firmware/acpi/tables/NHLT,
// evidence/msi-hackintosh-diagnostics-20261211-2144/04-acpi/NHLT.bin, 3918
// bytes). Reported in the registry (NhltSha256MatchesLinuxCapture), NOT a gate
// factor: a firmware update may change the table bytes.
constexpr uint32_t nhltLinuxBytes = 3918;
constexpr const char *nhltLinuxSha256 =
    "5add6f668a6ffe49647b6db3d8706133e50f52c4be98a69fdf958854fa0fbaac";

// --- Packed PCI identity (matches EnhancedChecks.hpp msiBootCandidate) -------
// configRead32(0x00) == 0x51c88086 (device 0x51C8 << 16 | vendor 0x8086);
// configRead32(0x2C) == 0x13FE1462 (subsys device 0x13FE << 16 | subsys vendor 0x1462).
constexpr uint32_t pciVendorDevice = 0x51c88086;
constexpr uint32_t pciSubsystem = 0x13FE1462;

// --- DMIC DAI parameters ----------------------------------------------------
// From the sof-hda-generic-2ch.tplg DMIC DAI vendor tokens and the NHLT EP0 PDM
// blob (tools/parse_pdm_config.py, evidence/dmic-params.md). The trace's
// DAI_CONFIG (msg2 below) carries exactly the IPC3 values: tests/host_msi_script.cpp
// checks each one against the words of msg2.
namespace Dai {
// IPC3 path (topology DMIC DAI tokens, = trace DAI_CONFIG):
constexpr uint32_t driverVersion   = 1;
constexpr uint32_t pdmClkMinHz      = 2400000;   // CLK_MIN (token 601)
constexpr uint32_t pdmClkMaxHz      = 4800000;   // CLK_MAX (token 602)
constexpr uint32_t dutyMinPercent   = 40;        // DUTY_MIN (token 603)
constexpr uint32_t dutyMaxPercent   = 60;        // DUTY_MAX (token 604)
constexpr uint32_t sampleRate       = 48000;     // SAMPLE_RATE (token 608)
constexpr uint32_t fifoWordLength   = 32;        // FIFO_WORD_LENGTH (token 609) -> S32_LE
constexpr uint32_t unmuteRampMs     = 200;       // UNMUTE_RAMP_TIME_MS (token 610)
constexpr uint32_t numPdmActiveIpc3 = 1;         // NUM_PDM_ACTIVE (token 605): 1 stereo PDM -> 2ch
                                                 //   (the HP 4ch trace in IpcReplay.hpp has 2)
// NHLT EP0 PDM hardware image (Windows/blob view), for cross-check only:
constexpr uint32_t nhltPdmControllersPopulated = 2;  // pdm_ctrl_mask popcount
constexpr uint32_t nhltOutputFormatIsS16       = 1;  // OUTCONTROL OF=0 (DAI FIFO 16-bit in NHLT path)
constexpr uint32_t micClockHz        = 2400000;  // 38.4 MHz IO clock / (clkdiv 14 + 2)
constexpr uint32_t cicDecimation     = 25;       // mcic = comb_count(24)+1
constexpr uint32_t firADecimation    = 2;        // FIR_A decimation
constexpr uint32_t totalDecimation   = 50;       // mcic * FIR_A dec -> 2.4MHz/50 = 48kHz
constexpr uint32_t firALengthTaps    = 119;      // FIR_A active length
constexpr uint32_t firBLengthTaps    = 233;      // FIR_B active length
}

// --- Board-specific PDM DAI image (authoritative, referenced not copied) ----
// The 3048-byte MSI PDM format-config blob is the board's DMIC hardware image
// (PDM control registers + FIR coefficient RAM). It is NOT hand-copied into the
// kext; it is pinned by SHA-256 of the extracted evidence file and interpreted
// by tools/parse_pdm_config.py. The IPC3 path below does not use it: with IPC3
// the firmware computes the PDM/FIR setup from DAI_CONFIG itself.
constexpr const char *pdmDaiBlobFile   = "evidence/ep0/ep0-format-config.bin";
constexpr uint32_t    pdmDaiBlobBytes  = 3048;
constexpr const char *pdmDaiBlobSha256 =
    "db1885ab2687aa0237eaecd1d7015945b067e96c4ce3901ed6d9cb432c341cd6";
constexpr const char *ep0CapsBlobSha256 =
    "c042d3504d1e7ddbec8c1936bea9e2013feb57725447ccd585f1e4e52b5b2974";
constexpr const char *topologySha256 =   // sof-hda-generic-2ch.tplg v2.2 (the file the trace loaded)
    "ef15886d14c5f5047b6f26f1ebd88f9b193de904ff3ea16eddb2bc937216c559";

// --- IPC3 message script (task 8.5, real MSI trace) ---------------------------
// Captured by tools/linux/capture-msi-sof-ipc.sh on this MSI under Debian 13
// (kernel 6.12.118+deb13-amd64, ipc_type=0 / IPC3, sof_debug=0xa00), run
// msi-sof-ipc-20261213-023214 (tarball SHA-256
// 072018dd4637620004c0d5c17f009fbd6be35a598211cc35d5432705e5939f09), converted by
// tools/ipc3_trace_to_profile.py (rc 0, no warnings, no skipped messages):
//   source data/ipc-trace.txt SHA-256
//     421c22726783c9623517d18a08ab93a8b613dce22493a14c5a75d855d8fb5165
//   session pcm6 capture (hw:sofhdadsp,6, S32_LE 2ch 48k), trace lines 472-698,
//   1 normalized cycle, 31 messages
//   normalized_sha256 (LE words of setup, start, stop, teardown; PCM_PARAMS
//   DMA address zeroed)
//     50ea7e22e2033c6ddf25bc561972e2497854476281c6b9af63599cf013355527
// Firmware: sof-adl.ri 2:2:0-57864, SHA-256 294e5a51... MATCH. Topology: the run
// served the pinned v2.2 file (ef15886d...) through a temporary
// firmware_class.path (--pinned-firmware-dir). The converter header and the
// trace's RUN-BEGIN show tplg_sha256=7896ab52... because the script hashes the
// system path, which holds the v2.2.1 alternative. The trace itself shows the
// v2.2 file was loaded: 71 widgets (0-70, last PIPELINE.30.HDA0.OUT) and 6 PCMs
// were loaded; v2.2 has 71 widgets / 6 PCMs, v2.2.1 has 76 / 7 (its extra
// deep-buffer pipeline 31: PCM31P, PGA31.0, BUF31.0/1, "HDA Analog Deep Buffer").
//
// The 31 messages are word-for-word identical to AcerDmicProfile.hpp (same
// normalized SHA-256): same SOF 2.2 image, same v2.2 sof-hda-generic-2ch
// topology, same kernel-assigned IDs. They are kept as MSI's own arrays so the
// MSI service never depends on the Acer profile.
//
// Pipeline 10 (comp 0x39, sched 0x38): DMIC0.IN DAI 0x38 -> BUF 0x37 -> EQIIR10.0
// 0x34 (highpass) -> BUF 0x36 -> Dmic0 volume 0x33 -> BUF 0x35 -> PCM6C host 0x32.
// Runtime patch (kPatchPcmParams, CaptureProfile::patchPcmParams): PCM_PARAMS
// word 8 host page-table address (zero here), 9 pages, 10 ring bytes, 18 stream
// tag | channels << 16, 20 host period bytes. No other message carries a host
// address, a stream tag or a descriptor index.
static const uint32_t msg0[] = { 0x30, 0x30100000, 0x39, 0xa, 0x38, 0x0, 0x3e8, 0x0, 0x1388, 0x0, 0x0, 0x1 };
static const uint32_t msg1[] = { 0x60, 0x30010000, 0x38, 0x2, 0xa, 0x0, 0x10, 0x24, 0x0, 0x2, 0x0, 0x0, 0x2, 0x0, 0x0, 0x0, 0x1, 0x0, 0x2, 0x0, 0xc2b00d27, 0x4150ffbc, 0x5c241aa5, 0x4be5c579 };
static const uint32_t msg2[] = { 0xd8, 0x80010000, 0x2, 0x0, 0x1000000, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x1, 0x249f00, 0x493e00, 0xbb80, 0x0, 0x200020, 0x3c0028, 0x1, 0x0, 0x0, 0xc8, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x10000, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0 };
static const uint32_t msg3[] = { 0x2c, 0x30200000, 0x37, 0xc, 0xa, 0x0, 0x0, 0x300, 0x71, 0x0, 0x0 };
static const uint32_t msg4[] = { 0xcc, 0x30010000, 0x34, 0xd, 0xa, 0x0, 0x10, 0x24, 0x0, 0x2, 0x2, 0x0, 0x2, 0x0, 0x0, 0x0, 0x58, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x58, 0x2, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x1, 0x1, 0x0, 0x0, 0x0, 0x0, 0xc078df4c, 0x7f86ae23, 0x1ff51b12, 0xc015c9db, 0x1ff51b12, 0xfffffffc, 0x4fd0, 0x5150c0e6, 0x4ec827f9, 0x5c75183, 0x2fd142b6 };
static const uint32_t msg5[] = { 0xd4, 0x50030000, 0x0, 0x34, 0x5, 0x3, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x58, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x464f53, 0x0, 0x58, 0x300e000, 0x0, 0x0, 0x0, 0x0, 0x58, 0x2, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x1, 0x1, 0x0, 0x0, 0x0, 0x0, 0xc078df4c, 0x7f86ae23, 0x1ff51b12, 0xc015c9db, 0x1ff51b12, 0xfffffffc, 0x4fd0 };
static const uint32_t msg6[] = { 0x2c, 0x30200000, 0x36, 0xc, 0xa, 0x0, 0x0, 0x300, 0x71, 0x0, 0x0 };
static const uint32_t msg7[] = { 0x64, 0x30010000, 0x33, 0x5, 0xa, 0x0, 0x10, 0x24, 0x0, 0x2, 0x2, 0x0, 0x2, 0x0, 0x0, 0x0, 0x2, 0x0, 0xa004a, 0x0, 0xfa, 0xb77e677e, 0x41885ff4, 0xa8fb14af, 0x8286bfbd };
static const uint32_t msg8[] = { 0x6c, 0x50010000, 0x0, 0x33, 0x1, 0x2, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x2, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x1, 0x1, 0x1 };
static const uint32_t msg9[] = { 0x6c, 0x50010000, 0x0, 0x33, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x2, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0xe428, 0x1, 0xe428 };
static const uint32_t msg10[] = { 0x2c, 0x30200000, 0x35, 0xc, 0xa, 0x0, 0x0, 0x300, 0x71, 0x0, 0x0 };
static const uint32_t msg11[] = { 0x5c, 0x30010000, 0x32, 0x1, 0xa, 0x0, 0x10, 0x24, 0x0, 0x0, 0x2, 0x0, 0x0, 0x0, 0x0, 0x0, 0x1, 0x0, 0x0, 0x8b9d100c, 0x418f6d78, 0xe8e0a390, 0x2b85d005 };
static const uint32_t msg12[] = { 0x10, 0x30030000, 0x35, 0x32 };
static const uint32_t msg13[] = { 0x10, 0x30030000, 0x33, 0x35 };
static const uint32_t msg14[] = { 0x10, 0x30030000, 0x36, 0x33 };
static const uint32_t msg15[] = { 0x10, 0x30030000, 0x34, 0x36 };
static const uint32_t msg16[] = { 0x10, 0x30030000, 0x37, 0x34 };
static const uint32_t msg17[] = { 0x10, 0x30030000, 0x38, 0x37 };
static const uint32_t msg18[] = { 0xc, 0x30130000, 0x39 };
static const uint32_t msg19[] = { 0x6c, 0x60010000, 0x32, 0x0, 0x0, 0x0, 0x54, 0x0, 0x0, 0x10, 0x10000, 0x0, 0x0, 0x0, 0x1, 0x2, 0x0, 0xbb80, 0x20001, 0x40004, 0x4000, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0 };
static const uint32_t msg20[] = { 0xc, 0x60040000, 0x32 };
static const uint32_t msg21[] = { 0xc, 0x60050000, 0x32 };
static const uint32_t msg22[] = { 0xc, 0x60030000, 0x32 };
static const uint32_t msg23[] = { 0xc, 0x30020000, 0x38 };
static const uint32_t msg24[] = { 0xc, 0x30210000, 0x37 };
static const uint32_t msg25[] = { 0xc, 0x30020000, 0x34 };
static const uint32_t msg26[] = { 0xc, 0x30210000, 0x36 };
static const uint32_t msg27[] = { 0xc, 0x30020000, 0x33 };
static const uint32_t msg28[] = { 0xc, 0x30210000, 0x35 };
static const uint32_t msg29[] = { 0xc, 0x30020000, 0x32 };
static const uint32_t msg30[] = { 0xc, 0x30110000, 0x39 };
static const IpcMsg setup[] = {
    { 0x30100000, 12, kPatchNone, msg0, "PIPE_NEW" },
    { 0x30010000, 24, kPatchNone, msg1, "COMP_NEW" },
    { 0x80010000, 54, kPatchNone, msg2, "DAI_CONFIG" },
    { 0x30200000, 11, kPatchNone, msg3, "BUFFER_NEW" },
    { 0x30010000, 51, kPatchNone, msg4, "COMP_NEW" },
    { 0x50030000, 53, kPatchNone, msg5, "SET_DATA" },
    { 0x30200000, 11, kPatchNone, msg6, "BUFFER_NEW" },
    { 0x30010000, 25, kPatchNone, msg7, "COMP_NEW" },
    { 0x50010000, 27, kPatchNone, msg8, "SET_VALUE" },
    { 0x50010000, 27, kPatchNone, msg9, "SET_VALUE" },
    { 0x30200000, 11, kPatchNone, msg10, "BUFFER_NEW" },
    { 0x30010000, 23, kPatchNone, msg11, "COMP_NEW" },
    { 0x30030000, 4, kPatchNone, msg12, "CONNECT" },
    { 0x30030000, 4, kPatchNone, msg13, "CONNECT" },
    { 0x30030000, 4, kPatchNone, msg14, "CONNECT" },
    { 0x30030000, 4, kPatchNone, msg15, "CONNECT" },
    { 0x30030000, 4, kPatchNone, msg16, "CONNECT" },
    { 0x30030000, 4, kPatchNone, msg17, "CONNECT" },
    { 0x30130000, 3, kPatchNone, msg18, "PIPE_COMPLETE" },
    { 0x60010000, 27, kPatchPcmParams, msg19, "PCM_PARAMS" },
};
static const IpcMsg start[] = {
    { 0x60040000, 3, kPatchNone, msg20, "START" },
};
static const IpcMsg stop[] = {
    { 0x60050000, 3, kPatchNone, msg21, "STOP" },
    { 0x60030000, 3, kPatchNone, msg22, "PCM_FREE" },
};
static const IpcMsg teardown[] = {
    { 0x30020000, 3, kPatchNone, msg23, "COMP_FREE" },
    { 0x30210000, 3, kPatchNone, msg24, "BUFFER_FREE" },
    { 0x30020000, 3, kPatchNone, msg25, "COMP_FREE" },
    { 0x30210000, 3, kPatchNone, msg26, "BUFFER_FREE" },
    { 0x30020000, 3, kPatchNone, msg27, "COMP_FREE" },
    { 0x30210000, 3, kPatchNone, msg28, "BUFFER_FREE" },
    { 0x30020000, 3, kPatchNone, msg29, "COMP_FREE" },
    { 0x30110000, 3, kPatchNone, msg30, "PIPE_FREE" },
};
// The script is present: the MSI service may power and program the DSP.
// Lifecycle::msiStartAllowed / Capture.cpp kMsiScript key off this flag.
constexpr bool ipc3ScriptAvailable = true;

// --- What the script sets (for the HAL DSP-gain mapping, a later step) -------
namespace Script {
constexpr uint32_t pipelineCompId = 0x39;   // PIPELINE.10.DMIC0.IN (PIPE_NEW / PIPE_COMPLETE / PIPE_FREE)
constexpr uint32_t pipelineId     = 10;
constexpr uint32_t daiCompId      = 0x38;   // DMIC0.IN (type DAI)
constexpr uint32_t eqIirCompId    = 0x34;   // EQIIR10.0 (type EQ_IIR), "eqiir_coef_10" highpass
constexpr uint32_t volumeCompId   = 0x33;   // Dmic0 (type VOLUME), "Dmic0 Capture Volume/Switch"
constexpr uint32_t hostCompId     = 0x32;   // PCM6C (type HOST), PCM_PARAMS / trigger target
// msg8 SET_VALUE: CHAN_SET, SWITCH, index 1, channels 0 and 1 = 1 (unmuted).
// msg9 SET_VALUE: CHAN_SET, VOLUME, index 0, channels 0 and 1 = 0xE428.
// 0xE428 / 0x10000 = 0.8912 linear = -1.0 dB: the kcontrol "Dmic0 Capture
// Volume" default 49 on 0..70, -50 dB at 0 (mute), 1 dB per step (amixer in the
// capture: values=49,49, dBscale-min=-50.00dB, step=1.00dB, mute=1).
constexpr uint32_t switchOn        = 1;
constexpr uint32_t volumeQ16       = 0xE428;
constexpr int32_t  volumeDb        = -1;
constexpr uint32_t volumeSteps     = 70;    // kcontrol max
constexpr int32_t  volumeMinDb     = -50;
constexpr uint32_t volumeDefault   = 49;
}

}
