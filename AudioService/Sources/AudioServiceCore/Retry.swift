//
//  Retry.swift
//  RoutingCore
//
//  Timed retries for a target input Local_Device that is not yet available
//  after a transition (Req 10.14): at most 5 attempts, all within 3 s. Pure;
//  the coordinator owns the timers. Input only: the coordinator never
//  retries or sets an output (task 11.7 rework).
//
//  Task 13.1 moved the decision of each attempt into Pending.swift: an
//  attempt is an observePending call, the same as a CoreAudio device-list
//  notification. It issues the target only if no Manual_Selection changed
//  that default since the transition and the deadline has not passed; a
//  change made by CoreAudio because the old default disappeared, or the echo
//  of the coordinator's own change, does not count as manual. The retries end
//  after 5 attempts; the pending target itself stays until its deadline
//  (start 15 s, wake 5 s, jack 3 s), so a device that is published later is
//  still selected on its device-list notification. At the deadline the
//  coordinator records the failure (12.3).
//
//  Validates: Requirements 10.14, 12.3.
//
import Foundation

public enum RetryPolicy {
    /// Req 10.14: at most 5 retries ...
    public static let maxAttempts = 5
    /// ... within 3 seconds.
    public static let windowSeconds = 3.0
    /// Spacing between attempts: 0.5, 1.0, 1.5, 2.0, 2.5 s after the transition.
    public static let intervalSeconds = 0.5

    /// Delay from the transition to attempt `n` (1-based), nil past the bound.
    public static func delay(forAttempt n: Int) -> Double? {
        guard n >= 1, n <= maxAttempts else { return nil }
        return Double(n) * intervalSeconds
    }
}
