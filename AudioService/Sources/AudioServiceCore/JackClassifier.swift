// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// Classifies the combo jack from the headphone and mic pin presence. When the
/// two disagree it runs the insertion check or the unplug cleanup.
///
/// It never blocks: on `.wait` the caller calls `step()` after that delay,
/// replacing any step it had scheduled. `cancel()` restores the pin before it
/// returns. Not thread-safe; use one queue.
public final class JackClassifier {
    public enum Check: Equatable {
        case none, insertion, cleanup
    }

    public struct Outcome: Equatable {
        public let state: JackState
        public let check: Check
        /// nil when no claim was attempted.
        public let claim: MicPinProbe.ClaimResult?
        /// The last mic pin reading: after an insertion check, whether presence
        /// was reported; after a cleanup, whether the leftover remains. nil if
        /// the read failed or was not made.
        public let micPresent: Bool?
        /// Since the start of the check; for a `headset` result of an insertion
        /// check, the time to presence.
        public let elapsedMs: Int
        /// A jack event arrived during a cleanup: call `jackEvent()` again.
        public let recheck: Bool
    }

    public enum Step: Equatable {
        case wait(ms: Int)
        case done(Outcome)
    }

    private struct Active {
        let check: Check
        let claim: MicPinProbe.ClaimResult
        let startMs: Int
        let deadlineMs: Int
        var nextReadMs: Int
        var recheck = false
    }

    private let pin: MicPinProbe
    private let headphonePresent: () -> Bool?
    private let micPresent: () -> Bool?
    private let nowMs: () -> Int
    private let logError: (String) -> Void
    private var active: Active?

    /// The presence closures return nil when the read fails. `nowMs` is a
    /// monotonic clock.
    public init(pin: MicPinProbe,
                headphonePresent: @escaping () -> Bool?,
                micPresent: @escaping () -> Bool?,
                nowMs: @escaping () -> Int,
                logError: @escaping (String) -> Void) {
        self.pin = pin
        self.headphonePresent = headphonePresent
        self.micPresent = micPresent
        self.nowMs = nowMs
        self.logError = logError
    }

    /// Handle a jack event, service start or wake.
    public func jackEvent() -> Step {
        guard let current = active else { return start(headphonePresent()) }
        if current.check == .cleanup {
            active?.recheck = true
            return wait(until: current.nextReadMs)
        }
        switch headphonePresent() {
        case true?:
            return wait(until: current.nextReadMs)   // same deadline
        case false?:
            guard release() else { return finish(.unknown, micPresent: nil) }
            active = nil
            return start(false)   // classify the empty jack
        case nil:
            logError("0x21 presence read failed")
            return finish(.unknown, micPresent: nil)
        }
    }

    /// The next presence read of the active check; nil if none is active.
    public func step() -> Step? {
        guard let current = active else { return nil }
        if pin.stillOwned() == nil {
            logError("pin control read failed; 0x19 not restored")
            return finish(.unknown, micPresent: nil)
        }
        guard let mic = micPresent() else {
            logError("0x19 presence read failed")
            return finish(.unknown, micPresent: nil)
        }
        // An insertion check waits for presence, a cleanup for absence.
        let insertion = current.check == .insertion
        if mic == insertion {
            return finish(insertion ? .headset : .unplugged, micPresent: mic)
        }
        if nowMs() >= current.deadlineMs {
            if !insertion { logError("cleanup bound reached with 0x19 still present") }
            return finish(insertion ? .headphones : .unplugged, micPresent: mic)
        }
        return scheduleRead()
    }

    /// End an active check for sleep, stop or a fatal error.
    public func cancel() {
        guard active != nil else { return }
        _ = release()
        active = nil
    }

    private func start(_ headphone: Bool?) -> Step {
        let startMs = nowMs()
        func done(_ state: JackState, check: Check = .none,
                  claim: MicPinProbe.ClaimResult? = nil, mic: Bool?) -> Step {
            .done(Outcome(state: state, check: check, claim: claim, micPresent: mic,
                          elapsedMs: nowMs() - startMs, recheck: false))
        }
        guard let headphone = headphone else {
            logError("0x21 presence read failed")
            return done(.unknown, mic: nil)
        }
        guard let mic = micPresent() else {
            logError("0x19 presence read failed")
            return done(.unknown, mic: nil)
        }
        if headphone == mic { return done(headphone ? .headset : .unplugged, mic: mic) }

        let check: Check = headphone ? .insertion : .cleanup
        let claim = pin.claim()
        switch claim {
        case .failed:
            logError("pin control read failed; no further write")
            return done(.unknown, check: check, claim: claim, mic: mic)
        case .unconfirmed:
            logError("pin control write not confirmed by read-back")
        case .owned, .notParked:
            break
        }
        // Without the pin there is nothing to clear. An insertion check still
        // reads, because AppleHDA may have input on or be about to enable it.
        if check == .cleanup && claim != .owned {
            return done(.unplugged, check: check, claim: claim, mic: mic)
        }
        let bound = headphone ? MicPinTiming.probeDeadlineMs : MicPinTiming.cleanupDeadlineMs
        active = Active(check: check, claim: claim, startMs: startMs,
                        deadlineMs: startMs + bound, nextReadMs: startMs)
        return scheduleRead()
    }

    private func scheduleRead() -> Step {
        guard let current = active else { preconditionFailure("no active check") }
        let next = min(nowMs() + MicPinTiming.probeIntervalMs, current.deadlineMs)
        active?.nextReadMs = next
        return wait(until: next)
    }

    private func wait(until ms: Int) -> Step {
        .wait(ms: max(0, ms - nowMs()))
    }

    /// Release before the state is published. False if the pin could not be read.
    private func release() -> Bool {
        switch pin.release() {
        case .released, .notOwner:
            return true
        case .writeFailed:
            logError("release write failed; 0x19 input may still be enabled")
            return true
        case .readFailed:
            logError("release failed, pin control unreadable; 0x19 input may still be enabled")
            return false
        }
    }

    private func finish(_ state: JackState, micPresent: Bool?) -> Step {
        guard let current = active else { preconditionFailure("no active check") }
        let readable = release()
        active = nil
        return .done(Outcome(state: readable ? state : .unknown, check: current.check,
                             claim: current.claim, micPresent: micPresent,
                             elapsedMs: nowMs() - current.startMs, recheck: current.recheck))
    }
}
