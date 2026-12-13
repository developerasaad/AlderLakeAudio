// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
public enum LifecycleTiming {
    /// Verb-client open attempts, ms after agent start: 6 attempts, the last
    /// 8 s after start (the open deadline).
    public static let verbOpenOffsetsMs: [Int] = [0, 500, 1_000, 2_000, 4_000, 8_000]

    /// Offset of open attempt `n` (1-based), nil past the bound.
    public static func verbOpenOffsetMs(attempt n: Int) -> Int? {
        guard n >= 1, n <= verbOpenOffsetsMs.count else { return nil }
        return verbOpenOffsetsMs[n - 1]
    }

    public static var verbOpenDeadlineMs: Int { verbOpenOffsetsMs[verbOpenOffsetsMs.count - 1] }

    /// Settle after kIOMessageSystemHasPoweredOn before the wake trigger.
    public static let wakeSettleMs = 1_000

    /// Worst case from agent start to the published boot Jack_State: the last
    /// open attempt, then one full classification. 8000 + 1000 = 9000 ms.
    public static var bootWorstCaseMs: Int {
        verbOpenDeadlineMs + ObservationalTiming.maxElapsedMs
    }

    /// Worst case from the wake notification to the published Jack_State:
    /// settle, then one full classification. 1000 + 1000 = 2000 ms.
    public static var wakeWorstCaseMs: Int {
        wakeSettleMs + ObservationalTiming.maxElapsedMs
    }
}

/// GET_PIN_SENSE bit 31: Presence Detect (HDA specification 7.3.3.15).
public let PIN_SENSE_PRESENCE_BIT: UInt32 = 0x8000_0000

/// The value AppleALC's ALCUserClientProvider::sendHdaCommand returns *as the
/// verb response* when it cannot run the verb (provider not ready, no
/// AlcEnabler, no executeVerb route): kIOReturnError. The IPC call itself
/// still succeeds, so this value is the only failure signal.
public let ALC_PROVIDER_ERROR_RESPONSE: UInt32 = 0xE000_02BC

/// Presence from one GET_PIN_SENSE response.
///
/// `response` is the 32-bit verb response, or nil if the user-client call
/// failed. Returns nil when the verb did not run (call failed, or AppleALC's
/// error value), which is "unknown", not "unplugged". The response is read
/// as UInt32: a present plug sets bit 31, so a signed Int32 view is negative.
public func pinSensePresence(_ response: UInt32?) -> Bool? {
    guard let r = response, r != ALC_PROVIDER_ERROR_RESPONSE else { return nil }
    return (r & PIN_SENSE_PRESENCE_BIT) == PIN_SENSE_PRESENCE_BIT
}
