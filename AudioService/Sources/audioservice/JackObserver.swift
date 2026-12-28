// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
import AudioServiceCore

/// Observes jack state with bounded read-only verb queries.
enum Trigger: String {
    case boot, dataSource, jackIsConnected, deviceReappeared, wake
}



final class JackObserver {
    private let verbs = VerbClient()
    private let listener = Listener()
    private let power = PowerNotifier()
    private let debouncer = Debouncer()   // Coalesces repeated physical-state events.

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
    private var classificationFailures = 0
    private var lastOpenResult: VerbClient.OpenResult?

    /// The pending settle or 0x19 re-check of the current classification.
    private var pendingRead: DispatchWorkItem?
    private var wakeWork: DispatchWorkItem?
    /// Triggers folded into the pending classification, and when the last came.
    private var pendingTriggers: [Trigger] = []
    private var lastTriggerTime: DispatchTime?
    private(set) var classifications = 0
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
        say(.event, "AudioService jack observer started (read-only: GET " +
            "0xF09/0xF07/0xF1C only); opening " +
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
            self?.onWake?()
            self?.scheduleWakeTrigger()
        }
        power.onSleep = { [weak self] in self?.cancelPending(reason: "sleep") }
        power.start()
    }

    /// CoreAudio listener, the power notification, the verb client.
    /// Idempotent.
    func stop() {
        guard !stopped else { return }
        stopped = true
        cancelPending(reason: nil)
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
        cancelPending(reason: nil)
        say(.event, "wake: trigger in \(LifecycleTiming.wakeSettleMs) ms (settle)")
        let item = DispatchWorkItem { [weak self] in
            guard let self = self else { return }
            self.wakeWork = nil
            self.listener.refresh(notify: false, force: false)
            self.trigger(.wake)
        }
        wakeWork = item
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(LifecycleTiming.wakeSettleMs), execute: item)
    }

    private func cancelPending(reason: String?) {
        if wakeWork != nil || pendingRead != nil, let r = reason {
            say(.event, "\(r): pending jack check cancelled")
        }
        wakeWork?.cancel()
        wakeWork = nil
        pendingRead?.cancel()
        pendingRead = nil
        pendingTriggers = []
    }

    // MARK: - Trigger -> settle -> read -> (re-check) -> classify

    private func trigger(_ t: Trigger) {
        guard !stopped else { return }
        let ds = listener.currentDataSource()
        let jack = listener.jackIsConnected()
        let restarted = pendingRead != nil
        say(.info, "trigger \(t.rawValue): dataSource=\(fourCCString(ds)) " +
            "jackIsConnected=\(jack.map { $0 ? "1" : "0" } ?? "n/a") device=\(listener.deviceUID ?? "none"); " +
            "reading pin sense in \(ObservationalTiming.settleMs) ms" + (restarted ? " (settle restarted)" : ""))
        pendingRead?.cancel()
        pendingTriggers.append(t)
        lastTriggerTime = DispatchTime.now()
        schedule(after: ObservationalTiming.settleMs) { [weak self] in self?.firstRead() }
    }

    private func schedule(after ms: Int, _ body: @escaping () -> Void) {
        let item = DispatchWorkItem(block: body)
        pendingRead = item
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(ms), execute: item)
    }

    private func firstRead() {
        pendingRead = nil
        guard !stopped else { return }
        let r21 = verbs.pinSense(HDANode.hpOut)
        let r19 = verbs.pinSense(HDANode.headsetMic)
        if pinSense(r21) == .present && pinSense(r19) == .absent {
            say(.info, "first read: 0x21 sense=\(hex(r21)) (present) 0x19 sense=\(hex(r19)) (absent); " +
                "pin-ctl 0x19=\(hex8(verbs.pinControl(HDANode.headsetMic))); " +
                "re-checking 0x19 in \(ObservationalTiming.micRecheckDelayMs) ms")
            schedule(after: ObservationalTiming.micRecheckDelayMs) { [weak self] in
                guard let self = self, !self.stopped else { return }
                self.pendingRead = nil
                self.finish([r21, r19, self.verbs.pinSense(HDANode.headsetMic)])
            }
            return
        }
        finish([r21, r19])
    }

    private func finish(_ raw: [UInt32?]) {
        let r = classifyObservational(raw)
        classifications += 1
        classificationFailures += r.failures
        let triggers = pendingTriggers.map { $0.rawValue }.joined(separator: ",")
        pendingTriggers = []
        let elapsed = lastTriggerTime.map {
            Int((DispatchTime.now().uptimeNanoseconds - $0.uptimeNanoseconds) / 1_000_000)
        } ?? 0

        // Logging-only GET_PIN_WIDGET_CONTROL reads, and AppleHDA's view.
        let ctl21 = verbs.pinControl(HDANode.hpOut)
        let ctl19 = verbs.pinControl(HDANode.headsetMic)
        let ctl14 = verbs.pinControl(HDANode.speaker)
        let ds = listener.currentDataSource()
        let jack = listener.jackIsConnected()

        var reads = "0x21 sense=\(hex(raw[0])) (\(r.hpSense.rawValue)) 0x19 sense=\(hex(raw[1])) " +
            "(\(r.micSense.rawValue))"
        if let again = r.micRecheckSense, raw.count > 2 {
            reads += " 0x19 re-check=\(hex(raw[2])) (\(again.rawValue))"
        }
        let transition = debouncer.feed(PresenceEvent(r.state, tMs: nowMs()))
        let line = "classified [\(triggers)]: \(reads); pin-ctl 0x21=\(hex8(ctl21)) 0x19=\(hex8(ctl19)) " +
            "0x14=\(hex8(ctl14)); dataSource=\(fourCCString(ds)) " +
            "jackIsConnected=\(jack.map { $0 ? "1" : "0" } ?? "n/a") " +
            "-> Jack_State=\(r.state.rawValue) " +
            "(\(transition != nil ? "transition" : "unchanged")) reads=\(r.readsUsed) " +
            "\(elapsed) ms after last trigger"
        say(.event, line)

        if r.failures > 0 {
            say(.error, "pin-sense read failed (0x21 \(r.hpSense.rawValue), 0x19 \(r.micSense.rawValue)" +
                (r.micRecheckSense.map { ", re-check \($0.rawValue)" } ?? "") +
                "); Jack_State Unknown (moves no input); the next trigger reads again")
        }
        if r.hpSense != .failed,
           nativePresenceDisagrees(pinSensePresent: r.hpSense == .present, dataSource: ds, jackIsConnected: jack) {
            say(.error, "AppleHDA presence (dataSource \(fourCCString(ds))) disagrees with 0x21 pin sense " +
                "(\(r.hpSense.rawValue)); Jack_State follows pin sense")
        }
        if r.hpSense == .absent, r.micSense == .present {
            say(.info, "note: 0x19 senses present while 0x21 is absent; Jack_State Unplugged follows 0x21")
        }

        guard transition != nil else { return }
        onJackState?(r.state)
    }

    private func hex(_ v: UInt32?) -> String { v.map { String(format: "0x%08X", $0) } ?? "failed" }
    private func hex8(_ v: UInt32?) -> String { v.map { String(format: "0x%02X", $0 & 0xFF) } ?? "failed" }
}

