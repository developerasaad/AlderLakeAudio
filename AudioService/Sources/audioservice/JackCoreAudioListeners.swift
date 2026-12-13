//
//  CoreAudioListeners.swift
//  MSIRoutingCoordinator
//
//  The CoreAudio side of JackAgentCore.ListenerRegistry (task 13.2, Req
//  12.5). The token is the listener block itself:
//  AudioObjectRemovePropertyListenerBlock removes only the identical block,
//  so the block is created once, kept in the token, and passed again on
//  removal. Same file in forks/jack-agent.
//
import Foundation
import CoreAudio
import AudioServiceCore

extension PropertyAddress {
    init(_ a: AudioObjectPropertyAddress) {
        self.init(selector: a.mSelector, scope: a.mScope, element: a.mElement)
    }
    var audioAddress: AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: selector, mScope: scope, mElement: element)
    }
}

final class CoreAudioListenerBackend: PropertyListenerBackend {
    private final class Token {
        let block: AudioObjectPropertyListenerBlock
        init(_ block: @escaping AudioObjectPropertyListenerBlock) { self.block = block }
    }

    /// Listener blocks run on the main queue.
    func addListener(_ key: ListenerKey, _ handler: @escaping () -> Void) -> AnyObject? {
        var addr = key.address.audioAddress
        let block: AudioObjectPropertyListenerBlock = { _, _ in handler() }
        guard AudioObjectAddPropertyListenerBlock(key.object, &addr, DispatchQueue.main, block) == noErr else {
            return nil
        }
        return Token(block)
    }

    @discardableResult
    func removeListener(_ key: ListenerKey, token: AnyObject) -> Bool {
        guard let t = token as? Token else { return false }
        var addr = key.address.audioAddress
        // The device may already be gone; a failed removal is harmless.
        return AudioObjectRemovePropertyListenerBlock(key.object, &addr, DispatchQueue.main, t.block) == noErr
    }
}
