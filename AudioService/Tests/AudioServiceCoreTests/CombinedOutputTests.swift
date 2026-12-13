//
//  CombinedOutputTests.swift
//  JackAgentCoreTests
//
//  Identification of the Option A combined AppleHDA output (layout 200 @
//  eb0697d) by stable identity, and the native-presence cross-check.
//

import XCTest
@testable import AudioServiceCore

final class CombinedOutputTests: XCTestCase {

    private let ispk = CombinedOutputIdentity.dataSourceInternalSpeaker
    private let hdpn = CombinedOutputIdentity.dataSourceHeadphones
    private let bltn = CombinedOutputIdentity.transportBuiltIn
    private let blue = fourCC("blue")
    private let usb = fourCC("usb ")

    private func dev(_ id: UInt32, _ uid: String, _ transport: UInt32, _ sources: [UInt32]) -> OutputDeviceInfo {
        OutputDeviceInfo(objectID: id, uid: uid, transport: transport, outputDataSources: sources)
    }

    // Layout 200 under Option A: one input engine (index 0), one combined
    // output engine (index 1), plus external devices.
    private var optionA: [OutputDeviceInfo] {
        [
            dev(60, "AppleHDAEngineInput:1F,3,0,1,0:1", bltn, []),
            dev(61, "AppleHDAEngineOutput:1F,3,0,1,1:0", bltn, [ispk, hdpn]),
            dev(70, "TGLDmic_InternalMic_P3_UID", bltn, []),
            dev(80, "AA-BB-CC-DD-EE-FF:output", blue, []),
            dev(90, "AppleUSBAudioEngine:Vendor:Dac:1234:1", usb, [ispk]),
        ]
    }

    func testFourCCMatchesCoreAudioCodes() {
        XCTAssertEqual(fourCC("ispk"), 0x6973_706B)
        XCTAssertEqual(fourCC("hdpn"), 0x6864_706E)
        XCTAssertEqual(fourCC("bltn"), 0x626C_746E)   // kAudioDeviceTransportTypeBuiltIn
    }

    func testFindsCombinedOutputByUID() {
        XCTAssertEqual(resolveCombinedOutput(optionA), .found(optionA[1], .uid))
    }

    /// The choice must not depend on device-list order or AudioObjectIDs
    /// (coreaudiod reorders/renumbers after a restart). Exhaustive over every
    /// permutation of the Option A list.
    func testSelectionIsIndependentOfListOrder() {
        func permutations(_ a: [OutputDeviceInfo]) -> [[OutputDeviceInfo]] {
            guard a.count > 1 else { return [a] }
            return a.indices.flatMap { i -> [[OutputDeviceInfo]] in
                var rest = a
                let head = rest.remove(at: i)
                return permutations(rest).map { [head] + $0 }
            }
        }
        for p in permutations(optionA) {
            guard case let .found(info, .uid) = resolveCombinedOutput(p) else {
                return XCTFail("not found for order \(p.map { $0.objectID })")
            }
            XCTAssertEqual(info.uid, "AppleHDAEngineOutput:1F,3,0,1,1:0")
        }
    }

    func testReappearedDeviceWithNewObjectIDIsFoundAgain() {
        var list = optionA
        list[1] = dev(212, list[1].uid, bltn, [hdpn, ispk])
        XCTAssertEqual(resolveCombinedOutput(list), .found(list[1], .uid))
    }

    /// Superseded layout 200 (b064a0c) / Layout_41: separate Speaker and
    /// Headphone devices, one data source each. Neither is the combined
    /// output, so nothing is selected (each has no jack-driven data source).
    func testSeparateSpeakerAndHeadphoneDevicesAreNotSelected() {
        let split = [
            dev(87, "AppleHDAEngineOutput:1F,3,0,1,2:0", bltn, [ispk]),
            dev(78, "AppleHDAEngineOutput:1F,3,0,1,3:1", bltn, [hdpn]),
        ]
        XCTAssertEqual(resolveCombinedOutput(split), .ambiguous([
            "AppleHDAEngineOutput:1F,3,0,1,2:0", "AppleHDAEngineOutput:1F,3,0,1,3:1",
        ]))
    }

    /// Hardware finding: the layout 200 combined output lists only its
    /// current data source ('ispk' unplugged, 'hdpn' plugged).
    func testCombinedOutputListingOnlyCurrentSourceIsFound() {
        for current in [ispk, hdpn] {
            let live = [
                dev(83, "AppleHDAEngineOutput:1F,3,0,1,1:0", bltn, [current]),
                dev(47, "TGLDmic_InternalMic_P3_UID", bltn, []),
            ]
            XCTAssertEqual(resolveCombinedOutput(live), .found(live[0], .uid))
        }
    }

    func testFallsBackToBuiltInTransportWithBothSources() {
        let list = [
            dev(5, "SomeOtherBuiltInOutput", bltn, [ispk, hdpn]),
            dev(6, "AA-BB:output", blue, [ispk, hdpn]),
        ]
        XCTAssertEqual(resolveCombinedOutput(list), .found(list[0], .builtInDataSources))
    }

    func testUIDTierWinsOverFallbackTier() {
        let list = [
            dev(5, "SomeOtherBuiltInOutput", bltn, [ispk, hdpn]),
            dev(6, "AppleHDAEngineOutput:1F,3,0,1,1:0", bltn, [ispk, hdpn]),
        ]
        XCTAssertEqual(resolveCombinedOutput(list), .found(list[1], .uid))
    }

    func testAmbiguousTierSelectsNothing() {
        let list = [
            dev(6, "AppleHDAEngineOutput:1F,3,0,1,2:0", bltn, [ispk, hdpn]),
            dev(5, "AppleHDAEngineOutput:1F,3,0,1,1:0", bltn, [ispk, hdpn]),
        ]
        XCTAssertEqual(resolveCombinedOutput(list), .ambiguous([
            "AppleHDAEngineOutput:1F,3,0,1,1:0", "AppleHDAEngineOutput:1F,3,0,1,2:0",
        ]))
    }

    func testEmptyListIsNotFound() {
        XCTAssertEqual(resolveCombinedOutput([]), .notFound)
    }

    // MARK: - Native presence cross-check

    func testPresenceFromDataSource() {
        XCTAssertEqual(presenceFromDataSource(hdpn), true)
        XCTAssertEqual(presenceFromDataSource(ispk), false)
        XCTAssertNil(presenceFromDataSource(nil))
        XCTAssertNil(presenceFromDataSource(fourCC("line")))
    }

    func testDisagreementOnlyFromAvailableSignals() {
        XCTAssertFalse(nativePresenceDisagrees(pinSensePresent: true, dataSource: hdpn, jackIsConnected: nil))
        XCTAssertFalse(nativePresenceDisagrees(pinSensePresent: false, dataSource: ispk, jackIsConnected: false))
        XCTAssertFalse(nativePresenceDisagrees(pinSensePresent: true, dataSource: nil, jackIsConnected: nil))
        XCTAssertTrue(nativePresenceDisagrees(pinSensePresent: true, dataSource: ispk, jackIsConnected: nil))
        XCTAssertTrue(nativePresenceDisagrees(pinSensePresent: false, dataSource: hdpn, jackIsConnected: nil))
        XCTAssertTrue(nativePresenceDisagrees(pinSensePresent: false, dataSource: nil, jackIsConnected: true))
    }
}
