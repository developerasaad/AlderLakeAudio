// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// ALC256 combo-jack pins in the supported layout 88 implementation.
public enum HDANode {
    public static let headsetMic: UInt32 = 0x19
    public static let hpOut: UInt32 = 0x21
}

/// Timing of the jack check. Start values; hardware validation tunes them.
public enum MicPinTiming {
    /// Delay from the first jack event to the first jack read.
    public static let settleMs = 0
    /// Time between mic pin presence reads in a check or cleanup.
    public static let probeIntervalMs = 10
    /// Insertion check: measured from its start.
    public static let probeDeadlineMs = 2_000
    /// Unplug cleanup: measured from its start.
    public static let cleanupDeadlineMs = 200
}

/// Ownership of the mic pin (`HDANode.headsetMic`) widget control, a register
/// AudioService shares with AppleHDA. The only writes set input enable on the
/// parked value and clear it again. The closures are the codec access.
public final class MicPinProbe {
    public static let inputEnable: UInt8 = 0x20
    /// What AppleHDA leaves on the pin when idle. Any other value is AppleHDA's.
    public static let parkedValue: UInt8 = 0x02
    /// The parked value with input enabled; written by a claim.
    public static let claimedValue: UInt8 = parkedValue | inputEnable

    public enum ClaimResult: Equatable {
        case owned
        case notParked
        /// Written, but the read-back shows another value.
        case unconfirmed
        /// A pin control read failed.
        case failed
    }

    public enum ReleaseResult: Equatable {
        case released, notOwner, readFailed, writeFailed
    }

    private let readControl: () -> UInt8?
    private let writeControl: (UInt8) -> Bool
    private var owner = false

    public init(readControl: @escaping () -> UInt8?,
                writeControl: @escaping (UInt8) -> Bool) {
        self.readControl = readControl
        self.writeControl = writeControl
    }

    public func claim() -> ClaimResult {
        owner = false
        guard let before = readControl() else { return .failed }
        guard before == Self.parkedValue else { return .notParked }
        _ = writeControl(Self.claimedValue)   // the read-back decides
        guard let after = readControl() else { return .failed }
        owner = after == Self.claimedValue
        return owner ? .owned : .unconfirmed
    }

    /// Whether the pin is still ours. Reading any other value loses ownership.
    /// nil if the read fails; ownership is dropped, so nothing more is written.
    public func stillOwned() -> Bool? {
        guard owner else { return false }
        let value = readControl()
        owner = value == Self.claimedValue
        return value.map { $0 == Self.claimedValue }
    }

    /// Restore the parked value if the pin is still ours.
    public func release() -> ReleaseResult {
        guard owner else { return .notOwner }
        owner = false
        guard let value = readControl() else { return .readFailed }
        guard value == Self.claimedValue else { return .notOwner }
        return writeControl(Self.parkedValue) ? .released : .writeFailed
    }
}
