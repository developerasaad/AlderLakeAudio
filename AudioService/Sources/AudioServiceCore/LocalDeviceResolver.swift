// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

public enum LocalIdentity {
    /// AppleHDA input data-source IDs on the tested layout 88.
    public static let internalMicSource = fourCC("imic")
    public static let headsetMicSource = fourCC("line")
    /// AppleHDA engines of HDEF (PCI 00:1F.3), codec 0, function group 1.
    public static let hdaInputPrefix = "AppleHDAEngineInput:1F,3,0,1,"
    public static let hdaOutputPrefix = CombinedOutputIdentity.uidPrefix
    /// Placeholders for unresolved inputs. CoreAudio UIDs never take this form.
    public static let unresolvedInternalMic = "<routing:unresolved-internal-mic>"
    public static let unresolvedHeadsetMic = "<routing:unresolved-headset-mic>"
}

/// What AudioService reads about one CoreAudio device.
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
    public let roles: InputRoles
    /// The AppleHDA output, for `status`; never set.
    public let output: RoleResolution
    public let headsetMic: RoleResolution
    public let internalMic: RoleResolution
}

private func isHDAEngine(_ uid: UID) -> Bool {
    uid.hasPrefix(LocalIdentity.hdaInputPrefix) || uid.hasPrefix(LocalIdentity.hdaOutputPrefix)
}

/// Resolve the built-in inputs from a device list. Order-independent.
public func resolveLocalDevices(_ list: [DeviceInfo]) -> ResolvedLocal {
    var output: RoleResolution
    switch resolveCombinedOutput(list) {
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

    var micUID = LocalIdentity.unresolvedHeadsetMic
    if case let .found(u) = headsetMic { micUID = u }
    var internalUID = LocalIdentity.unresolvedInternalMic
    if case let .found(u) = internalMic { internalUID = u }
    var builtIn = Set(list.map { $0.uid }.filter(isHDAEngine))
    if case let .found(u) = output { builtIn.insert(u) }

    let roles = InputRoles(headsetMic: micUID, internalMic: internalUID, otherBuiltIn: builtIn)
    return ResolvedLocal(roles: roles, output: output, headsetMic: headsetMic,
                         internalMic: internalMic)
}
