//
//  PlugPolicyTests.swift
//  JackAgentCoreTests
//
//  The plug policy (task 6.6 any-plug, owner decision): any-plug-headset vs
//  pin-sense classification, the command-line flag, and the LaunchAgent
//  plist's ProgramArguments. Mirrors the policy tests in
//  tools/tests/test_classifier_observational.py.
//
//  Validates: Requirements 5.1, 5.3, 12.6; owner-directed divergence from
//  5.2 and 10.2 (evidence/jack-agent-design.md).
//
import XCTest
@testable import JackAgentCore

final class PlugPolicyTests: XCTestCase {
    private let P: UInt32? = 0x8000_0000
    private let A: UInt32? = 0x0000_0000
    private let F: UInt32? = nil
    private let E: UInt32? = ALC_PROVIDER_ERROR_RESPONSE
    private var all: [UInt32?] { [P, A, F, E] }

    func testPolicyNamesAndAgentDefault() {
        XCTAssertEqual(PlugPolicy.anyPlugHeadset.rawValue, "any-plug-headset")
        XCTAssertEqual(PlugPolicy.pinSense.rawValue, "pin-sense")
        XCTAssertEqual(PlugPolicy.agentDefault, .anyPlugHeadset)
        XCTAssertEqual(plugPolicyChoices, "any-plug-headset|pin-sense")
    }

    func testAnyPlugTable() {
        let any = PlugPolicy.anyPlugHeadset
        XCTAssertEqual(classifyObservational([A, A], policy: any).state, .unplugged)
        XCTAssertEqual(classifyObservational([A, P], policy: any).state, .unplugged)
        XCTAssertEqual(classifyObservational([P, P], policy: any).state, .headset)
        // The observe-run case: 0x19 absent while the jack input is idle.
        let r = classifyObservational([P, A], policy: any)
        XCTAssertEqual(r.state, .headset)
        XCTAssertEqual(r.micSense, .absent)            // still read and reported
        XCTAssertNil(r.micRecheckSense)
        XCTAssertEqual(r.readsUsed, 2)
        XCTAssertEqual(r.elapsedMs, ObservationalTiming.settleMs)
        XCTAssertEqual(r.failures, 0)
        XCTAssertEqual(r.headsetType, .unknown)
    }

    func testAnyPlugFailuresComeFromHpOnly() {
        let any = PlugPolicy.anyPlugHeadset
        for reads in [[F, A], [F, P], [E, P], [F, F], [E, E], []] as [[UInt32?]] {
            let r = classifyObservational(reads, policy: any)
            XCTAssertEqual(r.state, .unknown, "\(reads)")
            XCTAssertEqual(r.failures, 1, "\(reads)")
        }
        // A failed or missing 0x19 read does not change a 0x21 decision.
        for reads in [[P, F], [P, E], [P]] as [[UInt32?]] {
            let r = classifyObservational(reads, policy: any)
            XCTAssertEqual(r.state, .headset, "\(reads)")
            XCTAssertEqual(r.failures, 0, "\(reads)")
            XCTAssertEqual(r.micSense, .failed, "\(reads)")
        }
        XCTAssertEqual(classifyObservational([A, F], policy: any).state, .unplugged)
    }

    func testAnyPlugNeverRechecks() {
        for hp in PinSense.allCases {
            for mic in PinSense.allCases {
                XCTAssertFalse(observationalNeedsMicRecheck(hp: hp, mic: mic, policy: .anyPlugHeadset))
                XCTAssertEqual(observationalNeedsMicRecheck(hp: hp, mic: mic, policy: .pinSense),
                               observationalNeedsMicRecheck(hp: hp, mic: mic))
            }
        }
    }

    /// All 64 three-read inputs: under any-plug-headset the state follows
    /// 0x21 alone, never Headphones, 2 reads, 300 ms; the default parameter
    /// is pin-sense; the policies differ only for 0x21 present with 0x19 not
    /// present at the first read.
    func testExhaustivePolicyComparison() {
        let hpState: [PinSense: JackState] = [.present: .headset, .absent: .unplugged, .failed: .unknown]
        for a in all { for b in all { for c in all {
            let reads = [a, b, c]
            let any = classifyObservational(reads, policy: .anyPlugHeadset)
            let pin = classifyObservational(reads, policy: .pinSense)
            XCTAssertEqual(classifyObservational(reads), pin, "\(reads)")
            XCTAssertEqual(any.state, hpState[pinSense(a)], "\(reads)")
            XCTAssertNotEqual(any.state, .headphones)
            XCTAssertEqual(any.readsUsed, 2)
            XCTAssertEqual(any.elapsedMs, ObservationalTiming.settleMs)
            XCTAssertNil(any.micRecheckSense)
            XCTAssertEqual(any.failures, any.state == .unknown ? 1 : 0)
            XCTAssertEqual(any.hpSense, pin.hpSense)
            XCTAssertEqual(any.micSense, pinSense(b))
            if any.state != pin.state {
                XCTAssertEqual(pinSense(a), .present, "\(reads)")
                XCTAssertNotEqual(pinSense(b), .present, "\(reads)")
            }
        } } }
    }

    // MARK: - Command line

    private func parse(_ args: [String]) -> AgentCommand? { try? parseAgentArguments(args).get() }
    private func error(_ args: [String]) -> String? {
        if case let .failure(e) = parseAgentArguments(args) { return e.message }
        return nil
    }

    func testArgumentsDefaultToAnyPlugHeadset() {
        XCTAssertEqual(parse([]), .start(policy: .anyPlugHeadset))
        XCTAssertEqual(parse(["start"]), .start(policy: .anyPlugHeadset))
        XCTAssertEqual(parse(["observe"]), .observe(seconds: 120, policy: .anyPlugHeadset))
    }

    func testPlugPolicyFlag() {
        XCTAssertEqual(parse(["start", "--plug-policy", "pin-sense"]), .start(policy: .pinSense))
        XCTAssertEqual(parse(["start", "--plug-policy", "any-plug-headset"]), .start(policy: .anyPlugHeadset))
        XCTAssertEqual(parse(["observe", "--plug-policy", "pin-sense", "--seconds", "30"]),
                       .observe(seconds: 30, policy: .pinSense))
        XCTAssertEqual(parse(["observe", "--seconds", "86400", "--plug-policy", "any-plug-headset"]),
                       .observe(seconds: 86_400, policy: .anyPlugHeadset))
        XCTAssertEqual(parse(["version"]), .version)
        XCTAssertEqual(parse(["-h"]), .help)
    }

    func testBadArgumentsAreRefused() {
        XCTAssertEqual(error(["start", "--plug-policy"]), "--plug-policy needs a value (any-plug-headset|pin-sense)")
        XCTAssertEqual(error(["start", "--plug-policy", "headset"]),
                       "--plug-policy needs any-plug-headset|pin-sense, got headset")
        XCTAssertNotNil(error(["start", "--plug-policy", "pin-sense", "--plug-policy", "pin-sense"]))
        XCTAssertNotNil(error(["start", "--seconds", "5"]))          // observe only
        XCTAssertNotNil(error(["observe", "--seconds", "0"]))
        XCTAssertNotNil(error(["observe", "--seconds", "86401"]))
        XCTAssertNotNil(error(["observe", "--seconds"]))
        XCTAssertNotNil(error(["observe", "extra"]))
        XCTAssertNotNil(error(["--plug-policy", "pin-sense"]))       // a command comes first
        XCTAssertNotNil(error(["run"]))
    }

    /// The LaunchAgent passes any-plug-headset explicitly, and the agent's
    /// parser accepts exactly those arguments.
    func testLaunchAgentPlistSelectsAnyPlugHeadset() throws {
        let url = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("com.msi.jackagent.plist")
        let plist = try PropertyListSerialization.propertyList(from: Data(contentsOf: url), format: nil)
        let args = try XCTUnwrap((plist as? [String: Any])?["ProgramArguments"] as? [String])
        XCTAssertEqual(args, ["/Library/Application Support/MSIAudio/bin/MSIJackAgent",
                              "start", "--plug-policy", "any-plug-headset"])
        XCTAssertEqual(parse(Array(args.dropFirst())), .start(policy: .anyPlugHeadset))
    }
}
