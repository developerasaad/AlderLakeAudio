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
// WHAT IS KNOWN vs WHAT IS DEFERRED
// ---------------------------------
// The fields below that describe the PDM endpoint format and the firmware
// identity are verified from the MSI NHLT and firmware manifest. The DMIC DAI
// configuration, the IPC3 pipeline message script (DAI_CONFIG / COMP_NEW /
// PCM_PARAMS / trigger / teardown), and the host-side stream geometry
// (frameBytes / ringBytes / periodBytes) are NOT yet derived. They must be
// built from the MSI NHLT EP0 + sof-hda-generic-2ch.tplg (and compared against
// the Acer reference) in task 8.5 — see evidence/dmic-params.md. They are left
// as explicit TODO-8.5 gaps here; no IPC blob is fabricated or copied from the
// Acer trace (the Acer DAI config/UUID words are board-specific and would be
// wrong for MSI).
#pragma once
#include <stdint.h>
// TODO-8.5: add `#include "IpcReplay.hpp"` here when the IpcMsg setup/start/
// stop/teardown arrays are introduced (mirrors AcerDmicProfile.hpp, which
// includes it for the IpcMsg type). Omitted for now so this identity-only
// profile pulls no unused IPC message tables into translation units that
// include it (e.g. TGLDmic.cpp's gate code).
namespace MsiDmic {

// --- PDM endpoint format (verified: evidence/ep0/ep0-summary.md) ------------
constexpr uint32_t channels = 2;        // EP0 format: 2 channels
constexpr uint32_t rate = 48000;        // EP0 format: 48000 Hz
constexpr uint32_t bitsPerSample = 16;  // EP0 format: 16-bit (valid 16)
constexpr uint32_t blockAlign = 4;      // EP0 format: nBlockAlign = 4 (2ch * 16-bit)
constexpr uint32_t channelMask = 0x3;   // EP0 format: dwChannelMask (FL|FR)

// HDA stream format word (SD_FMT) for 48 kHz / 16-bit / 2ch:
//   base=0 (48 kHz), mult=000, div=000, bits=001 (16-bit), chan=0001 (2ch-1).
//   (1u << 4) | (channels - 1) == 0x0011. Contrast AcerDmic::hdaFormat 0x0041,
//   which is 32-bit (bits=100) / 2ch — the Acer DSP pipeline widens to S32_LE.
// TODO-8.5: confirm whether the MSI DSP host pipeline delivers 16-bit (matching
//   the PDM NHLT format, hdaFormat 0x0011, frameBytes 4) or widens to S32_LE
//   like the Acer reference (hdaFormat 0x0041, frameBytes 8). This choice drives
//   frameBytes/ringBytes/periodBytes below and the HAL's reported format.
constexpr uint16_t hdaFormat = 0x0011;  // per 16-bit / 2ch / 48 kHz (see TODO-8.5)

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

// --- DMIC DAI / IPC3 pipeline / host stream geometry: DEFERRED to task 8.5 ---
// TODO-8.5: derive and add the MSI IPC3 message script and stream geometry from
//   the MSI NHLT EP0 (evidence/ep0/ep0-format-config.bin, ep0-endpoint-caps.bin)
//   + firmware/sof-hda-generic-2ch.tplg, compared against the Acer reference in
//   AcerDmicProfile.hpp. The fields to populate, mirroring AcerDmic, are:
//     constexpr uint32_t frameBytes, ringBytes, periodBytes;
//     static const uint32_t msgN[] = { ... };        // MSI DAI_CONFIG / COMP / PCM_PARAMS words
//     static const IpcMsg setup[]    = { ... };       // TPLG_PIPE_NEW ... STREAM_PCM_PARAMS
//     static const IpcMsg start[]    = { ... };       // STREAM_TRIG_START
//     static const IpcMsg stop[]     = { ... };       // STREAM_TRIG_STOP / STREAM_PCM_FREE
//     static const IpcMsg teardown[] = { ... };       // COMP_FREE / BUFFER_FREE / PIPE_FREE
//   These are intentionally absent: an empty or Acer-copied script would
//   misprogram the MSI DSP. Until task 8.5 lands them, the MSI profile matches
//   identity only and performs NO DSP/HDA/firmware writes (observer; the gate
//   wiring in TGLDmic.cpp enforces this).

}
