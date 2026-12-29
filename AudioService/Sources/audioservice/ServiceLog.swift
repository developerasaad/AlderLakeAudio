// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
import os
import AudioServiceCore
/// Shared, bounded logging for the single AudioService lifecycle.
final class Log {
    static let shared = Log()
    static let subsystem = "com.asaadkhan.alderlakeaudio.service"

    private let logger = Logger(subsystem: Log.subsystem, category: "service")
    private var limiter = LogRateLimiter()
    private let queue = DispatchQueue(label: "com.asaadkhan.alderlakeaudio.service.log")
    private let mirror = isatty(STDERR_FILENO) != 0
    private let formatter = ISO8601DateFormatter()

    private enum Level: String { case info = "INFO", event = "EVENT", error = "ERROR" }

    private func emit(_ level: Level, _ message: String, limited: Bool = true) {
        queue.sync {
            var text = message
            if limited {
                let decision = limiter.check(message, now: ProcessInfo.processInfo.systemUptime)
                guard decision.emit else { return }
                if decision.suppressed > 0 { text += " [\(decision.suppressed) repeats suppressed]" }
            }
            if level == .error { logger.error("\(text, privacy: .public)") }
            else { logger.notice("\(text, privacy: .public)") }
            if mirror {
                FileHandle.standardError.write(Data("\(formatter.string(from: Date())) [\(level.rawValue)] \(text)\n".utf8))
            }
        }
    }

    func info(_ message: String) { emit(.info, message) }
    func error(_ message: String) { emit(.error, message) }
    func event(_ message: String) { emit(.event, message) }
    /// Never rate limited. Only for lines that a jack event bounds in number:
    /// check results and pin writes.
    func record(_ message: String) { emit(.event, message, limited: false) }
}
