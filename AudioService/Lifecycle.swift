// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
enum LifecycleTiming {
    /// Verb-client open attempts, ms after service start: 6 attempts, the last
    /// 8 s after start (the open deadline).
    static let verbOpenOffsetsMs: [Int] = [0, 500, 1_000, 2_000, 4_000, 8_000]

    /// Offset of open attempt `n` (1-based), nil past the bound.
    static func verbOpenOffsetMs(attempt n: Int) -> Int? {
        guard n >= 1, n <= verbOpenOffsetsMs.count else { return nil }
        return verbOpenOffsetsMs[n - 1]
    }

    static var verbOpenDeadlineMs: Int { verbOpenOffsetsMs[verbOpenOffsetsMs.count - 1] }

    /// Settle after kIOMessageSystemHasPoweredOn before the wake trigger.
    static let wakeSettleMs = 1_000
}
