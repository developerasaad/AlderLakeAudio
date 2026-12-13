//
//  GetVerbAllowlist.swift
//  JackAgentCore
//
//  The read-only verb gate of the observational jack agent (task 6.6,
//  observational rework; owner direction: no vendor COEF, COEFEX, pin-control
//  or any other SET verb). Every HDA verb the agent sends goes through
//  ReadOnlyVerbConduit.sendVerbRaw, which refuses anything that is not one of
//  three GET verbs with a zero payload on codec address 0:
//
//    0xF09  GET_PIN_SENSE              (classification: 0x21 and 0x19)
//    0xF07  GET_PIN_WIDGET_CONTROL     (logging: 0x14, 0x19, 0x21)
//    0xF1C  GET_CONFIGURATION_DEFAULT  (diagnostics)
//
//  The conduit never calls its transport for a refused command, so a refused
//  verb never reaches AppleALC's ALCUserClientProvider. The transport (the
//  IOConnectCallScalarMethod call) lives in the executable's VerbClient and is
//  reachable only through this conduit. GetVerbAllowlistTests proves the
//  refusal over every 12-bit verb id; `make check-nowrite` and
//  SourceNoWriteTests fail the build if a SET opcode appears in Sources/.
//
//  Command encoding (AppleALC / MicFix convention): nid << 20 | verb << 8 |
//  param, decoded into the three scalars the user client takes.
//
//  Validates: Requirements 5.11 (no sample data), 4.10/7.1 (gate), and the
//  owner's observational direction (no codec writes).
//
import Foundation

/// The only HDA verbs the agent may send. All are GET verbs.
public enum GetVerb: UInt32, CaseIterable {
    case pinSense = 0xF09
    case pinWidgetControl = 0xF07
    case configurationDefault = 0xF1C
}

/// A command split into the three scalars ALCUserClient::executeVerb takes.
public struct DecodedVerb: Equatable {
    public let codecAddress: UInt32   // bits 31:28, must be 0
    public let nid: UInt32            // bits 27:20
    public let verb: UInt32           // bits 19:8 (12-bit verb id)
    public let param: UInt32          // bits 7:0
    public init(_ command: UInt32) {
        codecAddress = command >> 28
        nid = (command >> 20) & 0xFF
        verb = (command >> 8) & 0xFFF
        param = command & 0xFF
    }
}

/// Encode a GET verb for node `nid` (payload 0). The only command builder in
/// the package; it cannot express a SET verb.
public func getVerbCommand(_ nid: UInt32, _ verb: GetVerb) -> UInt32 {
    precondition(nid <= 0xFF, "node id must fit 8 bits")
    return (nid << 20) | (verb.rawValue << 8)
}

public enum VerbRefusal: Equatable {
    case notAGetVerb(UInt32)       // verb id outside the allowlist
    case nonZeroPayload(UInt32)    // GET verbs here take payload 0
    case codecAddress(UInt32)      // only codec 0 (the ALC256)
}

/// nil if `command` is allowed, else why it is refused.
public func verbRefusal(_ command: UInt32) -> VerbRefusal? {
    let d = DecodedVerb(command)
    if d.codecAddress != 0 { return .codecAddress(d.codecAddress) }
    guard GetVerb(rawValue: d.verb) != nil else { return .notAGetVerb(d.verb) }
    if d.param != 0 { return .nonZeroPayload(d.param) }
    return nil
}

public func isAllowedVerb(_ command: UInt32) -> Bool { verbRefusal(command) == nil }

/// The single path from the agent to the codec. `transport` performs the real
/// call with already-checked (nid, verb, param) and returns the 32-bit
/// response or nil on failure; it is never invoked for a refused command.
public final class ReadOnlyVerbConduit {
    public typealias Transport = (_ nid: UInt32, _ verb: UInt32, _ param: UInt32) -> UInt32?

    private let transport: Transport
    /// Called once per refused command (the executable logs it, rate-limited).
    public var onRefused: ((UInt32, VerbRefusal) -> Void)?
    public private(set) var refusedCount = 0
    public private(set) var sentCount = 0

    public init(transport: @escaping Transport) {
        self.transport = transport
    }

    /// Send one allowlisted GET verb. Returns nil for a refused command
    /// (the transport is not called), a failed call, or AppleALC's error value.
    public func sendVerbRaw(_ command: UInt32) -> UInt32? {
        if let why = verbRefusal(command) {
            refusedCount += 1
            onRefused?(command, why)
            return nil
        }
        let d = DecodedVerb(command)
        sentCount += 1
        guard let r = transport(d.nid, d.verb, d.param), r != ALC_PROVIDER_ERROR_RESPONSE else { return nil }
        return r
    }

    /// Typed GET helper.
    public func get(_ nid: UInt32, _ verb: GetVerb) -> UInt32? {
        sendVerbRaw(getVerbCommand(nid, verb))
    }
}
