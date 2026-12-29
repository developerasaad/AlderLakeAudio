// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import XCTest
@testable import AudioServiceCore

private let ispk = fourCC("ispk"), hdpn = fourCC("hdpn"), bltn = fourCC("bltn")
private let OUT = "AppleHDAEngineOutput:1F,3,0,1,1:0"
private let MIC = "AppleHDAEngineInput:1F,3,0,1,0:1"
private let DMIC = "AppleHDAEngineInput:1F,3,0,1,1:3"
private let BT = "80-B9-89-1F-2A-3C:output"
private let USBIN = "AppleUSBAudioEngine:Jabra:Link 380:cd34:2"

private func dev(_ id: UInt32, _ uid: String, sources: [UInt32] = [], input: Bool = false,
                 output: Bool = false, transport: UInt32 = bltn) -> DeviceInfo {
    let inputSources: [UInt32] = uid == MIC ? [LocalIdentity.headsetMicSource] : uid == DMIC ? [LocalIdentity.internalMicSource] : []
    return DeviceInfo(objectID: id, uid: uid, transport: transport, outputDataSources: sources, inputDataSources: inputSources,
               hasInputStreams: input, hasOutputStreams: output)
}

/// Synthetic layout 88 device list based on the reported configuration,
/// with nothing plugged ('ispk' only).
private let layout88: [DeviceInfo] = [
    dev(40, MIC, input: true),
    dev(41, OUT, sources: [ispk], output: true),
    dev(50, DMIC, input: true),
    dev(60, BT, output: true, transport: fourCC("blue")),
    dev(61, USBIN, input: true, transport: fourCC("usb ")),
]

/// ... and with a plug in the jack ('hdpn' only).
private let layout88Plugged: [DeviceInfo] = layout88.map {
    $0.uid == OUT ? dev(41, OUT, sources: [hdpn], output: true) : $0
}

final class ResolverTests: XCTestCase {
    func testLayout88Resolution() {
        let r = resolveLocalDevices(layout88)
        XCTAssertEqual(r.output, .found(OUT))
        XCTAssertEqual(r.headsetMic, .found(MIC))
        XCTAssertEqual(r.internalMic, .found(DMIC))
        XCTAssertEqual(r.roles, InputRoles(headsetMic: MIC, internalMic: DMIC, otherBuiltIn: [OUT]))
    }

    func testLivePluggedListingResolvesTheSameRoles() {
        let r = resolveLocalDevices(layout88Plugged)
        XCTAssertEqual(r.output, .found(OUT))
        XCTAssertEqual(r.headsetMic, .found(MIC))
        XCTAssertEqual(r, resolveLocalDevices(layout88))
    }

    func testOrderIndependent() {
        XCTAssertEqual(resolveLocalDevices(layout88), resolveLocalDevices(layout88.reversed()))
    }

    /// The input roles never depend on the output role.
    func testInputRolesDoNotDependOnTheOutput() {
        let inputsOnly = layout88.filter { $0.uid != OUT }
        let noSources = layout88.map { $0.uid == OUT ? dev(41, OUT, output: true) : $0 }
        let twoOutputs = layout88 + [dev(42, "AppleHDAEngineOutput:1F,3,0,1,2:1", sources: [hdpn], output: true)]
        for list in [layout88, layout88Plugged, inputsOnly, noSources, twoOutputs] {
            let r = resolveLocalDevices(list)
            XCTAssertEqual(r.headsetMic, .found(MIC))
            XCTAssertEqual(r.roles.headsetMic, MIC)
            XCTAssertEqual(r.roles.internalMic, DMIC)
            for j in [JackState.unplugged, .headphones, .headset] {
                let x = RouteInputs(jack: j, defaultInput: USBIN,
                                    available: Set(list.map { $0.uid }).subtracting([USBIN]), roles: r.roles)
                XCTAssertEqual(inputToSet(x), j == .headset ? MIC : DMIC)
            }
        }
        XCTAssertEqual(resolveLocalDevices(inputsOnly).output, .notFound)
        XCTAssertEqual(resolveLocalDevices(noSources).output, .notFound)
        XCTAssertEqual(resolveLocalDevices(twoOutputs).output,
                       .ambiguous([OUT, "AppleHDAEngineOutput:1F,3,0,1,2:1"]))
    }

    func testOutputNeverTakesAnInputRole() {
        // A device with an AppleHDA input UID that also lists 'ispk' is never
        // the output role; the headset mic keeps it.
        let odd = [dev(40, MIC, sources: [ispk], input: true), dev(50, DMIC, input: true)]
        let r = resolveLocalDevices(odd)
        XCTAssertEqual(r.headsetMic, .found(MIC))
        XCTAssertEqual(r.output, .notFound)
    }

    func testLayout41SplitDevicesAreLocalButNotTargets() {
        // Layout_41: separate Speaker / Headphone (one source each), two inputs.
        // Each split output lists one of 'ispk' / 'hdpn', so under the
        // hardware rule (AudioServiceCore: one current source is enough) both
        // match the UID tier and the result is ambiguous: neither is chosen.
        // (Under the old "both sources" rule neither matched: notFound.)
        let l41 = [
            dev(1, "AppleHDAEngineInput:1F,3,0,1,0:2", input: true),
            dev(2, "AppleHDAEngineInput:1F,3,0,1,1:4", input: true),
            dev(3, "AppleHDAEngineOutput:1F,3,0,1,2:0", sources: [ispk], output: true),
            dev(4, "AppleHDAEngineOutput:1F,3,0,1,3:1", sources: [hdpn], output: true),
        ]
        let r = resolveLocalDevices(l41)
        XCTAssertEqual(r.output, .ambiguous(["AppleHDAEngineOutput:1F,3,0,1,2:0",
                                             "AppleHDAEngineOutput:1F,3,0,1,3:1"]))
        XCTAssertEqual(r.headsetMic, .notFound)
        for d in l41 { XCTAssertTrue(r.roles.builtIn.contains(d.uid), d.uid) }
        // Placeholders are never published, so they are never selected.
        let x = RouteInputs(jack: .headset, defaultInput: nil,
                            available: Set(l41.map { $0.uid }), roles: r.roles)
        XCTAssertNil(inputToSet(x))
    }

    func testAmbiguousAndMixedInputSourcesAreNotSelected() {
        let duplicate = DeviceInfo(objectID: 99, uid: LocalIdentity.hdaInputPrefix + "9:1",
                                   transport: bltn, inputDataSources: [LocalIdentity.headsetMicSource],
                                   hasInputStreams: true, hasOutputStreams: false)
        let mixed = DeviceInfo(objectID: 100, uid: LocalIdentity.hdaInputPrefix + "9:2",
                               transport: bltn, inputDataSources: [LocalIdentity.headsetMicSource, LocalIdentity.internalMicSource],
                               hasInputStreams: true, hasOutputStreams: false)
        XCTAssertEqual(resolveLocalDevices(layout88 + [duplicate]).headsetMic,
                       .ambiguous([MIC, duplicate.uid].sorted()))
        let unresolved = resolveLocalDevices([mixed])
        XCTAssertEqual(unresolved.headsetMic, .notFound)
        XCTAssertEqual(unresolved.internalMic, .notFound)
        XCTAssertTrue(unresolved.roles.builtIn.contains(mixed.uid))
    }

    func testExternalInputWithMatchingSourceIsNotLocal() {
        let external = DeviceInfo(objectID: 110, uid: USBIN, transport: fourCC("usb "),
                                  inputDataSources: [LocalIdentity.internalMicSource],
                                  hasInputStreams: true, hasOutputStreams: false)
        let resolved = resolveLocalDevices([external])
        XCTAssertEqual(resolved.internalMic, .notFound)
        XCTAssertFalse(resolved.roles.builtIn.contains(external.uid))
    }

    func testNothingPublishedYet() {
        let r = resolveLocalDevices([])
        XCTAssertEqual(r.output, .notFound)
        XCTAssertEqual(r.headsetMic, .notFound)
        XCTAssertNotEqual(r.roles.headsetMic, r.roles.internalMic)
    }
}

final class InputRuleTests: XCTestCase {
    private let roles = resolveLocalDevices(layout88).roles
    private let all = Set(layout88.map { $0.uid })

    private func inputs(_ jack: JackState, _ input: UID?, available: Set<UID>? = nil,
                        changed: Bool = true) -> RouteInputs {
        RouteInputs(jack: jack, defaultInput: input, available: available ?? all, roles: roles,
                    jackChanged: changed)
    }

    func testHeadsetSelectsTheHeadsetMic() {                                 // 4.1
        XCTAssertEqual(inputToSet(inputs(.headset, DMIC)), MIC)
        XCTAssertNil(inputToSet(inputs(.headset, MIC)))
    }

    func testHeadphonesAndUnpluggedSelectTheInternalMic() {                  // 4.2
        for jack in [JackState.headphones, .unplugged] {
            XCTAssertEqual(inputToSet(inputs(jack, MIC)), DMIC)
            XCTAssertNil(inputToSet(inputs(jack, DMIC)))
        }
    }

    func testExternalInputIsKept() {                                         // 4.3
        for jack in JackState.allCases {
            for changed in [true, false] {
                XCTAssertNil(inputToSet(inputs(jack, USBIN, changed: changed)), "\(jack) \(changed)")
            }
        }
    }

    func testBuiltInChoiceIsKeptWhileTheJackIsUnchangedOrUnknown() {         // 4.4, 4.7
        XCTAssertNil(inputToSet(inputs(.headset, DMIC, changed: false)))
        XCTAssertNil(inputToSet(inputs(.unplugged, MIC, changed: false)))
        XCTAssertNil(inputToSet(inputs(.unknown, MIC)))
        XCTAssertNil(inputToSet(inputs(.unknown, DMIC)))
    }

    func testMissingDefaultIsReplaced() {
        for current in [nil, USBIN] as [UID?] {
            for jack in JackState.allCases {
                let x = inputs(jack, current, available: all.subtracting([USBIN]), changed: false)
                XCTAssertEqual(inputToSet(x), jack == .headset ? MIC : DMIC, "\(jack)")
            }
        }
    }

    func testUnpublishedTargetIsNotSet() {
        let x = inputs(.headset, DMIC, available: all.subtracting([MIC]))
        XCTAssertNil(inputToSet(x))
        XCTAssertEqual(unavailableInputTarget(x), MIC)
    }

    /// Every jack state, current default and set of published inputs.
    func testSelectsOnlyPublishedDevicesAndTheHeadsetMicOnlyForAHeadset() {
        let universe = [MIC, DMIC, USBIN]
        for jack in JackState.allCases {
            for current in [nil] + universe.map(Optional.some) {
                for mask in 0..<8 {
                    let available = Set(universe.enumerated().filter { mask & (1 << $0.offset) != 0 }.map { $0.element })
                    for changed in [true, false] {
                        guard let chosen = inputToSet(inputs(jack, current, available: available,
                                                             changed: changed)) else { continue }
                        XCTAssertTrue(available.contains(chosen))
                        XCTAssertNotEqual(chosen, current)
                        XCTAssertNotEqual(chosen, USBIN)
                        if chosen == MIC { XCTAssertEqual(jack, .headset) }
                    }
                }
            }
        }
    }
}

final class RetryTests: XCTestCase {
    private let roles = resolveLocalDevices(layout88).roles
    private let all = Set(layout88.map { $0.uid })

    func testScheduleIsFiveAttemptsWithinThreeSeconds() {
        let delays = (1...10).compactMap(RetryPolicy.delay(forAttempt:))
        XCTAssertEqual(delays.count, RetryPolicy.maxAttempts)
        XCTAssertEqual(RetryPolicy.maxAttempts, 5)
        XCTAssertTrue(delays.allSatisfy { $0 > 0 && $0 <= RetryPolicy.windowSeconds })
        XCTAssertEqual(delays, delays.sorted())
        XCTAssertNil(RetryPolicy.delay(forAttempt: 0))
        XCTAssertNil(RetryPolicy.delay(forAttempt: 6))
    }

    private func headsetWithoutMic(changed: Bool = true) -> RouteInputs {
        RouteInputs(jack: .headset, defaultInput: DMIC, available: all.subtracting([MIC]),
                    roles: roles, jackChanged: changed)
    }

    func testPendingOnlyFromTransition() {
        let s = beginPending(prev: nil, headsetWithoutMic(), kind: .jack, nowMs: 0).session
        XCTAssertEqual(s.pending, Pending(target: MIC, deadlineMs: 3000))
        // A non-transition evaluation without a session plan has nothing pending.
        XCTAssertNil(unavailableInputTarget(headsetWithoutMic(changed: false)))
    }

    func testRetryIssuesTargetOnceAvailable() {
        let s = beginPending(prev: nil, headsetWithoutMic(), kind: .jack, nowMs: 0).session
        // Still missing: stays pending, nothing issued.
        let s1 = observePending(s, headsetWithoutMic(changed: false), nowMs: 500)
        XCTAssertNil(s1.setInput)
        XCTAssertEqual(s1.session.pending, s.pending)
        // Appears: issued once and dropped.
        var appeared = headsetWithoutMic(changed: false)
        appeared.available.insert(MIC)
        let s2 = observePending(s1.session, appeared, nowMs: 1000)
        XCTAssertEqual(s2.setInput, MIC)
        XCTAssertEqual(s2.note, PendingNote(target: MIC, reason: .applied, issued: MIC))
        XCTAssertNil(s2.session.pending)
        XCTAssertNil(observePending(s2.session, appeared, nowMs: 1500).setInput)
    }

    func testRetryYieldsToManualChange() {
        let s = beginPending(prev: nil, headsetWithoutMic(), kind: .jack, nowMs: 0).session
        var manual = headsetWithoutMic(changed: false)
        manual.defaultInput = USBIN
        manual.available.insert(MIC)
        let step = observePending(s, manual, nowMs: 800)
        XCTAssertNil(step.setInput)
        XCTAssertEqual(step.note?.reason, .manual)
        XCTAssertTrue(step.session.watch.manual)
    }

}

/// A target that appears late is still applied within the start (15 s) or jack (3 s) bound.
final class PendingTargetTests: XCTestCase {
    private let roles = resolveLocalDevices(layout88).roles
    private let all = Set(layout88.map { $0.uid })

    private func x(_ jack: JackState, inp: UID?, available: Set<UID>,
                   roles r: InputRoles? = nil) -> RouteInputs {
        RouteInputs(jack: jack, defaultInput: inp, available: available, roles: r ?? roles,
                    jackChanged: false)
    }

    func testBoundsMatchRequirements() {
        XCTAssertEqual(PendingBounds.ms(.start), 15_000)
        XCTAssertEqual(PendingBounds.ms(.jack), 3_000)
    }

    func testLateDmicReplacesHeadsetMicPickedByMacOSAtLogin() {
        let early = all.subtracting([DMIC])
        let s = beginPending(prev: nil, x(.unplugged, inp: MIC, available: early),
                             kind: .start, nowMs: 0)
        XCTAssertNil(s.setInput)
        XCTAssertEqual(s.session.pending, Pending(target: DMIC, deadlineMs: 15_000))
        // 6 s later: past the 3 s retry window, inside the login bound.
        let step = observePending(s.session, x(.unplugged, inp: MIC, available: all), nowMs: 6_000)
        XCTAssertEqual(step.setInput, DMIC)
        XCTAssertEqual(step.session.watch.own, DMIC)
    }

    func testJackTransitionInsideLoginWindowKeepsWindow() {
        let early = all.subtracting([DMIC])
        let s0 = beginPending(prev: nil, x(.unknown, inp: MIC, available: early),
                              kind: .start, nowMs: 0).session
        let s1 = beginPending(prev: s0, x(.unplugged, inp: MIC, available: early),
                              kind: .jack, nowMs: 2_000).session
        XCTAssertEqual(s1.pending?.deadlineMs, 15_000)
        XCTAssertEqual(observePending(s1, x(.unplugged, inp: MIC, available: all), nowMs: 9_000).setInput,
                       DMIC)
    }

    func testNotAppliedAfterTheDeadline() {
        let early = all.subtracting([DMIC])
        let s = beginPending(prev: nil, x(.unplugged, inp: MIC, available: early),
                             kind: .jack, nowMs: 100).session
        XCTAssertEqual(s.pending?.deadlineMs, 3_100)
        let late = observePending(s, x(.unplugged, inp: MIC, available: all), nowMs: 3_100)
        XCTAssertNil(late.setInput)
        XCTAssertEqual(late.note?.reason, .expired)
        let e = expirePending(s, nowMs: 3_100)
        XCTAssertEqual(e.note?.reason, .expired)
        XCTAssertNil(e.session.pending)
        XCTAssertNil(expirePending(s, nowMs: 3_099).note)
    }

    func testInputRoutedWhileOutputUnresolved() {
        // Only the two input devices are published at login: the output role
        // is unresolved, the headset mic is still routed, nothing is pending.
        let early = resolveLocalDevices(layout88.filter { $0.uid == MIC || $0.uid == DMIC })
        XCTAssertEqual(early.output, .notFound)
        let b = beginPending(prev: nil, x(.headset, inp: DMIC, available: [MIC, DMIC],
                                          roles: early.roles), kind: .start, nowMs: 0)
        XCTAssertEqual(b.setInput, MIC)
        XCTAssertNil(b.session.pending)
    }
}

/// The service's own changes come back as notifications; they must not count
/// as a manual selection.
final class EchoSuppressionTests: XCTestCase {
    private let roles = resolveLocalDevices(layout88).roles
    private let all = Set(layout88.map { $0.uid })

    private func x(_ jack: JackState, inp: UID?, available: Set<UID>? = nil) -> RouteInputs {
        RouteInputs(jack: jack, defaultInput: inp, available: available ?? all, roles: roles,
                    jackChanged: false)
    }

    func testOwnChangeIsRecordedAndItsEchoIsNotManual() {
        let b = beginPending(prev: nil, x(.headset, inp: DMIC), kind: .jack, nowMs: 0)
        XCTAssertEqual(b.setInput, MIC)
        XCTAssertEqual(b.session.watch, Watch(seen: DMIC, own: MIC, manual: false))
        let echo = observePending(b.session, x(.headset, inp: MIC), nowMs: 20)
        XCTAssertEqual(echo.session.watch, Watch(seen: MIC, own: nil, manual: false))
        XCTAssertNil(echo.setInput)
    }

    func testChangeAfterEchoIsManual() {
        let b = beginPending(prev: nil, x(.headset, inp: DMIC), kind: .jack, nowMs: 0)
        let echo = observePending(b.session, x(.headset, inp: MIC), nowMs: 20)
        let user = observePending(echo.session, x(.headset, inp: USBIN), nowMs: 900)
        XCTAssertTrue(user.session.watch.manual)
        XCTAssertNil(user.session.watch.own)
    }

    func testOwnRepairEchoIsNotManual() {
        // A missing default input repaired on a CoreAudio
        // notification (the USB mic was unplugged).
        let s = beginPending(prev: nil, x(.unplugged, inp: USBIN), kind: .start, nowMs: 0).session
        let gone = observePending(s, x(.unplugged, inp: USBIN, available: all.subtracting([USBIN])),
                                  nowMs: 100)
        XCTAssertEqual(gone.setInput, DMIC)
        XCTAssertEqual(gone.session.watch.own, DMIC)
        let echo = observePending(gone.session, x(.unplugged, inp: DMIC,
                                                  available: all.subtracting([USBIN])), nowMs: 120)
        XCTAssertFalse(echo.session.watch.manual)
        XCTAssertNil(echo.setInput)
    }

    func testClassifyChangeRules() {
        let avail: Set<UID> = [OUT, MIC, DMIC]
        let w = Watch(seen: MIC)
        XCTAssertEqual(classifyChange(w, cur: MIC, available: avail), w)
        XCTAssertEqual(classifyChange(Watch(seen: MIC, own: DMIC), cur: DMIC, available: avail), Watch(seen: DMIC))
        XCTAssertTrue(classifyChange(w, cur: DMIC, available: avail).manual)          // published -> published
        XCTAssertFalse(classifyChange(Watch(seen: nil), cur: MIC, available: avail).manual)
        XCTAssertFalse(classifyChange(Watch(seen: "gone"), cur: MIC, available: avail).manual)
        XCTAssertFalse(classifyChange(w, cur: nil, available: avail).manual)
        XCTAssertNil(classifyChange(Watch(seen: MIC, own: OUT), cur: DMIC, available: avail).own)
    }
}

final class JackStateInputTests: XCTestCase {
    func testTrackerReportsOnlyRealTransitions() {
        var tracker = JackChangeTracker()
        XCTAssertFalse(tracker.notification(.unknown))
        XCTAssertTrue(tracker.notification(.unplugged))
        XCTAssertTrue(tracker.notification(.headset))
        XCTAssertFalse(tracker.notification(.headset))
        XCTAssertFalse(tracker.notification(.unknown))
        XCTAssertEqual(tracker.lastKnown, .headset)
        XCTAssertFalse(tracker.notification(.headset))
        XCTAssertTrue(tracker.notification(.unplugged))
    }

    /// Wake is one more published Jack_State, routed as RoutingController does:
    /// every state before sleep, every state read after wake, and each built-in
    /// or external input selected before sleep.
    /// **Validates: Requirements 3.5, 4.3, 4.4, 4.5, 4.6**
    func testAfterWakeTheInputMovesOnlyWhenTheJackStateChanged() {
        let roles = resolveLocalDevices(layout88).roles
        func inputs(_ jack: JackState, _ input: UID) -> RouteInputs {
            RouteInputs(jack: jack, defaultInput: input,
                        available: Set(layout88.map { $0.uid }), roles: roles)
        }
        for before in [JackState.unplugged, .headphones, .headset] {
            for after in JackState.allCases {
                for selected in [MIC, DMIC, USBIN] {
                    let context = "\(before) -> \(after), selected \(selected)"
                    // Before sleep: automatic selection, then the user's choice.
                    var tracker = JackChangeTracker()
                    XCTAssertTrue(tracker.notification(before))
                    let start = beginPending(prev: nil, inputs(before, DMIC), kind: .jack, nowMs: 0)
                    let automatic = start.setInput ?? DMIC
                    let echo = observePending(start.session, inputs(before, automatic), nowMs: 100)
                    let slept = observePending(echo.session, inputs(before, selected), nowMs: 200).session
                    XCTAssertEqual(slept.watch.manual, selected != automatic, context)

                    // The first read after wake.
                    let changed = tracker.notification(after)
                    let woke = inputs(tracker.lastKnown, selected)
                    let step = changed
                        ? beginPending(prev: slept, woke, kind: .jack, nowMs: 60_000)
                        : observePending(slept, woke, nowMs: 60_000)

                    var expected: UID?
                    if selected != USBIN && after != before && after != .unknown {
                        let target = after == .headset ? MIC : DMIC
                        if target != selected { expected = target }
                    }
                    XCTAssertEqual(step.setInput, expected, context)
                    if !changed { XCTAssertEqual(step.session.watch, slept.watch, context) }
                }
            }
        }
    }
}
