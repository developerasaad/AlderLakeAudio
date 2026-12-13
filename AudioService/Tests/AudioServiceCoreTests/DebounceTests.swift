//
//  DebounceTests.swift
//  JackAgentCoreTests
//
//  Unit tests for the pure debounce (mirrors Python property test 6.5): the
//  number of emitted transitions equals the number of actual state changes
//  after coalescing same-state runs; a run of identical states yields at most
//  one transition.
//

import XCTest
@testable import AudioServiceCore

final class DebounceTests: XCTestCase {

    func testCoalescesSameStateChatter() {
        let U = JackState.unplugged, H = JackState.headphones, S = JackState.headset
        let stream = [
            PresenceEvent(U, tMs: 0),
            PresenceEvent(S, tMs: 100),   // insert headset
            PresenceEvent(S, tMs: 120),   // chatter -> coalesced
            PresenceEvent(S, tMs: 140),   // chatter -> coalesced
            PresenceEvent(U, tMs: 900),   // unplug
            PresenceEvent(U, tMs: 905),   // chatter -> coalesced
            PresenceEvent(H, tMs: 1500),  // insert headphones
        ]
        let transitions = debounce(stream)
        XCTAssertEqual(transitions.map { $0.state }, [U, S, U, H])
        XCTAssertEqual(transitions.map { $0.tMs }, [0, 100, 900, 1500])
    }

    func testTransitionCountEqualsStateChanges() {
        let states: [JackState] = [.unplugged, .unplugged, .headset, .headphones,
                                   .headphones, .headphones, .unplugged]
        let events = states.enumerated().map { PresenceEvent($1, tMs: $0 * 50) }
        let transitions = debounce(events)
        // Raw state changes: U->S, S->H, H->U = 3, plus the initial emit = 4.
        XCTAssertEqual(transitions.count, 4)
    }

    func testEmptyStreamYieldsNoTransitions() {
        XCTAssertEqual(debounce([]).count, 0)
    }

    func testStableSortByTimestamp() {
        // Out-of-order timestamps are stably sorted before processing.
        let H = JackState.headphones, U = JackState.unplugged
        let stream = [
            PresenceEvent(U, tMs: 300),
            PresenceEvent(H, tMs: 100),
            PresenceEvent(U, tMs: 0),
        ]
        let t = debounce(stream)
        XCTAssertEqual(t.map { $0.state }, [U, H, U])
    }

    func testStreamingDebouncerMatchesPureFunction() {
        let d = Debouncer()
        XCTAssertNotNil(d.feed(PresenceEvent(.headset, tMs: 0)))   // first emit
        XCTAssertNil(d.feed(PresenceEvent(.headset, tMs: 50)))     // coalesced
        XCTAssertNotNil(d.feed(PresenceEvent(.unplugged, tMs: 100)))
    }
}
