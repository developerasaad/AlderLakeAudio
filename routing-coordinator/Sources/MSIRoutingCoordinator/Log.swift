//
//  Log.swift
//  MSIRoutingCoordinator
//
//  Logging (task 13.2), same rules as forks/jack-agent/Sources/MSIJackAgent/Log.swift:
//
//  * unified log, subsystem "com.msi.routingcoordinator", category
//    "coordinator"; no launchd log file (the old /tmp/com.msi.routingcoordinator.log
//    grew without a bound); messages public (device UIDs and states only);
//  * info and event lines at notice level, errors at error level;
//  * every line rate-limited by its text (JackAgentCore.LogRateLimiter, 60 s,
//    Requirement 12.4);
//  * mirrored to stderr only when stderr is a terminal.
//
import Foundation
import os
import JackAgentCore

final class Log {
    static let shared = Log()
    static let subsystem = "com.msi.routingcoordinator"

    private let logger = Logger(subsystem: Log.subsystem, category: "coordinator")
    private var limiter = LogRateLimiter()
    private let queue = DispatchQueue(label: "com.msi.routingcoordinator.log")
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

    func info(_ message: String) { emit(.info, message) }
    func error(_ message: String) { emit(.error, message) }
    /// Lifecycle lines and default-device changes (rate-limited like every line).
    func event(_ message: String) { emit(.event, message) }
}
