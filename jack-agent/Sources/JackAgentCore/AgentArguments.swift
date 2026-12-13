//
//  AgentArguments.swift
//  JackAgentCore
//
//  Command-line parsing for MSIJackAgent (task 6.6 any-plug policy). Pure, so
//  the accepted forms, including the LaunchAgent plist's ProgramArguments,
//  are unit-tested without running the agent.
//
//    MSIJackAgent                                       start, default policy
//    MSIJackAgent start [--plug-policy P]
//    MSIJackAgent observe [--seconds N] [--plug-policy P]
//    MSIJackAgent version | help | --help | -h
//
//  P is any-plug-headset (default, PlugPolicy.agentDefault) or pin-sense.
//  N is an integer 1-86400 (default 120). A flag given twice is an error.
//
import Foundation

public enum AgentCommand: Equatable {
    case start(policy: PlugPolicy)
    case observe(seconds: Int, policy: PlugPolicy)
    case version
    case help
}

public struct AgentArgumentError: Error, Equatable {
    public let message: String
    public init(_ message: String) { self.message = message }
}

public enum AgentArgumentDefaults {
    public static let observeSeconds = 120
    public static let observeSecondsRange = 1...86_400
}

/// Parse the arguments after the program name.
public func parseAgentArguments(_ args: [String]) -> Result<AgentCommand, AgentArgumentError> {
    let command = args.first ?? "start"
    var rest = args.dropFirst()
    switch command {
    case "version":
        return .success(.version)
    case "help", "--help", "-h":
        return .success(.help)
    case "start", "observe":
        let observe = command == "observe"
        var seconds: Int?
        var policy: PlugPolicy?
        while let a = rest.popFirst() {
            switch a {
            case "--plug-policy":
                guard policy == nil else { return .failure(AgentArgumentError("--plug-policy given twice")) }
                guard let v = rest.popFirst() else {
                    return .failure(AgentArgumentError("--plug-policy needs a value (\(plugPolicyChoices))"))
                }
                guard let p = PlugPolicy(rawValue: v) else {
                    return .failure(AgentArgumentError("--plug-policy needs \(plugPolicyChoices), got \(v)"))
                }
                policy = p
            case "--seconds" where observe:
                guard seconds == nil else { return .failure(AgentArgumentError("--seconds given twice")) }
                guard let v = rest.popFirst() else { return .failure(AgentArgumentError("--seconds needs a value")) }
                guard let n = Int(v), AgentArgumentDefaults.observeSecondsRange.contains(n) else {
                    return .failure(AgentArgumentError("--seconds needs an integer 1-86400, got \(v)"))
                }
                seconds = n
            default:
                return .failure(AgentArgumentError("unknown \(command) argument: \(a)"))
            }
        }
        let p = policy ?? PlugPolicy.agentDefault
        return .success(observe ? .observe(seconds: seconds ?? AgentArgumentDefaults.observeSeconds, policy: p)
                                : .start(policy: p))
    default:
        return .failure(AgentArgumentError("unknown command: \(command)"))
    }
}

/// "any-plug-headset|pin-sense", for messages and usage.
public let plugPolicyChoices = PlugPolicy.allCases.map { $0.rawValue }.joined(separator: "|")
