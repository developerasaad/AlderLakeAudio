//
//  CoreAudioSystem.swift
//  MSIRoutingCoordinator
//
//  Everything the coordinator does with CoreAudio:
//    * read the device list (UID, transport, output data sources, whether the
//      device has input / output streams) and the default INPUT device;
//    * set the default input device, given its UID (Req 10.12);
//    * listen, on the system object, for default input changes, device-list
//      changes, and coreaudiod restarts.
//
//  Input only (task 11.7 rework, owner direction): output is native
//  AppleHDA/macOS. This file neither reads, sets nor listens to the default
//  output or the default system output; the only write is setDefaultInput,
//  whose selector is fixed. `make check-nowrite` fails the build if either
//  output-default selector (or its four-character code) appears in Sources.
//
//  Only AudioObject property calls are used. No IOProc, no AudioUnit, no
//  AudioQueue, so no audio stream is ever opened (Req 10.13; `make
//  check-nostream` greps for those APIs). Reading
//  kAudioDevicePropertyStreams lists the device's stream objects; it does not
//  start I/O.
//
//  Listeners go through JackAgentCore.ListenerRegistry (task 13.2), which
//  keeps the identical block AudioObjectRemovePropertyListenerBlock needs and
//  removes every registration in stop() (Req 12.5).
//
//  Validates: Requirements 10.11, 10.12, 10.13, 12.5.
//
import Foundation
import CoreAudio
import AudioServiceCore
import AudioServiceCore

enum CAEvent: String {
    case defaultInput, devices, serviceRestarted
}

struct CASnapshot {
    let devices: [DeviceInfo]
    let defaultInput: UID?
    var available: Set<UID> { Set(devices.map { $0.uid }) }
}

final class CoreAudioSystem {
    /// A watched property changed (main queue).
    var onEvent: ((CAEvent) -> Void)?

    private let system = AudioObjectID(kAudioObjectSystemObject)
    private let listeners = ListenerRegistry(backend: CoreAudioListenerBackend())

    private static func address(_ selector: AudioObjectPropertySelector,
                                _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal)
        -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: selector, mScope: scope,
                                   mElement: kAudioObjectPropertyElementMain)
    }

    private static let watched: [(CAEvent, AudioObjectPropertySelector)] = [
        (.defaultInput, kAudioHardwarePropertyDefaultInputDevice),
        (.devices, kAudioHardwarePropertyDevices),
        (.serviceRestarted, kAudioHardwarePropertyServiceRestarted),
    ]

    // MARK: - Listeners

    func start() {
        guard listeners.isEmpty else { return }
        for (event, selector) in CoreAudioSystem.watched {
            let key = ListenerKey(object: system, address: PropertyAddress(CoreAudioSystem.address(selector)))
            if !listeners.add(key, { [weak self] in self?.onEvent?(event) }) {
                Log.shared.error("could not listen for \(event.rawValue) changes")
            }
        }
    }

    /// Remove every listener this class added (Req 12.5).
    func stop() {
        listeners.removeAll()
    }

    /// Live listener registrations (0 after stop).
    var listenerCount: Int { listeners.keys.count }

    // MARK: - Reads

    func snapshot() -> CASnapshot {
        let devices = enumerateDevices()
        let byID = Dictionary(devices.map { ($0.objectID, $0.uid) }, uniquingKeysWith: { a, _ in a })
        var addr = CoreAudioSystem.address(kAudioHardwarePropertyDefaultInputDevice)
        var input: UID?
        if let id = readUInt32(system, &addr), id != kAudioObjectUnknown { input = byID[id] ?? uid(of: id) }
        return CASnapshot(devices: devices, defaultInput: input)
    }

    // MARK: - Write (the only one)

    /// Set the default INPUT device by UID. The UID is translated to the
    /// current AudioObjectID from a fresh device list, so a stale ID is never
    /// used. The selector is fixed: this cannot set any other default.
    @discardableResult
    func setDefaultInput(uid: UID) -> Bool {
        guard var id = enumerateDevices().first(where: { $0.uid == uid && $0.hasInputStreams })?.objectID else {
            Log.shared.error("cannot set default input: input device \"\(uid)\" is not published")
            return false
        }
        var addr = CoreAudioSystem.address(kAudioHardwarePropertyDefaultInputDevice)
        let st = AudioObjectSetPropertyData(system, &addr, 0, nil,
                                            UInt32(MemoryLayout<AudioObjectID>.size), &id)
        if st != noErr {
            Log.shared.error("setting the default input to \"\(uid)\" failed (OSStatus \(st))")
            return false
        }
        return true
    }

    // MARK: - Helpers

    private func enumerateDevices() -> [DeviceInfo] {
        var listAddr = CoreAudioSystem.address(kAudioHardwarePropertyDevices)
        var transportAddr = CoreAudioSystem.address(kAudioDevicePropertyTransportType)
        var sourcesAddr = CoreAudioSystem.address(kAudioDevicePropertyDataSources, kAudioDevicePropertyScopeOutput)
        var inStreams = CoreAudioSystem.address(kAudioDevicePropertyStreams, kAudioDevicePropertyScopeInput)
        var outStreams = CoreAudioSystem.address(kAudioDevicePropertyStreams, kAudioDevicePropertyScopeOutput)
        return readUInt32Array(system, &listAddr).compactMap { id in
            guard let u = uid(of: id) else { return nil }
            return DeviceInfo(objectID: id, uid: u,
                              transport: readUInt32(id, &transportAddr) ?? 0,
                              outputDataSources: readUInt32Array(id, &sourcesAddr),
                              hasInputStreams: dataSize(id, &inStreams) > 0,
                              hasOutputStreams: dataSize(id, &outStreams) > 0)
        }
    }

    private func uid(of id: AudioObjectID) -> UID? {
        var addr = CoreAudioSystem.address(kAudioDevicePropertyDeviceUID)
        guard AudioObjectHasProperty(id, &addr) else { return nil }
        var value: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        guard AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &value) == noErr,
              let s = value else { return nil }
        return s.takeRetainedValue() as String
    }

    private func dataSize(_ id: AudioObjectID, _ addr: inout AudioObjectPropertyAddress) -> UInt32 {
        guard AudioObjectHasProperty(id, &addr) else { return 0 }
        var size: UInt32 = 0
        return AudioObjectGetPropertyDataSize(id, &addr, 0, nil, &size) == noErr ? size : 0
    }

    private func readUInt32(_ id: AudioObjectID, _ addr: inout AudioObjectPropertyAddress) -> UInt32? {
        guard AudioObjectHasProperty(id, &addr) else { return nil }
        var value: UInt32 = 0
        var size = UInt32(MemoryLayout<UInt32>.size)
        return AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &value) == noErr ? value : nil
    }

    private func readUInt32Array(_ id: AudioObjectID, _ addr: inout AudioObjectPropertyAddress) -> [UInt32] {
        let size0 = dataSize(id, &addr)
        guard size0 > 0 else { return [] }
        var size = size0
        var values = [UInt32](repeating: 0, count: Int(size) / MemoryLayout<UInt32>.size)
        guard AudioObjectGetPropertyData(id, &addr, 0, nil, &size, &values) == noErr else { return [] }
        return Array(values.prefix(Int(size) / MemoryLayout<UInt32>.size))
    }
}
