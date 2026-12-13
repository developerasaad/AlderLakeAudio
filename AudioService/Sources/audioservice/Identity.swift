//
//  Identity.swift
//  MSIJackAgent
//
//  Reads the unspoofed hardware identity from the IORegistry so the MSI gate
//  (JackAgentCore.isMSIFull) can refuse to run on any other machine
//  (Requirements 4.10, 7.1). Walks up from AppleALC's verb-client provider:
//
//     ALCUserClientProvider -> IOHDACodecDevice -> AppleHDAController -> HDEF(PCI)
//
//  reading the codec vendor/device, the PCI controller + subsystem 4-tuple, and
//  the selected AppleALC layout id. The IORegistry-walk approach is derived from
//  MicFix's getAudioID (upstream/MicFix); attribution preserved in ../../NOTICE.
//

import Foundation
import IOKit
import AudioServiceCore

struct HardwareIdentity {
    let pci: PciIdentity
    let codecVendorDevice: UInt32
    let codecSubsystem: UInt32
    let layoutId: UInt32

    var description: String {
        String(format: "PCI %04x:%04x subsys %04x:%04x codec %08x codecSubsys %08x layout %u",
               pci.vendor, pci.device, pci.subsysVendor, pci.subsysDevice,
               codecVendorDevice, codecSubsystem, layoutId)
    }
}

enum Identity {

    /// Read a numeric IORegistry property that may be stored as a CFNumber or
    /// as little-endian CFData (OpenCore DeviceProperties inject CFData).
    private static func readUInt32(_ entry: io_registry_entry_t, _ key: String) -> UInt32? {
        guard let cf = IORegistryEntrySearchCFProperty(
            entry, kIOServicePlane, key as CFString, kCFAllocatorDefault,
            IOOptionBits(kIORegistryIterateRecursively | kIORegistryIterateParents)
        ) else { return nil }

        let value = cf as AnyObject
        if let num = value as? NSNumber {
            return num.uint32Value
        }
        if let data = value as? Data {
            var result: UInt32 = 0
            for (i, byte) in data.prefix(4).enumerated() {
                result |= UInt32(byte) << (8 * i)   // little-endian
            }
            return result
        }
        return nil
    }

    private static func parent(_ entry: io_registry_entry_t) -> io_registry_entry_t {
        var p: io_registry_entry_t = 0
        IORegistryEntryGetParentEntry(entry, kIOServicePlane, &p)
        return p
    }

    /// Read the full hardware identity starting from the verb-client provider
    /// service. Returns nil if the IORegistry walk cannot find the needed nodes.
    static func read(fromProvider provider: io_service_t) -> HardwareIdentity? {
        guard provider != 0 else { return nil }

        let codecDevice = parent(provider)          // IOHDACodecDevice
        guard codecDevice != 0 else { return nil }
        let controller = parent(codecDevice)         // AppleHDAController
        let pciDevice = controller != 0 ? parent(controller) : 0  // HDEF (PCI)

        defer {
            if codecDevice != 0 { IOObjectRelease(codecDevice) }
            if controller != 0 { IOObjectRelease(controller) }
            if pciDevice != 0 { IOObjectRelease(pciDevice) }
        }

        // Codec vendor+device, e.g. 0x10EC0256 for ALC256.
        let codecVD = readUInt32(codecDevice, "IOHDACodecVendorID") ?? 0

        // PCI controller + subsystem 4-tuple from the HDEF PCI node.
        let pciRoot = pciDevice != 0 ? pciDevice : provider
        let vendor = readUInt32(pciRoot, "vendor-id") ?? 0
        let device = readUInt32(pciRoot, "device-id") ?? 0
        let subVendor = readUInt32(pciRoot, "subsystem-vendor-id") ?? 0
        let subDevice = readUInt32(pciRoot, "subsystem-id") ?? 0

        // Codec subsystem id: prefer an explicit codec property; otherwise
        // compose from the PCI subsystem (they coincide on this board:
        // 0x1462 << 16 | 0x13FE == 0x146213FE).
        let codecSubsys = readUInt32(codecDevice, "IOHDACodecSubsystemID")
            ?? ((subVendor << 16) | subDevice)

        // Selected AppleALC layout id (alc-layout-id injected by OpenCore).
        let layout = readUInt32(pciRoot, "alc-layout-id")
            ?? readUInt32(codecDevice, "alc-layout-id")
            ?? 0

        let pci = PciIdentity(vendor: vendor & 0xFFFF, device: device & 0xFFFF,
                              subsysVendor: subVendor & 0xFFFF,
                              subsysDevice: subDevice & 0xFFFF)
        return HardwareIdentity(pci: pci, codecVendorDevice: codecVD,
                                codecSubsystem: codecSubsys, layoutId: layout)
    }
}
