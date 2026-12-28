// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
public enum LocalIdentity {
    /// AppleHDA input data-source IDs on the tested layout 88.
    public static let internalMicSource = fourCC("imic")
    public static let headsetMicSource = fourCC("line")
    /// AppleHDA engines of HDEF (PCI 00:1F.3), codec 0, function group 1.
    public static let hdaInputPrefix = "AppleHDAEngineInput:1F,3,0,1,"
    public static let hdaOutputPrefix = CombinedOutputIdentity.uidPrefix
    /// Placeholders for unresolved roles. CoreAudio UIDs never take this form.
    public static let unresolvedOutput = "<routing:unresolved-output>"
    public static let unresolvedInternalMic = "<routing:unresolved-internal-mic>"
    public static let unresolvedHeadsetMic = "<routing:unresolved-headset-mic>"
}

/// What the coordinator reads about one CoreAudio device.
public struct DeviceInfo: Equatable {
    public let objectID: UInt32
    public let uid: UID
    public let transport: UInt32
    public let outputDataSources: [UInt32]
    public let inputDataSources: [UInt32]
    public let hasInputStreams: Bool
    public let hasOutputStreams: Bool

    public init(objectID: UInt32, uid: UID, transport: UInt32,
                outputDataSources: [UInt32] = [], inputDataSources: [UInt32] = [],
                hasInputStreams: Bool, hasOutputStreams: Bool) {
        self.objectID = objectID
        self.uid = uid
        self.transport = transport
        self.outputDataSources = outputDataSources
        self.inputDataSources = inputDataSources
        self.hasInputStreams = hasInputStreams
        self.hasOutputStreams = hasOutputStreams
    }
}

public enum RoleResolution: Equatable {
    case found(UID)
    case notFound
    case ambiguous([UID])
}

public struct ResolvedLocal: Equatable {
    public let devices: LocalDevices
    public let output: RoleResolution
    public let headsetMic: RoleResolution
    public let internalMic: RoleResolution
}

private func isHDAEngine(_ uid: UID) -> Bool {
    uid.hasPrefix(LocalIdentity.hdaInputPrefix) || uid.hasPrefix(LocalIdentity.hdaOutputPrefix)
}

/// Resolve the local roles from a device list. Order-independent.
public func resolveLocalDevices(_ list: [DeviceInfo]) -> ResolvedLocal {
    var output: RoleResolution
    switch resolveCombinedOutput(list.map {
        OutputDeviceInfo(objectID: $0.objectID, uid: $0.uid, transport: $0.transport,
                         outputDataSources: $0.outputDataSources)
    }) {
    case let .found(info, _): output = .found(info.uid)
    case .notFound: output = .notFound
    case let .ambiguous(uids): output = .ambiguous(uids)
    }
    // Only real input engines on this controller, not display audio or USB.
    let mics = list.filter {
        $0.hasInputStreams && $0.uid.hasPrefix(LocalIdentity.hdaInputPrefix)
    }
    func resolve(_ source: UInt32) -> RoleResolution {
        // A device exposing both sources is not two independently routable mics.
        // Require exactly one matching input source and one matching device.
        let matches = Set(mics.filter { mic in
            Set(mic.inputDataSources) == [source] &&
                mics.filter { $0.uid == mic.uid }.allSatisfy { Set($0.inputDataSources) == [source] }
        }.map { $0.uid }).sorted()
        switch matches.count {
        case 0: return .notFound
        case 1: return .found(matches[0])
        default: return .ambiguous(matches)
        }
    }
    let headsetMic = resolve(LocalIdentity.headsetMicSource)
    let internalMic = resolve(LocalIdentity.internalMicSource)

    if case let .found(u) = output, u.hasPrefix(LocalIdentity.hdaInputPrefix) {
        output = .notFound
    }
    var outUID = LocalIdentity.unresolvedOutput
    if case let .found(u) = output { outUID = u }
    var micUID = LocalIdentity.unresolvedHeadsetMic
    if case let .found(u) = headsetMic { micUID = u }
    var internalUID = LocalIdentity.unresolvedInternalMic
    if case let .found(u) = internalMic { internalUID = u }

    let named: Set<UID> = [outUID, micUID, internalUID]
    let other = Set(list.map { $0.uid }.filter(isHDAEngine)).subtracting(named)
    // The two roles require mutually exclusive source IDs and cannot equal
    // the output. Unresolved placeholders are distinct and never published.
    let devices = try! LocalDevices(speaker: outUID, headphone: outUID,
                                    headsetMic: micUID, dmic: internalUID,
                                    otherLocal: other)
    return ResolvedLocal(devices: devices, output: output, headsetMic: headsetMic,
                         internalMic: internalMic)
}
