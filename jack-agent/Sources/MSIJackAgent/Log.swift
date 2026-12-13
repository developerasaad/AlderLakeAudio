//
//  Log.swift
//  MSIJackAgent
//
//  Logging (task 13.2).
//
//  * Destination: the unified log, subsystem "com.msi.jackagent", category
//    "agent" (`log show --predicate 'subsystem == "com.msi.jackagent"'`).
//    The system rotates and bounds it, so the old launchd StandardErrorPath
//    file (/tmp/com.msi.jackagent.log), which grew without a bound, is gone
//    from the LaunchAgent plist. Messages are marked public: they hold device
//    UIDs, register values and states, no user data.
//  * Levels: info and event lines are "notice" (default level, kept on disk
//    and shown by `log show` without --info); errors are "error".
//  * Rate limit (Requirement 12.4): every line, lifecycle lines included,
//    goes through JackAgentCore.LogRateLimiter keyed by its text: an
//    identical line at most once per 60 s, and the next written one says how
//    many repeats were dropped.
//  * When stderr is a terminal (the agent run by hand), lines are also
//    written there with a time stamp. Under launchd stderr is /dev/null.
//
import Foundation
import os
import JackAgentCore

final class Log {
    static let shared = Log()
    static let subsystem = "com.msi.jackagent"

    private let logger = Logger(subsystem: Log.subsystem, category: "agent")
    private var limiter = LogRateLimiter()
    private let queue = DispatchQueue(label: "com.msi.jackagent.log")
    private let mirror = isatty(STDERR_FILENO) != 0
    private let formatter = ISO8601DateFormatter()

    private enum Level: String { case info = "INFO", event = "EVENT", error = "ERROR" }

    private func emit(_ level: Level, _ message: String) {
        queue.sync {
            let d = limiter.check(message, now: ProcessInfo.processInfo.systemUptime)
            guard d.emit else { return }
            let text = d.suppressed > 0 ? "\(message) [\(d.suppressed) repeats suppressed]" : message
            if level == .error {
                logger.error("\(text, privacy: .public)")
            } else {
                logger.notice("\(text, privacy: .public)")
            }
            if mirror {
                FileHandle.standardError.write(Data("\(formatter.string(from: Date())) [\(level.rawValue)] \(text)\n".utf8))
            }
        }
    }

    /// Informational line (rate-limited, Req 12.4).
    func info(_ message: String) { emit(.info, message) }
    /// Error line (rate-limited).
    func error(_ message: String) { emit(.error, message) }
    /// Lifecycle milestone or state change (rate-limited like every line;
    /// these normally carry a sequence number or occur once).
    func event(_ message: String) { emit(.event, message) }
}
