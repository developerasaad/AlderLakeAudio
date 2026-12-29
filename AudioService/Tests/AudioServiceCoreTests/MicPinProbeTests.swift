// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
import XCTest
@testable import AudioServiceCore

private enum Op: Equatable {
    case headphoneRead(Bool?)
    case micRead(Bool?)
    case controlRead(UInt8?)
    case controlWrite(UInt8)
}

/// A scripted codec at the transport boundary, with a manual clock.
private final class Codec {
    var pin: UInt8 = 0x02
    var headphone = true
    /// Mic pin presence by mic read number, from 0.
    var mic: (Int) -> Bool = { _ in false }
    /// Another writer: the value it sets just before control access `n`.
    var foreign: (Int) -> UInt8? = { _ in nil }
    /// The read (of any kind, numbered from 0) that fails.
    var failedRead: Int?
    var failWrite: (UInt8) -> Bool = { _ in false }
    var nowMs = 0

    private(set) var log: [(op: Op, ms: Int)] = []
    private(set) var errors: [String] = []
    /// The latest time any returned wait asked to be woken at.
    private(set) var latestWakeMs = 0
    private(set) var reads = 0
    private var micReads = 0
    private var controlAccesses = 0

    var ops: [Op] { log.map { $0.op } }
    var writes: [UInt8] {
        ops.compactMap { if case let .controlWrite(v) = $0 { return v } else { return nil } }
    }

    private(set) lazy var classifier = JackClassifier(
        pin: MicPinProbe(readControl: { [unowned self] in self.readControl() },
                         writeControl: { [unowned self] in self.writeControl($0) }),
        headphonePresent: { [unowned self] in
            let value = self.read(self.headphone)
            self.record(.headphoneRead(value))
            return value
        },
        micPresent: { [unowned self] in
            let value = self.read(self.mic(self.micReads))
            self.micReads += 1
            self.record(.micRead(value))
            return value
        },
        nowMs: { [unowned self] in self.nowMs },
        logError: { [unowned self] in self.errors.append($0) })

    private func record(_ op: Op) { log.append((op, nowMs)) }

    private func read<T>(_ value: T) -> T? {
        defer { reads += 1 }
        return reads == failedRead ? nil : value
    }

    private func access() {
        if let other = foreign(controlAccesses) { pin = other }
        controlAccesses += 1
    }

    private func readControl() -> UInt8? {
        access()
        let value = read(pin)
        record(.controlRead(value))
        return value
    }

    private func writeControl(_ value: UInt8) -> Bool {
        access()
        record(.controlWrite(value))
        if failWrite(value) { return false }
        pin = value
        return true
    }

    func note(_ step: JackClassifier.Step) {
        if case let .wait(ms) = step { latestWakeMs = max(latestWakeMs, nowMs + ms) }
    }

    /// Drive `step` to its outcome; every timer fires `lateMs` late.
    @discardableResult
    func finish(_ first: JackClassifier.Step, lateMs: Int = 0) -> JackClassifier.Outcome {
        var step = first
        for _ in 0..<1_000 {
            note(step)
            switch step {
            case let .done(outcome):
                return outcome
            case let .wait(ms):
                nowMs += ms + lateMs
                step = classifier.step()!
            }
        }
        preconditionFailure("the check never ended")
    }

    @discardableResult
    func run(lateMs: Int = 0) -> JackClassifier.Outcome {
        finish(classifier.jackEvent(), lateMs: lateMs)
    }
}

/// An insertion check, or an unplug cleanup, whose wait ends at mic read `k`.
private func scenario(insertion: Bool, endingAtRead k: Int = 3, pin: UInt8 = 0x02) -> Codec {
    let codec = Codec()
    codec.pin = pin
    codec.headphone = insertion
    codec.mic = insertion ? { $0 >= k } : { $0 < k }
    return codec
}

/// Every write differs from the value just read in the input enable bit only.
private func narrowViolation(_ ops: [Op]) -> String? {
    var lastRead: UInt8?
    for op in ops {
        switch op {
        case let .controlRead(value):
            lastRead = value
        case let .controlWrite(value):
            guard let read = lastRead else { return "write without a successful read" }
            if value ^ read != 0x20 { return "wrote \(value) after reading \(read)" }
        case .headphoneRead, .micRead:
            break
        }
    }
    return nil
}

/// A release is written only while the service owns the pin and has just read
/// 0x22; nothing is written after ownership is lost; an owner releases.
private func ownershipViolation(_ ops: [Op]) -> String? {
    var previous: Op?
    var claimed = false, lost = false, released = false
    for op in ops {
        switch op {
        case let .controlWrite(value):
            if lost { return "wrote \(value) after losing the pin" }
            if value == 0x22 {
                if claimed { return "claimed twice" }
                if previous != .controlRead(0x02) { return "claimed without reading 0x02" }
                claimed = true
            } else if value == 0x02 {
                if !claimed || released { return "released a pin it did not own" }
                if previous != .controlRead(0x22) { return "released without reading 0x22" }
                released = true
            } else {
                return "wrote \(value)"
            }
        case let .controlRead(value):
            if claimed && !released && value != 0x22 { lost = true }
        case .headphoneRead, .micRead:
            continue
        }
        previous = op
    }
    return claimed && !lost && !released ? "the owner never released" : nil
}

final class MicPinProbePropertyTests: XCTestCase {

    /// Property 1: narrow writes. The only write path is the mic pin control.
    /// **Validates: Requirements 2.1, 2.2**
    func testProperty1NarrowWrites() {
        var writes = 0
        for value in UInt8.min...UInt8.max {
            for insertion in [true, false] {
                // Value as found, then another writer setting it at each access.
                for position in [nil, 0, 1, 2, 3, 4, 5, 6] as [Int?] {
                    let codec = scenario(insertion: insertion, pin: position == nil ? value : 0x02)
                    codec.foreign = { $0 == position ? value : nil }
                    codec.run()
                    if let violation = narrowViolation(codec.ops) {
                        return XCTFail("value \(value) at \(String(describing: position)), " +
                            "insertion \(insertion): \(violation)")
                    }
                    writes += codec.writes.count
                }
            }
        }
        XCTAssertGreaterThan(writes, 0)
    }

    /// Property 2: no unneeded writes.
    /// **Validates: Requirements 1.5, 1.6, 1.9, 2.5, 2.6**
    func testProperty2NoUnneededWrites() {
        // Read 0 is the headphone pin, 1 the mic pin, 2 the pin control.
        for value in UInt8.min...UInt8.max {
            for headphone in [true, false] {
                for micAtStart in [true, false] {
                    for failed in [nil, 0, 1, 2] as [Int?] {
                        let codec = Codec()
                        codec.pin = value
                        codec.headphone = headphone
                        codec.mic = { $0 == 0 ? micAtStart : !headphone }
                        codec.failedRead = failed
                        let outcome = codec.run()
                        let needed = headphone != micAtStart && value == 0x02 && failed == nil
                        let context = "pin \(value), 0x21 \(headphone), 0x19 \(micAtStart), " +
                            "failed read \(String(describing: failed))"
                        if codec.writes.isEmpty == needed {
                            return XCTFail("\(context): writes \(codec.writes)")
                        }
                        if headphone == micAtStart && (failed == nil || failed == 2) {
                            if outcome.state != (headphone ? .headset : .unplugged) || outcome.check != .none {
                                return XCTFail("\(context): \(outcome)")
                            }
                        }
                    }
                }
            }
        }
    }

    /// Property 3: ownership, with other writers, in a check and a cleanup.
    /// **Validates: Requirements 2.3, 2.4, 2.5, 2.8**
    func testProperty3Ownership() {
        // Every sequence of parked, AppleHDA and own values (or no write)
        // before each of the first seven control accesses.
        let writers: [UInt8?] = [nil, 0x02, 0x04, 0x22, 0x24]
        let positions = 7
        let sequences = (0..<positions).reduce(1) { total, _ in total * writers.count }
        for insertion in [true, false] {
            for n in 0..<sequences {
                var rest = n
                let foreign: [UInt8?] = (0..<positions).map { _ in
                    defer { rest /= writers.count }
                    return writers[rest % writers.count]
                }
                let codec = scenario(insertion: insertion)
                codec.foreign = { $0 < positions ? foreign[$0] : nil }
                codec.run()
                if let violation = ownershipViolation(codec.ops) {
                    return XCTFail("insertion \(insertion), writers \(foreign): \(violation)")
                }
            }
        }
        // Any value, at any one access of a full-length check or cleanup.
        for insertion in [true, false] {
            for value in [0x00, 0x02, 0x04, 0x20, 0x22, 0x24, 0xFF] as [UInt8] {
                for position in 0...205 {
                    let codec = scenario(insertion: insertion, endingAtRead: .max)
                    codec.foreign = { $0 == position ? value : nil }
                    codec.run()
                    if let violation = ownershipViolation(codec.ops) {
                        return XCTFail("insertion \(insertion), \(value) at \(position): \(violation)")
                    }
                }
            }
            for value in UInt8.min...UInt8.max {
                for position in 0..<positions {
                    let codec = scenario(insertion: insertion)
                    codec.foreign = { $0 == position ? value : nil }
                    codec.run()
                    if let violation = ownershipViolation(codec.ops) {
                        return XCTFail("insertion \(insertion), \(value) at \(position): \(violation)")
                    }
                }
            }
        }
    }

    /// Property 3: a failed release write is logged and not retried.
    /// **Validates: Requirements 2.8**
    func testProperty3ReleaseWriteFailureIsLogged() {
        for insertion in [true, false] {
            for k in [1, 3, Int.max] {
                let codec = scenario(insertion: insertion, endingAtRead: k)
                codec.failWrite = { $0 == 0x02 }
                let outcome = codec.run()
                XCTAssertEqual(codec.writes, [0x22, 0x02])
                XCTAssertTrue(codec.errors.contains { $0.hasPrefix("release write failed") }, "\(codec.errors)")
                XCTAssertNotEqual(outcome.state, .unknown)
                XCTAssertNil(codec.classifier.step())
            }
        }
    }

    /// Property 4: no assumed microphone.
    /// **Validates: Requirements 1.3, 1.4, 1.6, 1.7**
    func testProperty4NoAssumedMicrophone() {
        // All presence sequences of ten reads (then absent), and a first
        // presence at each read up to past the deadline.
        var sequences: [(String, (Int) -> Bool)] = (0..<1_024).map { bits in
            ("bits \(bits)", { $0 < 10 && bits & (1 << $0) != 0 })
        }
        sequences += (0...205).map { k in ("first at \(k)", { $0 == k }) }
        var headsets = 0
        for headphone in [true, false] {
            for pin in [0x02, 0x24] as [UInt8] {
                for (name, mic) in sequences {
                    let codec = Codec()
                    codec.pin = pin
                    codec.headphone = headphone
                    codec.mic = mic
                    let state = codec.run().state
                    let reported = codec.ops.contains(.micRead(true))
                    let expected: JackState = !headphone ? .unplugged : reported ? .headset : .headphones
                    if state != expected {
                        return XCTFail("0x21 \(headphone), pin \(pin), \(name): \(state), expected \(expected)")
                    }
                    if state == .headset { headsets += 1 }
                }
            }
        }
        XCTAssertGreaterThan(headsets, 0)
    }

    /// Property 5: fail closed, for a failure of each read in turn.
    /// **Validates: Requirements 2.6, 2.7**
    func testProperty5FailClosed() {
        let scenarios: [(String, () -> Codec)] = [
            ("headset", { let c = Codec(); c.mic = { _ in true }; return c }),
            ("unplugged", { let c = Codec(); c.headphone = false; return c }),
            ("check, detected", { scenario(insertion: true) }),
            ("check, deadline", { scenario(insertion: true, endingAtRead: .max) }),
            ("check, not parked", { scenario(insertion: true, endingAtRead: .max, pin: 0x24) }),
            ("cleanup, cleared", { scenario(insertion: false) }),
            ("cleanup, bound", { scenario(insertion: false, endingAtRead: .max) }),
            ("cleanup, not parked", { scenario(insertion: false, pin: 0x24) }),
        ]
        for (name, make) in scenarios {
            let healthy = make()
            XCTAssertNotEqual(healthy.run().state, .unknown, name)
            for position in 0..<healthy.reads {
                let codec = make()
                codec.failedRead = position
                let state = codec.run().state
                let context = "\(name), failed read \(position)"
                if state != .unknown { return XCTFail("\(context): \(state)") }
                if codec.errors.isEmpty { return XCTFail("\(context): not logged") }
                if let failed = codec.ops.firstIndex(of: .controlRead(nil)) {
                    // Nothing is written after the pin could not be read.
                    if codec.ops[failed...].contains(where: { if case .controlWrite = $0 { return true } else { return false } }) {
                        return XCTFail("\(context): wrote after the failure")
                    }
                } else if codec.writes.contains(0x22) && codec.pin != 0x02 {
                    return XCTFail("\(context): pin left at \(codec.pin)")
                }
            }
        }
    }

    /// Property 6: bounded probe (insertion check).
    /// **Validates: Requirements 1.1, 1.2, 2.9**
    func testProperty6BoundedInsertionCheck() {
        for k in Array(1...210) + [Int.max] {
            let codec = scenario(insertion: true, endingAtRead: k)
            let outcome = codec.run()
            let end = k <= 200 ? k * 10 : 2_000
            let times = codec.log.filter { if case .micRead = $0.op { return true } else { return false } }.map { $0.ms }
            let writes = codec.log.compactMap { entry -> [Int]? in
                if case let .controlWrite(v) = entry.op { return [Int(v), entry.ms] } else { return nil }
            }
            if times != Array(stride(from: 0, through: end, by: 10)) { return XCTFail("k \(k): reads at \(times)") }
            if writes != [[0x22, 0], [0x02, end]] { return XCTFail("k \(k): writes \(writes)") }
            if outcome.state != (k <= 200 ? .headset : .headphones) || outcome.elapsedMs != end {
                return XCTFail("k \(k): \(outcome)")
            }
        }
    }

    /// Property 6: bounded probe (unplug cleanup).
    /// **Validates: Requirements 1.9, 2.9**
    func testProperty6BoundedCleanup() {
        for k in Array(1...30) + [Int.max] {
            let codec = scenario(insertion: false, endingAtRead: k)
            let outcome = codec.run()
            let end = k <= 20 ? k * 10 : 200
            let release = codec.log.last { if case .controlWrite = $0.op { return true } else { return false } }
            if codec.writes != [0x22, 0x02] || release?.ms != end { return XCTFail("k \(k): \(codec.log)") }
            if outcome.state != .unplugged || outcome.elapsedMs != end || outcome.micPresent != (k > 20) {
                return XCTFail("k \(k): \(outcome)")
            }
            if codec.errors.isEmpty != (k <= 20) { return XCTFail("k \(k): errors \(codec.errors)") }
        }
    }

    /// Property 6: late timers never move a requested wake past the bound.
    /// **Validates: Requirements 1.1, 1.2, 1.9, 2.9**
    func testProperty6LateTimers() {
        for insertion in [true, false] {
            let bound = insertion ? 2_000 : 200
            for late in 0...250 {
                let codec = scenario(insertion: insertion, endingAtRead: .max)
                let outcome = codec.run(lateMs: late)
                if codec.latestWakeMs > bound || outcome.elapsedMs > bound + late || codec.pin != 0x02 {
                    return XCTFail("insertion \(insertion), late \(late): wake \(codec.latestWakeMs), \(outcome)")
                }
            }
        }
    }
}

final class JackClassifierEventTests: XCTestCase {

    func testStartValuesAndPinValues() {
        XCTAssertEqual(MicPinTiming.settleMs, 0)
        XCTAssertEqual(MicPinTiming.probeIntervalMs, 10)
        XCTAssertEqual(MicPinTiming.probeDeadlineMs, 2_000)
        XCTAssertEqual(MicPinTiming.cleanupDeadlineMs, 200)
        XCTAssertEqual(MicPinProbe.parkedValue, 0x02)
        XCTAssertEqual(MicPinProbe.claimedValue, 0x22)
    }

    func testEventDuringCheckKeepsTheScheduleAndDeadline() {
        let codec = scenario(insertion: true, endingAtRead: .max)
        _ = codec.classifier.jackEvent()
        codec.nowMs = 4
        let step = codec.classifier.jackEvent()
        XCTAssertEqual(step, .wait(ms: 6))
        XCTAssertEqual(codec.finish(step).elapsedMs, 2_000)
        XCTAssertEqual(codec.writes, [0x22, 0x02])
    }

    func testUnplugDuringCheckReleasesThenCleansUp() {
        let codec = scenario(insertion: true, endingAtRead: .max)
        _ = codec.classifier.jackEvent()
        codec.headphone = false
        codec.mic = { $0 < 3 }
        codec.nowMs = 500
        let step = codec.classifier.jackEvent()
        XCTAssertEqual(codec.writes, [0x22, 0x02, 0x22])
        let outcome = codec.finish(step)
        XCTAssertEqual(outcome.state, .unplugged)
        XCTAssertEqual(outcome.check, .cleanup)
        XCTAssertEqual(codec.writes, [0x22, 0x02, 0x22, 0x02])
    }

    func testEventDuringCleanupIsHandledAfterIt() {
        let codec = scenario(insertion: false)
        _ = codec.classifier.jackEvent()
        codec.headphone = true
        let step = codec.classifier.jackEvent()
        XCTAssertEqual(step, .wait(ms: 10))
        let outcome = codec.finish(step)
        XCTAssertEqual(outcome.state, .unplugged)
        XCTAssertTrue(outcome.recheck)
    }

    func testHeadphoneReadFailureDuringCheckReleasesAndIsUnknown() {
        let codec = scenario(insertion: true, endingAtRead: .max)
        _ = codec.classifier.jackEvent()
        codec.failedRead = codec.reads
        XCTAssertEqual(codec.finish(codec.classifier.jackEvent()).state, .unknown)
        XCTAssertEqual(codec.writes, [0x22, 0x02])
    }

    func testCancelRestoresThePinBeforeReturning() {
        for insertion in [true, false] {
            let codec = scenario(insertion: insertion, endingAtRead: .max)
            _ = codec.classifier.jackEvent()
            codec.classifier.cancel()
            XCTAssertEqual(codec.pin, 0x02)
            XCTAssertNil(codec.classifier.step())
            codec.classifier.cancel()
            XCTAssertEqual(codec.writes, [0x22, 0x02])
        }
    }

    func testCancelLeavesAPinAppleHDAHasTaken() {
        let codec = scenario(insertion: true, endingAtRead: .max)
        _ = codec.classifier.jackEvent()
        codec.pin = 0x24
        codec.classifier.cancel()
        XCTAssertEqual(codec.pin, 0x24)
        XCTAssertEqual(codec.writes, [0x22])
    }

    /// AppleHDA passes through 0x22 when going idle, so a pin that was taken
    /// and reads 0x22 again is not released.
    func testPinTakenDuringCheckIsNotReleasedWhenItReads0x22Again() {
        let codec = scenario(insertion: true, endingAtRead: .max)
        _ = codec.classifier.jackEvent()
        codec.pin = 0x24
        codec.nowMs = 10
        let step = codec.classifier.step()!
        codec.pin = 0x22
        XCTAssertEqual(codec.finish(step).state, .headphones)
        XCTAssertEqual(codec.writes, [0x22])
    }

    func testUnconfirmedClaimKeepsReadingWithoutWriting() {
        let codec = scenario(insertion: true)
        codec.failWrite = { $0 == 0x22 }
        let outcome = codec.run()
        XCTAssertEqual(outcome.claim, .unconfirmed)
        XCTAssertEqual(outcome.state, .headset)
        XCTAssertEqual(codec.writes, [0x22])
        XCTAssertFalse(codec.errors.isEmpty)
    }
}
