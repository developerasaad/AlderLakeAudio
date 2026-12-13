// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
import AudioServiceCore

let audioServiceVersion = "0.1.0"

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

    usage: audioservice [start [--plug-policy P] | version | help]
      start                 Run AudioService (default).
      version               Print the service version.
      help                  Show this message.
    """
}

switch parseServiceArguments(Array(CommandLine.arguments.dropFirst())) {
case let .failure(error):
    FileHandle.standardError.write(Data("\(error.message)\n\n\(usage())\n".utf8))
    exit(2)
case .success(.version): print(audioServiceVersion)
case .success(.help): print(usage())
case .success(.start): runService()
}
