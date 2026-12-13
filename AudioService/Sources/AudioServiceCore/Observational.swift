// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation

/// ALC256 combo-jack pins in the supported layout 200 implementation.
public enum HDANode {
    public static let speaker: UInt32 = 0x14
    public static let headsetMic: UInt32 = 0x19
    public static let hpOut: UInt32 = 0x21
}

public enum ObservationalTiming {
    public static let settleMs = 300
    public static let micRecheckDelayMs = 700
    public static let maxElapsedMs = 1000
    public static let maxReads = 3
}

/// A pin-sense result. Failed reads fail closed as `unknown` routing state.
public enum PinSense: String, Equatable, CaseIterable {
    case present, absent, failed
}

public func pinSense(_ response: UInt32?) -> PinSense {
    switch pinSensePresence(response) {
    case true?: return .present
    case false?: return .absent
    case nil: return .failed
    }
}

/// True when the bounded delayed microphone query is required.
public func observationalNeedsMicRecheck(hp: PinSense, mic: PinSense) -> Bool {
    hp == .present && mic == .absent
}

public struct ObservationalResult: Equatable {
    public let state: JackState
    public let hpSense: PinSense
    public let micSense: PinSense
    public let micRecheckSense: PinSense?
    public let readsUsed: Int
    public let elapsedMs: Int
    public let failures: Int
    public var rechecked: Bool { micRecheckSense != nil }
    public var headsetType: HeadsetType {
        switch state {
        case .headset, .unknown: return .unknown
        case .headphones, .unplugged: return .none
        }
    }
}

/// Classify a combo-jack state with read-only GET_PIN_SENSE evidence.
/// A connected plug is a headset only when the microphone pin is present on
/// the first read or one bounded recheck. This avoids representing a TRS plug
/// as a confirmed headset microphone.
public func classifyObservational(_ reads: [UInt32?]) -> ObservationalResult {
    func at(_ index: Int) -> PinSense { index < reads.count ? pinSense(reads[index]) : .failed }
    let hp = at(0)
    let mic = at(1)
    func result(_ state: JackState, recheck: PinSense? = nil) -> ObservationalResult {
        ObservationalResult(state: state, hpSense: hp, micSense: mic, micRecheckSense: recheck,
                            readsUsed: recheck == nil ? 2 : 3,
                            elapsedMs: ObservationalTiming.settleMs + (recheck == nil ? 0 : ObservationalTiming.micRecheckDelayMs),
                            failures: state == .unknown ? 1 : 0)
    }
    switch (hp, mic) {
    case (.failed, _): return result(.unknown)
    case (.absent, _): return result(.unplugged)
    case (.present, .present): return result(.headset)
    case (.present, .failed): return result(.unknown)
    case (.present, .absent):
        switch at(2) {
        case .present: return result(.headset, recheck: .present)
        case .absent: return result(.headphones, recheck: .absent)
        case .failed: return result(.unknown, recheck: .failed)
        }
    }
}
