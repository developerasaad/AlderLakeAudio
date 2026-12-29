// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
private func installSignalHandlers(_ onSignal: @escaping () -> Void) -> [DispatchSourceSignal] {
    [SIGTERM, SIGINT].map { signalNumber in
        signal(signalNumber, SIG_IGN)
        let source = DispatchSource.makeSignalSource(signal: signalNumber, queue: .main)
        source.setEventHandler(handler: onSignal)
        source.resume()
        return source
    }
}

private func runService() -> Never {
    let service = AudioService()
    let signals = installSignalHandlers {
        service.stop()
        exit(0)
    }
    service.start()
    withExtendedLifetime((service, signals)) { RunLoop.main.run() }
    exit(0)
}

private func usage() -> String {
    """
    audioservice \(audioServiceVersion): Alder Lake audio jack observation and input routing.

    usage: audioservice [start | status | version | help]
      start                 Run AudioService (default).
      status                Show device roles without changing audio state.
      version               Print the service version.
      help                  Show this message.
    """
}

switch Array(CommandLine.arguments.dropFirst()) {
case [], ["start"]: runService()
case ["status"]: RoutingController.printStatus()
case ["version"]: print(audioServiceVersion)
case ["help"], ["--help"], ["-h"]: print(usage())
default:
    FileHandle.standardError.write(Data("unknown AudioService command or argument\n\n\(usage())\n".utf8))
    exit(2)
}
