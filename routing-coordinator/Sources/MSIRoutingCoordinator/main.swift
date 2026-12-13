//
//  main.swift
//  MSIRoutingCoordinator
//
//  MSI Modern 14 C12MO Routing_Coordinator (task 11.7). Headless, event-driven
//  LaunchAgent that keeps the CoreAudio default INPUT on the Requirement 10
//  target for the current Jack_State (DMIC or headset mic). Output is native
//  AppleHDA/macOS: since 1.1.0 (owner direction) the coordinator never sets
//  the default output or the default system output. It never opens an audio
//  stream and never reads samples (Req 10.13). See README.md.
//
//  Usage:  MSIRoutingCoordinator [start|status|version|help]
//
import Foundation

let coordinatorVersion = "1.1.0"

func runStart() -> Never {
    let coordinator = Coordinator()
    // Clean shutdown on SIGTERM (launchctl bootout) and SIGINT: remove every
    // listener before exit (Req 12.5). Installed before start (task 13.2), so
    // a signal during start is handled the same way.
    var sources: [DispatchSourceSignal] = []
    for sig in [SIGTERM, SIGINT] {
        signal(sig, SIG_IGN)
        let src = DispatchSource.makeSignalSource(signal: sig, queue: .main)
        src.setEventHandler {
            coordinator.stop()
            sources.forEach { $0.cancel() }
            exit(0)
        }
        src.resume()
        sources.append(src)
    }
    coordinator.start()
    withExtendedLifetime(sources) { RunLoop.main.run() }
    exit(0)
}

let args = CommandLine.arguments
switch args.count == 1 ? "start" : args[1] {
case "start":
    runStart()
case "status":
    Coordinator.printStatus()
case "version":
    print(coordinatorVersion)
case "help", "-h", "--help":
    print("""
    MSIRoutingCoordinator — automatic default-INPUT routing for the MSI Modern 14 C12MO.
    Input only: the default output is left to AppleHDA/macOS and never set.
    usage: MSIRoutingCoordinator <command>
      start    Run the event-driven coordinator (default)
      status   Print the devices, Jack_State and the input action the coordinator
               would take now; changes nothing
      version  Print the version
      help     Show this help
    """)
default:
    FileHandle.standardError.write(Data("unknown command; try help\n".utf8))
    exit(2)
}
