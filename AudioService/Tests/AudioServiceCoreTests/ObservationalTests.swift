//
//  ObservationalTests.swift
//  JackAgentCoreTests
//
//  The read-only classification table, the single bounded 0x19 re-check and
//  failed reads (Observational.swift). Mirrors
//  tools/tests/test_classifier_observational.py.
//
//  Validates: Requirements 5.1, 5.3, 10.2, 12.6.
//
import XCTest
@testable import AudioServiceCore

final class ObservationalTests: XCTestCase {
    private let P: UInt32? = 0x8000_0000          // bit 31 set
    private let A: UInt32? = 0x0000_0000          // bit 31 clear
    private let F: UInt32? = nil                  // call failed
    private let E: UInt32? = ALC_PROVIDER_ERROR_RESPONSE

    func testPinSenseDecoding() {
        XCTAssertEqual(pinSense(P), .present)
        XCTAssertEqual(pinSense(0x8000_0001), .present)
        XCTAssertEqual(pinSense(A), .absent)
        XCTAssertEqual(pinSense(0x7FFF_FFFF), .absent)
        XCTAssertEqual(pinSense(F), .failed)
        XCTAssertEqual(pinSense(E), .failed)
    }

    // The owner's table, first reads only.
    func testTable() {
        XCTAssertEqual(classifyObservational([A, A]).state, .unplugged)   // nothing plugged (Stage B)
        XCTAssertEqual(classifyObservational([A, P]).state, .unplugged)   // 0x21 decides
        XCTAssertEqual(classifyObservational([P, P]).state, .headset)     // 4-pole headset (Stage B)
        XCTAssertEqual(classifyObservational([P, A, A]).state, .headphones)
        for r in [classifyObservational([A, A]), classifyObservational([P, P])] {
            XCTAssertEqual(r.readsUsed, 2)
            XCTAssertFalse(r.rechecked)
            XCTAssertEqual(r.failures, 0)
            XCTAssertEqual(r.elapsedMs, ObservationalTiming.settleMs)
        }
    }

    func testRecheckOnlyWhenHpPresentAndMicAbsent() {
        for hp in PinSense.allCases {
            for mic in PinSense.allCases {
                XCTAssertEqual(observationalNeedsMicRecheck(hp: hp, mic: mic), hp == .present && mic == .absent)
            }
        }
        // A third read is ignored when the protocol does not take it.
        XCTAssertNil(classifyObservational([P, P, A]).micRecheckSense)
        XCTAssertNil(classifyObservational([A, A, P]).micRecheckSense)
        XCTAssertEqual(classifyObservational([A, A, P]).state, .unplugged)
    }

    func testLateMicContactIsHeadsetOnRecheck() {
        let r = classifyObservational([P, A, P])
        XCTAssertEqual(r.state, .headset)
        XCTAssertEqual(r.micRecheckSense, .present)
        XCTAssertEqual(r.readsUsed, 3)
        XCTAssertEqual(r.elapsedMs, 1000)
        XCTAssertEqual(r.failures, 0)
    }

    func testMicStillAbsentOnRecheckIsHeadphones() {
        let r = classifyObservational([P, A, A])
        XCTAssertEqual(r.state, .headphones)
        XCTAssertEqual(r.headsetType, .none)
        XCTAssertTrue(r.rechecked)
        XCTAssertEqual(r.readsUsed, 3)
    }

    func testFailedReadsGiveUnknownWithOneFailure() {
        for reads in [[F, A], [E, P], [F, F], [P, F], [P, E], [P, A, F], [P, A, E], [P, A], [P], []] as [[UInt32?]] {
            let r = classifyObservational(reads)
            XCTAssertEqual(r.state, .unknown, "\(reads)")
            XCTAssertEqual(r.failures, 1, "\(reads)")
        }
        // 0x21 absent decides Unplugged even if the 0x19 read failed.
        XCTAssertEqual(classifyObservational([A, F]).state, .unplugged)
        XCTAssertEqual(classifyObservational([A, F]).failures, 0)
    }

    /// Every combination of three reads: bounded, total, failures exactly
    /// when Unknown, and Headset only with a sensed 0x19.
    func testExhaustiveBoundsAndConsistency() {
        let values: [UInt32?] = [P, A, F, E]
        for a in values { for b in values { for c in values {
            let r = classifyObservational([a, b, c])
            XCTAssertLessThanOrEqual(r.readsUsed, ObservationalTiming.maxReads)
            XCTAssertLessThanOrEqual(r.elapsedMs, ObservationalTiming.maxElapsedMs)
            XCTAssertEqual(r.failures, r.state == .unknown ? 1 : 0)
            if r.state == .headset {
                XCTAssertTrue(r.micSense == .present || r.micRecheckSense == .present)
                XCTAssertEqual(r.hpSense, .present)
            }
            if r.state == .headphones {
                XCTAssertEqual([r.hpSense, r.micSense, r.micRecheckSense], [.present, .absent, .absent])
            }
        } } }
    }

    func testTimingConstants() {
        XCTAssertEqual(ObservationalTiming.settleMs, 300)
        XCTAssertEqual(ObservationalTiming.micRecheckDelayMs, 700)
        XCTAssertLessThanOrEqual(ObservationalTiming.settleMs + ObservationalTiming.micRecheckDelayMs,
                                 ObservationalTiming.maxElapsedMs)
        XCTAssertEqual(ObservationalTiming.settleMs, DEBOUNCE_WINDOW_MS)
        XCTAssertLessThanOrEqual(ObservationalTiming.maxReads, 5)     // Req 5.3
    }

    func testPayloadHeadsetTypeMapping() {
        XCTAssertEqual(classifyObservational([P, P]).headsetType, .unknown)   // wiring not determined
        XCTAssertEqual(classifyObservational([A, A]).headsetType, .none)
        XCTAssertEqual(classifyObservational([F, F]).headsetType, .unknown)
    }
}
