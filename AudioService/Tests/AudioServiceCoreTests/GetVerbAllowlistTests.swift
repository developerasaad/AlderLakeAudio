//
//  GetVerbAllowlistTests.swift
//  JackAgentCoreTests
//
//  The agent's verb conduit sends only GET_PIN_SENSE (0xF09),
//  GET_PIN_WIDGET_CONTROL (0xF07) and GET_CONFIGURATION_DEFAULT (0xF1C) with
//  payload 0, and refuses every other command BEFORE the transport (the
//  IOConnectCallScalarMethod call) runs. Mirrors test_classifier_observational.py.
//
import XCTest
@testable import AudioServiceCore

final class GetVerbAllowlistTests: XCTestCase {
    /// Records every call that reaches the transport (the hardware boundary).
    private final class Transport {
        var calls: [(UInt32, UInt32, UInt32)] = []
        var response: UInt32? = 0x8000_0000
        func call(_ nid: UInt32, _ verb: UInt32, _ param: UInt32) -> UInt32? {
            calls.append((nid, verb, param))
            return response
        }
    }

    private func make() -> (ReadOnlyVerbConduit, Transport) {
        let t = Transport()
        return (ReadOnlyVerbConduit { t.call($0, $1, $2) }, t)
    }

    private func cmd(_ nid: UInt32, _ verb: UInt32, _ param: UInt32) -> UInt32 {
        (nid << 20) | (verb << 8) | param
    }

    func testAllowlistIsExactlyTheThreeGetVerbs() {
        XCTAssertEqual(Set(GetVerb.allCases.map { $0.rawValue }), [0xF09, 0xF07, 0xF1C])
        let allowed = (UInt32(0)...0xFFF).filter { isAllowedVerb(cmd(0x21, $0, 0)) }
        XCTAssertEqual(allowed, [0xF07, 0xF09, 0xF1C])
    }

    /// The verbs the pre-observational agent wrote, plus the 4-bit SET verbs
    /// in every payload high byte: all refused, and none reaches the transport.
    func testSetVerbsAreRefusedAndNeverSent() {
        let (conduit, t) = make()
        var refused: [UInt32] = []
        conduit.onRefused = { c, _ in refused.append(c) }
        var setCommands: [UInt32] = [
            cmd(0x19, 0x707, 0x24),   // SET_PIN_WIDGET_CONTROL 0x19 <- IN|VREF_80
            cmd(0x19, 0x707, 0x00),   // SET_PIN_WIDGET_CONTROL 0x19 <- 0
            cmd(0x14, 0x707, 0x40),   // SET_PIN_WIDGET_CONTROL 0x14 <- OUT
            cmd(0x21, 0x708, 0x81),   // SET_UNSOLICITED_ENABLE
            cmd(0x14, 0x70C, 0x02),   // SET_EAPD_BTL_ENABLE
        ]
        for hi in UInt32(0)...0xFF {
            setCommands.append(cmd(0x20, 0x500 | hi, 0x1B))   // SET_COEF_INDEX
            setCommands.append(cmd(0x20, 0x400 | hi, 0x4B))   // SET_PROC_COEF
            setCommands.append(cmd(0x57, 0x500 | hi, 0x03))   // COEFEX index
            setCommands.append(cmd(0x14, 0x300 | hi, 0x80))   // SET_AMP_GAIN_MUTE
            setCommands.append(cmd(0x19, 0x700 | hi, 0x24))   // every 0x7xx SET verb
        }
        for c in setCommands {
            XCTAssertFalse(isAllowedVerb(c), String(format: "0x%08X", c))
            XCTAssertNil(conduit.sendVerbRaw(c), String(format: "0x%08X", c))
        }
        XCTAssertTrue(t.calls.isEmpty, "a refused command reached the transport")
        XCTAssertEqual(conduit.refusedCount, setCommands.count)
        XCTAssertEqual(refused, setCommands)
        XCTAssertEqual(conduit.sentCount, 0)
    }

    func testEveryNonAllowlistedVerbIsRefusedOnEveryNode() {
        let (conduit, t) = make()
        for verb in UInt32(0)...0xFFF where GetVerb(rawValue: verb) == nil {
            for nid: UInt32 in [0x00, 0x14, 0x19, 0x20, 0x21, 0x57] {
                XCTAssertNil(conduit.sendVerbRaw(cmd(nid, verb, 0)))
            }
        }
        XCTAssertTrue(t.calls.isEmpty)
    }

    func testGetVerbWithPayloadOrOtherCodecIsRefused() {
        let (conduit, t) = make()
        XCTAssertEqual(verbRefusal(cmd(0x21, 0xF09, 0x01)), .nonZeroPayload(0x01))
        XCTAssertEqual(verbRefusal((1 << 28) | cmd(0x21, 0xF09, 0)), .codecAddress(1))
        XCTAssertEqual(verbRefusal(cmd(0x19, 0x707, 0x24)), .notAGetVerb(0x707))
        XCTAssertNil(conduit.sendVerbRaw(cmd(0x21, 0xF07, 0xC0)))
        XCTAssertNil(conduit.sendVerbRaw((2 << 28) | cmd(0x21, 0xF09, 0)))
        XCTAssertTrue(t.calls.isEmpty)
    }

    func testAllowedGetVerbsReachTheTransportDecoded() {
        let (conduit, t) = make()
        XCTAssertEqual(conduit.get(0x21, .pinSense), 0x8000_0000)
        XCTAssertEqual(conduit.sendVerbRaw(cmd(0x19, 0xF07, 0)), 0x8000_0000)
        XCTAssertNotNil(conduit.get(0x12, .configurationDefault))
        XCTAssertEqual(t.calls.map { $0.0 }, [0x21, 0x19, 0x12])
        XCTAssertEqual(t.calls.map { $0.1 }, [0xF09, 0xF07, 0xF1C])
        XCTAssertEqual(t.calls.map { $0.2 }, [0, 0, 0])
        XCTAssertEqual(conduit.sentCount, 3)
        XCTAssertEqual(conduit.refusedCount, 0)
        XCTAssertEqual(getVerbCommand(0x21, .pinSense), 0x021F_0900)
    }

    func testProviderErrorAndFailedCallReadAsNil() {
        let (conduit, t) = make()
        t.response = ALC_PROVIDER_ERROR_RESPONSE
        XCTAssertNil(conduit.get(0x21, .pinSense))
        t.response = nil
        XCTAssertNil(conduit.get(0x21, .pinSense))
        XCTAssertEqual(t.calls.count, 2)
    }
}
