// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// The IORegistry walk in read(fromProvider:) was reimplemented in 0.1.3 from
// AppleALC's provider topology. See NOTICE.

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

    /// Parent of `entry` in the IOService plane (caller releases), or 0.
    private static func parent(of entry: io_registry_entry_t) -> io_registry_entry_t {
        var p: io_registry_entry_t = 0
        guard IORegistryEntryGetParentEntry(entry, kIOServicePlane, &p) == KERN_SUCCESS else { return 0 }
        return p
    }

    /// Read the hardware identity starting from the held ALCUserClientProvider
    /// (child of IOHDACodecDevice -> AppleHDAController -> HDEF IOPCIDevice).
    /// Validation is left to the caller.
    static func read(fromProvider provider: io_service_t) -> HardwareIdentity? {
        guard provider != 0 else { return nil }

        let codec = parent(of: provider)
        guard codec != 0 else { return nil }
        defer { IOObjectRelease(codec) }

        let controller = parent(of: codec)
        defer { if controller != 0 { IOObjectRelease(controller) } }

        let pciNode = controller != 0 ? parent(of: controller) : 0
        defer { if pciNode != 0 { IOObjectRelease(pciNode) } }

        let pciSource = pciNode != 0 ? pciNode : provider

        let codecVendorDevice = readUInt32(codec, "IOHDACodecVendorID") ?? 0
        let vendor = readUInt32(pciSource, "vendor-id") ?? 0
        let device = readUInt32(pciSource, "device-id") ?? 0
        let subsysVendor = readUInt32(pciSource, "subsystem-vendor-id") ?? 0
        let subsysDevice = readUInt32(pciSource, "subsystem-id") ?? 0

        let codecSubsystem = readUInt32(codec, "IOHDACodecSubsystemID")
            ?? ((subsysVendor << 16) | subsysDevice)
        let layoutId = readUInt32(pciSource, "alc-layout-id")
            ?? readUInt32(codec, "alc-layout-id")
            ?? 0

        let pci = PciIdentity(vendor: vendor & 0xFFFF,
                              device: device & 0xFFFF,
                              subsysVendor: subsysVendor & 0xFFFF,
                              subsysDevice: subsysDevice & 0xFFFF)
        return HardwareIdentity(pci: pci,
                                codecVendorDevice: codecVendorDevice,
                                codecSubsystem: codecSubsystem,
                                layoutId: layoutId)
    }
}
