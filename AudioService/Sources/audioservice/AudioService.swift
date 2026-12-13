// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
import AudioServiceCore

/// Owns the complete userspace lifecycle: one jack observer, one routing
/// controller, one power notifier, and direct in-process state transfer.
final class AudioService {
    private let observer = JackObserver()
    private let routing = RoutingController()
    private var stopped = false

    init() {
        observer.onJackState = { [weak self] state in self?.routing.jackStateDidChange(state) }
        observer.onWake = { [weak self] in self?.routing.wake() }
        observer.onFatal = { [weak self] reason in
            Log.shared.error("jack observation stopped after \(reason); input routing remains fail-closed")
            self?.routing.jackStateDidChange(.unknown)
        }
    }

    func start() {
        routing.start()
        observer.start()
        Log.shared.event("AudioService started")
    }

    func stop() {
        guard !stopped else { return }
        stopped = true
        observer.stop()
        routing.stop()
        Log.shared.event("AudioService stopped")
    }
}
