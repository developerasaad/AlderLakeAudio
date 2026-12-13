// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// Tracks debounced state handoffs from the in-process jack observer.
public struct JackChangeTracker: Equatable {
    public private(set) var lastProcessed: JackState?
    public init() {}

    public mutating func notification(_ state: JackState) -> Bool {
        defer { lastProcessed = state }
        return state != lastProcessed
    }

    public mutating func lifecycle(_ state: JackState) -> Bool {
        lastProcessed = state
        return true
    }
}
