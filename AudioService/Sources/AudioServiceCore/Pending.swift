// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// What caused a routing transition.
public enum TransitionKind: String, Equatable {
    case start, jack
}

/// How long a target that is not published yet stays pending.
public enum PendingBounds {
    public static let startMs = 15_000
    public static let jackMs = 3_000

    public static func ms(_ k: TransitionKind) -> Int {
        switch k {
        case .start: return startMs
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
    /// The UID AudioService set and has not observed yet.
    public var own: UID?
    /// A manual selection changed the default input since the transition.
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
    public var watch: Watch
    public var pending: Pending?

    public init(jack: JackState, windowEndMs: Int, watch: Watch, pending: Pending? = nil) {
        self.jack = jack
        self.windowEndMs = windowEndMs
        self.watch = watch
        self.pending = pending
    }
}

/// A pending input target that was dropped; RoutingController logs it once.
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
    /// The default input to set, or nil.
    public let setInput: UID?
    public let session: PendingSession
    public let note: PendingNote?
}

/// Update `w` for the default `cur` seen now.
public func classifyChange(_ w: Watch, cur: UID?, available: Set<UID>) -> Watch {
    if cur == w.seen { return w }
    if let own = w.own, cur == own {
        return Watch(seen: cur, own: nil, manual: w.manual)                 // echo
    }
    let systemPick = cur == nil || !available.contains(cur!)
        || w.seen == nil || !available.contains(w.seen!)
    return Watch(seen: cur, own: nil, manual: w.manual || !systemPick)
}

/// A Jack_State transition or the start.
public func beginPending(prev: PendingSession?, _ inputs: RouteInputs,
                         kind: TransitionKind, nowMs: Int) -> PendingStep {
    var x = inputs
    x.jackChanged = true
    let setInput = inputToSet(x)

    let bound = PendingBounds.ms(kind)
    let windowEnd = kind == .jack ? (prev?.windowEndMs ?? nowMs) : nowMs + bound
    let deadline = max(nowMs + bound, windowEnd)

    let session = PendingSession(
        jack: x.jack, windowEndMs: windowEnd,
        watch: Watch(seen: x.defaultInput, own: setInput),
        pending: unavailableInputTarget(x).map { Pending(target: $0, deadlineMs: deadline) })
    let note = prev?.pending.map { PendingNote(target: $0.target, reason: .superseded) }
    return PendingStep(setInput: setInput, session: session, note: note)
}

/// A non-transition evaluation: CoreAudio notification or timed retry.
public func observePending(_ s: PendingSession, _ inputs: RouteInputs, nowMs: Int) -> PendingStep {
    var x = inputs
    x.jackChanged = false
    var forcedX = x
    forcedX.jackChanged = true
    var w = classifyChange(s.watch, cur: x.defaultInput, available: x.available)

    let cur = x.defaultInput
    var note: PendingNote?
    var applied: UID?
    var kept: Pending?

    if let p = s.pending {
        if nowMs >= p.deadlineMs {
            note = PendingNote(target: p.target, reason: .expired)
        } else if x.jack != s.jack {
            note = PendingNote(target: p.target, reason: .superseded)
        } else if let c = cur, x.available.contains(c), c == builtInTarget(x) {
            note = PendingNote(target: p.target, reason: .reached)
        } else if w.manual {
            note = PendingNote(target: p.target, reason: .manual)
        } else if let i = inputToSet(forcedX) {
            applied = i
            note = PendingNote(target: p.target, reason: .applied, issued: i)
        } else if unavailableInputTarget(forcedX) != nil {
            kept = p
        } else {
            note = PendingNote(target: p.target, reason: .superseded)
        }
    }

    let setInput = applied ?? inputToSet(x)
    if let i = setInput { w.own = i }
    var next = s
    next.watch = w
    next.pending = kept
    return PendingStep(setInput: setInput, session: next, note: note)
}

/// The deadline timer fired: drop the pending target if its deadline has
/// passed. Sets nothing.
public func expirePending(_ s: PendingSession, nowMs: Int) -> PendingStep {
    guard let p = s.pending, nowMs >= p.deadlineMs else {
        return PendingStep(setInput: nil, session: s, note: nil)
    }
    var next = s
    next.pending = nil
    return PendingStep(setInput: nil, session: next,
                       note: PendingNote(target: p.target, reason: .expired))
}
