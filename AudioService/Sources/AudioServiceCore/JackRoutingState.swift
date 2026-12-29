// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// The last known Jack_State, as routing sees it. Jack events and the reads at
/// start and after wake all report here, so automatic selection runs only when
/// the jack differs from what was last known. A manual selection otherwise
/// stays, including across sleep.
public struct JackChangeTracker: Equatable {
    /// `.unknown` until a read succeeds; a failed read never replaces a state.
    public private(set) var lastKnown: JackState = .unknown

    public init() {}

    /// True when routing must apply automatic input selection for `state`.
    public mutating func notification(_ state: JackState) -> Bool {
        guard state != .unknown, state != lastKnown else { return false }
        lastKnown = state
        return true
    }
}
