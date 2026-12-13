//
//  Coordinator.swift
//  MSIRoutingCoordinator
//
//  Wires the event sources to the pure reducer (RoutingCore.coordinatorAction,
//  the input part of reduceRoute, the Swift mirror of tools/routing.py) and
//  issues its default-INPUT changes.
//
//  Input only (task 11.7 rework, owner direction): output is native
//  AppleHDA/macOS, including the fallback when an external output
//  disappears. The coordinator never reads, sets or listens to the default
//  output or the default system output. The reducer's output rules are kept
//  for the Requirement 10 tests and vectors, and their result is dropped by
//  coordinatorAction. An unresolved output is not a failure.
//
//  Event sources, and the jackChanged flag each one passes to the reducer:
//
//    Jack_State notification (com.msi.jackagent.jackstate)
//        true iff the state differs from the last one processed (10.15)
//    CoreAudio property notification on the system object (default input,
//    device list, coreaudiod restart)
//        false: only a missing default input is repaired (10.7), a manual
//        choice of a local input is kept (10.8), and the coordinator's own
//        changes come back as no-ops
//    start (login, via launchd) and wake
//        true: the table is applied to the physical jack state (12.1, 12.2)
//
//  Events are coalesced into one evaluation per main-queue turn, so a burst of
//  CoreAudio notifications costs one snapshot (12.8). There is no polling.
//
//  Pending targets (task 13.1, RoutingCore/Pending.swift, the mirror of
//  tools/routing_pending.py): a transition records the input target that was
//  not published yet. A later CoreAudio notification (normally the
//  device-list change that publishes it) applies it as if jackChanged were
//  still true, unless a Manual_Selection changed the default input since the
//  transition or the deadline passed (start 15 s, wake 5 s, jack 3 s; a jack
//  transition in the start or wake window keeps that window). The
//  coordinator's own changes come back as property notifications; the "own"
//  UID in the Watch keeps them from counting as manual.
//
//  Timers, all one-shot and bounded (evidence/lifecycle-timing.md):
//    * retries after a transition with a pending target (10.14): at most 5,
//      at 0.5 s steps, all within 3 s;
//    * one deadline timer per transition with a pending target: drops what is
//      left and records the failure (12.3);
//    * one start-window report 15 s after start: logs once which input roles
//      or the Jack_State payload are still missing (12.3).
//
//  Validates: Requirements 10.2-10.4 / 10.6-10.8 (input direction),
//  10.11-10.15, 12.1-12.5, 12.8. Output (10.1-10.4, 10.7, 10.9 for output) is
//  native AppleHDA/macOS: an owner-directed divergence, see
//  evidence/routing-model.md.
//
import Foundation
import CoreAudio
import JackAgentCore
import RoutingCore

final class Coordinator {
    private let ca = CoreAudioSystem()
    private let jack = JackStateObserver()
    private let power = PowerNotifier()
    private var tracker = JackChangeTracker()
    private var jackState: JackState = .unknown

    private var evaluationQueued = false
    /// The transition the queued evaluation stands for, nil for CoreAudio
    /// notifications only. Precedence when coalesced: start > wake > jack.
    private var queuedKind: TransitionKind?
    private var queuedReasons: [String] = []

    /// Incremented by every transition; an older retry plan sees a different
    /// value and stops.
    private var retryGeneration = 0
    private(set) var recordedFailures = 0
    private var lastResolution: ResolvedLocal?

    /// Pending targets and manual-selection tracking since the last transition.
    private var session: PendingSession?
    private var transitionKind: TransitionKind = .start
    private var transitionAtMs = 0
    private var deadlineItem: DispatchWorkItem?
    private var windowItem: DispatchWorkItem?
    /// Set by stop(): no evaluation, timer or notification acts after it, so
    /// nothing queued before a SIGTERM sets a default afterwards (task 13.2).
    private var stopped = false

    /// One monotonic clock for the pending model and its timers.
    private let clockStart = DispatchTime.now()
    private func nowMs() -> Int {
        Int((DispatchTime.now().uptimeNanoseconds - clockStart.uptimeNanoseconds) / 1_000_000)
    }

    // MARK: - Lifecycle

    func start() {
        ca.onEvent = { [weak self] e in self?.coreAudioEvent(e) }
        ca.start()
        jack.onNotification = { [weak self] in self?.jackNotification() }
        jack.start()
        power.onWake = { [weak self] in self?.lifecycle(.wake) }
        power.start()
        Log.shared.event("routing coordinator started (event-driven; no polling, no audio stream)")
        lifecycle(.start)
    }

    /// Release every listener, observer and timer (Req 12.5). Idempotent.
    func stop() {
        guard !stopped else { return }
        stopped = true
        retryGeneration += 1
        deadlineItem?.cancel()
        deadlineItem = nil
        windowItem?.cancel()
        windowItem = nil
        jack.stop()
        ca.stop()
        power.stop()
        Log.shared.event("routing coordinator stopped; \(ca.listenerCount) CoreAudio listeners left, Jack_State " +
                         "observer and power notification removed")
    }

    // MARK: - Events

    private func coreAudioEvent(_ e: CAEvent) {
        guard !stopped else { return }
        if e == .serviceRestarted {
            // Registrations made before the restart are not trusted.
            ca.stop()
            ca.start()
            Log.shared.event("coreaudiod restarted; CoreAudio listeners re-registered")
        }
        queueEvaluation(kind: nil, reason: e.rawValue)
    }

    private static func describePayload(_ p: JackStatePayload?) -> String {
        guard let p = p else { return " (no jack agent payload)" }
        return " (seq \(p.sequence)" + (p.agentStatus.map { ", jack agent status \($0)" } ?? "") + ")"
    }

    private func jackNotification() {
        guard !stopped else { return }
        let (s, payload) = jack.currentState()
        let changed = tracker.notification(s)
        jackState = s
        Log.shared.event("Jack_State notification: \(s.rawValue)\(Coordinator.describePayload(payload)), " +
                         (changed ? "transition" : "repeat, no routing change"))
        queueEvaluation(kind: changed ? .jack : nil, reason: "jackState")
    }

    private func lifecycle(_ kind: TransitionKind) {
        guard !stopped else { return }
        let (s, payload) = jack.currentState()
        _ = tracker.lifecycle(s)
        jackState = s
        Log.shared.event("\(kind.rawValue): Jack_State \(s.rawValue)\(Coordinator.describePayload(payload)); " +
                         "applying the routing table")
        queueEvaluation(kind: kind, reason: kind.rawValue)
    }

    private static func rank(_ k: TransitionKind?) -> Int {
        switch k {
        case .start?: return 3
        case .wake?: return 2
        case .jack?: return 1
        case nil: return 0
        }
    }

    private func queueEvaluation(kind: TransitionKind?, reason: String) {
        if Coordinator.rank(kind) > Coordinator.rank(queuedKind) { queuedKind = kind }
        if !queuedReasons.contains(reason) { queuedReasons.append(reason) }
        guard !evaluationQueued else { return }
        evaluationQueued = true
        DispatchQueue.main.async { [weak self] in self?.evaluate() }
    }

    // MARK: - Evaluation

    private func currentInputs(jackChanged: Bool) -> RouteInputs {
        let snap = ca.snapshot()
        let resolved = resolveLocalDevices(snap.devices)
        if resolved != lastResolution {
            lastResolution = resolved
            Log.shared.event("input devices: headset mic \(Coordinator.describe(resolved.headsetMic)), " +
                             "DMIC \"\(LocalIdentity.dmicUID)\" " +
                             (snap.available.contains(LocalIdentity.dmicUID) ? "published" : "not published") +
                             "; output not managed (native AppleHDA/macOS)")
        }
        // The default output and system output are not read: the input
        // decision does not use them (tools/routing.py, coordinator_action).
        return RouteInputs(jack: jackState, defaultOutput: nil,
                           defaultInput: snap.defaultInput, defaultSysout: nil,
                           available: snap.available, local: resolved.devices,
                           jackChanged: jackChanged)
    }

    private func evaluate() {
        evaluationQueued = false
        guard !stopped else { return }
        let kind = queuedKind
        let reason = queuedReasons.joined(separator: "+")
        queuedKind = nil
        queuedReasons.removeAll()

        let x = currentInputs(jackChanged: kind != nil)
        let now = nowMs()
        if let k = kind {
            transition(k, x, now: now, reason: reason)
        } else if let s = session {
            observe(s, x, now: now, reason: reason)
        } else {
            // Only before the start transition has been evaluated.
            apply(coordinatorAction(x), x, reason: reason)
        }
    }

    /// A Jack_State transition, start or wake (tools/routing_pending.begin).
    private func transition(_ k: TransitionKind, _ x: RouteInputs, now: Int, reason: String) {
        let step = beginPending(prev: session, x, kind: k, nowMs: now)
        log(step.notes, x)
        session = step.session
        transitionKind = k
        transitionAtMs = now
        apply(step.action, x, reason: reason)

        retryGeneration += 1
        deadlineItem?.cancel()
        deadlineItem = nil
        if k != .jack {
            windowItem?.cancel()
            windowItem = nil
        }
        if k == .start { scheduleWindowReport(atMs: step.session.windowEndMs) }

        guard let p = step.session.pendingIn else { return }
        let deadline = p.deadlineMs
        Log.shared.event("input target \"\(p.target)\" not published yet; retrying up to " +
                         "\(RetryPolicy.maxAttempts) times within \(RetryPolicy.windowSeconds) s and on " +
                         "every CoreAudio notification until \(deadline - now) ms from now")
        scheduleRetry(attempt: 1, planStart: .now(), generation: retryGeneration)
        scheduleDeadline(atMs: deadline)
    }

    /// A CoreAudio notification or a timed retry (tools/routing_pending.observe).
    private func observe(_ s: PendingSession, _ x: RouteInputs, now: Int, reason: String) {
        let step = observePending(s, x, nowMs: now)
        if step.session.inp.manual && !s.inp.manual {
            Log.shared.event("Manual_Selection of the default input: \"\(x.defaultInput ?? "none")\"; " +
                             "kept until the next Jack_State transition (10.8)")
        }
        log(step.notes, x)
        session = step.session
        apply(step.action, x, reason: reason)
        if !step.session.hasPending {
            deadlineItem?.cancel()
            deadlineItem = nil
        }
    }

    // MARK: - Pending-target log (each note once)

    private func log(_ notes: [PendingNote], _ x: RouteInputs) {
        for n in notes {
            let d = "input"
            let cur = x.defaultInput ?? "none"
            switch n.reason {
            case .applied:
                Log.shared.event("\(d) target \"\(n.issued ?? n.target)\" is published; applying it " +
                                 "\(nowMs() - transitionAtMs) ms after the \(transitionKind.rawValue) transition")
            case .reached:
                Log.shared.event("\(d) default is already the target \"\(cur)\"; pending target done")
            case .manual:
                Log.shared.event("\(d) pending target \"\(n.target)\" dropped: a Manual_Selection " +
                                 "changed the default to \"\(cur)\" (10.8)")
            case .superseded:
                Log.shared.event("\(d) pending target \"\(n.target)\" dropped: superseded " +
                                 "(new transition, or the rules no longer pick it; default \"\(cur)\")")
            case .expired:
                recordedFailures += 1
                Log.shared.error("routing failure: \(d) target \"\(n.target)\" was not published within " +
                                 "\(PendingBounds.ms(transitionKind)) ms of the \(transitionKind.rawValue) " +
                                 "transition; keeping \"\(cur)\" (failures so far: \(recordedFailures))")
            }
        }
    }

    // MARK: - Bounded timers (Req 10.14, 12.3)

    private func scheduleRetry(attempt: Int, planStart: DispatchTime, generation: Int) {
        guard let delay = RetryPolicy.delay(forAttempt: attempt) else { return }
        DispatchQueue.main.asyncAfter(deadline: planStart + delay) { [weak self] in
            self?.retry(attempt: attempt, planStart: planStart, generation: generation)
        }
    }

    private func retry(attempt: Int, planStart: DispatchTime, generation: Int) {
        // A newer transition owns the routing now, or nothing is pending.
        guard generation == retryGeneration, let s = session, s.hasPending else { return }
        observe(s, currentInputs(jackChanged: false), now: nowMs(),
                reason: "retry \(attempt)/\(RetryPolicy.maxAttempts)")
        guard let after = session, after.hasPending else { return }
        if attempt >= RetryPolicy.maxAttempts {
            Log.shared.event("target still not published after \(RetryPolicy.maxAttempts) retries in " +
                             "\(RetryPolicy.windowSeconds) s (10.14); waiting for a CoreAudio notification " +
                             "until the deadline in \(max(0, (after.nextDeadlineMs ?? 0) - nowMs())) ms")
            return
        }
        scheduleRetry(attempt: attempt + 1, planStart: planStart, generation: generation)
    }

    private func scheduleDeadline(atMs ms: Int) {
        deadlineItem?.cancel()
        let item = DispatchWorkItem { [weak self] in self?.deadlineReached() }
        deadlineItem = item
        DispatchQueue.main.asyncAfter(deadline: clockStart + .milliseconds(ms), execute: item)
    }

    private func deadlineReached() {
        deadlineItem = nil
        guard !stopped else { return }
        guard let s = session else { return }
        let step = expirePending(s, nowMs: nowMs())
        let x = currentInputs(jackChanged: false)
        log(step.notes, x)
        session = step.session
        // expirePending drops every target whose deadline has passed, so a
        // remaining one has a later deadline: at most one more timer.
        if let next = step.session.nextDeadlineMs { scheduleDeadline(atMs: next) }
    }

    /// One report at the end of the start window (15 s after start): which
    /// local roles or the Jack_State payload are still missing (12.3).
    /// Routing continues on CoreAudio notifications afterwards.
    private func scheduleWindowReport(atMs ms: Int) {
        windowItem?.cancel()
        let item = DispatchWorkItem { [weak self] in self?.windowReport() }
        windowItem = item
        DispatchQueue.main.asyncAfter(deadline: clockStart + .milliseconds(ms), execute: item)
    }

    private func windowReport() {
        windowItem = nil
        guard !stopped else { return }
        let snap = ca.snapshot()
        let r = resolveLocalDevices(snap.devices)
        let (state, payload) = jack.currentState()
        var missing: [String] = []
        if payload == nil || state == .unknown {
            missing.append("Jack_State is \(state.rawValue)\(Coordinator.describePayload(payload))")
        }
        if case .found = r.headsetMic {} else { missing.append("headset mic \(Coordinator.describe(r.headsetMic))") }
        if !snap.available.contains(LocalIdentity.dmicUID) { missing.append("DMIC not published") }
        let s = PendingBounds.startMs / 1000
        if missing.isEmpty {
            Log.shared.event("start window (\(s) s) closed: input roles resolved, Jack_State \(state.rawValue)")
        } else {
            recordedFailures += 1
            Log.shared.error("start window (\(s) s) closed with: \(missing.joined(separator: "; ")). " +
                             "A missing default input is still repaired on CoreAudio notifications " +
                             "(failures so far: \(recordedFailures))")
        }
    }

    // MARK: - Issue

    /// Issue a CoordinatorAction: the default input only. The type has no
    /// output field, and CoreAudioSystem has no output setter.
    private func apply(_ a: CoordinatorAction, _ x: RouteInputs, reason: String) {
        let state = "jack=\(x.jack.rawValue) changed=\(x.jackChanged) in=\(x.defaultInput ?? "none")"
        guard let i = a.setInput else {
            Log.shared.info("[\(reason)] no change (\(state))")
            return
        }
        Log.shared.event("[\(reason)] \(state) -> input=\(i)")
        ca.setDefaultInput(uid: i)
    }

    private static func describe(_ r: RoleResolution) -> String {
        switch r {
        case let .found(u): return "\"\(u)\""
        case .notFound: return "not found"
        case let .ambiguous(us): return "ambiguous (\(us.joined(separator: ", ")))"
        }
    }

    // MARK: - Dry run (`status` command)

    private static func fourCCString(_ v: UInt32) -> String {
        String(decoding: [24, 16, 8, 0].map { UInt8((v >> UInt32($0)) & 0xff) }, as: UTF8.self)
    }

    /// Print what the coordinator sees and would do. Sets nothing, and reads
    /// no output default.
    static func printStatus() {
        let ca = CoreAudioSystem()
        let snap = ca.snapshot()
        let resolved = resolveLocalDevices(snap.devices)
        let (state, payload) = JackStateObserver().currentState()
        let dmicPublished = snap.devices.contains { $0.uid == LocalIdentity.dmicUID && $0.hasInputStreams }
        print("MSIRoutingCoordinator \(coordinatorVersion): input-only")
        print("output: NOT MANAGED (native AppleHDA/macOS). The coordinator never sets, reads or listens to " +
              "the default output or the default system output, and never retries an output.")
        print("Jack_State: \(state.rawValue)" + (payload.map { " (payload seq \($0.sequence))" } ?? " (no payload)"))
        print("default input: \(snap.defaultInput ?? "none")")
        print("input roles: headset mic \(Coordinator.describe(resolved.headsetMic)); " +
              "DMIC \"\(LocalIdentity.dmicUID)\" \(dmicPublished ? "published" : "not published")")
        print("AppleHDA output (informational, never set): \(Coordinator.describe(resolved.output))")
        for d in snap.devices.sorted(by: { $0.uid < $1.uid }) {
            let loc = resolved.devices.locality(d.uid)?.rawValue ?? "?"
            let src = d.outputDataSources.isEmpty ? "" :
                " outDataSources=[\(d.outputDataSources.map(Coordinator.fourCCString).joined(separator: ","))]"
            print("  [\(loc)] \(d.uid) in=\(d.hasInputStreams) out=\(d.hasOutputStreams)\(src)")
        }
        print("pending-target bounds: start \(PendingBounds.startMs) ms, wake \(PendingBounds.wakeMs) ms, " +
              "jack \(PendingBounds.jackMs) ms; retries \(RetryPolicy.maxAttempts) within \(RetryPolicy.windowSeconds) s")
        func row(_ j: JackState, _ jc: Bool) -> String {
            let x = RouteInputs(jack: j, defaultOutput: nil, defaultInput: snap.defaultInput, defaultSysout: nil,
                                available: snap.available, local: resolved.devices, jackChanged: jc)
            return "input=\(coordinatorAction(x).setInput ?? "-") retry=\(unavailableInputTarget(x) ?? "-")"
        }
        print("now (Jack_State \(state.rawValue)): jackChanged=true: \(row(state, true)); " +
              "jackChanged=false: \(row(state, false))")
        print("on a transition to (jackChanged=true, current default input):")
        for j in [JackState.unplugged, .headphones, .headset, .unknown] {
            print("  \(j.rawValue): \(row(j, true)); output: no action")
        }
    }
}
