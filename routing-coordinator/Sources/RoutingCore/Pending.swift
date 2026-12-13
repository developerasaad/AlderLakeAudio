//
//  Pending.swift
//  RoutingCore
//
//  Swift mirror of tools/routing_pending.py (task 13.1, input-only since the
//  task 11.7 rework): the pending input target after a transition, and
//  Manual_Selection detection with echo suppression.
//  Tests/RoutingCoreTests/PendingVectorTests.swift replays every scenario the
//  Python model wrote to Fixtures/pending-vectors.json.
//
//  Input only (owner direction): output is native AppleHDA/macOS. Every
//  action is a CoordinatorAction (setInput only); there is no output watch
//  and no pending output, so an unresolved or missing output is neither
//  retried nor recorded as a failure.
//
//  A transition (beginPending: Jack_State change, start at login, wake)
//  records the input target the reducer chose but could not issue because
//  the device was not published yet. Every later non-transition evaluation
//  (observePending: a CoreAudio notification or a timed retry) treats the
//  input as if jackChanged were still true and issues its target when (a) no
//  Manual_Selection changed the default input since the transition and (b)
//  now < deadline. Deadlines: start 15 s (Req 12.1), wake 5 s (12.2), jack
//  3 s (10.14); a jack transition inside the window of the last start or wake
//  keeps that window. After the deadline, a manual change, or when the rules
//  no longer pick it, the target is dropped with a note the coordinator logs
//  once. EXPIRED is the reported failure state (12.3).
//
//  Echo suppression: the Watch remembers the UID the coordinator set
//  ("own"). The property notification that shows that UID is the
//  coordinator's own change, not a Manual_Selection. A change away from a
//  default that is no longer published (or from no default) is CoreAudio
//  picking a replacement, also not manual. Only a published default replaced
//  by another published device, not by the coordinator, is a Manual_Selection.
//
//  Pure, deterministic, total. Times are integer milliseconds on one
//  monotonic clock supplied by the caller.
//
//  Validates: Requirements 12.1, 12.2, 12.3, 10.8, 10.14, 12.7.
//
import Foundation
import JackAgentCore

public enum TransitionKind: String, Equatable {
    case start, wake, jack
}

public enum PendingBounds {
    /// Req 12.1: routing within 15 s after login (the LaunchAgent starts at login).
    public static let startMs = 15_000
    /// Req 12.2: routing within 5 s after wake.
    public static let wakeMs = 5_000
    /// Req 10.14: a jack transition's retry window.
    public static let jackMs = 3_000

    public static func ms(_ k: TransitionKind) -> Int {
        switch k {
        case .start: return startMs
        case .wake: return wakeMs
        case .jack: return jackMs
        }
    }
}

public enum DropReason: String, Equatable {
    case applied, reached, manual, expired, superseded
}

/// Manual-selection tracking for the default input since the last transition.
public struct Watch: Equatable {
    /// The default at the previous evaluation.
    public var seen: UID?
    /// The UID the coordinator set and has not observed yet.
    public var own: UID?
    /// A Manual_Selection changed the default input since the transition.
    public var manual: Bool

    public init(seen: UID?, own: UID? = nil, manual: Bool = false) {
        self.seen = seen
        self.own = own
        self.manual = manual
    }
}

public struct Pending: Equatable {
    /// The target chosen at the transition (for the log; re-derived on use).
    public let target: UID
    public let deadlineMs: Int

    public init(target: UID, deadlineMs: Int) {
        self.target = target
        self.deadlineMs = deadlineMs
    }
}

public struct PendingSession: Equatable {
    public var jack: JackState
    public var windowEndMs: Int
    public var inp: Watch
    public var pendingIn: Pending?

    public init(jack: JackState, windowEndMs: Int, inp: Watch, pendingIn: Pending? = nil) {
        self.jack = jack
        self.windowEndMs = windowEndMs
        self.inp = inp
        self.pendingIn = pendingIn
    }

    public var nextDeadlineMs: Int? { pendingIn?.deadlineMs }

    public var hasPending: Bool { pendingIn != nil }
}

/// A pending input target that was dropped; the coordinator logs each note once.
public struct PendingNote: Equatable {
    public let target: UID
    public let reason: DropReason
    public let issued: UID?

    public init(target: UID, reason: DropReason, issued: UID? = nil) {
        self.target = target
        self.reason = reason
        self.issued = issued
    }
}

public struct PendingStep: Equatable {
    public let action: CoordinatorAction
    public let session: PendingSession
    public let notes: [PendingNote]
}

/// Update `w` for the default `cur` seen now (mirrors `classify_change`).
public func classifyChange(_ w: Watch, cur: UID?, available: Set<UID>) -> Watch {
    if cur == w.seen { return w }
    if let own = w.own, cur == own {
        return Watch(seen: cur, own: nil, manual: w.manual)                 // echo
    }
    let systemPick = cur == nil || !available.contains(cur!)
        || w.seen == nil || !available.contains(w.seen!)
    return Watch(seen: cur, own: nil, manual: w.manual || !systemPick)
}

private func withOwn(_ w: Watch, _ issued: UID?) -> Watch {
    guard let i = issued else { return w }
    var v = w
    v.own = i
    return v
}

/// A Jack_State transition, start or wake (mirrors `begin`).
public func beginPending(prev: PendingSession?, _ inputs: RouteInputs,
                         kind: TransitionKind, nowMs: Int) -> PendingStep {
    var x = inputs
    x.jackChanged = true
    let action = coordinatorAction(x)
    let bound = PendingBounds.ms(kind)
    let windowEnd = kind == .jack ? (prev?.windowEndMs ?? nowMs) : nowMs + bound
    let deadline = max(nowMs + bound, windowEnd)

    var notes: [PendingNote] = []
    if let i = prev?.pendingIn { notes.append(PendingNote(target: i.target, reason: .superseded)) }
    let session = PendingSession(
        jack: x.jack, windowEndMs: windowEnd,
        inp: Watch(seen: x.defaultInput, own: action.setInput),
        pendingIn: unavailableInputTarget(x).map { Pending(target: $0, deadlineMs: deadline) })
    return PendingStep(action: action, session: session, notes: notes)
}

private func wantedInput(_ x: RouteInputs) -> UID {
    localTargets(x.jack, x.local).1 ?? fallbackTargets(x.jack, x.local).1
}

/// A non-transition evaluation: CoreAudio notification or timed retry
/// (mirrors `observe`).
public func observePending(_ s: PendingSession, _ inputs: RouteInputs, nowMs: Int) -> PendingStep {
    var x = inputs
    x.jackChanged = false
    var forcedX = x
    forcedX.jackChanged = true
    let base = coordinatorAction(x)
    let forced = coordinatorAction(forcedX)
    let still = unavailableInputTarget(forcedX)

    let w = classifyChange(s.inp, cur: x.defaultInput, available: x.available)
    let cur = x.defaultInput

    var notes: [PendingNote] = []
    var applied = false
    var kept: Pending?
    if let p = s.pendingIn {
        if nowMs >= p.deadlineMs {
            notes.append(PendingNote(target: p.target, reason: .expired))
        } else if x.jack != s.jack {
            notes.append(PendingNote(target: p.target, reason: .superseded))
        } else if let c = cur, x.available.contains(c), c == wantedInput(x) {
            notes.append(PendingNote(target: p.target, reason: .reached))
        } else if w.manual {
            notes.append(PendingNote(target: p.target, reason: .manual))
        } else if let i = forced.setInput {
            applied = true
            notes.append(PendingNote(target: p.target, reason: .applied, issued: i))
        } else if still != nil {
            kept = p
        } else {
            notes.append(PendingNote(target: p.target, reason: .superseded))
        }
    }

    let action = applied ? forced : base
    var next = s
    next.inp = withOwn(w, action.setInput)
    next.pendingIn = kept
    return PendingStep(action: action, session: next, notes: notes)
}

/// The deadline timer fired: drop the pending target if its deadline has
/// passed. Issues nothing (mirrors `expire`).
public func expirePending(_ s: PendingSession, nowMs: Int) -> PendingStep {
    guard let p = s.pendingIn, nowMs >= p.deadlineMs else {
        return PendingStep(action: .noChange, session: s, notes: [])
    }
    var next = s
    next.pendingIn = nil
    return PendingStep(action: .noChange, session: next,
                       notes: [PendingNote(target: p.target, reason: .expired)])
}
