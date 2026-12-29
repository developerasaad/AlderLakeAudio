// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
import CoreAudio
import AudioServiceCore

/// Coordinates one authoritative jack state with CoreAudio default-input routing.
final class RoutingController {
    private let ca = CoreAudioSystem()
    private var tracker = JackChangeTracker()
    private var jackState: JackState { tracker.lastKnown }

    private var evaluationQueued = false
    /// The transition the queued evaluation stands for, nil for CoreAudio
    /// notifications only. Precedence when coalesced: start > jack.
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
    /// Set by stop(): no evaluation, timer or notification acts after it.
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
        Log.shared.event("input routing started (event-driven; no polling, no audio stream)")
        queueEvaluation(kind: .start, reason: TransitionKind.start.rawValue)
    }

    func stop() {
        guard !stopped else { return }
        stopped = true
        retryGeneration += 1
        deadlineItem?.cancel()
        deadlineItem = nil
        windowItem?.cancel()
        windowItem = nil
        ca.stop()
        Log.shared.event("routing controller stopped; \(ca.listenerCount) CoreAudio listeners left")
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

    /// Receives every classification from JackObserver, including the one after
    /// wake. Wake has no routing step of its own.
    func jackStateDidChange(_ state: JackState) {
        guard !stopped else { return }
        let changed = tracker.notification(state)
        Log.shared.event("jack state: \(state.rawValue), " +
                         (changed ? "transition" : "no transition (last known \(jackState.rawValue))"))
        queueEvaluation(kind: changed ? .jack : nil, reason: "jackState")
    }

    private static func rank(_ k: TransitionKind?) -> Int {
        switch k {
        case .start?: return 2
        case .jack?: return 1
        case nil: return 0
        }
    }

    private func queueEvaluation(kind: TransitionKind?, reason: String) {
        if RoutingController.rank(kind) > RoutingController.rank(queuedKind) { queuedKind = kind }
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
            Log.shared.event("input devices: headset mic \(RoutingController.describe(resolved.headsetMic)), " +
                             "internal mic \(RoutingController.describe(resolved.internalMic))" +
                             "; output not managed (native AppleHDA/macOS)")
        }
        return RouteInputs(jack: jackState, defaultInput: snap.defaultInput,
                           available: snap.available, roles: resolved.roles,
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
            apply(inputToSet(x), x, reason: reason)
        }
    }

    /// Apply a physical state transition or the startup state.
    private func transition(_ k: TransitionKind, _ x: RouteInputs, now: Int, reason: String) {
        let step = beginPending(prev: session, x, kind: k, nowMs: now)
        log(step.note, x)
        session = step.session
        transitionKind = k
        transitionAtMs = now
        apply(step.setInput, x, reason: reason)

        retryGeneration += 1
        deadlineItem?.cancel()
        deadlineItem = nil
        if k == .start { scheduleWindowReport(atMs: step.session.windowEndMs) }

        guard let p = step.session.pending else { return }
        let deadline = p.deadlineMs
        Log.shared.event("input target \"\(p.target)\" not published yet; retrying up to " +
                         "\(RetryPolicy.maxAttempts) times within \(RetryPolicy.windowSeconds) s and on " +
                         "every CoreAudio notification until \(deadline - now) ms from now")
        scheduleRetry(attempt: 1, planStart: .now(), generation: retryGeneration)
        scheduleDeadline(atMs: deadline)
    }

    /// Re-evaluate a pending route after a CoreAudio notification or bounded retry.
    private func observe(_ s: PendingSession, _ x: RouteInputs, now: Int, reason: String) {
        let step = observePending(s, x, nowMs: now)
        if step.session.watch.manual && !s.watch.manual {
            Log.shared.event("manual selection of the default input: \"\(x.defaultInput ?? "none")\"; " +
                             "kept until the next Jack_State transition")
        }
        log(step.note, x)
        session = step.session
        apply(step.setInput, x, reason: reason)
        if step.session.pending == nil {
            deadlineItem?.cancel()
            deadlineItem = nil
        }
    }

    // MARK: - Pending-target log (each note once)

    private func log(_ note: PendingNote?, _ x: RouteInputs) {
        guard let n = note else { return }
        let cur = x.defaultInput ?? "none"
        switch n.reason {
        case .applied:
            Log.shared.event("input target \"\(n.issued ?? n.target)\" is published; applying it " +
                             "\(nowMs() - transitionAtMs) ms after the \(transitionKind.rawValue) transition")
        case .reached:
            Log.shared.event("input default is already the target \"\(cur)\"; pending target done")
        case .manual:
            Log.shared.event("input pending target \"\(n.target)\" dropped: a manual selection " +
                             "changed the default to \"\(cur)\"")
        case .superseded:
            Log.shared.event("input pending target \"\(n.target)\" dropped: superseded " +
                             "(new transition, or the rules no longer pick it; default \"\(cur)\")")
        case .expired:
            recordedFailures += 1
            Log.shared.error("routing failure: input target \"\(n.target)\" was not published within " +
                             "\(PendingBounds.ms(transitionKind)) ms of the \(transitionKind.rawValue) " +
                             "transition; keeping \"\(cur)\" (failures so far: \(recordedFailures))")
        }
    }

    private func scheduleRetry(attempt: Int, planStart: DispatchTime, generation: Int) {
        guard let delay = RetryPolicy.delay(forAttempt: attempt) else { return }
        DispatchQueue.main.asyncAfter(deadline: planStart + delay) { [weak self] in
            self?.retry(attempt: attempt, planStart: planStart, generation: generation)
        }
    }

    private func retry(attempt: Int, planStart: DispatchTime, generation: Int) {
        // A newer transition owns the routing now, or nothing is pending.
        guard generation == retryGeneration, let s = session, s.pending != nil else { return }
        observe(s, currentInputs(jackChanged: false), now: nowMs(),
                reason: "retry \(attempt)/\(RetryPolicy.maxAttempts)")
        guard let pending = session?.pending else { return }
        if attempt >= RetryPolicy.maxAttempts {
            Log.shared.event("target still not published after \(RetryPolicy.maxAttempts) retries in " +
                             "\(RetryPolicy.windowSeconds) s; waiting for a CoreAudio notification " +
                             "until the deadline in \(max(0, pending.deadlineMs - nowMs())) ms")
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
        log(step.note, x)
        session = step.session
        // A target still pending has a later deadline: time it again.
        if let next = step.session.pending?.deadlineMs { scheduleDeadline(atMs: next) }
    }

    /// One report at the end of the start window (15 s after start): which
    /// input roles or the Jack_State are still missing.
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
        let state = jackState
        var missing: [String] = []
        if state == .unknown {
            missing.append("jack state is Unknown")
        }
        if case .found = r.headsetMic {} else { missing.append("headset mic \(RoutingController.describe(r.headsetMic))") }
        if case .found = r.internalMic {} else { missing.append("internal mic \(RoutingController.describe(r.internalMic))") }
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

    /// Set the default input, the only thing AudioService changes;
    /// CoreAudioSystem has no output setter.
    private func apply(_ input: UID?, _ x: RouteInputs, reason: String) {
        let state = "jack=\(x.jack.rawValue) changed=\(x.jackChanged) in=\(x.defaultInput ?? "none")"
        guard let i = input else {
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

    /// Print what AudioService sees and would do. Sets nothing, and reads
    /// no output default.
    static func printStatus() {
        let ca = CoreAudioSystem()
        let snap = ca.snapshot()
        let resolved = resolveLocalDevices(snap.devices)
        let state: JackState = .unknown
        print("AudioService routing diagnostic: input-only")
        print("output: NOT MANAGED (native AppleHDA/macOS). AudioService never sets, reads or listens to " +
              "the default output or the default system output, and never retries an output.")
        print("jack state: \(state.rawValue) (available only in the running service)")
        print("default input: \(snap.defaultInput ?? "none")")
        print("input roles: headset mic \(RoutingController.describe(resolved.headsetMic)); " +
              "internal mic \(RoutingController.describe(resolved.internalMic))")
        print("AppleHDA output (informational, never set): \(RoutingController.describe(resolved.output))")
        for d in snap.devices.sorted(by: { $0.uid < $1.uid }) {
            let loc = resolved.roles.builtIn.contains(d.uid) ? "Local" : "External"
            let src = d.outputDataSources.isEmpty ? "" :
                " outDataSources=[\(d.outputDataSources.map(RoutingController.fourCCString).joined(separator: ","))]"
            let inputSrc = d.inputDataSources.isEmpty ? "" :
                " inDataSources=[\(d.inputDataSources.map(RoutingController.fourCCString).joined(separator: ","))]"
            print("  [\(loc)] \(d.uid) in=\(d.hasInputStreams) out=\(d.hasOutputStreams)\(src)\(inputSrc)")
        }
        print("pending-target bounds: start \(PendingBounds.startMs) ms, " +
              "jack \(PendingBounds.jackMs) ms; retries \(RetryPolicy.maxAttempts) within \(RetryPolicy.windowSeconds) s")
        func row(_ j: JackState, _ jc: Bool) -> String {
            let x = RouteInputs(jack: j, defaultInput: snap.defaultInput,
                                available: snap.available, roles: resolved.roles, jackChanged: jc)
            return "input=\(inputToSet(x) ?? "-") retry=\(unavailableInputTarget(x) ?? "-")"
        }
        print("now (Jack_State \(state.rawValue)): jackChanged=true: \(row(state, true)); " +
              "jackChanged=false: \(row(state, false))")
        print("on a transition to (jackChanged=true, current default input):")
        for j in [JackState.unplugged, .headphones, .headset, .unknown] {
            print("  \(j.rawValue): \(row(j, true)); output: no action")
        }
    }
}
