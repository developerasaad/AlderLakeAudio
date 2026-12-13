//
//  LogRateLimiter.swift
//  JackAgentCore
//
//  Rate limit for the agents' log lines (task 13.2, Requirement 12.4): a
//  message key (normally the full message text) is written at most once per
//  60 s. The next written line of that key reports how many were dropped.
//  Used by MSIJackAgent's and MSIRoutingCoordinator's Log, which apply it to
//  every line, lifecycle lines included.
//
//  Pure and clock-injected (the caller passes monotonic seconds), so the rule
//  is unit-tested (LogRateLimiterTests). Bounded memory: at most `capacity`
//  keys are remembered. When a new key arrives and the table is full, keys
//  whose 60 s window has passed are dropped first (nothing would be limited
//  by them), then the key written longest ago. Evicting a key whose window is
//  still open can let it through early; that needs more than `capacity`
//  distinct messages within 60 s.
//
//  Validates: Requirements 12.4, 12.5 (no unbounded growth).
//
import Foundation

public struct LogRateLimiter {
    /// Minimum interval between two written lines of one key (Req 12.4).
    public static let intervalSeconds: Double = 60

    public struct Decision: Equatable {
        /// Write the line now.
        public let emit: Bool
        /// Lines of this key dropped since its last written line.
        public let suppressed: Int
    }

    public let capacity: Int
    private var entries: [String: (last: Double, suppressed: Int)] = [:]
    public private(set) var evictions = 0

    public init(capacity: Int = 256) {
        precondition(capacity > 0, "capacity must be positive")
        self.capacity = capacity
    }

    /// Keys currently remembered (never more than `capacity`).
    public var count: Int { entries.count }

    public mutating func check(_ key: String, now: Double) -> Decision {
        if var e = entries[key] {
            // A clock that moves backwards re-allows the key.
            if now >= e.last, now - e.last < LogRateLimiter.intervalSeconds {
                e.suppressed += 1
                entries[key] = e
                return Decision(emit: false, suppressed: 0)
            }
            entries[key] = (now, 0)
            return Decision(emit: true, suppressed: e.suppressed)
        }
        if entries.count >= capacity {
            entries = entries.filter { now >= $0.value.last && now - $0.value.last < LogRateLimiter.intervalSeconds }
            if entries.count >= capacity, let oldest = entries.min(by: { $0.value.last < $1.value.last })?.key {
                entries.removeValue(forKey: oldest)
                evictions += 1
            }
        }
        entries[key] = (now, 0)
        return Decision(emit: true, suppressed: 0)
    }
}
