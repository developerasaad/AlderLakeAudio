// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
public struct LogRateLimiter {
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
