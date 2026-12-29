// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation

// Exact PCI and codec identity of the supported MSI Modern 14 C12MO, required
// before AudioService sends any HDA verb.

let supportedPciVendor: UInt32 = 0x8086              // Intel
let supportedPciDevice: UInt32 = 0x51C8              // Alder Lake PCH-P HD Audio
let supportedSubsystemVendor: UInt32 = 0x1462        // Micro-Star International (MSI)
let supportedSubsystemDevice: UInt32 = 0x13FE        // MSI Modern 14 C12MO subsystem

// MARK: - Extended identity (codec + selected layout)

let supportedCodecVendorDevice: UInt32 = 0x10EC0256  // Realtek ALC256
let supportedCodecSubsystem: UInt32 = 0x146213FE     // ALC256 codec subsystem id
let supportedLayoutId: UInt32 = 88                  // AppleALC ALC256 layout 88

/// The unspoofed PCI identity of the HDA controller. All fields are integers
/// read from hardware.
struct PciIdentity: Equatable {
    let vendor: UInt32
    let device: UInt32
    let subsysVendor: UInt32
    let subsysDevice: UInt32

    init(vendor: UInt32, device: UInt32, subsysVendor: UInt32, subsysDevice: UInt32) {
        self.vendor = vendor
        self.device = device
        self.subsysVendor = subsysVendor
        self.subsysDevice = subsysDevice
    }
}

/// The exact supported PCI identity. The gate is defined as equality against this value.
let supportedPciIdentity = PciIdentity(vendor: supportedPciVendor,
                                              device: supportedPciDevice,
                                              subsysVendor: supportedSubsystemVendor,
                                              subsysDevice: supportedSubsystemDevice)

/// Returns true only when the complete supported PCI identity matches.
func matchesSupportedPci(_ identity: PciIdentity) -> Bool {
    return identity == supportedPciIdentity
}

/// Full supported-hardware predicate: exact PCI identity, Realtek ALC256
/// codec identity and subsystem, and layout 88.
func matchesSupportedHardware(_ pci: PciIdentity,
                                     codecVendorDevice: UInt32,
                                     codecSubsystem: UInt32,
                                     layoutId: UInt32) -> Bool {
    return matchesSupportedPci(pci)
        && codecVendorDevice == supportedCodecVendorDevice
        && codecSubsystem == supportedCodecSubsystem
        && layoutId == supportedLayoutId
}
