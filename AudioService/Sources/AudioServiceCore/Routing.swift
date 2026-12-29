// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// Input selection. AudioService never sets an output device; AppleHDA and
/// macOS handle speaker and headphone switching.
public typealias UID = String

/// The built-in inputs as CoreAudio publishes them now.
public struct InputRoles: Equatable {
    /// A placeholder while the device is not resolved; it is never published.
    public let headsetMic: UID
    public let internalMic: UID
    /// Every built-in device. Any other default input is external.
    public let builtIn: Set<UID>

    public init(headsetMic: UID, internalMic: UID, otherBuiltIn: Set<UID> = []) {
        self.headsetMic = headsetMic
        self.internalMic = internalMic
        self.builtIn = otherBuiltIn.union([headsetMic, internalMic])
    }
}

/// Everything input selection looks at.
public struct RouteInputs: Equatable {
    public var jack: JackState
    public var defaultInput: UID?
    public var available: Set<UID>
    public var roles: InputRoles
    public var jackChanged: Bool

    public init(jack: JackState, defaultInput: UID?, available: Set<UID>, roles: InputRoles,
                jackChanged: Bool = true) {
        self.jack = jack
        self.defaultInput = defaultInput
        self.available = available
        self.roles = roles
        self.jackChanged = jackChanged
    }
}

/// The built-in input for the jack state.
func builtInTarget(_ x: RouteInputs) -> UID {
    x.jack == .headset ? x.roles.headsetMic : x.roles.internalMic
}

/// The input the rules pick, published or not; nil keeps the current default.
private func pick(_ x: RouteInputs) -> UID? {
    // A missing default is always replaced.
    guard let current = x.defaultInput, x.available.contains(current) else { return builtInTarget(x) }
    // An external input is kept. So is a manual built-in choice while the jack
    // state is unchanged or unknown.
    guard x.roles.builtIn.contains(current), x.jackChanged, x.jack != .unknown else { return nil }
    return builtInTarget(x)
}

/// The default input to set, or nil to leave it.
public func inputToSet(_ x: RouteInputs) -> UID? {
    guard let target = pick(x), x.available.contains(target), target != x.defaultInput else { return nil }
    return target
}

/// The picked input if it is not published yet; RoutingController retries it.
public func unavailableInputTarget(_ x: RouteInputs) -> UID? {
    guard let target = pick(x), !x.available.contains(target) else { return nil }
    return target
}
