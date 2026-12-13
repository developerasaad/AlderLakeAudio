//
//  Agent.swift
//  MSIJackAgent
//
//  The observational Jack_Event_Path (task 6.6, observational rework; owner
//  direction). The agent writes NO codec state: no vendor COEF, no COEFEX, no
//  pin control, no SET verb of any kind. AppleHDA owns codec state, speaker
//  muting and output switching. The agent only reads pin sense and publishes
//  Jack_State for the routing coordinator (input-only).
//
//  Flow: verb client open (bounded retry) -> MSI gate -> listeners ->
//  boot trigger; then every trigger (combined-output DataSource or
//  JackIsConnected change, device re-registration, wake) runs:
//
//    settle 300 ms (a new trigger restarts it, so a burst coalesces)
//    read GET_PIN_SENSE 0x21 and 0x19
//    pin-sense policy only: if 0x21 present and 0x19 absent, re-read 0x19
//      once after 700 ms
//    classifyObservational(policy:) (JackAgentCore/Observational.swift)
//    debounce, publish on a transition (run mode only)
//
//  Plug policy (`--plug-policy`, default any-plug-headset, owner decision):
//  any-plug-headset makes 0x21 alone decide (present -> Headset), logs the
//  0x19 value as evidence, and takes no re-check, so a transition is decided
//  300 ms after the last trigger. pin-sense is the 0x21/0x19 rule.
//
//  At most 3 reads and 1000 ms after the last trigger. No polling: nothing
//  runs without a trigger. A failed 0x21 read (or, under pin-sense, a failed
//  0x19 read that decides) gives Unknown and one logged failure. The
//  data-source value is logged as a cross-check and never decides the state.
//
//  Modes:
//    run      the LaunchAgent: publishes each transition (Darwin notification
//             com.msi.jackagent.jackstate + state.json, unchanged schema).
//    observe  foreground verification: prints every trigger, the raw 0x21 and
//             0x19 sense values, the data source and the resulting Jack_State,
//             and publishes NOTHING (no Publisher is created).
//
//  Bounds (numbers in JackAgentCore.LifecycleTiming / ObservationalTiming):
//    * verb client open: 6 attempts at 0, 0.5, 1, 2, 4, 8 s after start; then
//      a reported failure state and a clean exit that launchd does not restart;
//    * wake: the trigger fires 1 s after the wake notification; a sleep before
//      then cancels it.
//
//  Validates: Requirements 5.1, 5.3, 5.7, 5.8, 5.10, 5.11, 5.12, 4.10, 7.1,
//  12.1, 12.2, 12.3, 12.4, 12.6.
//

import Foundation
import JackAgentCore

/// What started a classification.
enum Trigger: String {
    case boot, dataSource, jackIsConnected, deviceReappeared, wake
}

enum AgentMode: String {
    case run, observe
}

final class Agent {
    let mode: AgentMode
    let policy: PlugPolicy
    private let verbs = VerbClient()
    private let listener = Listener()
    private let power = PowerNotifier()
    /// nil in observe mode: nothing can be published.
    private let publisher: Publisher?
    private let debouncer = Debouncer()   // same-state coalescing (Req 5.10)

    /// Called once when the agent reaches a fatal, reported failure state
    /// (verb client unavailable by its deadline, identity unreadable, MSI
    /// gate mismatch).
    var onFatal: ((String) -> Void)?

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

    init(mode: AgentMode, policy: PlugPolicy) {
        self.mode = mode
        self.policy = policy
        publisher = mode == .run ? Publisher() : nil
    }

    private func nowMs() -> Int {
        Int((DispatchTime.now().uptimeNanoseconds - startTime.uptimeNanoseconds) / 1_000_000)
    }

    // MARK: - Output

    private enum Level { case info, event, error }

    /// run: the rate-limited unified log (Req 12.4). observe: stdout.
    private func say(_ level: Level, _ message: String) {
        switch mode {
        case .observe:
            ObserveConsole.line(message)
        case .run:
            switch level {
            case .info: Log.shared.info(message)
            case .event: Log.shared.event(message)
            case .error: Log.shared.error(message)
            }
        }
    }

    // MARK: - Start: bounded verb-client open (Req 12.1, 12.3)

    func start() {
        say(.event, "agent started (mode \(mode.rawValue), plug policy \(policy.rawValue), read-only: GET " +
            "0xF09/0xF07/0xF1C only); opening " +
            "\(ALCVERB_PROVIDER) (\(LifecycleTiming.verbOpenOffsetsMs.count) attempts within " +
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
            say(.info, "verb client attempt \(n): \(Agent.describe(r)); retrying on the bounded schedule")
            lastOpenResult = r
        }
        guard let next = LifecycleTiming.verbOpenOffsetMs(attempt: n + 1) else {
            fatal("verbClientUnavailable",
                  "\(ALCVERB_PROVIDER) not available within \(LifecycleTiming.verbOpenDeadlineMs) ms of agent " +
                  "start (\(Agent.describe(r)), \(n) attempts); reported failure state, exiting")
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
        if let p = publisher {
            p.publishFailure(reason: code)
        } else {
            say(.error, "observe mode: failure state \(code) not published")
        }
        stop()
        onFatal?(code)
    }

    // MARK: - Activation after the verb client is open

    private func activate() {
        // MSI hardware gate (Req 4.10, 7.1): no verb, not even a GET, unless
        // the exact MSI identity is read.
        guard let id = Identity.read(fromProvider: verbs.providerService) else {
            fatal("identityUnreadable", "could not read hardware identity; refusing to run (no verb sent)")
            return
        }
        say(.event, "hardware identity: \(id.description)")
        guard isMSIFull(id.pci,
                        codecVendorDevice: id.codecVendorDevice,
                        codecSubsystem: id.codecSubsystem,
                        layoutId: id.layoutId) else {
            fatal("msiGateMismatch",
                  "hardware is not the gated MSI Modern 14 C12MO identity; refusing to run (no verb sent)")
            return
        }
        say(.event, "MSI gate PASSED; agent active")

        // Triggers (no polling). Registered before the boot trigger, so an
        // insertion between the two cannot be missed.
        listener.onJackEvent = { [weak self] source in
            self?.trigger(source == .dataSource ? .dataSource : .jackIsConnected)
        }
        listener.onReregistered = { [weak self] in self?.trigger(.deviceReappeared) }
        listener.start()

        trigger(.boot)   // boot/login (Req 5.7)

        power.onWake = { [weak self] in self?.scheduleWakeTrigger() }   // Req 5.8
        power.onSleep = { [weak self] in self?.cancelPending(reason: "sleep") }
        power.start()
    }

    /// Release everything the agent holds (Req 12.5): pending reads, every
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
        let r19 = verbs.pinSense(HDANode.headsetMic)   // any-plug-headset: evidence only
        if observationalNeedsMicRecheck(hp: pinSense(r21), mic: pinSense(r19), policy: policy) {
            say(.info, "first read: 0x21 sense=\(hex(r21)) (present) 0x19 sense=\(hex(r19)) (absent); " +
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
        let r = classifyObservational(raw, policy: policy)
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
            "jackIsConnected=\(jack.map { $0 ? "1" : "0" } ?? "n/a") policy=\(policy.rawValue) " +
            "-> Jack_State=\(r.state.rawValue) " +
            "(\(transition != nil ? "transition" : "unchanged")) reads=\(r.readsUsed) " +
            "\(elapsed) ms after last trigger"
        say(.event, line)

        if r.failures > 0 {
            say(.error, "pin-sense read failed (0x21 \(r.hpSense.rawValue), 0x19 \(r.micSense.rawValue)" +
                (r.micRecheckSense.map { ", re-check \($0.rawValue)" } ?? "") +
                "); Jack_State Unknown (moves no input); the next trigger reads again")
        }
        if policy == .anyPlugHeadset, r.state == .headset, r.micSense != .present {
            say(.info, "note: 0x19 sense \(r.micSense.rawValue) at \(ObservationalTiming.settleMs) ms; " +
                "Headset by policy any-plug-headset (0x21 decides, 0x19 logged only)")
        }
        if r.hpSense != .failed,
           nativePresenceDisagrees(pinSensePresent: r.hpSense == .present, dataSource: ds, jackIsConnected: jack) {
            say(.error, "AppleHDA presence (dataSource \(fourCCString(ds))) disagrees with 0x21 pin sense " +
                "(\(r.hpSense.rawValue)); Jack_State follows pin sense")
        }
        if r.hpSense == .absent, r.micSense == .present {
            say(.info, "note: 0x19 senses present while 0x21 is absent; Jack_State Unplugged follows 0x21")
        }

        guard transition != nil else { return }   // coalesced same state (Req 5.10)
        if let p = publisher {
            p.publish(state: r.state, headsetType: r.headsetType, failures: classificationFailures)   // Req 5.12
        } else {
            say(.event, "observe mode: Jack_State=\(r.state.rawValue) not published")
        }
    }

    private func hex(_ v: UInt32?) -> String { v.map { String(format: "0x%08X", $0) } ?? "failed" }
    private func hex8(_ v: UInt32?) -> String { v.map { String(format: "0x%02X", $0 & 0xFF) } ?? "failed" }
}

/// Timestamped stdout lines for `observe`.
enum ObserveConsole {
    private static let formatter: ISO8601DateFormatter = {
        let f = ISO8601DateFormatter()
        f.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return f
    }()

    static func line(_ s: String) {
        print("\(formatter.string(from: Date())) \(s)")
        fflush(stdout)
    }
}
