//
//  Observational.swift
//  JackAgentCore
//
//  Read-only Jack_State classification from hardware pin sense (task 6.6,
//  observational rework). Mirrors `classify_observational` in
//  tools/headset_classifier.py.
//
//  The CoreAudio data-source / JackIsConnected change on AppleHDA's combined
//  output, boot/login and wake are only TRIGGERS. The state comes from two
//  GET_PIN_SENSE reads (bit 31, Presence Detect), under one of two policies
//  (`PlugPolicy`, selected with `--plug-policy`):
//
//  any-plug-headset (the install default, owner decision, task 6.6 any-plug):
//
//    0x21 (HP pin)   0x19 (mic pin)   Jack_State
//    -------------   --------------   ----------------------------------------
//    failed          any              Unknown (1 failure)
//    absent          any              Unplugged
//    present         any              Headset (0x19 read and logged only)
//
//    No re-check: 2 reads, decided 300 ms after the last trigger. Owner-directed
//    divergence from Req 5.2/10.2: a 3-pole plug is also reported as Headset.
//    Basis: passive 0x19 sense missed the owner's 4-pole headset at +0.3 s and
//    +1.0 s while AppleHDA kept the jack input idle (0x19 pin-ctl 0x04).
//
//  pin-sense (kept for future 3-pole support; the library default):
//
//    0x21 (HP pin)   0x19 (mic pin)   Jack_State
//    -------------   --------------   ----------------------------------------
//    failed          any              Unknown (1 failure)
//    absent          any              Unplugged
//    present         present          Headset
//    present         failed           Unknown (1 failure)
//    present         absent           re-read 0x19 once after 700 ms:
//                                       present -> Headset
//                                       absent  -> Headphones
//                                       failed  -> Unknown (1 failure)
//
//  Timing: the first reads are taken `settleMs` (300 ms) after the trigger.
//  Under pin-sense the single 0x19 re-check follows `micRecheckDelayMs`
//  (700 ms) later, because the mic ring contact can close after the HP
//  switch. At most 3 reads and 1000 ms from the trigger.
//
//  Hardware basis (Stage B, layout 200, agents disabled, read-only verbs):
//  nothing plugged reads 0x21 absent / 0x19 absent; static reads long after
//  insertion of the owner's 4-pole headset give 0x21 present / 0x19 present.
//  In the `observe` run (input idle, 0x19 pin-ctl 0x04) 0x19 read absent at
//  +0.3 s and +1.0 s; it reported present within 1 s only with the input
//  active (pin-ctl 0x24). A 3-pole plug is NOT TESTED.
//
//  Unknown moves no default (routing coordinator rule, Req 6.3/12.6).
//  Pure: no I/O, no sleeping.
//
//  Validates: Requirements 5.1, 5.3, 5.11, 10.2 (pin-sense), 12.6.
//
import Foundation

/// Combo-jack pins (ALC256, layout 200).
public enum HDANode {
    public static let speaker: UInt32 = 0x14      // internal speaker pin (logged only)
    public static let headsetMic: UInt32 = 0x19   // combo-jack mic pin
    public static let hpOut: UInt32 = 0x21        // combo-jack HP pin
}

public enum ObservationalTiming {
    /// Trigger -> first 0x21/0x19 reads. Triggers inside this window coalesce
    /// into one classification (equal to DEBOUNCE_WINDOW_MS).
    public static let settleMs = 300
    /// First reads -> the single 0x19 re-check (0x21 present, 0x19 absent).
    public static let micRecheckDelayMs = 700
    /// Upper bound from the trigger to the decision.
    public static let maxElapsedMs = 1000
    /// 0x21, 0x19, and at most one 0x19 re-check.
    public static let maxReads = 3
}

/// How a 0x21-present plug is classified.
public enum PlugPolicy: String, Equatable, CaseIterable {
    /// Any plug in the combo jack is a Headset; 0x19 is read for evidence
    /// only and there is no re-check (owner decision, task 6.6 any-plug).
    case anyPlugHeadset = "any-plug-headset"
    /// 0x19 decides Headset vs Headphones, with the single 700 ms re-check.
    case pinSense = "pin-sense"

    /// The policy the agent runs when `--plug-policy` is not given.
    public static let agentDefault: PlugPolicy = .anyPlugHeadset
}

/// One GET_PIN_SENSE result.
public enum PinSense: String, Equatable, CaseIterable {
    case present = "present"   // bit 31 set
    case absent = "absent"     // bit 31 clear
    case failed = "failed"     // call failed, or AppleALC's error value
}

/// Decode one GET_PIN_SENSE response (nil = the call failed).
public func pinSense(_ response: UInt32?) -> PinSense {
    switch pinSensePresence(response) {
    case true?: return .present
    case false?: return .absent
    case nil: return .failed
    }
}

/// True iff the first reads call for the one 0x19 re-check: pin-sense policy,
/// 0x21 present and 0x19 absent. Never under any-plug-headset.
public func observationalNeedsMicRecheck(hp: PinSense, mic: PinSense,
                                         policy: PlugPolicy = .pinSense) -> Bool {
    return policy == .pinSense && hp == .present && mic == .absent
}

public struct ObservationalResult: Equatable {
    public let state: JackState
    public let hpSense: PinSense
    public let micSense: PinSense
    /// The 0x19 re-check, nil when the protocol did not take it.
    public let micRecheckSense: PinSense?
    public let readsUsed: Int
    /// Modeled time from the trigger to the decision.
    public let elapsedMs: Int
    /// 1 when a failed read made the state Unknown, else 0.
    public let failures: Int

    public var rechecked: Bool { micRecheckSense != nil }

    /// Wiring is not determined: telling CTIA from OMTP needs vendor COEF
    /// access, which the observational agent does not have.
    public var headsetType: HeadsetType {
        switch state {
        case .headphones, .unplugged: return .none
        case .headset, .unknown: return .unknown
        }
    }
}

/// Classify from raw GET_PIN_SENSE responses in protocol order:
/// `reads[0]` = 0x21, `reads[1]` = 0x19, `reads[2]` = the 0x19 re-check.
/// A missing entry counts as a failed read; entries the protocol does not
/// take are ignored. Total: defined for every input, at most 3 reads and
/// 1000 ms (any-plug-headset: 2 reads, 300 ms). `policy` defaults to
/// `.pinSense`; the agent passes its configured policy.
public func classifyObservational(_ reads: [UInt32?],
                                  policy: PlugPolicy = .pinSense) -> ObservationalResult {
    func at(_ i: Int) -> PinSense { i < reads.count ? pinSense(reads[i]) : .failed }
    let hp = at(0)
    let mic = at(1)
    let first = ObservationalTiming.settleMs

    func result(_ s: JackState, recheck: PinSense? = nil) -> ObservationalResult {
        let elapsed = first + (recheck == nil ? 0 : ObservationalTiming.micRecheckDelayMs)
        return ObservationalResult(state: s, hpSense: hp, micSense: mic, micRecheckSense: recheck,
                                   readsUsed: recheck == nil ? 2 : 3, elapsedMs: elapsed,
                                   failures: s == .unknown ? 1 : 0)
    }

    if policy == .anyPlugHeadset {
        switch hp {
        case .failed: return result(.unknown)
        case .absent: return result(.unplugged)
        case .present: return result(.headset)
        }
    }

    switch (hp, mic) {
    case (.failed, _): return result(.unknown)
    case (.absent, _): return result(.unplugged)
    case (.present, .present): return result(.headset)
    case (.present, .failed): return result(.unknown)
    case (.present, .absent):
        let again = at(2)
        switch again {
        case .present: return result(.headset, recheck: again)
        case .absent: return result(.headphones, recheck: again)
        case .failed: return result(.unknown, recheck: again)
        }
    }
}
