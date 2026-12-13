//
//  Publisher.swift
//  MSIJackAgent
//
//  Publishes each Jack_State transition over a no-poll user-space channel the
//  Routing_Coordinator (task 11.7) can observe without polling (Req 5.12).
//
//  Reconciliation (recorded in evidence/jack-event-investigation.md): the design
//  originally suggested an IORegistry property + notification. A user-space agent
//  cannot create an IORegistry property, so it publishes via:
//
//    1. A Darwin notification (CFNotificationCenterGetDarwinNotifyCenter),
//       system-wide and cross-session, so it reaches an observer whether that
//       observer is a per-user LaunchAgent or a root LaunchDaemon, with NO
//       polling. Two names are posted on every transition:
//         * "com.msi.jackagent.jackstate"            (generic: state changed)
//         * "com.msi.jackagent.jackstate.<state>"    (per-state convenience)
//       Darwin notifications carry no payload, so the payload is read from (2).
//    2. A small JSON state file written atomically before the notification is
//       posted, so an observer that wakes on the notification reads a consistent
//       current state. Payload schema documented in evidence/jack-agent-design.md.
//
//  Validates: Requirements 5.12.
//

import Foundation
import JackAgentCore

/// Darwin notification channel constants (documented in jack-agent-design.md).
enum Channel {
    static let generic = "com.msi.jackagent.jackstate"
    static let prefix = "com.msi.jackagent.jackstate."   // + lowercased state
    static let prefsDomain = "com.msi.jackagent"
}

final class Publisher {
    /// Monotonic transition counter included in every payload.
    private var sequence: UInt64 = 0

    /// Path of the JSON state file. Daemon (root) -> /var/run; user agent ->
    /// ~/Library/Application Support/MSIJackAgent.
    let stateFileURL: URL

    init() {
        let fm = FileManager.default
        let dir: URL
        if getuid() == 0 {
            dir = URL(fileURLWithPath: "/var/run/com.msi.jackagent", isDirectory: true)
        } else {
            dir = fm.homeDirectoryForCurrentUser
                .appendingPathComponent("Library/Application Support/MSIJackAgent", isDirectory: true)
        }
        try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
        stateFileURL = dir.appendingPathComponent("state.json")
    }

    /// Publish a transition: write the payload file, then post the Darwin
    /// notifications. Called ONLY on an actual (debounced) Jack_State change.
    func publish(state: JackState, headsetType: HeadsetType, failures: Int) {
        sequence += 1
        writePayload(state: state, headsetType: headsetType, failures: failures, agentStatus: nil)
        postDarwin(state: state)
        Log.shared.event("published Jack_State=\(state.rawValue) type=\(headsetType.rawValue) seq=\(sequence)")
    }

    /// Publish a fatal, reported failure state once before the agent exits
    /// (task 13.1, Req 12.3): Jack_State Unknown with
    /// `agentStatus = "failed:<reason>"`. The Routing_Coordinator reads it as
    /// Unknown, which moves no valid default (Req 12.6), and logs the status.
    func publishFailure(reason: String) {
        sequence += 1
        writePayload(state: .unknown, headsetType: .unknown, failures: 0, agentStatus: "failed:\(reason)")
        postDarwin(state: .unknown)
        Log.shared.event("published failure state agentStatus=failed:\(reason) seq=\(sequence)")
    }

    private func writePayload(state: JackState, headsetType: HeadsetType, failures: Int,
                              agentStatus: String?) {
        var payload: [String: Any] = [
            "schema": "com.msi.jackagent.jackstate/1",
            "state": state.rawValue,                 // Unplugged|Headphones|Headset|Unknown
            "headsetType": headsetType.rawValue,     // None|CTIA|OMTP|Unknown
            "ctia": headsetType == .ctia,
            "failures": failures,
            "sequence": sequence,
            "timestamp": ISO8601DateFormatter().string(from: Date()),
        ]
        if let s = agentStatus { payload["agentStatus"] = s }
        if let data = try? JSONSerialization.data(withJSONObject: payload,
                                                  options: [.prettyPrinted, .sortedKeys]) {
            try? data.write(to: stateFileURL, options: .atomic)
        }
        // Mirror into a CFPreferences domain for an easy keyed read.
        let d = UserDefaults(suiteName: Channel.prefsDomain)
        d?.set(state.rawValue, forKey: "state")
        d?.set(headsetType.rawValue, forKey: "headsetType")
        d?.set(Int(sequence), forKey: "sequence")
    }

    private func postDarwin(state: JackState) {
        let center = CFNotificationCenterGetDarwinNotifyCenter()
        CFNotificationCenterPostNotification(center,
            CFNotificationName(Channel.generic as CFString), nil, nil, true)
        let perState = Channel.prefix + state.rawValue.lowercased()
        CFNotificationCenterPostNotification(center,
            CFNotificationName(perState as CFString), nil, nil, true)
    }
}
