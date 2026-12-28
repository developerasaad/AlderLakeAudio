// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
public enum ServiceCommand: Equatable { case start, status, version, help }
public struct ServiceArgumentError: Error, Equatable {
    public let message: String
    public init(_ message: String) { self.message = message }
}

/// The installed service has one evidence-based classification policy.
public func parseServiceArguments(_ arguments: [String]) -> Result<ServiceCommand, ServiceArgumentError> {
    switch arguments {
    case [], ["start"]: return .success(.start)
    case ["status"]: return .success(.status)
    case ["version"]: return .success(.version)
    case ["help"], ["--help"], ["-h"]: return .success(.help)
    default: return .failure(ServiceArgumentError("unknown AudioService command or argument"))
    }
}
