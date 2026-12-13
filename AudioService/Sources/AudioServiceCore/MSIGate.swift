//
//  MSIGate.swift
//  JackAgentCore
//
//  MSI hardware activation gate — a Swift port of `tools/msi_gate.py` (the
//  authoritative reference for the MSI activation predicate; task 5.4/5.5,
//  design "Hard hardware gates"). The jack agent refuses to send ANY codec
//  verb (it sends only allowlisted GET verbs, GetVerbAllowlist.swift) unless
//  `isMSIFull` matches the exact MSI identity read from hardware
//  (Requirements 4.10, 7.1).
//
//  Pure and total: no I/O. The hardware identity read lives in the JackAgent
//  executable (Identity.swift); this file only decides.
//
//  Validates: Requirements 4.10, 7.1 (shared gate, mirrors msi_gate.py).
//

import Foundation

// MARK: - Core PCI 4-tuple (the Property 4 gate). Values verified from the
// live machine (requirements.md) and identical to msi_gate.py's constants.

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

/// Property 4 gate: true iff all four PCI fields equal the MSI 4-tuple.
/// Any single-field change makes it false. Mirrors `msi_gate.is_msi`.
public func isMSI(_ identity: PciIdentity) -> Bool {
    return identity == MSI_IDENTITY
}

/// Full MSI predicate: `isMSI(pci)` AND the Realtek ALC256 codec id, the codec
/// subsystem, and the selected AppleALC layout id all match exactly. Mirrors
/// `msi_gate.is_msi_full` and Requirement 4.10's full predicate.
public func isMSIFull(_ pci: PciIdentity,
                      codecVendorDevice: UInt32,
                      codecSubsystem: UInt32,
                      layoutId: UInt32) -> Bool {
    return isMSI(pci)
        && codecVendorDevice == MSI_CODEC_VENDOR_DEVICE
        && codecSubsystem == MSI_CODEC_SUBSYSTEM
        && layoutId == MSI_LAYOUT_ID
}
