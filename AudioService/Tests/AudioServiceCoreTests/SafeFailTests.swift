//
//  SafeFailTests.swift
//  RoutingCoreTests
//
//  Task 13.2: safe selection when jack classification fails (Req 12.6, 12.7).
//  The jack agent then publishes Headphones (the Req 5.4 fallback: timeout or
//  a failed 0x19 mic-sense read) or Unknown (pin sense unreadable, or a fatal
//  agent failure). For both, over every combination of defaults and published
//  devices in a small universe (both output modes, with and without a jack
//  change), the reducer, the retry targets and the pending-target model:
//    * never select the headset mic;
//    * never select a device that is not published;
//    * on Unknown, never move a valid default;
//    * on Headphones, move a valid local input to the DMIC only when the DMIC
//      is published, else keep it.
//  The coordinator has no speaker field at all; `make check-nowrite` checks
//  that its sources write nothing but the three default devices.
//  Mirrors tools/tests/test_safe_fail.py.
//
//  Validates: Requirements 12.6, 12.7, 6.3, 10.2.
//
import XCTest
@testable import AudioServiceCore
@testable import AudioServiceCore

private let BT = "bt-out", USB = "usb-in"

private func subsets(_ xs: [UID]) -> [Set<UID>] {
    (0..<(1 << xs.count)).map { m in Set(xs.enumerated().filter { m & (1 << $0.offset) != 0 }.map { $0.element }) }
}

final class SafeFailTests: XCTestCase {
    private func modes() throws -> [LocalDevices] {
        [try LocalDevices(speaker: "spk", headphone: "hp", headsetMic: "hsmic", dmic: "dmic"),
         try LocalDevices(speaker: "out", headphone: "out", headsetMic: "hsmic", dmic: "dmic")]
    }

    func testClassificationFailureNeverSelectsHeadsetMicOrMissingDevice() throws {
        var checked = 0, movedToDmic = 0, keptForMissingDmic = 0
        for local in try modes() {
            let universe = Array(local.allLocal.union([BT, USB])).sorted()
            let choices: [UID?] = [nil] + universe
            for jack in [JackState.headphones, .unknown] {
                for available in subsets(universe) {
                    for out in choices {
                        for inp in choices {
                            for sysout in [nil, local.speaker, BT] as [UID?] {
                                for changed in [true, false] {
                                    let x = RouteInputs(jack: jack, defaultOutput: out, defaultInput: inp,
                                                        defaultSysout: sysout, available: available,
                                                        local: local, jackChanged: changed)
                                    let a = reduceRoute(x)
                                    let u = unavailableTargets(x)
                                    // Never the headset mic (Req 12.6), never a missing device (12.7).
                                    XCTAssertNotEqual(a.setInput, local.headsetMic)
                                    XCTAssertNotEqual(u.input, local.headsetMic)
                                    for s in [a.setOutput, a.setInput, a.setSysout] {
                                        if let s = s { XCTAssertTrue(available.contains(s)) }
                                    }
                                    let inValid = inp.map(available.contains) ?? false
                                    let outValid = out.map(available.contains) ?? false
                                    if jack == .unknown {
                                        // Unknown moves no valid default (6.3, 12.6).
                                        if inValid { XCTAssertNil(a.setInput) }
                                        if outValid { XCTAssertNil(a.setOutput) }
                                    } else if inValid, inp == local.headsetMic, changed {
                                        // Headphones fallback: the table targets the DMIC;
                                        // a missing DMIC keeps the previous valid input.
                                        if available.contains(local.dmic) {
                                            XCTAssertEqual(a.setInput, local.dmic); movedToDmic += 1
                                        } else {
                                            XCTAssertNil(a.setInput); keptForMissingDmic += 1
                                        }
                                    }
                                    // The pending-target model re-derives targets from the
                                    // same rules: neither the transition nor a later
                                    // evaluation with every device published picks the mic.
                                    let step = beginPending(prev: nil, x, kind: .jack, nowMs: 0)
                                    XCTAssertNotEqual(step.action.setInput, local.headsetMic)
                                    XCTAssertNotEqual(step.session.pendingIn?.target, local.headsetMic)
                                    var later = x
                                    later.available = Set(universe)
                                    let next = observePending(step.session, later, nowMs: 100)
                                    XCTAssertNotEqual(next.action.setInput, local.headsetMic)
                                    checked += 1
                                }
                            }
                        }
                    }
                }
            }
        }
        // distinct: 2 jacks x 64 subsets x 7 x 7 x 3 x 2; combined: 2 x 32 x 6 x 6 x 3 x 2
        XCTAssertEqual(checked, 2 * 64 * 7 * 7 * 3 * 2 + 2 * 32 * 6 * 6 * 3 * 2)
        XCTAssertGreaterThan(movedToDmic, 0)
        XCTAssertGreaterThan(keptForMissingDmic, 0)
    }

    /// The end-to-end rows: the agent's two failure outputs on the layout 200
    /// UIDs, DMIC published or not.
    func testFailureRowsOnLayout200() throws {
        let out = "AppleHDAEngineOutput:1F,3,0,1,1:0", mic = "AppleHDAEngineInput:1F,3,0,1,0:2"
        let dmic = LocalIdentity.dmicUID
        let local = try LocalDevices(speaker: out, headphone: out, headsetMic: mic, dmic: dmic)
        let all: Set<UID> = [out, mic, dmic]
        func run(_ jack: JackState, _ inp: UID?, _ avail: Set<UID>) -> RouteAction {
            reduceRoute(RouteInputs(jack: jack, defaultOutput: out, defaultInput: inp, defaultSysout: out,
                                    available: avail, local: local, jackChanged: true))
        }
        // Headphones fallback (classification timed out or the 0x19 read failed).
        XCTAssertEqual(run(.headphones, dmic, all), .noChange)                      // stays on the DMIC
        XCTAssertEqual(run(.headphones, mic, all), RouteAction(setInput: dmic))     // back to the DMIC
        XCTAssertEqual(run(.headphones, mic, all.subtracting([dmic])), .noChange)   // DMIC missing: keep
        XCTAssertEqual(run(.headphones, nil, all.subtracting([dmic])), .noChange)   // nothing invented
        // Unknown (pin sense unreadable, or the agent's reported failure state).
        XCTAssertEqual(run(.unknown, dmic, all), .noChange)
        XCTAssertEqual(run(.unknown, mic, all), .noChange)                          // previous valid input kept
        XCTAssertEqual(run(.unknown, nil, all), RouteAction(setInput: dmic))        // missing: DMIC only
        XCTAssertEqual(run(.unknown, nil, all.subtracting([dmic])), .noChange)
    }
}
