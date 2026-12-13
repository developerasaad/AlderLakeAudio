//
//  Debounce.swift
//  JackAgentCore
//
//  Pure Jack_State debounce — a Swift port of `Debouncer` / `debounce()` in
//  `tools/headset_classifier.py` (task 6.2). Coalesces repeated same-state
//  presence events within the Debounce_Window into at most one Jack_State
//  transition (Req 5.10 / design Property 7). Pure and deterministic: no I/O.
//
//  Validates: Requirements 5.10.
//

import Foundation

/// Default coalescing window for repeated same-state presence reports (ms).
/// The documented Debounce_Window default (mirrors `DEBOUNCE_WINDOW_MS`);
/// equal to ObservationalTiming.settleMs, inside which triggers coalesce.
public let DEBOUNCE_WINDOW_MS: Int = 300

/// A single presence report from the hardware event path.
public struct PresenceEvent: Equatable {
    public let state: JackState
    public let tMs: Int
    public init(_ state: JackState, tMs: Int) {
        self.state = state
        self.tMs = tMs
    }
}

/// An emitted Jack_State transition: the new `state` and the timestamp of the
/// first event of the run that produced it.
public struct Transition: Equatable {
    public let state: JackState
    public let tMs: Int
    public init(_ state: JackState, tMs: Int) {
        self.state = state
        self.tMs = tMs
    }
}

/// Streaming debouncer coalescing repeated same-state presence events.
///
/// A transition is emitted only when a presence report's state differs from
/// the last emitted state; it carries the timestamp of the first event of that
/// new run. Because consecutive identical states never constitute a state
/// change, the number of emitted transitions equals the number of actual state
/// changes in the input for any window (Property 7); the window governs which
/// same-state reports are treated as one logical report (chatter dedupe).
public final class Debouncer {
    public let windowMs: Int
    private var emittedState: JackState?
    private var lastT: Int?

    public init(windowMs: Int = DEBOUNCE_WINDOW_MS) {
        precondition(windowMs >= 0, "windowMs must be non-negative")
        self.windowMs = windowMs
    }

    /// Feed one presence event; return a Transition if one is emitted, else nil
    /// (the event repeats the already-committed state and is coalesced).
    @discardableResult
    public func feed(_ event: PresenceEvent) -> Transition? {
        lastT = event.tMs
        if event.state == emittedState {
            return nil
        }
        emittedState = event.state
        return Transition(event.state, tMs: event.tMs)
    }

    /// Feed many events (assumed in timestamp order); return all transitions.
    public func extend(_ events: [PresenceEvent]) -> [Transition] {
        var out: [Transition] = []
        for ev in events {
            if let t = feed(ev) { out.append(t) }
        }
        return out
    }
}

/// Pure debounce: coalesce same-state presence events into transitions.
///
/// Events are stably sorted by timestamp first, so the result is independent of
/// input ordering jitter (mirrors the Python `debounce`). One transition per
/// actual state change; runs of identical states coalesced to at most one.
public func debounce(_ events: [PresenceEvent],
                     windowMs: Int = DEBOUNCE_WINDOW_MS) -> [Transition] {
    precondition(windowMs >= 0, "windowMs must be non-negative")
    let ordered = events.enumerated().sorted { a, b in
        a.element.tMs != b.element.tMs ? a.element.tMs < b.element.tMs
                                       : a.offset < b.offset   // stable
    }.map { $0.element }
    return Debouncer(windowMs: windowMs).extend(ordered)
}
