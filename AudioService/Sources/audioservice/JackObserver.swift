// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
import AudioServiceCore

/// What made AudioService read the jack.
enum Trigger: String {
    case boot, dataSource, jackIsConnected, deviceReappeared, wake
}

/// Drives the JackClassifier from jack events, service start and wake. All of
/// it runs on the main queue, and no timer is scheduled while idle.
final class JackObserver {
    private let verbs = VerbClient()
    private let listener = Listener()
    private let power = PowerNotifier()
    private lazy var classifier = makeClassifier()

    /// Called once when the agent reaches a fatal, reported failure state
    /// (verb client unavailable by its deadline, identity unreadable,
    /// unsupported hardware configuration).
    var onFatal: ((String) -> Void)?
    /// Only start routing after verifying the hardware and layout.
    var onActivated: (() -> Void)?
    /// Direct in-process handoff to the routing controller.
    var onJackState: ((JackState) -> Void)?
    /// The service owns one power observer; wake routing and reclassification share it.
    var onWake: (() -> Void)?

    private let startTime = DispatchTime.now()
    private var lastOpenResult: VerbClient.OpenResult?

    /// The jack read scheduled by an event (settle), and the next probe read.
    /// `probeRead` is set exactly while a check or cleanup is running.
    private var eventRead: DispatchWorkItem?
    private var probeRead: DispatchWorkItem?
    private var wakeWork: DispatchWorkItem?
    /// Triggers since the last result, for its log line.
    private var pendingTriggers: [Trigger] = []
    /// When the latest jack event arrived, and how long it then waited for the
    /// current check to start (settle, or the end of a cleanup).
    private var eventAtMs = 0
    private var waitedMs = 0
    private var pinWrites = 0
    /// From the sleep announcement until wake: no codec access.
    private var asleep = false
    private var stopped = false

    init() {}

    private func nowMs() -> Int {
        Int((DispatchTime.now().uptimeNanoseconds - startTime.uptimeNanoseconds) / 1_000_000)
    }

    // MARK: - Output

    private enum Level { case info, event, error }

    private func say(_ level: Level, _ message: String) {
        switch level {
        case .info: Log.shared.info(message)
        case .event: Log.shared.event(message)
        case .error: Log.shared.error(message)
        }
    }


    func start() {
        say(.event, "AudioService jack observer started (GET 0xF09/0xF07/0xF1C; " +
            "writes only the mic pin control); opening " +
            "\(alcUserClientProviderClass) (\(LifecycleTiming.verbOpenOffsetsMs.count) attempts within " +
            "\(LifecycleTiming.verbOpenDeadlineMs) ms)")
        attemptOpen(1)
    }

    private func attemptOpen(_ n: Int) {
        guard !stopped else { return }
        let r = verbs.open()
        if r == .opened {
            say(.event, "verb client opened (attempt \(n), \(nowMs()) ms after start)")
            activate()
            return
        }
        if r != lastOpenResult {
            say(.info, "verb client attempt \(n): \(JackObserver.describe(r)); retrying on the bounded schedule")
            lastOpenResult = r
        }
        guard let next = LifecycleTiming.verbOpenOffsetMs(attempt: n + 1) else {
            fatal("verbClientUnavailable",
                  "\(alcUserClientProviderClass) not available within \(LifecycleTiming.verbOpenDeadlineMs) ms of agent " +
                  "start (\(JackObserver.describe(r)), \(n) attempts); reported failure state, exiting")
            return
        }
        DispatchQueue.main.asyncAfter(deadline: startTime + .milliseconds(next)) { [weak self] in
            self?.attemptOpen(n + 1)
        }
    }

    private static func describe(_ r: VerbClient.OpenResult) -> String {
        switch r {
        case .opened: return "opened"
        case .notPublished: return "provider not published (AppleALC not matched yet, or alc-verbs off)"
        case let .openFailed(kr): return "IOServiceOpen failed (kr=\(kr))"
        }
    }

    /// Report once, publish the failure payload (run mode), release
    /// everything, hand over.
    private func fatal(_ code: String, _ message: String) {
        say(.error, message)
        endChecks(reason: "fatal error")   // restore the pin before publishing
        onJackState?(.unknown)
        stop()
        onFatal?(code)
    }

    // MARK: - Activation after the verb client is open

    private func activate() {
        // the exact supported hardware identity is read.
        guard let id = Identity.read(fromProvider: verbs.providerService) else {
            fatal("identityUnreadable", "could not read hardware identity; refusing to run (no verb sent)")
            return
        }
        say(.event, "hardware identity: \(id.description)")
        guard matchesSupportedHardware(id.pci,
                                       codecVendorDevice: id.codecVendorDevice,
                                       codecSubsystem: id.codecSubsystem,
                                       layoutId: id.layoutId) else {
            fatal("hardwareIdentityMismatch",
                  "unsupported hardware configuration (not the MSI Modern 14 C12MO identity); refusing to run (no verb sent)")
            return
        }
        say(.event, "hardware identity verified; agent active")
        onActivated?()

        // Triggers (no polling). Registered before the boot trigger, so an
        // insertion between the two cannot be missed.
        listener.onJackEvent = { [weak self] source in
            self?.trigger(source == .dataSource ? .dataSource : .jackIsConnected)
        }
        listener.onReregistered = { [weak self] in self?.trigger(.deviceReappeared) }
        listener.start()

        trigger(.boot)

        power.onWake = { [weak self] in
            self?.asleep = false
            self?.onWake?()
            self?.scheduleWakeTrigger()
        }
        // PowerNotifier acknowledges sleep after this returns.
        power.onSleep = { [weak self] in
            self?.asleep = true
            self?.endChecks(reason: "sleep")
        }
        power.start()
    }

    /// CoreAudio listener, the power notification, the verb client.
    /// Idempotent.
    func stop() {
        guard !stopped else { return }
        stopped = true
        endChecks(reason: "stop")   // needs the verb client
        listener.stop()
        power.stop()
        verbs.close()
        say(.event, "agent stopped; \(listener.listenerCount) CoreAudio listeners left, power notification " +
            "and verb client released")
    }

    var listenerCount: Int { listener.listenerCount }

    // MARK: - Wake

    private func scheduleWakeTrigger() {
        guard !stopped else { return }
        wakeWork?.cancel()
        say(.event, "wake: trigger in \(LifecycleTiming.wakeSettleMs) ms (settle)")
        wakeWork = after(LifecycleTiming.wakeSettleMs) { [weak self] in
            guard let self = self else { return }
            self.wakeWork = nil
            self.listener.refresh(notify: false, force: false)
            self.trigger(.wake)
        }
    }

    /// Cancel every scheduled read. A running check restores the pin before
    /// this returns.
    private func endChecks(reason: String) {
        if probeRead != nil {
            Log.shared.record("\(reason): ending the mic pin check")
        } else if wakeWork != nil || eventRead != nil {
            say(.event, "\(reason): pending jack check cancelled")
        }
        wakeWork?.cancel()
        wakeWork = nil
        eventRead?.cancel()
        eventRead = nil
        probeRead?.cancel()
        probeRead = nil
        classifier.cancel()
        pendingTriggers = []
        pinWrites = 0
    }

    // MARK: - Jack event -> settle -> classify (-> probe) -> publish

    private func makeClassifier() -> JackClassifier {
        let pin = MicPinProbe(
            readControl: { [verbs] in
                verbs.pinControl(HDANode.headsetMic).map { UInt8(truncatingIfNeeded: $0) }
            },
            writeControl: { [weak self, verbs] value in
                let ok = verbs.writeMicPinControl(value)
                self?.pinWrites += 1
                Log.shared.record(String(format: "pin write: 0x19 control <- 0x%02X", value) + (ok ? "" : " FAILED"))
                return ok
            })
        return JackClassifier(
            pin: pin,
            headphonePresent: { [verbs] in pinSensePresence(verbs.pinSense(HDANode.hpOut)) },
            micPresent: { [verbs] in pinSensePresence(verbs.pinSense(HDANode.headsetMic)) },
            nowMs: { [weak self] in self?.nowMs() ?? 0 },
            logError: { Log.shared.error($0) })
    }

    private func after(_ ms: Int, _ body: @escaping () -> Void) -> DispatchWorkItem {
        let item = DispatchWorkItem(block: body)
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(ms), execute: item)
        return item
    }

    private func trigger(_ t: Trigger) {
        guard !stopped, !asleep else { return }
        pendingTriggers.append(t)
        // Events during the settle share its read, so it is never postponed.
        if eventRead == nil {
            eventAtMs = nowMs()
            eventRead = after(MicPinTiming.settleMs) { [weak self] in self?.readJack() }
        }
        let jack = listener.jackIsConnected()
        say(.info, "trigger \(t.rawValue): dataSource=\(fourCCString(listener.currentDataSource())) " +
            "jackIsConnected=\(jack.map { $0 ? "1" : "0" } ?? "n/a") device=\(listener.deviceUID ?? "none")")
    }

    private func readJack() {
        eventRead = nil
        guard !stopped, !asleep else { return }
        if probeRead == nil { waitedMs = nowMs() - eventAtMs }
        advance(classifier.jackEvent())
    }

    private func advance(_ step: JackClassifier.Step) {
        probeRead?.cancel()
        probeRead = nil
        switch step {
        case let .wait(ms):
            probeRead = after(ms) { [weak self] in
                guard let self = self, !self.stopped, !self.asleep, let next = self.classifier.step() else { return }
                self.advance(next)
            }
        case let .done(outcome):
            publish(outcome)
            if outcome.recheck {
                waitedMs = nowMs() - eventAtMs
                advance(classifier.jackEvent())
            }
        }
    }

    private func publish(_ o: JackClassifier.Outcome) {
        let sinceEventMs = waitedMs + o.elapsedMs
        onJackState?(o.state)   // before the logging reads below

        let triggers = pendingTriggers.map { $0.rawValue }.joined(separator: ",")
        let writes = pinWrites
        // Keep those still waiting for a read; its result line reports them.
        if !o.recheck && eventRead == nil { pendingTriggers = [] }
        pinWrites = 0
        let ds = listener.currentDataSource()
        let jack = listener.jackIsConnected()
        let claim = o.claim.map { "\($0)" } ?? "none"
        let mic = o.micPresent.map { $0 ? "present" : "absent" } ?? "not read"
        Log.shared.record("classified [\(triggers)]: Jack_State=\(o.state.rawValue), " +
            "\(o.state == .headset ? "presence" : "result") \(sinceEventMs) ms after the jack event; " +
            "check=\(o.check) claim=\(claim) checkMs=\(o.elapsedMs) 0x19=\(mic) " +
            (writes == 0 ? "no pin write" : "pin writes=\(writes)") +
            "; 0x19 pin-ctl=\(hex8(verbs.pinControl(HDANode.headsetMic))) dataSource=\(fourCCString(ds))")

        if o.state != .unknown,
           nativePresenceDisagrees(pinSensePresent: o.state != .unplugged, dataSource: ds, jackIsConnected: jack) {
            say(.error, "AppleHDA presence (dataSource \(fourCCString(ds))) disagrees with 0x21 pin sense; " +
                "Jack_State follows pin sense")
        }
    }

    private func hex8(_ v: UInt32?) -> String { v.map { String(format: "0x%02X", $0 & 0xFF) } ?? "failed" }
}

