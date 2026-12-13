// Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
// TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
// Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
// See LICENSE and NOTICE at the repository root.
#pragma once
#include <stdint.h>

// Pure bounds checks, usable by the kext and host tests.
namespace Enhanced {
// OEM candidate, not a blanket allowlist for every Alder Lake notebook.
constexpr bool adlBootCandidate(uint32_t pci, uint32_t subsystem, uint32_t fwBytes, bool optedIn) {
    return optedIn && pci == 0x51c88086u && subsystem == 0x16161025u && fwBytes == 525056u;
}

// Sibling of adlBootCandidate; an MSI-only candidate, never a blanket allowlist
// for every Alder Lake notebook. The CANONICAL reference predicate for the MSI
// identity is tools/msi_gate.py (is_msi / is_msi_full); this C++ MUST agree
// with it. The magic numbers below are the little-endian PCI-config-register
// packings of that file's constants:
//   pci       == 0x51c88086  <= (MSI_PCI_DEVICE 0x51C8 << 16) | MSI_PCI_VENDOR 0x8086
//   subsystem == 0x13FE1462  <= (MSI_SUBSYS_DEVICE 0x13FE << 16) | MSI_SUBSYS_VENDOR 0x1462
// PCI reg 0x00 packs vendor in [15:0] and device in [31:16]; reg 0x2C packs
// subsystem vendor in [15:0] and subsystem device in [31:16]. configRead32 is
// little-endian, so this is the identical packing adlBootCandidate uses for the
// Acer words 0x51c88086 / 0x16161025 (Acer subsystem 1025:1616 -> 0x16161025;
// MSI subsystem 1462:13FE -> 0x13FE1462). fwBytes pins the SOF ADL image
// (sof-adl.ri, 525056 B; firmware/manifest.json). optedIn is the explicit
// boot-arg opt-in, exactly as the Acer gate requires.
constexpr bool msiBootCandidate(uint32_t pci, uint32_t subsystem, uint32_t fwBytes, bool optedIn) {
    return optedIn && pci == 0x51c88086u && subsystem == 0x13FE1462u && fwBytes == 525056u;
}

// contain a PDM capture endpoint matching the MSI EP0 identity). Field values
// are the verified EP0 identity from evidence/ep0/ep0-summary.md. link type 2
// is NHLT_LINK_DMIC (see tools/nhlt.py LinkType.PDM); direction 1 is capture.
constexpr bool msiNhltEp0Match(uint32_t linkType, uint16_t vendorId, uint16_t deviceId,
                               uint8_t direction, uint32_t channels, uint32_t rate) {
    return linkType == 2u &&        // PDM / NHLT_LINK_DMIC
           vendorId == 0x8086u &&   // Intel
           deviceId == 0xAE20u &&   // MSI EP0 PDM device id
           direction == 1u &&       // capture
           channels == 2u && rate == 48000u;
}

// Full MSI profile gate — the DMIC-side analogue of tools/msi_gate.py
// is_msi_full: the core PCI/subsystem/firmware identity (msiBootCandidate,
// mirroring is_msi over the packed register words) AND the exact extra identity
// factor. For the DMIC driver that extra factor is the NHLT PDM endpoint (the
// equivalent of is_msi_full's codec + codec-subsystem + layout factors, which
// belong to the AppleALC side). True iff every factor matches exactly.
constexpr bool msiProfileCandidate(uint32_t pci, uint32_t subsystem, uint32_t fwBytes, bool optedIn,
                                   uint32_t nhltLinkType, uint16_t nhltVendor, uint16_t nhltDevice,
                                   uint8_t nhltDirection, uint32_t nhltChannels, uint32_t nhltRate) {
    return msiBootCandidate(pci, subsystem, fwBytes, optedIn) &&
           msiNhltEp0Match(nhltLinkType, nhltVendor, nhltDevice, nhltDirection, nhltChannels, nhltRate);
}

// The two gates key on mutually exclusive subsystem words (0x16161025 vs
// 0x13FE1462), so a single configRead32(0x2C) can satisfy at most one of them.
// This predicate is therefore identically true; a host test static_asserts it
// to lock the invariant in place for every possible input.
constexpr bool atMostOneProfile(uint32_t pci, uint32_t subsystem, uint32_t fwBytes,
                                bool acerOptedIn, bool msiOptedIn) {
    return !(adlBootCandidate(pci, subsystem, fwBytes, acerOptedIn) &&
             msiBootCandidate(pci, subsystem, fwBytes, msiOptedIn));
}
constexpr bool idleStream(uint32_t ctl, uint32_t ppctl, uint32_t observed, uint32_t index) {
    return index < 30 && ctl != UINT32_MAX && ppctl != UINT32_MAX &&
           !(ctl & (0xFu << 20 | 3u)) && !(ppctl & (1u << index)) &&
           !(observed & (1u << index));
}
constexpr bool range32(uint64_t address, uint64_t bytes) {
    return address != 0 && address < 0x100000000ULL &&
           bytes != 0 && bytes <= 0x100000000ULL - address;
}
constexpr bool validPageRange(uint64_t address, uint64_t bytes) {
    return range32(address, bytes) && !(address & 4095u) && !(bytes & 4095u);
}
constexpr bool ipcRequest(uint32_t words, uint32_t declaredBytes) {
    return words >= 2 && words <= 64 && declaredBytes == words * 4;
}
constexpr bool ipcReply(uint32_t bytes, uint64_t capacity) {
    return bytes >= 12 && !(bytes & 3u) && bytes <= capacity;
}
constexpr bool validStream(uint32_t index, uint32_t count, uint32_t tag) {
    return index < count && index < 30 && tag >= 1 && tag <= 15;
}
}
