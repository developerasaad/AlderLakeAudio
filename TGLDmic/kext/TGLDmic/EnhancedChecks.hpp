// Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
// TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
// Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
// See LICENSE and NOTICE at the repository root.
#pragma once
#include <stdint.h>

// Pure bounds checks, usable by the kext and host tests.
namespace Enhanced {
// The MSI Modern 14 C12MO identity, never a blanket allowlist for every Alder
// Lake notebook. The values are the little-endian PCI configuration words:
//   pci       == 0x51c88086  <= register 0x00: device 0x51C8 << 16 | vendor 0x8086
//   subsystem == 0x13FE1462  <= register 0x2C: subsystem 0x13FE << 16 | subsystem vendor 0x1462
// fwBytes pins the SOF ADL image (sof-adl.ri, 525056 bytes). optedIn is the
// explicit boot-arg opt-in.
constexpr bool matchesControllerIdentity(uint32_t pci, uint32_t subsystem, uint32_t fwBytes, bool optedIn) {
    return optedIn && pci == 0x51c88086u && subsystem == 0x13FE1462u && fwBytes == 525056u;
}
// The NHLT must contain a PDM capture endpoint with the EP0 identity of the
// MSI Modern 14 C12MO DMIC. Link type 2 is NHLT_LINK_DMIC; direction 1 is
// capture.
constexpr bool matchesDmicEndpoint(uint32_t linkType, uint16_t vendorId, uint16_t deviceId,
                               uint8_t direction, uint32_t channels, uint32_t rate) {
    return linkType == 2u &&        // PDM / NHLT_LINK_DMIC
           vendorId == 0x8086u &&   // Intel
           deviceId == 0xAE20u &&   // EP0 PDM device id of the MS-14J1 NHLT
           direction == 1u &&       // capture
           channels == 2u && rate == 48000u;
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
