//
//  JackStateInput.swift
//  RoutingCore
//
//  The coordinator's Jack_State input (Req 10.11) and the `jackChanged` flag
//  the reducer needs (tools/routing.py, "Manual selection").
//
//  MSIJackAgent publishes each Jack_State transition as the Darwin
//  notification "com.msi.jackagent.jackstate" and writes the payload to a JSON
//  state file first (evidence/jack-agent-design.md §7). This file parses that
//  payload. A payload written before the current boot is stale and reads as
//  Unknown, so a coordinator that starts before the jack agent never applies
//  the previous session's state. Unknown moves no valid default (Req 6.3,
//  12.6); the jack agent always publishes once at its own start.
//
//  Validates: Requirements 10.8, 10.11, 10.15, 12.1, 12.2.
//
import Foundation
import JackAgentCore

public enum JackChannel {
    /// Generic Darwin notification name posted on every transition.
    public static let notification = "com.msi.jackagent.jackstate"
    public static let schema = "com.msi.jackagent.jackstate/1"
    /// Per-user agent payload, relative to the home directory.
    public static let userStateFile = "Library/Application Support/MSIJackAgent/state.json"
    /// Root-daemon payload.
    public static let rootStateFile = "/var/run/com.msi.jackagent/state.json"
}

public struct JackStatePayload: Equatable {
    public let state: JackState
    public let sequence: Int
    public let timestamp: Date?
    /// Optional (task 13.1): "failed:<reason>" when the jack agent reached a
    /// reported failure state (verb client not available by its deadline,
    /// MSI gate mismatch). Absent in normal payloads.
    public let agentStatus: String?
}

/// Parse a state.json payload. nil if it is not JSON or the schema differs.
/// An unrecognised state string reads as Unknown.
public func parseJackStatePayload(_ data: Data) -> JackStatePayload? {
    guard let obj = try? JSONSerialization.jsonObject(with: data),
          let d = obj as? [String: Any],
          d["schema"] as? String == JackChannel.schema else { return nil }
    let state = (d["state"] as? String).flatMap(JackState.init(rawValue:)) ?? .unknown
    let seq = (d["sequence"] as? NSNumber)?.intValue ?? 0
    let ts = (d["timestamp"] as? String).flatMap { ISO8601DateFormatter().date(from: $0) }
    return JackStatePayload(state: state, sequence: seq, timestamp: ts,
                            agentStatus: d["agentStatus"] as? String)
}

/// The newest payload by timestamp (then sequence); payloads without a
/// timestamp sort first.
public func newestPayload(_ payloads: [JackStatePayload]) -> JackStatePayload? {
    payloads.max { a, b in
        let ta = a.timestamp ?? .distantPast, tb = b.timestamp ?? .distantPast
        return ta != tb ? ta < tb : a.sequence < b.sequence
    }
}

/// Jack_State to route on. No payload, no timestamp, or a timestamp before
/// `bootTime` (stale, previous session) -> Unknown.
public func effectiveJackState(_ payload: JackStatePayload?, bootTime: Date?) -> JackState {
    guard let p = payload, let ts = p.timestamp else { return .unknown }
    if let boot = bootTime, ts < boot { return .unknown }
    return p.state
}

/// Supplies `jackChanged` (tools/routing.py, "Manual selection"):
///  * a Jack_State notification -> true iff its state differs from the last
///    state processed (Req 10.15: a repeated state changes nothing);
///  * start / wake -> true, so the table is applied to the physical state
///    (Req 12.1, 12.2);
///  * CoreAudio property notifications -> false (the coordinator passes false
///    directly; they do not touch the tracker).
public struct JackChangeTracker: Equatable {
    public private(set) var lastProcessed: JackState?

    public init() {}

    public mutating func notification(_ s: JackState) -> Bool {
        defer { lastProcessed = s }
        return s != lastProcessed
    }

    public mutating func lifecycle(_ s: JackState) -> Bool {
        lastProcessed = s
        return true
    }
}
