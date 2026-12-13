//
//  CombinedOutput.swift
//  JackAgentCore
//
//  Pure identification of the AppleHDA combined output device that layout 200
//  publishes under Option A (AppleALC fork commit eb0697d): one output device
//  with the speaker path 0x14 (data source 'ispk') and the headphone path 0x21
//  (data source 'hdpn'). AppleHDA flips that device's data source on 0x21
//  presence, so its kAudioDevicePropertyDataSource is the agent's jack trigger
//  whichever device is the current default output.
//
//  The device is chosen by a stable identity, never by its index in the
//  CoreAudio device list (whose order and AudioObjectIDs change when
//  coreaudiod restarts or a device reappears):
//
//    1. UID tier: UID starts with "AppleHDAEngineOutput:1F,3,0,1," (HDEF at PCI
//       00:1F.3, codec 0, function group 1; see
//       evidence/native-routing/coreaudio-snapshot-layout41.txt) AND the output
//       data sources include 'ispk' or 'hdpn'. AppleHDA lists only the
//       current one (hardware finding, see hasSpeakerOrHeadphoneSource).
//    2. Fallback tier: transport 'bltn' (built-in) AND 'ispk' or 'hdpn'.
//
//  A tier with more than one candidate is ambiguous and selects nothing (the
//  agent then relies on its boot/wake checks until the list changes). The
//  result does not depend on the order of the input list.
//
//  Foundation only, no CoreAudio import, so it unit-tests without hardware.
//
//  Validates: Requirements 5.1, 5.12.
//

import Foundation

/// Encode a four-character code ("ispk") the way CoreAudio does (big-endian).
public func fourCC(_ s: String) -> UInt32 {
    precondition(s.utf8.count == 4, "four-character code must be 4 bytes")
    return s.utf8.reduce(0) { ($0 << 8) | UInt32($1) }
}

public enum CombinedOutputIdentity {
    /// UID prefix of the AppleHDA output engines for this controller + codec.
    public static let uidPrefix = "AppleHDAEngineOutput:1F,3,0,1,"
    /// kAudioDeviceTransportTypeBuiltIn.
    public static let transportBuiltIn: UInt32 = fourCC("bltn")
    /// Speaker path data source (Internal Speakers).
    public static let dataSourceInternalSpeaker: UInt32 = fourCC("ispk")
    /// Headphone path data source (Headphones).
    public static let dataSourceHeadphones: UInt32 = fourCC("hdpn")
}

/// What the agent reads about one CoreAudio device to identify it.
public struct OutputDeviceInfo: Equatable {
    public let objectID: UInt32
    public let uid: String
    public let transport: UInt32
    public let outputDataSources: [UInt32]

    public init(objectID: UInt32, uid: String, transport: UInt32, outputDataSources: [UInt32]) {
        self.objectID = objectID
        self.uid = uid
        self.transport = transport
        self.outputDataSources = outputDataSources
    }

    /// True iff the device offers the speaker or the headphone data source.
    ///
    /// Hardware finding (Stage B, layout 200, macOS 15.8.3): AppleHDA's
    /// combined output lists only the CURRENT data source in
    /// kAudioDevicePropertyDataSources ('ispk' with nothing plugged, 'hdpn'
    /// with a plug), never both at once. Requiring both made the device
    /// unidentifiable. The split layouts (Layout_41, b064a0c) publish two
    /// AppleHDA outputs with one source each, so they resolve as ambiguous and
    /// are still never selected.
    var hasSpeakerOrHeadphoneSource: Bool {
        outputDataSources.contains(CombinedOutputIdentity.dataSourceInternalSpeaker)
            || outputDataSources.contains(CombinedOutputIdentity.dataSourceHeadphones)
    }
}

/// Which identity rule selected the device.
public enum CombinedOutputMatch: String, Equatable {
    case uid = "uid"
    case builtInDataSources = "transport+dataSources"
}

public enum CombinedOutputResolution: Equatable {
    case found(OutputDeviceInfo, CombinedOutputMatch)
    case notFound
    /// More than one device matched the deciding tier; UIDs sorted.
    case ambiguous([String])
}

/// Select the AppleHDA combined output from a device list by identity.
public func resolveCombinedOutput(_ devices: [OutputDeviceInfo]) -> CombinedOutputResolution {
    let combined = devices.filter { $0.hasSpeakerOrHeadphoneSource }

    let byUID = combined.filter { $0.uid.hasPrefix(CombinedOutputIdentity.uidPrefix) }
    if byUID.count == 1 { return .found(byUID[0], .uid) }
    if byUID.count > 1 { return .ambiguous(byUID.map { $0.uid }.sorted()) }

    let builtIn = combined.filter { $0.transport == CombinedOutputIdentity.transportBuiltIn }
    if builtIn.count == 1 { return .found(builtIn[0], .builtInDataSources) }
    if builtIn.count > 1 { return .ambiguous(builtIn.map { $0.uid }.sorted()) }

    return .notFound
}

/// AppleHDA's view of 0x21 presence, read from the combined device's current
/// data source: 'hdpn' => present, 'ispk' => absent, anything else => nil.
/// Used only as a cross-check; Jack_State comes from the 0x21 pin sense.
public func presenceFromDataSource(_ dataSource: UInt32?) -> Bool? {
    switch dataSource {
    case CombinedOutputIdentity.dataSourceHeadphones?: return true
    case CombinedOutputIdentity.dataSourceInternalSpeaker?: return false
    default: return nil
    }
}

/// True iff a native signal that is available (data source, JackIsConnected)
/// disagrees with the 0x21 pin sense. Missing signals never count as
/// disagreement.
public func nativePresenceDisagrees(pinSensePresent: Bool,
                                    dataSource: UInt32?,
                                    jackIsConnected: Bool?) -> Bool {
    if let ds = presenceFromDataSource(dataSource), ds != pinSensePresent { return true }
    if let jack = jackIsConnected, jack != pinSensePresent { return true }
    return false
}
