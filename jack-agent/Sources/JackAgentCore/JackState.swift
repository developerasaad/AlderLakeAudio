//
//  JackState.swift
//  JackAgentCore
//
//  Jack_State / HeadsetType value types for the MSI Modern 14 C12MO
//  Jack_Event_Path. They mirror the enums in tools/headset_classifier.py and
//  are the one JackState definition the routing coordinator also uses.
//
//  Pure value types. Foundation only, so this module compiles and unit-tests
//  without CoreAudio/IOKit and without hardware.
//
//  Validates: Requirements 5.2, 5.10.
//
import Foundation

/// The Jack_State of the Combo_Jack (requirements glossary). `.unknown` is
/// the result of a failed pin-sense read and the agent's failure state; the
/// routing coordinator moves no default on it (Req 6.3, 12.6).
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
