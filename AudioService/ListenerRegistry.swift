// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
/// A CoreAudio property address as plain numbers (selector, scope, element),
/// so the registry needs no CoreAudio import.
struct PropertyAddress: Hashable {
    let selector: UInt32
    let scope: UInt32
    let element: UInt32
    init(selector: UInt32, scope: UInt32, element: UInt32) {
        self.selector = selector
        self.scope = scope
        self.element = element
    }
}

/// One listener registration: an AudioObjectID and a property address.
struct ListenerKey: Hashable {
    let object: UInt32
    let address: PropertyAddress
    init(object: UInt32, address: PropertyAddress) {
        self.object = object
        self.address = address
    }
}

/// Adds and removes the real listeners.
protocol PropertyListenerBackend: AnyObject {
    /// Register `handler` for `key`. Returns the token `removeListener` needs,
    /// or nil when the registration failed (nothing to remove later).
    func addListener(_ key: ListenerKey, _ handler: @escaping () -> Void) -> AnyObject?
    /// Remove the registration `token` stands for. False when the backend
    /// reports a failure (for example a device that is already gone).
    @discardableResult
    func removeListener(_ key: ListenerKey, token: AnyObject) -> Bool
}

final class ListenerRegistry {
    private let backend: PropertyListenerBackend
    private var live: [ListenerKey: AnyObject] = [:]

    init(backend: PropertyListenerBackend) {
        self.backend = backend
    }

    /// Keys with a live registration.
    var keys: Set<ListenerKey> { Set(live.keys) }
    var isEmpty: Bool { live.isEmpty }
    func isRegistered(_ key: ListenerKey) -> Bool { live[key] != nil }

    /// Register `handler` for `key`, replacing an earlier registration of the
    /// same key. False when the backend refused (nothing is kept).
    @discardableResult
    func add(_ key: ListenerKey, _ handler: @escaping () -> Void) -> Bool {
        remove(key)
        guard let token = backend.addListener(key, handler) else { return false }
        live[key] = token
        return true
    }

    /// Remove the registration of `key`, if any.
    func remove(_ key: ListenerKey) {
        if let token = live.removeValue(forKey: key) {
            backend.removeListener(key, token: token)
        }
    }

    /// Remove every registration on `object` (a device that went away).
    func removeAll(object: UInt32) {
        for key in Array(live.keys) where key.object == object { remove(key) }
    }

    func removeAll() {
        for key in Array(live.keys) { remove(key) }
    }

    deinit { removeAll() }
}
