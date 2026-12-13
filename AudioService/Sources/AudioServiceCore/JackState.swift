// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
/// The Jack_State of the Combo_Jack (requirements glossary). `.unknown` is
/// the result of a failed pin-sense read and the agent's failure state; the
public enum JackState: String, Equatable, CaseIterable {
    case unplugged = "Unplugged"
    case headphones = "Headphones"
    case headset = "Headset"
    case unknown = "Unknown"
}

/// Microphone wiring of a Headset plug, carried in the state.json payload
/// ("headsetType"). The observational agent cannot tell CTIA from OMTP (that
/// needs vendor COEF access), so it publishes `.none` for Headphones and
/// Unplugged and `.unknown` for Headset and Unknown. `.ctia`/`.omtp` stay in
/// the schema for compatibility.
public enum HeadsetType: String, Equatable, CaseIterable {
    case none = "None"
    case ctia = "CTIA"
    case omtp = "OMTP"
    case unknown = "Unknown"
}
