// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
enum RetryPolicy {
    static let maxAttempts = 5
    /// ... within 3 seconds.
    static let windowSeconds = 3.0
    /// Spacing between attempts: 0.5, 1.0, 1.5, 2.0, 2.5 s after the transition.
    static let intervalSeconds = 0.5

    /// Delay from the transition to attempt `n` (1-based), nil past the bound.
    static func delay(forAttempt n: Int) -> Double? {
        guard n >= 1, n <= maxAttempts else { return nil }
        return Double(n) * intervalSeconds
    }
}
