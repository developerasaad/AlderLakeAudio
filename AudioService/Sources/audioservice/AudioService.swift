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
    private var routingStarted = false

    init() {
        observer.onActivated = { [weak self] in
            guard let self = self, !self.stopped else { return }
            self.routingStarted = true
            self.routing.start()
        }
        observer.onJackState = { [weak self] state in
            guard let self = self, self.routingStarted else { return }
            self.routing.jackStateDidChange(state)
        }
        observer.onWake = { [weak self] in self?.routing.wake() }
        observer.onFatal = { [weak self] reason in
            Log.shared.error("jack observation stopped after \(reason); input routing remains fail-closed")
            if let self = self, self.routingStarted { self.routing.stop() }
        }
    }

    func start() {
        observer.start()
        Log.shared.event("AudioService started")
    }

    func stop() {
        guard !stopped else { return }
        stopped = true
        observer.stop()
        if routingStarted { routing.stop() }
        Log.shared.event("AudioService stopped")
    }
}
