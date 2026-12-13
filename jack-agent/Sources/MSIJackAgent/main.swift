//
//  main.swift
//  MSIJackAgent
//
//  MSI Modern 14 C12MO Jack_Event_Path user-space agent (task 6.6,
//  observational). Event-driven, no polling, no pop-ups, no codec writes:
//  it sends only the GET verbs of JackAgentCore.GetVerb through AppleALC's
//  HDA-verb user client (ALCUserClientProvider), and only on the exact MSI
//  hardware identity (Req 4.10, 7.1).
//
//  The user-client conduit is derived in part from MicFix (c) WingLim
//  (upstream/MicFix); see ../../NOTICE for attribution.
//
//  Usage:  MSIJackAgent [start [--plug-policy P] |
//                        observe [--seconds N] [--plug-policy P] | version | help]
//          P = any-plug-headset (default) | pin-sense
//  Parsing: JackAgentCore/AgentArguments.swift.
//

import Foundation
import JackAgentCore

let agentVersion = "2.1.0"

/// SIGTERM/SIGINT: run `onSignal` on the main queue (Req 12.5).
func installSignalHandlers(_ onSignal: @escaping () -> Void) -> [DispatchSourceSignal] {
    var sources: [DispatchSourceSignal] = []
    for sig in [SIGTERM, SIGINT] {
        signal(sig, SIG_IGN)
        let src = DispatchSource.makeSignalSource(signal: sig, queue: .main)
        src.setEventHandler(handler: onSignal)
        src.resume()
        sources.append(src)
    }
    return sources
}

func runStart(policy: PlugPolicy) {
    let agent = Agent(mode: .run, policy: policy)
    agent.onFatal = { _ in
        // Reported failure state, already logged once and published. Exit 0:
        // KeepAlive {SuccessfulExit=false, Crashed=true} restarts only after a
        // non-zero exit or a crash, so a clean failure is not relaunched in a
        // loop (task 13.1).
        exit(0)
    }
    let sources = installSignalHandlers {
        agent.stop()
        exit(0)
    }
    agent.start()
    // Event-driven: the only timers are the bounded open attempts, the wake
    // settle, and the 300 ms settle (and, under pin-sense, the 700 ms
    // re-check) of each classification.
    withExtendedLifetime((agent, sources)) { RunLoop.current.run() }
}

/// Foreground verification: same listener and classification, prints every
/// trigger and result, publishes nothing, exits after `seconds`.
func runObserve(seconds: Int, policy: PlugPolicy) {
    let agent = Agent(mode: .observe, policy: policy)
    ObserveConsole.line("MSIJackAgent \(agentVersion) observe for \(seconds) s, plug policy \(policy.rawValue): " +
                        "prints triggers, raw 0x21/0x19 pin sense, data source and Jack_State; publishes " +
                        "nothing (no notification, no state.json)")
    func finish(_ why: String, status: Int32) {
        agent.stop()
        ObserveConsole.line("observe: \(why); \(agent.classifications) classifications, " +
                            "\(agent.listenerCount) listeners left, nothing published")
        exit(status)
    }
    agent.onFatal = { code in finish("stopped on failure \(code)", status: 1) }
    let sources = installSignalHandlers { finish("interrupted", status: 130) }
    DispatchQueue.main.asyncAfter(deadline: .now() + .seconds(seconds)) {
        finish("\(seconds) s elapsed", status: 0)
    }
    agent.start()
    withExtendedLifetime((agent, sources)) { RunLoop.current.run() }
}

func usage() -> String {
    """
    MSIJackAgent \(agentVersion): MSI Modern 14 C12MO combo-jack observer (read-only).

    usage: MSIJackAgent <command>
      start [--plug-policy P]
                             Run the event-driven agent and publish Jack_State (default)
      observe [--seconds N] [--plug-policy P]
                             Run in the foreground for N seconds (default 120, 1-86400),
                             print the policy, each trigger, the raw 0x21/0x19 pin sense,
                             the data source and the Jack_State; publish nothing
      version                Print the version
      help                   Show this help

    plug policy P (default \(PlugPolicy.agentDefault.rawValue)):
      any-plug-headset  0x21 present -> Headset, absent -> Unplugged; 0x19 is read
                        and logged only; decided 300 ms after the last trigger
      pin-sense         0x21 present + 0x19 present -> Headset; 0x19 absent ->
                        re-read 0x19 once 700 ms later (absent -> Headphones)
    """
}

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("\(message)\n\n\(usage())\n".utf8))
    exit(2)
}

switch parseAgentArguments(Array(CommandLine.arguments.dropFirst())) {
case let .failure(e):
    fail(e.message)
case .success(.version):
    print(agentVersion)
case .success(.help):
    print(usage())
case let .success(.start(policy)):
    runStart(policy: policy)
case let .success(.observe(seconds, policy)):
    runObserve(seconds: seconds, policy: policy)
}
