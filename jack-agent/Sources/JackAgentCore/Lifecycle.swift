//
//  Lifecycle.swift
//  JackAgentCore
//
//  Boot, login and wake bounds of the jack agent (task 13.1, revised for the
//  observational agent in task 6.6). Pure constants, so the bounds are
//  unit-tested and the worst-case sums in evidence/lifecycle-timing.md come
//  from the numbers the agent uses.
//
//  * Verb client open at login: AppleALC publishes ALCUserClientProvider
//    during boot, but a LaunchAgent can start before it is matched. The agent
//    tries at fixed offsets from its start and gives up after the last one:
//    a reported failure state, logged once, then a clean exit that launchd
//    does not restart (KeepAlive SuccessfulExit=false).
//  * Boot and wake are triggers for the read-only classification
//    (Observational.swift): settle 300 ms, read 0x21 and 0x19, at most one
//    0x19 re-check 700 ms later; <= 3 reads, <= 1000 ms. A failed read gives
//    Unknown and one logged failure; the next trigger reads again. There is
//    no other retry and no probe write.
//  * Wake: the trigger fires wakeSettleMs after kIOMessageSystemHasPoweredOn,
//    so AppleHDA has re-initialised the codec first.
//
//  No schedule here is unbounded: every one is a finite list or a constant.
//
//  Validates: Requirements 12.1, 12.2, 12.3, 5.3, 5.7, 5.8.
//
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
