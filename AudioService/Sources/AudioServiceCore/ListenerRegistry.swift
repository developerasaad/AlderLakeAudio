//
//  ListenerRegistry.swift
//  JackAgentCore
//
//  Book-keeping for CoreAudio property listeners (task 13.2, Requirement
//  12.5). Every listener the jack agent and the routing coordinator add goes
//  through one registry, which keeps the token the backend needs to remove it
//  (for CoreAudio: the identical listener block, because
//  AudioObjectRemovePropertyListenerBlock removes only that block). So
//  removeAll() at stop removes every listener that was added, a re-add of the
//  same object and address replaces the old listener instead of stacking a
//  second one, and a failed add leaves nothing to remove.
//
//  Pure: the CoreAudio calls live in a backend (CoreAudioListenerBackend in
//  each executable). ListenerRegistryTests drives it with a counting fake.
//
//  Validates: Requirement 12.5.
//
import Foundation

/// A CoreAudio property address as plain numbers (selector, scope, element),
/// so the registry needs no CoreAudio import.
public struct PropertyAddress: Hashable {
    public let selector: UInt32
    public let scope: UInt32
    public let element: UInt32
    public init(selector: UInt32, scope: UInt32, element: UInt32) {
        self.selector = selector
        self.scope = scope
        self.element = element
    }
}

/// One listener registration: an AudioObjectID and a property address.
public struct ListenerKey: Hashable {
    public let object: UInt32
    public let address: PropertyAddress
    public init(object: UInt32, address: PropertyAddress) {
        self.object = object
        self.address = address
    }
}

/// Adds and removes the real listeners.
public protocol PropertyListenerBackend: AnyObject {
    /// Register `handler` for `key`. Returns the token `removeListener` needs,
    /// or nil when the registration failed (nothing to remove later).
    func addListener(_ key: ListenerKey, _ handler: @escaping () -> Void) -> AnyObject?
    /// Remove the registration `token` stands for. False when the backend
    /// reports a failure (for example a device that is already gone).
    @discardableResult
    func removeListener(_ key: ListenerKey, token: AnyObject) -> Bool
}

public final class ListenerRegistry {
    private let backend: PropertyListenerBackend
    private var live: [ListenerKey: AnyObject] = [:]

    public init(backend: PropertyListenerBackend) {
        self.backend = backend
    }

    /// Keys with a live registration.
    public var keys: Set<ListenerKey> { Set(live.keys) }
    public var isEmpty: Bool { live.isEmpty }
    public func isRegistered(_ key: ListenerKey) -> Bool { live[key] != nil }

    /// Register `handler` for `key`, replacing an earlier registration of the
    /// same key. False when the backend refused (nothing is kept).
    @discardableResult
    public func add(_ key: ListenerKey, _ handler: @escaping () -> Void) -> Bool {
        remove(key)
        guard let token = backend.addListener(key, handler) else { return false }
        live[key] = token
        return true
    }

    /// Remove the registration of `key`, if any.
    public func remove(_ key: ListenerKey) {
        if let token = live.removeValue(forKey: key) {
            backend.removeListener(key, token: token)
        }
    }

    /// Remove every registration on `object` (a device that went away).
    public func removeAll(object: UInt32) {
        for key in Array(live.keys) where key.object == object { remove(key) }
    }

    /// Remove every registration (stop, Req 12.5).
    public func removeAll() {
        for key in Array(live.keys) { remove(key) }
    }

    deinit { removeAll() }
}
