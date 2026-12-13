//
//  LifecycleTests.swift
//  JackAgentCoreTests
//
//  The jack agent's boot, login and wake bounds (task 13.1, revised for the
//  observational agent), and the pin-sense decoding (bit 31 must read as
//  present, AppleALC's error value as unknown).
//
//  Validates: Requirements 12.1, 12.2, 12.3, 5.3.
//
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

    func testWorstCaseSumsFitTheBudgets() {                            // 12.1, 12.2
        XCTAssertEqual(LifecycleTiming.bootWorstCaseMs, 9_000)
        XCTAssertEqual(LifecycleTiming.wakeWorstCaseMs, 2_000)
        // 12.1: 15 s after login, leaving >= 5 s for launchd start and the
        // coordinator. 12.2: 5 s after wake, leaving >= 2 s.
        XCTAssertLessThanOrEqual(LifecycleTiming.bootWorstCaseMs + 5_000, 15_000)
        XCTAssertLessThanOrEqual(LifecycleTiming.wakeWorstCaseMs + 2_000, 5_000)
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
