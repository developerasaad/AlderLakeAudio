// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation

// Exact PCI and codec identity required before AudioService sends any HDA verb.
// The public MSI-prefixed constants are retained for source compatibility.

public let MSI_PCI_VENDOR: UInt32 = 0x8086         // Intel
public let MSI_PCI_DEVICE: UInt32 = 0x51C8         // Alder Lake PCH-P HD Audio
public let MSI_SUBSYS_VENDOR: UInt32 = 0x1462      // Micro-Star International (MSI)
public let MSI_SUBSYS_DEVICE: UInt32 = 0x13FE      // MSI Modern 14 C12MO subsystem

// MARK: - Extended identity (codec + selected layout)

public let MSI_CODEC_VENDOR_DEVICE: UInt32 = 0x10EC0256 // Realtek ALC256
public let MSI_CODEC_SUBSYSTEM: UInt32 = 0x146213FE     // ALC256 codec subsystem id
public let MSI_LAYOUT_ID: UInt32 = 200                  // MSI_Layout AppleALC layout ID

/// The unspoofed PCI identity of the HDA controller. All fields are integers
/// read from hardware. Mirrors `msi_gate.PciIdentity`.
public struct PciIdentity: Equatable {
    public let vendor: UInt32
    public let device: UInt32
    public let subsysVendor: UInt32
    public let subsysDevice: UInt32

    public init(vendor: UInt32, device: UInt32, subsysVendor: UInt32, subsysDevice: UInt32) {
        self.vendor = vendor
        self.device = device
        self.subsysVendor = subsysVendor
        self.subsysDevice = subsysDevice
    }
}

/// The exact MSI identity. The gate is defined as equality against this value.
public let MSI_IDENTITY = PciIdentity(vendor: MSI_PCI_VENDOR,
                                      device: MSI_PCI_DEVICE,
                                      subsysVendor: MSI_SUBSYS_VENDOR,
                                      subsysDevice: MSI_SUBSYS_DEVICE)

/// Returns true only when the complete supported PCI identity matches.
public func isMSI(_ identity: PciIdentity) -> Bool {
    return identity == MSI_IDENTITY
}

/// Full supported-hardware predicate: exact PCI identity, Realtek ALC256
/// codec identity and subsystem, and layout 200.
public func isMSIFull(_ pci: PciIdentity,
                      codecVendorDevice: UInt32,
                      codecSubsystem: UInt32,
                      layoutId: UInt32) -> Bool {
    return isMSI(pci)
        && codecVendorDevice == MSI_CODEC_VENDOR_DEVICE
        && codecSubsystem == MSI_CODEC_SUBSYSTEM
        && layoutId == MSI_LAYOUT_ID
}
