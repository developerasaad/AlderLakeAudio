// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import XCTest
@testable import AudioServiceCore

final class LifecycleTests: XCTestCase {
    func testVerbOpenScheduleIsFiniteIncreasingAndEndsAtDeadline() {
        let offsets = (1...20).compactMap(LifecycleTiming.verbOpenOffsetMs(attempt:))
        XCTAssertEqual(offsets, LifecycleTiming.verbOpenOffsetsMs)
        XCTAssertEqual(offsets.count, 6)
        XCTAssertEqual(offsets.first, 0)
        XCTAssertEqual(offsets, offsets.sorted())
        XCTAssertEqual(Set(offsets).count, offsets.count)
        XCTAssertEqual(offsets.last, LifecycleTiming.verbOpenDeadlineMs)
        XCTAssertNil(LifecycleTiming.verbOpenOffsetMs(attempt: 0))
        XCTAssertNil(LifecycleTiming.verbOpenOffsetMs(attempt: 7))
    }

    func testPinSensePresenceDecoding() {
        XCTAssertEqual(pinSensePresence(0x8000_0000), true)    // bit 31: present
        XCTAssertEqual(pinSensePresence(0x8000_0001), true)
        XCTAssertEqual(pinSensePresence(0x0000_0000), false)
        XCTAssertEqual(pinSensePresence(0x7FFF_FFFF), false)
        XCTAssertNil(pinSensePresence(nil))                    // call failed
        XCTAssertNil(pinSensePresence(ALC_PROVIDER_ERROR_RESPONSE))
        // A signed view would reject a present plug (the pre-13.1 bug).
        XCTAssertLessThan(Int32(bitPattern: 0x8000_0000), 0)
    }
}
