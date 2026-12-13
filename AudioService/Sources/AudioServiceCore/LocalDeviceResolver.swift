// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
public enum LocalIdentity {
    /// TGLDmic device UID of the DMIC hardware profile, id 3 (TGLDmic/hal/EnhancedAudio.hpp).
    public static let dmicUID = "TGLDmic_InternalMic_P3_UID"
    /// Upstream / Acer TGLDmic UID. Local if it ever appears, never a target.
    public static let upstreamDmicUID = "TGLDmic_InternalMic_UID"
    /// AppleHDA engines of HDEF (PCI 00:1F.3), codec 0, function group 1.
    public static let hdaInputPrefix = "AppleHDAEngineInput:1F,3,0,1,"
    public static let hdaOutputPrefix = CombinedOutputIdentity.uidPrefix
    /// Placeholders for unresolved roles. CoreAudio UIDs never take this form.
    public static let unresolvedOutput = "<routing:unresolved-output>"
    public static let unresolvedHeadsetMic = "<routing:unresolved-headset-mic>"
}

/// What the coordinator reads about one CoreAudio device.
public struct DeviceInfo: Equatable {
    public let objectID: UInt32
    public let uid: UID
    public let transport: UInt32
    public let outputDataSources: [UInt32]
    public let hasInputStreams: Bool
    public let hasOutputStreams: Bool

    public init(objectID: UInt32, uid: UID, transport: UInt32,
                outputDataSources: [UInt32] = [],
                hasInputStreams: Bool, hasOutputStreams: Bool) {
        self.objectID = objectID
        self.uid = uid
        self.transport = transport
        self.outputDataSources = outputDataSources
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
    // Never an input role: the output yields to the inputs, not the reverse.
    if case let .found(u) = output, u == LocalIdentity.dmicUID || u.hasPrefix(LocalIdentity.hdaInputPrefix) {
        output = .notFound
    }

    // Independent of `output` (input-only coordinator).
    let mics = list.filter { $0.hasInputStreams && $0.uid.hasPrefix(LocalIdentity.hdaInputPrefix) }
        .map { $0.uid }
    let headsetMic: RoleResolution
    switch mics.count {
    case 0: headsetMic = .notFound
    case 1: headsetMic = .found(mics[0])
    default: headsetMic = .ambiguous(mics.sorted())
    }

    var outUID = LocalIdentity.unresolvedOutput
    if case let .found(u) = output { outUID = u }
    var micUID = LocalIdentity.unresolvedHeadsetMic
    if case let .found(u) = headsetMic { micUID = u }

    let named: Set<UID> = [outUID, micUID, LocalIdentity.dmicUID]
    var other = Set(list.map { $0.uid }.filter(isHDAEngine))
    other.insert(LocalIdentity.upstreamDmicUID)
    other.subtract(named)

    // Cannot throw: the UIDs are non-empty, the headset mic has the input
    // prefix and the output never does (nor is it the DMIC), the placeholders
    // differ from each other and from the DMIC UID, and `other` excludes the
    // named UIDs.
    let devices = try! LocalDevices(speaker: outUID, headphone: outUID,
                                    headsetMic: micUID, dmic: LocalIdentity.dmicUID,
                                    otherLocal: other)
    return ResolvedLocal(devices: devices, output: output, headsetMic: headsetMic)
}
