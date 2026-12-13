//
//  Listener.swift
//  MSIJackAgent
//
//  Event trigger WITHOUT polling (Req 5.1, 5.12), reworked for Option A.
//
//  Layout 200 (AppleALC fork eb0697d) publishes one AppleHDA output device with
//  the speaker path ('ispk') and the headphone path ('hdpn'). AppleHDA flips its
//  kAudioDevicePropertyDataSource (output scope) on node 0x21 presence. This
//  class listens on THAT device, wherever the default output currently is
//  (Bluetooth, USB, ...). The old version listened on the default output, so it
//  missed every jack event while an external device was the default
//  (evidence/native-routing-assessment.md, Q2 benefit 1).
//
//  - The device is found by identity (JackAgentCore.resolveCombinedOutput: UID
//    prefix, else built-in transport + ispk/hdpn), never by device-list index.
//  - kAudioDevicePropertyJackIsConnected is also registered when the device
//    reports it (absent on this machine under Layout_41; unknown for layout 200).
//  - The device is re-resolved and re-registered on kAudioHardwarePropertyDevices
//    and kAudioHardwarePropertyServiceRestarted (coreaudiod restart).
//
//  Every listener goes through JackAgentCore.ListenerRegistry (task 13.2),
//  which keeps the identical block AudioObjectRemovePropertyListenerBlock
//  needs, replaces instead of stacking a re-registration, and removes all of
//  them in stop().
//
//  The CoreAudio-DataSource trigger is the MicFix model
//  (upstream/MicFix/Sources/MicFix/Listener.swift); attribution in ../../NOTICE.
//
//  Validates: Requirements 5.1, 5.12, 12.5 (listener cleanup).
//

import Foundation
import CoreAudio
import AudioServiceCore

enum JackEventSource: String {
    case dataSource
    case jackIsConnected
}

/// Printable four-character code, for logs.
func fourCCString(_ v: UInt32?) -> String {
    guard let v = v else { return "n/a" }
    let bytes = [24, 16, 8, 0].map { UInt8((v >> UInt32($0)) & 0xff) }
    if bytes.allSatisfy({ $0 >= 0x20 && $0 < 0x7f }) {
        return "'" + String(decoding: bytes, as: UTF8.self) + "'"
    }
    return String(format: "0x%08x", v)
}

final class Listener {
    /// A jack-relevant property changed on the combined output (main queue).
    var onJackEvent: ((JackEventSource) -> Void)?
    /// The combined output was (re)registered after a device-list change or a
    /// coreaudiod restart. Events in the gap may have been missed, so the
    /// Agent runs one reconcile read. Not called from start() or on a wake
    /// refresh, because the boot and wake checks follow those directly.
    var onReregistered: (() -> Void)?

    private(set) var device: AudioObjectID = 0
    private(set) var deviceUID: String?

    private let listeners = ListenerRegistry(backend: CoreAudioListenerBackend())

    private let system = AudioObjectID(kAudioObjectSystemObject)

    private static func address(_ selector: AudioObjectPropertySelector,
                                _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal)
        -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: selector, mScope: scope,
                                   mElement: kAudioObjectPropertyElementMain)
    }

    private var dataSourceAddr = Listener.address(kAudioDevicePropertyDataSource, kAudioDevicePropertyScopeOutput)
    private var jackAddr = Listener.address(kAudioDevicePropertyJackIsConnected, kAudioDevicePropertyScopeOutput)
    private var devicesAddr = Listener.address(kAudioHardwarePropertyDevices)
    private var restartAddr = Listener.address(kAudioHardwarePropertyServiceRestarted)

    private func key(_ object: AudioObjectID, _ addr: AudioObjectPropertyAddress) -> ListenerKey {
        ListenerKey(object: object, address: PropertyAddress(addr))
    }

    // MARK: - Lifecycle

    func start() {
        guard !listeners.isRegistered(key(system, devicesAddr)) else { return }
        if !listeners.add(key(system, devicesAddr), { [weak self] in self?.refresh(notify: true, force: false) }) {
            Log.shared.error("could not listen for device-list changes; re-resolution only on wake")
        }
        listeners.add(key(system, restartAddr)) { [weak self] in
            Log.shared.event("coreaudiod restarted; re-registering the jack trigger")
            self?.refresh(notify: true, force: true)
        }
        refresh(notify: false, force: false)
        Log.shared.event("jack watcher started (combined-output DataSource trigger, no polling)")
    }

    /// Release every listener this class added (Req 12.5).
    func stop() {
        listeners.removeAll()
        device = 0
        deviceUID = nil
    }

    /// Live listener registrations (0 after stop).
    var listenerCount: Int { listeners.keys.count }

    // MARK: - Resolution

    /// Re-resolve the combined output and (re)register on it if it changed.
    /// `force` re-registers even when the same device is found (after a
    /// coreaudiod restart the old registrations are not trusted).
    /// Returns true iff a new registration was made.
    @discardableResult
    func refresh(notify: Bool, force: Bool) -> Bool {
        switch resolveCombinedOutput(enumerateDevices()) {
        case let .found(info, match):
            if !force, info.objectID == device, info.uid == deviceUID {
                return false
            }
            unbindDevice()
            bindDevice(info.objectID, uid: info.uid)
            let jackRegistered = listeners.isRegistered(key(info.objectID, jackAddr))
            Log.shared.event("jack trigger on \"\(info.uid)\" (id \(info.objectID), matched by \(match.rawValue), " +
                             "JackIsConnected \(jackRegistered ? "registered" : "absent"))")
            if notify { onReregistered?() }
            return true
        case .notFound:
            if device != 0 {
                Log.shared.event("combined output \"\(deviceUID ?? "?")\" disappeared; jack trigger paused")
                unbindDevice()
            }
            Log.shared.info("combined AppleHDA output ('ispk' or 'hdpn') not found; waiting for a device-list change")
            return false
        case let .ambiguous(uids):
            unbindDevice()
            Log.shared.error("combined output ambiguous (\(uids.joined(separator: ", "))); no jack trigger registered")
            return false
        }
    }

    private func bindDevice(_ id: AudioObjectID, uid: String) {
        guard listeners.add(key(id, dataSourceAddr), { [weak self] in self?.onJackEvent?(.dataSource) }) else {
            Log.shared.error("could not register DataSource listener on \"\(uid)\"")
            return
        }
        device = id
        deviceUID = uid
        if AudioObjectHasProperty(id, &jackAddr) {
            listeners.add(key(id, jackAddr)) { [weak self] in self?.onJackEvent?(.jackIsConnected) }
        }
    }

    private func unbindDevice() {
        guard device != 0 else { return }
        // The device may already be gone; a failed removal is harmless.
        listeners.removeAll(object: device)
        device = 0
        deviceUID = nil
    }

    // MARK: - One-shot reads (boot/wake checks and event cross-checks)

    /// Current output data source of the combined device, or nil.
    func currentDataSource() -> UInt32? {
        guard device != 0 else { return nil }
        return readUInt32(device, &dataSourceAddr)
    }

    /// kAudioDevicePropertyJackIsConnected, or nil when the device lacks it.
    func jackIsConnected() -> Bool? {
        guard device != 0, AudioObjectHasProperty(device, &jackAddr) else { return nil }
        return readUInt32(device, &jackAddr).map { $0 != 0 }
    }

    // MARK: - CoreAudio reads

    private func readUInt32(_ id: AudioObjectID, _ addr: inout AudioObjectPropertyAddress) -> UInt32? {
        guard AudioObjectHasProperty(id, &addr) else { return nil }
        var value: UInt32 = 0
        var size = UInt32(MemoryLayout<UInt32>.size)
        return AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &value) == noErr ? value : nil
    }

    private func readUInt32Array(_ id: AudioObjectID, _ addr: inout AudioObjectPropertyAddress) -> [UInt32] {
        guard AudioObjectHasProperty(id, &addr) else { return [] }
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(id, &addr, 0, nil, &size) == noErr, size > 0 else { return [] }
        var values = [UInt32](repeating: 0, count: Int(size) / MemoryLayout<UInt32>.size)
        guard AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &values) == noErr else { return [] }
        return Array(values.prefix(Int(size) / MemoryLayout<UInt32>.size))
    }

    private func readString(_ id: AudioObjectID, _ addr: inout AudioObjectPropertyAddress) -> String? {
        guard AudioObjectHasProperty(id, &addr) else { return nil }
        var value: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        guard AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &value) == noErr,
              let s = value else { return nil }
        return s.takeRetainedValue() as String
    }

    /// Identity facts for every device. The list order is not used for
    /// selection (resolveCombinedOutput is order-independent).
    private func enumerateDevices() -> [OutputDeviceInfo] {
        var listAddr = Listener.address(kAudioHardwarePropertyDevices)
        var uidAddr = Listener.address(kAudioDevicePropertyDeviceUID)
        var transportAddr = Listener.address(kAudioDevicePropertyTransportType)
        var sourcesAddr = Listener.address(kAudioDevicePropertyDataSources, kAudioDevicePropertyScopeOutput)
        return readUInt32Array(system, &listAddr).compactMap { id in
            guard let uid = readString(id, &uidAddr) else { return nil }
            return OutputDeviceInfo(objectID: id, uid: uid,
                                    transport: readUInt32(id, &transportAddr) ?? 0,
                                    outputDataSources: readUInt32Array(id, &sourcesAddr))
        }
    }
}
