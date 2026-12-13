// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation

/// Input-only routing model. AppleHDA remains responsible for output selection.
public typealias UID = String

/// Whether a CoreAudio device is a Local_Device or an External_Device.
public enum Locality: String, Equatable {
    case local = "Local"
    case external = "External"
}

public enum LocalDevicesError: Error, Equatable {
    case emptyUID
    case micsNotDistinct
    case micEqualsOutput
    case otherLocalRepeatsNamed
}

/// CoreAudio UIDs of the Local_Devices (mirrors `routing.LocalDevices`).
public struct LocalDevices: Equatable {
    public let speaker: UID
    public let headphone: UID
    public let headsetMic: UID
    public let dmic: UID
    public let otherLocal: Set<UID>

    public init(speaker: UID, headphone: UID, headsetMic: UID, dmic: UID,
                otherLocal: Set<UID> = []) throws {
        let named = [speaker, headphone, headsetMic, dmic]
        if named.contains(where: { $0.isEmpty }) { throw LocalDevicesError.emptyUID }
        if headsetMic == dmic { throw LocalDevicesError.micsNotDistinct }
        let outputs: Set<UID> = [speaker, headphone]
        if outputs.contains(headsetMic) || outputs.contains(dmic) {
            throw LocalDevicesError.micEqualsOutput
        }
        if !otherLocal.isDisjoint(with: named) { throw LocalDevicesError.otherLocalRepeatsNamed }
        self.speaker = speaker
        self.headphone = headphone
        self.headsetMic = headsetMic
        self.dmic = dmic
        self.otherLocal = otherLocal
    }

    /// True if speaker and headphone are one device (combined mode).
    public var combinedOutput: Bool { speaker == headphone }

    public var allLocal: Set<UID> {
        Set([speaker, headphone, headsetMic, dmic]).union(otherLocal)
    }

    /// Local / External for a UID, nil for a nil default.
    public func locality(_ uid: UID?) -> Locality? {
        guard let uid = uid else { return nil }
        return allLocal.contains(uid) ? .local : .external
    }
}

/// Everything the reducer looks at (mirrors `routing.RouteInputs`).
public struct RouteInputs: Equatable {
    public var jack: JackState
    public var defaultOutput: UID?
    public var defaultInput: UID?
    public var defaultSysout: UID?
    public var available: Set<UID>
    public var local: LocalDevices
    public var jackChanged: Bool

    public init(jack: JackState, defaultOutput: UID?, defaultInput: UID?,
                defaultSysout: UID?, available: Set<UID>, local: LocalDevices,
                jackChanged: Bool = true) {
        self.jack = jack
        self.defaultOutput = defaultOutput
        self.defaultInput = defaultInput
        self.defaultSysout = defaultSysout
        self.available = available
        self.local = local
        self.jackChanged = jackChanged
    }

    public var outLoc: Locality? { local.locality(defaultOutput) }
    public var inLoc: Locality? { local.locality(defaultInput) }
    public var sysoutLoc: Locality? { local.locality(defaultSysout) }
}

/// Default-device changes to issue; nil means no change.
public struct RouteAction: Equatable {
    public var setOutput: UID?
    public var setInput: UID?
    public var setSysout: UID?

    public init(setOutput: UID? = nil, setInput: UID? = nil, setSysout: UID? = nil) {
        self.setOutput = setOutput
        self.setInput = setInput
        self.setSysout = setSysout
    }

    public var isNoop: Bool { setOutput == nil && setInput == nil && setSysout == nil }
    public static let noChange = RouteAction()
}

public func localTargets(_ jack: JackState, _ local: LocalDevices) -> (UID?, UID?) {
    switch jack {
    case .unplugged: return (local.speaker, local.dmic)
    case .headphones: return (local.headphone, local.dmic)
    case .headset: return (local.headphone, local.headsetMic)
    case .unknown: return (nil, nil)
    }
}

/// (output, input) used when a default is missing; speaker + DMIC on Unknown.
public func fallbackTargets(_ jack: JackState, _ local: LocalDevices) -> (UID, UID) {
    switch jack {
    case .unplugged, .unknown: return (local.speaker, local.dmic)
    case .headphones: return (local.headphone, local.dmic)
    case .headset: return (local.headphone, local.headsetMic)
    }
}

/// Rules 1-5 for one direction, before the availability filter
/// (mirrors `routing._choose`). nil means keep the current default.
private func choose(_ cur: UID?, _ tableTarget: UID?, _ fallbackTarget: UID,
                    _ x: RouteInputs) -> UID? {
    guard let cur = cur, x.available.contains(cur) else { return fallbackTarget }  // 1
    if x.local.locality(cur) == .external { return nil }                            // 2
    if !x.jackChanged { return nil }                                                // 5
    return tableTarget                                                              // 3 / 4
}

/// Mirrors `routing._decide`.
private func decide(_ cur: UID?, _ tableTarget: UID?, _ fallbackTarget: UID,
                    _ x: RouteInputs) -> UID? {
    guard let target = choose(cur, tableTarget, fallbackTarget, x),
          x.available.contains(target), target != cur else { return nil }
    return target
}

/// Map routing inputs to the default-device changes to issue
/// (mirrors `routing.reduce_route`).
public func reduceRoute(_ x: RouteInputs) -> RouteAction {
    let (outT, inT) = localTargets(x.jack, x.local)
    let (outFb, inFb) = fallbackTargets(x.jack, x.local)
    let setOutput = decide(x.defaultOutput, outT, outFb, x)
    let setInput = decide(x.defaultInput, inT, inFb, x)
    var setSysout: UID?
    if let o = setOutput, x.sysoutLoc == .local, x.defaultSysout != o {
        setSysout = o
    }
    return RouteAction(setOutput: setOutput, setInput: setInput, setSysout: setSysout)
}

/// (output, input) targets the rules chose that are not available
/// (mirrors `routing.unavailable_targets`). The coordinator retries these
public func unavailableTargets(_ x: RouteInputs) -> (output: UID?, input: UID?) {
    let (outT, inT) = localTargets(x.jack, x.local)
    let (outFb, inFb) = fallbackTargets(x.jack, x.local)
    func missing(_ cur: UID?, _ t: UID?, _ fb: UID) -> UID? {
        guard let target = choose(cur, t, fb, x), !x.available.contains(target) else { return nil }
        return target
    }
    return (missing(x.defaultOutput, outT, outFb), missing(x.defaultInput, inT, inFb))
}

/// What the Routing_Coordinator issues: the default input only (mirrors
/// `routing.CoordinatorAction`). There is no output or system-output field:
public struct CoordinatorAction: Equatable {
    public var setInput: UID?

    public init(setInput: UID? = nil) {
        self.setInput = setInput
    }

    public var isNoop: Bool { setInput == nil }
    public static let noChange = CoordinatorAction()
}

/// The input part of `reduceRoute`; setOutput / setSysout are ignored
/// (mirrors `routing.coordinator_action`). Reads neither defaultOutput nor
/// defaultSysout.
public func coordinatorAction(_ x: RouteInputs) -> CoordinatorAction {
    CoordinatorAction(setInput: reduceRoute(x).setInput)
}

/// (mirrors `routing.unavailable_input_target`).
public func unavailableInputTarget(_ x: RouteInputs) -> UID? {
    unavailableTargets(x).input
}

/// The state after CoreAudio applies `action` (mirrors `routing.apply_action`).
public func applyAction(_ x: RouteInputs, _ a: RouteAction, jackChanged: Bool = false) -> RouteInputs {
    var y = x
    if let o = a.setOutput { y.defaultOutput = o }
    if let i = a.setInput { y.defaultInput = i }
    if let s = a.setSysout { y.defaultSysout = s }
    y.jackChanged = jackChanged
    return y
}
