// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import XCTest
@testable import AudioServiceCore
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
        XCTAssertTrue(r.devices.combinedOutput)
        XCTAssertEqual(r.internalMic, .found(DMIC))
        XCTAssertEqual(r.devices.dmic, DMIC)
        XCTAssertEqual(r.devices.locality(BT), .external)
        XCTAssertEqual(r.devices.locality(USBIN), .external)
        XCTAssertEqual(r.devices.locality(DMIC), .local)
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

    /// The input roles never depend on the output role (input-only coordinator).
    func testInputRolesDoNotDependOnTheOutput() {
        let inputsOnly = layout88.filter { $0.uid != OUT }
        let noSources = layout88.map { $0.uid == OUT ? dev(41, OUT, output: true) : $0 }
        let twoOutputs = layout88 + [dev(42, "AppleHDAEngineOutput:1F,3,0,1,2:1", sources: [hdpn], output: true)]
        for list in [layout88, layout88Plugged, inputsOnly, noSources, twoOutputs] {
            let r = resolveLocalDevices(list)
            XCTAssertEqual(r.headsetMic, .found(MIC))
            XCTAssertEqual(r.devices.headsetMic, MIC)
            XCTAssertEqual(r.devices.dmic, DMIC)
            for j in [JackState.unplugged, .headphones, .headset] {
                let x = RouteInputs(jack: j, defaultOutput: nil, defaultInput: USBIN, defaultSysout: nil,
                                    available: Set(list.map { $0.uid }).subtracting([USBIN]), local: r.devices)
                XCTAssertEqual(coordinatorAction(x).setInput, j == .headset ? MIC : DMIC)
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
        XCTAssertEqual(r.devices.speaker, LocalIdentity.unresolvedOutput)
        for d in l41 { XCTAssertEqual(r.devices.locality(d.uid), .local, d.uid) }
        // Placeholders are never published, so they are never selected.
        let x = RouteInputs(jack: .headset, defaultOutput: nil, defaultInput: nil, defaultSysout: nil,
                            available: Set(l41.map { $0.uid }), local: r.devices)
        XCTAssertTrue(reduceRoute(x).isNoop)
        XCTAssertTrue(coordinatorAction(x).isNoop)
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
        XCTAssertEqual(unresolved.devices.locality(mixed.uid), .local)
    }

    func testExternalInputWithMatchingSourceIsNotLocal() {
        let external = DeviceInfo(objectID: 110, uid: USBIN, transport: fourCC("usb "),
                                  inputDataSources: [LocalIdentity.internalMicSource],
                                  hasInputStreams: true, hasOutputStreams: false)
        let resolved = resolveLocalDevices([external])
        XCTAssertEqual(resolved.internalMic, .notFound)
        XCTAssertEqual(resolved.devices.locality(external.uid), .external)
    }

    func testNothingPublishedYet() {
        let r = resolveLocalDevices([])
        XCTAssertEqual(r.output, .notFound)
        XCTAssertEqual(r.headsetMic, .notFound)
        XCTAssertNotEqual(r.devices.headsetMic, r.devices.dmic)
    }
}

final class CombinedModeRoutingTests: XCTestCase {
    private let local = resolveLocalDevices(layout88).devices
    private let all = Set(layout88.map { $0.uid })

    private func x(_ jack: JackState, out: UID?, inp: UID?, sysout: UID? = nil,
                   available: Set<UID>? = nil, changed: Bool = true) -> RouteInputs {
        RouteInputs(jack: jack, defaultOutput: out, defaultInput: inp, defaultSysout: sysout ?? out,
                    available: available ?? all, local: local, jackChanged: changed)
    }

    func testHeadsetInsertMovesInputOnlyOutputIsNative() {   // 10.3
        XCTAssertEqual(reduceRoute(x(.headset, out: OUT, inp: DMIC)), RouteAction(setInput: MIC))
        XCTAssertEqual(coordinatorAction(x(.headset, out: OUT, inp: DMIC)), CoordinatorAction(setInput: MIC))
    }

    func testHeadphonesAfterHeadsetBackToDmic() {             // 10.2
        XCTAssertEqual(reduceRoute(x(.headphones, out: OUT, inp: MIC)), RouteAction(setInput: DMIC))
    }

    func testUnplugBackToDmic() {                              // 10.4
        XCTAssertEqual(reduceRoute(x(.unplugged, out: OUT, inp: MIC)), RouteAction(setInput: DMIC))
    }

    func testExternalDefaultsKept() {                          // 10.5, 10.6
        XCTAssertTrue(reduceRoute(x(.headset, out: BT, inp: USBIN)).isNoop)
    }

    func testVanishedExternalOutputFallsBack() {               // 10.7, 10.9
        let a = reduceRoute(x(.headphones, out: BT, inp: DMIC, sysout: OUT,
                              available: all.subtracting([BT]), changed: false))
        XCTAssertEqual(a, RouteAction(setOutput: OUT))
        let b = reduceRoute(x(.headphones, out: BT, inp: DMIC, sysout: MIC,
                              available: all.subtracting([BT]), changed: false))
        XCTAssertEqual(b, RouteAction(setOutput: OUT, setSysout: OUT))
        // Input-only coordinator: macOS handles the output fallback natively.
        XCTAssertTrue(coordinatorAction(x(.headphones, out: BT, inp: DMIC, sysout: MIC,
                                          available: all.subtracting([BT]), changed: false)).isNoop)
    }

    func testCoordinatorNeverCarriesAnOutput() {
        // Distinct mode, where the reducer moves the output on every jack
        // change: the coordinator still issues the input only.
        let hp = "AppleHDAEngineOutput:1F,3,0,1,2:1"
        let d = try! LocalDevices(speaker: OUT, headphone: hp, headsetMic: MIC, dmic: DMIC)
        let y = RouteInputs(jack: .headset, defaultOutput: OUT, defaultInput: DMIC, defaultSysout: OUT,
                            available: all.union([hp]), local: d)
        XCTAssertEqual(reduceRoute(y), RouteAction(setOutput: hp, setInput: MIC, setSysout: hp))
        XCTAssertEqual(coordinatorAction(y), CoordinatorAction(setInput: MIC))
    }

    func testManualLocalChoiceKeptUntilNextTransition() {     // 10.8
        XCTAssertTrue(reduceRoute(x(.unplugged, out: OUT, inp: MIC, changed: false)).isNoop)
    }

    func testRepeatedStateIsNoop() {                           // 10.15
        XCTAssertTrue(reduceRoute(x(.headset, out: OUT, inp: MIC)).isNoop)
    }

    func testUnknownMovesNothing() {                           // 6.3, 12.6
        XCTAssertTrue(reduceRoute(x(.unknown, out: OUT, inp: MIC)).isNoop)
    }

    func testDmicMissingNeverSelected() {                      // 12.7
        let y = x(.unplugged, out: OUT, inp: nil, available: all.subtracting([DMIC]))
        XCTAssertTrue(reduceRoute(y).isNoop)
        XCTAssertEqual(unavailableTargets(y).input, DMIC)
    }
}

final class RetryTests: XCTestCase {
    private let local = resolveLocalDevices(layout88).devices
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
        RouteInputs(jack: .headset, defaultOutput: OUT, defaultInput: DMIC, defaultSysout: OUT,
                    available: all.subtracting([MIC]), local: local, jackChanged: changed)
    }

    func testPendingOnlyFromTransition() {
        let s = beginPending(prev: nil, headsetWithoutMic(), kind: .jack, nowMs: 0).session
        XCTAssertEqual(s.pendingIn, Pending(target: MIC, deadlineMs: 3000))
        // A non-transition evaluation without a session plan has nothing pending.
        XCTAssertEqual(unavailableTargets(headsetWithoutMic(changed: false)).input, nil)
    }

    func testRetryIssuesTargetOnceAvailable() {
        let s = beginPending(prev: nil, headsetWithoutMic(), kind: .jack, nowMs: 0).session
        // Still missing: stays pending, nothing issued.
        let s1 = observePending(s, headsetWithoutMic(changed: false), nowMs: 500)
        XCTAssertTrue(s1.action.isNoop)
        XCTAssertEqual(s1.session.pendingIn, s.pendingIn)
        // Appears: issued once and dropped.
        var appeared = headsetWithoutMic(changed: false)
        appeared.available.insert(MIC)
        let s2 = observePending(s1.session, appeared, nowMs: 1000)
        XCTAssertEqual(s2.action, CoordinatorAction(setInput: MIC))
        XCTAssertEqual(s2.notes, [PendingNote(target: MIC, reason: .applied, issued: MIC)])
        XCTAssertNil(s2.session.pendingIn)
        XCTAssertTrue(observePending(s2.session, appeared, nowMs: 1500).action.isNoop)
    }

    func testRetryYieldsToManualChange() {                    // 10.8
        let s = beginPending(prev: nil, headsetWithoutMic(), kind: .jack, nowMs: 0).session
        var manual = headsetWithoutMic(changed: false)
        manual.defaultInput = USBIN
        manual.available.insert(MIC)
        let step = observePending(s, manual, nowMs: 800)
        XCTAssertTrue(step.action.isNoop)
        XCTAssertEqual(step.notes.map { $0.reason }, [.manual])
        XCTAssertTrue(step.session.inp.manual)
    }

    func testMissingOutputIsNeitherPendingNorIssued() {
        // BT output vanished while the combined output was not published yet:
        // output is native, so nothing is pending, retried, issued or failed.
        let start = RouteInputs(jack: .headphones, defaultOutput: BT, defaultInput: DMIC, defaultSysout: MIC,
                                available: [DMIC, MIC], local: local, jackChanged: false)
        let b = beginPending(prev: nil, start, kind: .jack, nowMs: 0)
        XCTAssertTrue(b.action.isNoop)
        XCTAssertFalse(b.session.hasPending)
        XCTAssertNil(b.session.nextDeadlineMs)
        var later = start
        later.available.insert(OUT)
        let o = observePending(b.session, later, nowMs: 1000)
        XCTAssertTrue(o.action.isNoop)
        XCTAssertTrue(o.notes.isEmpty)
    }
}

/// window is still applied within the start (15 s) or wake (5 s) bound.
final class PendingTargetTests: XCTestCase {
    private let local = resolveLocalDevices(layout88).devices
    private let all = Set(layout88.map { $0.uid })

    private func x(_ jack: JackState, out: UID?, inp: UID?, available: Set<UID>,
                   local l: LocalDevices? = nil) -> RouteInputs {
        RouteInputs(jack: jack, defaultOutput: out, defaultInput: inp, defaultSysout: out,
                    available: available, local: l ?? local, jackChanged: false)
    }

    func testBoundsMatchRequirements() {
        XCTAssertEqual(PendingBounds.ms(.start), 15_000)       // 12.1
        XCTAssertEqual(PendingBounds.ms(.wake), 5_000)         // 12.2
        XCTAssertEqual(PendingBounds.ms(.jack), 3_000)         // 10.14
    }

    func testLateDmicReplacesHeadsetMicPickedByMacOSAtLogin() {   // 12.1
        let early = all.subtracting([DMIC])
        let s = beginPending(prev: nil, x(.unplugged, out: OUT, inp: MIC, available: early),
                             kind: .start, nowMs: 0)
        XCTAssertTrue(s.action.isNoop)
        XCTAssertEqual(s.session.pendingIn, Pending(target: DMIC, deadlineMs: 15_000))
        // 6 s later: past the 3 s retry window, inside the login bound.
        let step = observePending(s.session, x(.unplugged, out: OUT, inp: MIC, available: all), nowMs: 6_000)
        XCTAssertEqual(step.action, CoordinatorAction(setInput: DMIC))
        XCTAssertEqual(step.session.inp.own, DMIC)
    }

    func testJackTransitionInsideLoginWindowKeepsWindow() {
        let early = all.subtracting([DMIC])
        let s0 = beginPending(prev: nil, x(.unknown, out: OUT, inp: MIC, available: early),
                              kind: .start, nowMs: 0).session
        let s1 = beginPending(prev: s0, x(.unplugged, out: OUT, inp: MIC, available: early),
                              kind: .jack, nowMs: 2_000).session
        XCTAssertEqual(s1.pendingIn?.deadlineMs, 15_000)
        XCTAssertEqual(observePending(s1, x(.unplugged, out: OUT, inp: MIC, available: all), nowMs: 9_000).action,
                       CoordinatorAction(setInput: DMIC))
    }

    func testNotAppliedAfterWakeDeadline() {                    // 12.2, 12.3
        let early = all.subtracting([DMIC])
        let s = beginPending(prev: nil, x(.unplugged, out: OUT, inp: MIC, available: early),
                             kind: .wake, nowMs: 100).session
        XCTAssertEqual(s.nextDeadlineMs, 5_100)
        let late = observePending(s, x(.unplugged, out: OUT, inp: MIC, available: all), nowMs: 5_100)
        XCTAssertTrue(late.action.isNoop)
        XCTAssertEqual(late.notes.map { $0.reason }, [.expired])
        let e = expirePending(s, nowMs: 5_100)
        XCTAssertEqual(e.notes.map { $0.reason }, [.expired])
        XCTAssertNil(e.session.nextDeadlineMs)
        XCTAssertTrue(expirePending(s, nowMs: 5_099).notes.isEmpty)
    }

    func testInputRoutedWhileOutputUnresolved() {
        // Only the two input devices are published at login: the output role
        // is unresolved, the headset mic is still routed, nothing is pending.
        let early = resolveLocalDevices(layout88.filter { $0.uid == MIC || $0.uid == DMIC })
        XCTAssertEqual(early.output, .notFound)
        let b = beginPending(prev: nil, x(.headset, out: nil, inp: DMIC, available: [MIC, DMIC],
                                          local: early.devices), kind: .start, nowMs: 0)
        XCTAssertEqual(b.action, CoordinatorAction(setInput: MIC))
        XCTAssertFalse(b.session.hasPending)
    }
}

/// notifications; they must not count as a Manual_Selection.
final class EchoSuppressionTests: XCTestCase {
    private let local = resolveLocalDevices(layout88).devices
    private let all = Set(layout88.map { $0.uid })

    private func x(_ jack: JackState, out: UID?, inp: UID?, available: Set<UID>? = nil) -> RouteInputs {
        RouteInputs(jack: jack, defaultOutput: out, defaultInput: inp, defaultSysout: out,
                    available: available ?? all, local: local, jackChanged: false)
    }

    func testOwnChangeIsRecordedAndItsEchoIsNotManual() {
        let b = beginPending(prev: nil, x(.headset, out: OUT, inp: DMIC), kind: .jack, nowMs: 0)
        XCTAssertEqual(b.action, CoordinatorAction(setInput: MIC))
        XCTAssertEqual(b.session.inp, Watch(seen: DMIC, own: MIC, manual: false))
        let echo = observePending(b.session, x(.headset, out: OUT, inp: MIC), nowMs: 20)
        XCTAssertEqual(echo.session.inp, Watch(seen: MIC, own: nil, manual: false))
        XCTAssertTrue(echo.action.isNoop)
    }

    func testChangeAfterEchoIsManual() {
        let b = beginPending(prev: nil, x(.headset, out: OUT, inp: DMIC), kind: .jack, nowMs: 0)
        let echo = observePending(b.session, x(.headset, out: OUT, inp: MIC), nowMs: 20)
        let user = observePending(echo.session, x(.headset, out: OUT, inp: USBIN), nowMs: 900)
        XCTAssertTrue(user.session.inp.manual)
        XCTAssertNil(user.session.inp.own)
    }

    func testOwnRepairEchoIsNotManual() {
        // A missing default input repaired by rule 1 on a CoreAudio
        // notification (the USB mic was unplugged).
        let s = beginPending(prev: nil, x(.unplugged, out: OUT, inp: USBIN), kind: .start, nowMs: 0).session
        let gone = observePending(s, x(.unplugged, out: OUT, inp: USBIN, available: all.subtracting([USBIN])),
                                  nowMs: 100)
        XCTAssertEqual(gone.action, CoordinatorAction(setInput: DMIC))
        XCTAssertEqual(gone.session.inp.own, DMIC)
        let echo = observePending(gone.session, x(.unplugged, out: OUT, inp: DMIC,
                                                  available: all.subtracting([USBIN])), nowMs: 120)
        XCTAssertFalse(echo.session.inp.manual)
        XCTAssertTrue(echo.action.isNoop)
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
        let local = resolveLocalDevices(layout88).devices
        func inputs(_ jack: JackState, _ input: UID) -> RouteInputs {
            RouteInputs(jack: jack, defaultOutput: nil, defaultInput: input, defaultSysout: nil,
                        available: Set(layout88.map { $0.uid }), local: local)
        }
        for before in [JackState.unplugged, .headphones, .headset] {
            for after in JackState.allCases {
                for selected in [MIC, DMIC, USBIN] {
                    let context = "\(before) -> \(after), selected \(selected)"
                    // Before sleep: automatic selection, then the user's choice.
                    var tracker = JackChangeTracker()
                    XCTAssertTrue(tracker.notification(before))
                    let start = beginPending(prev: nil, inputs(before, DMIC), kind: .jack, nowMs: 0)
                    let automatic = start.action.setInput ?? DMIC
                    let echo = observePending(start.session, inputs(before, automatic), nowMs: 100)
                    let slept = observePending(echo.session, inputs(before, selected), nowMs: 200).session
                    XCTAssertEqual(slept.inp.manual, selected != automatic, context)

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
                    XCTAssertEqual(step.action.setInput, expected, context)
                    if !changed { XCTAssertEqual(step.session.inp, slept.inp, context) }
                }
            }
        }
    }
}
