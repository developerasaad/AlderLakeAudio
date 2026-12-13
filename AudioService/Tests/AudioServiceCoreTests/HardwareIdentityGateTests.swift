// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import XCTest
@testable import AudioServiceCore

final class HardwareIdentityGateTests: XCTestCase {

    func testExactTupleMatchesSupportedPci() {
        XCTAssertTrue(matchesSupportedPci(supportedPciIdentity))
    }

    func testSingleFieldMutationsDoNotMatchSupportedPci() {
        XCTAssertFalse(matchesSupportedPci(PciIdentity(vendor: 0x8087, device: 0x51C8,
                                                       subsysVendor: 0x1462, subsysDevice: 0x13FE)))
        XCTAssertFalse(matchesSupportedPci(PciIdentity(vendor: 0x8086, device: 0x51C9,
                                                       subsysVendor: 0x1462, subsysDevice: 0x13FE)))
        XCTAssertFalse(matchesSupportedPci(PciIdentity(vendor: 0x8086, device: 0x51C8,
                                                       subsysVendor: 0x1463, subsysDevice: 0x13FE)))
        XCTAssertFalse(matchesSupportedPci(PciIdentity(vendor: 0x8086, device: 0x51C8,
                                                       subsysVendor: 0x1462, subsysDevice: 0x13FF)))
    }

    func testFullPredicateRequiresEverything() {
        XCTAssertTrue(matchesSupportedHardware(supportedPciIdentity,
                                               codecVendorDevice: 0x10EC0256,
                                               codecSubsystem: 0x146213FE,
                                               layoutId: 200))
        // Wrong layout (41 baseline) -> false.
        XCTAssertFalse(matchesSupportedHardware(supportedPciIdentity,
                                                codecVendorDevice: 0x10EC0256,
                                                codecSubsystem: 0x146213FE,
                                                layoutId: 41))
        // Wrong codec -> false.
        XCTAssertFalse(matchesSupportedHardware(supportedPciIdentity,
                                                codecVendorDevice: 0x10EC0255,
                                                codecSubsystem: 0x146213FE,
                                                layoutId: 200))
        // Wrong codec subsystem -> false.
        XCTAssertFalse(matchesSupportedHardware(supportedPciIdentity,
                                                codecVendorDevice: 0x10EC0256,
                                                codecSubsystem: 0x10EC0000,
                                                layoutId: 200))
        // Wrong PCI tuple -> false even with right codec/layout.
        XCTAssertFalse(matchesSupportedHardware(PciIdentity(vendor: 0x8086, device: 0x51C8,
                                                            subsysVendor: 0x1028, subsysDevice: 0x085C),
                                                codecVendorDevice: 0x10EC0256,
                                                codecSubsystem: 0x146213FE,
                                                layoutId: 200))
    }
}
