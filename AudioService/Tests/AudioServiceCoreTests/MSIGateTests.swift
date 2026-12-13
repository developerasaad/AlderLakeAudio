//
//  MSIGateTests.swift
//  JackAgentCoreTests
//
//  Unit tests for the pure MSI gate (mirrors Python property test 5.5 against
//  tools/msi_gate.py): true iff the exact MSI tuple; any single-field mutation
//  is false; the full predicate also requires codec + codec subsystem + layout.
//

import XCTest
@testable import AudioServiceCore

final class MSIGateTests: XCTestCase {

    func testExactTupleIsMSI() {
        XCTAssertTrue(isMSI(MSI_IDENTITY))
    }

    func testSingleFieldMutationsAreNotMSI() {
        XCTAssertFalse(isMSI(PciIdentity(vendor: 0x8087, device: 0x51C8,
                                         subsysVendor: 0x1462, subsysDevice: 0x13FE)))
        XCTAssertFalse(isMSI(PciIdentity(vendor: 0x8086, device: 0x51C9,
                                         subsysVendor: 0x1462, subsysDevice: 0x13FE)))
        XCTAssertFalse(isMSI(PciIdentity(vendor: 0x8086, device: 0x51C8,
                                         subsysVendor: 0x1463, subsysDevice: 0x13FE)))
        XCTAssertFalse(isMSI(PciIdentity(vendor: 0x8086, device: 0x51C8,
                                         subsysVendor: 0x1462, subsysDevice: 0x13FF)))
    }

    func testFullPredicateRequiresEverything() {
        XCTAssertTrue(isMSIFull(MSI_IDENTITY,
                                codecVendorDevice: 0x10EC0256,
                                codecSubsystem: 0x146213FE,
                                layoutId: 200))
        // Wrong layout (41 baseline) -> false.
        XCTAssertFalse(isMSIFull(MSI_IDENTITY,
                                 codecVendorDevice: 0x10EC0256,
                                 codecSubsystem: 0x146213FE,
                                 layoutId: 41))
        // Wrong codec -> false.
        XCTAssertFalse(isMSIFull(MSI_IDENTITY,
                                 codecVendorDevice: 0x10EC0255,
                                 codecSubsystem: 0x146213FE,
                                 layoutId: 200))
        // Wrong codec subsystem -> false.
        XCTAssertFalse(isMSIFull(MSI_IDENTITY,
                                 codecVendorDevice: 0x10EC0256,
                                 codecSubsystem: 0x10EC0000,
                                 layoutId: 200))
        // Wrong PCI tuple -> false even with right codec/layout.
        XCTAssertFalse(isMSIFull(PciIdentity(vendor: 0x8086, device: 0x51C8,
                                             subsysVendor: 0x1028, subsysDevice: 0x085C),
                                 codecVendorDevice: 0x10EC0256,
                                 codecSubsystem: 0x146213FE,
                                 layoutId: 200))
    }
}
