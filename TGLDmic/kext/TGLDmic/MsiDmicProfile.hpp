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
// WHAT IS KNOWN vs WHAT IS DEFERRED (task 8.5, see evidence/dmic-params.md)
// ------------------------------------------------------------------------
// FINALIZED offline (derived with evidence, HIGH confidence):
//   - PDM endpoint format + firmware identity (from NHLT EP0 / manifest).
//   - Host stream geometry: frameBytes / ringBytes / periodBytes, host frame
//     format (S32_LE) and hdaFormat — derived from the sof-hda-generic-2ch.tplg
//     DMIC DAI token FIFO_WORD_LENGTH=32, the DMIC capture PCM caps, and the
//     identical-stack Acer/HP IPC3 reference (same SOF 2.2 firmware + topology
//     family). This resolves the task-8.3 open question: the MSI DSP host
//     pipeline WIDENS TO S32_LE (frameBytes 8), it does not deliver raw 16-bit.
//   - DMIC DAI parameter VALUES (mic clock, decimation, duty, num_pdm, FIR
//     geometry) extracted by tools/parse_pdm_config.py from the NHLT EP0 blob
//     and the topology DMIC DAI tokens.
//
// DEFERRED to the live MSI SOF IPC3 trace (task 13.3) — NOT fabricated here:
//   - The concrete IPC3 message script (DAI_CONFIG / COMP_NEW / BUFFER_NEW /
//     SET_DATA / SET_VALUE / CONNECT / PIPE_COMPLETE / PCM_PARAMS / trigger /
//     teardown). Each message carries kernel-assigned component/pipeline IDs,
//     UUIDs, the num_pdm_active=1 DAI_CONFIG image, and the EQ-IIR/gain wire
//     blobs that differ from the Acer 4ch/num_pdm=2 trace and are not
//     recoverable byte-correct from the .tplg offline. No IPC blob is
//     fabricated or copied from the Acer trace (its DAI config/UUID/coefficient
//     words are board-specific and would misprogram the MSI DSP).
// Until the trace lands, the MSI profile matches identity + records parameters
// only and performs NO DSP/HDA/firmware write (observer; enforced in TGLDmic.cpp).
#pragma once
#include <stdint.h>
// Task 13.3: add `#include "IpcReplay.hpp"` here when the captured MSI IpcMsg
// setup/start/stop/teardown arrays are introduced (mirrors AcerDmicProfile.hpp,
// which includes it for the IpcMsg type). Omitted for now so this
// identity+parameters profile pulls no unused IPC message tables into
// translation units that include it (e.g. TGLDmic.cpp's gate code).
namespace MsiDmic {

// --- PDM endpoint format (verified: evidence/ep0/ep0-summary.md) ------------
constexpr uint32_t channels = 2;        // EP0 format: 2 channels
constexpr uint32_t rate = 48000;        // EP0 format: 48000 Hz
constexpr uint32_t bitsPerSample = 16;  // EP0 format: 16-bit (valid 16)
constexpr uint32_t blockAlign = 4;      // EP0 format: nBlockAlign = 4 (2ch * 16-bit)
constexpr uint32_t channelMask = 0x3;   // EP0 format: dwChannelMask (FL|FR)

// --- Host-delivered stream geometry (DERIVED, task 8.5) ---------------------
// The PDM endpoint ADVERTISES 16-bit (bitsPerSample above, NHLT/Windows view),
// but the SOF IPC3 pipeline the board actually ran DELIVERS S32_LE to the host
// DMA ring. Evidence (evidence/dmic-params.md):
//   * sof-hda-generic-2ch.tplg DMIC DAI token FIFO_WORD_LENGTH = 32;
//   * the DMIC capture PCM permits S16/S24/S32_LE and the EQ/gain pipeline runs
//     in 32-bit;
//   * the identical-stack Acer/HP IPC3 reference delivered S32_LE
//     (STREAM_PCM_PARAMS.frame_fmt=2, dmic_params.fifo_bits=32).
// So the host container is S32_LE: 2ch * 4 bytes = 8 bytes/frame.
//
// HDA stream format word (SD_FMT) for 48 kHz / 32-bit / 2ch:
//   base=0 (48 kHz), mult=000, div=000, bits=100 (32-bit), chan=0001 (2ch-1).
//   (0b100 << 4) | (channels - 1) == 0x0041 (== AcerDmic::hdaFormat, same
//   geometry). Live trace (task 13.3) confirms the exact frame_fmt word.
constexpr uint16_t hdaFormat = 0x0041;        // 32-bit / 2ch / 48 kHz (S32_LE host)
constexpr uint32_t hostFrameFormatS32 = 1;    // host container is S32_LE (not raw 16-bit)
constexpr uint32_t frameBytes = 8;            // 2ch * 4 bytes (S32_LE)
constexpr uint32_t periodBytes = 16384;       // host DMA period; matches topology host
                                              //   buffer max (16384 B) and the reference
constexpr uint32_t ringBytes = 65536;         // host DMA ring = 4 * periodBytes (reference)

// --- Firmware identity (verified: firmware/manifest.json) -------------------
// sof-adl.ri, SOF 2.2.0-57864, Intel-signed, loaded UNMODIFIED. Task 8.4 keys
// the firmware SHA-256 integrity check off THIS profile's pinned hash/size
// (not a global constant). Same image family the board ran under Linux.
constexpr const char *firmwareName = "sof-adl.ri";
constexpr uint32_t firmwareBytes = 525056;      // pinned size (manifest "size")
constexpr const char *firmwareSha256 =          // pinned SHA-256 (manifest "sha256")
    "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30";
// FW_READY ABI advertised by the SOF 2.2 ADL image (same family as the Acer
// reference AcerDmic::firmwareAbi). TODO-8.5/8.4: confirm the MSI image reports
// this exact ABI at FW_READY before relying on it.
constexpr uint32_t firmwareAbi = 0x03016001;

// --- NHLT EP0 match identity (verified: evidence/ep0/ep0-summary.md) --------
// The gate (EnhancedChecks.hpp msiNhltEp0Match) requires the ACPI NHLT to carry
// a PDM capture endpoint with exactly this identity. Kept here so the profile is
// the single place the MSI EP0 identity is written down for the driver.
constexpr uint32_t nhltLinkType = 2;        // PDM / NHLT_LINK_DMIC
constexpr uint16_t nhltVendorId = 0x8086;   // Intel
constexpr uint16_t nhltDeviceId = 0xAE20;   // MSI EP0 PDM device id
constexpr uint32_t nhltSubsystemId = 0x13FE1462; // EP0 ssid
constexpr uint8_t  nhltDirection = 1;       // capture

// --- Packed PCI identity (matches EnhancedChecks.hpp msiBootCandidate) -------
// configRead32(0x00) == 0x51c88086 (device 0x51C8 << 16 | vendor 0x8086);
// configRead32(0x2C) == 0x13FE1462 (subsys device 0x13FE << 16 | subsys vendor 0x1462).
constexpr uint32_t pciVendorDevice = 0x51c88086;
constexpr uint32_t pciSubsystem = 0x13FE1462;

// --- DMIC DAI parameters (DERIVED, task 8.5) --------------------------------
// From the sof-hda-generic-2ch.tplg DMIC DAI vendor tokens (the IPC3 computed
// path the board ran) and the NHLT EP0 PDM blob. Decoder + provenance:
// tools/parse_pdm_config.py, evidence/dmic-params.md. The driver does NOT send
// these yet (the full IPC3 message image is deferred below); they are recorded
// so the single source of MSI DMIC truth lives beside the profile and so the
// live-trace DAI_CONFIG (task 13.3) can be cross-checked against them.
namespace Dai {
// IPC3 path (topology DMIC DAI tokens):
constexpr uint32_t driverVersion   = 1;
constexpr uint32_t pdmClkMinHz      = 2400000;   // CLK_MIN (token 601)
constexpr uint32_t pdmClkMaxHz      = 4800000;   // CLK_MAX (token 602)
constexpr uint32_t dutyMinPercent   = 40;        // DUTY_MIN (token 603)
constexpr uint32_t dutyMaxPercent   = 60;        // DUTY_MAX (token 604)
constexpr uint32_t sampleRate       = 48000;     // SAMPLE_RATE (token 608)
constexpr uint32_t fifoWordLength   = 32;        // FIFO_WORD_LENGTH (token 609) -> S32_LE
constexpr uint32_t unmuteRampMs     = 200;       // UNMUTE_RAMP_TIME_MS (token 610)
constexpr uint32_t numPdmActiveIpc3 = 1;         // NUM_PDM_ACTIVE (token 605): 1 stereo PDM -> 2ch
                                                 //   (differs from Acer 4ch num_pdm=2)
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
// by tools/parse_pdm_config.py. If the driver ever needs to emit the NHLT-blob
// DMIC path, it must load this exact image (verified against this hash) rather
// than embed literal bytes.
constexpr const char *pdmDaiBlobFile   = "evidence/ep0/ep0-format-config.bin";
constexpr uint32_t    pdmDaiBlobBytes  = 3048;
constexpr const char *pdmDaiBlobSha256 =
    "db1885ab2687aa0237eaecd1d7015945b067e96c4ce3901ed6d9cb432c341cd6";
constexpr const char *ep0CapsBlobSha256 =
    "c042d3504d1e7ddbec8c1936bea9e2013feb57725447ccd585f1e4e52b5b2974";
constexpr const char *topologySha256 =   // sof-hda-generic-2ch.tplg (DMIC DAI source)
    "ef15886d14c5f5047b6f26f1ebd88f9b193de904ff3ea16eddb2bc937216c559";

// --- IPC3 message script: DEFERRED to the live MSI trace (task 13.3) --------
// Compile-safe placeholder. The setup/start/stop/teardown IpcMsg arrays are
// intentionally ABSENT, not empty-but-callable: an empty script would be a
// no-op and an Acer-copied script would misprogram the MSI DSP (MSI IPC3 uses
// num_pdm_active=1, 2 channels, and kernel-assigned component/pipeline IDs and
// EQ/gain/DAI_CONFIG wire blobs that differ from the Acer 4ch/num_pdm=2 trace).
// Capture.cpp must not reference any MsiDmic IPC array until task 13.3 provides
// a captured, normalized MSI script (the MSI equivalent of the AcerDmic arrays,
// produced by forks/TGLDmic/linux/extract-ipc.py). The flag below lets the
// driver assert "MSI capture not yet wired" at compile and run time.
constexpr bool ipc3ScriptAvailable = false;   // becomes true when task 13.3 lands the arrays
// What the live trace MUST provide (see evidence/dmic-params.md section 5):
//   setup[]:    TPLG_PIPE_NEW, TPLG_COMP_NEW(DMIC0.IN / EQIIR / gain / host),
//               DAI_CONFIG (num_pdm_active=1, fifo_bits=32, clk 2.4-4.8MHz,
//               duty 40-60, unmute 200ms), TPLG_BUFFER_NEW x N,
//               COMP_SET_DATA (EQ-IIR highpass coeffs), COMP_SET_VALUE (gain),
//               TPLG_COMP_CONNECT x N, TPLG_PIPE_COMPLETE, STREAM_PCM_PARAMS
//               (expect frame_fmt=S32_LE, channels=2, ring=ringBytes,
//                host_period=periodBytes).
//   start[]:    STREAM_TRIG_START.
//   stop[]:     STREAM_TRIG_STOP, STREAM_PCM_FREE.
//   teardown[]: TPLG_COMP_FREE / TPLG_BUFFER_FREE x N, TPLG_PIPE_FREE.

}
