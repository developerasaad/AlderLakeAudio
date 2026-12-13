//
//  ReducerVectorTests.swift
//  RoutingCoreTests
//
//  Equivalence with the Python reference reducer: for every vector in
//  Fixtures/routing-vectors.json (written by tools/gen_routing_vectors.py from
//  tools/routing.py), the Swift reduceRoute and unavailableTargets return what
//  the Python model returned. tools/tests/test_routing_vectors.py checks that
//  the fixture is current, so the two implementations cannot drift apart.
//
//  The idempotence check (design Property 10, Req 10.15) is repeated on the
//  same vectors for the Swift side.
//
import XCTest
@testable import AudioServiceCore
@testable import AudioServiceCore

final class ReducerVectorTests: XCTestCase {
    private struct Vector {
        let index: Int
        let inputs: RouteInputs
        let expect: RouteAction
        let unavailableOutput: UID?
        let unavailableInput: UID?
    }

    private static func loadVectors() throws -> [Vector] {
        let url = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
            .appendingPathComponent("Fixtures/routing-vectors.json")
        let doc = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(contentsOf: url)) as? [String: Any])
        XCTAssertEqual(doc["schema"] as? String, "msi.routing.vectors/1")
        let raw = try XCTUnwrap(doc["vectors"] as? [[String: Any]])
        XCTAssertEqual(raw.count, (doc["count"] as? NSNumber)?.intValue)
        func s(_ d: [String: Any], _ k: String) -> String? { d[k] as? String }
        return try raw.enumerated().map { i, v in
            let l = try XCTUnwrap(v["local"] as? [String: Any])
            let local = try LocalDevices(speaker: try XCTUnwrap(s(l, "speaker")),
                                         headphone: try XCTUnwrap(s(l, "headphone")),
                                         headsetMic: try XCTUnwrap(s(l, "headset_mic")),
                                         dmic: try XCTUnwrap(s(l, "dmic")),
                                         otherLocal: Set(try XCTUnwrap(l["other_local"] as? [String])))
            let jack = try XCTUnwrap(JackState(rawValue: try XCTUnwrap(s(v, "jack"))))
            let x = RouteInputs(jack: jack, defaultOutput: s(v, "default_output"),
                                defaultInput: s(v, "default_input"),
                                defaultSysout: s(v, "default_sysout"),
                                available: Set(try XCTUnwrap(v["available"] as? [String])),
                                local: local,
                                jackChanged: try XCTUnwrap(v["jack_changed"] as? Bool))
            let e = try XCTUnwrap(v["expect"] as? [String: Any])
            return Vector(index: i, inputs: x,
                          expect: RouteAction(setOutput: s(e, "set_output"), setInput: s(e, "set_input"),
                                              setSysout: s(e, "set_sysout")),
                          unavailableOutput: s(e, "unavailable_output"),
                          unavailableInput: s(e, "unavailable_input"))
        }
    }

    func testSwiftReducerMatchesPythonOnEveryVector() throws {
        let vectors = try Self.loadVectors()
        XCTAssertGreaterThanOrEqual(vectors.count, 1000)
        var mismatches = 0
        for v in vectors {
            let got = reduceRoute(v.inputs)
            if got != v.expect {
                mismatches += 1
                if mismatches <= 5 { XCTFail("vector \(v.index): reduceRoute \(got) != python \(v.expect)") }
            }
            let u = unavailableTargets(v.inputs)
            if u.output != v.unavailableOutput || u.input != v.unavailableInput {
                mismatches += 1
                if mismatches <= 5 {
                    XCTFail("vector \(v.index): unavailableTargets \(u) != python " +
                            "(\(v.unavailableOutput ?? "nil"), \(v.unavailableInput ?? "nil"))")
                }
            }
        }
        XCTAssertEqual(mismatches, 0)
    }

    func testVectorsCoverBothOutputModes() throws {
        let vectors = try Self.loadVectors()
        let combined = vectors.filter { $0.inputs.local.combinedOutput }
        XCTAssertFalse(combined.isEmpty)
        XCTAssertLessThan(combined.count, vectors.count)
        XCTAssertTrue(combined.contains { $0.expect.setOutput != nil })
        XCTAssertTrue(combined.contains { $0.expect.setInput != nil })
    }

    /// Input-only coordinator (task 11.7 rework): on every vector the
    /// coordinator issues only reduceRoute's setInput, and that result is the
    /// same with no default output / system output and with an unresolved
    /// output role. Mirrors tools/tests/test_routing_vectors.py.
    func testCoordinatorActionIsInputOnlyAndIgnoresOutput() throws {
        var droppedOutput = 0
        for v in try Self.loadVectors() {
            let x = v.inputs
            let a = coordinatorAction(x)
            XCTAssertEqual(a, CoordinatorAction(setInput: v.expect.setInput), "vector \(v.index)")
            XCTAssertEqual(unavailableInputTarget(x), v.unavailableInput, "vector \(v.index)")
            if v.expect.setOutput != nil || v.expect.setSysout != nil { droppedOutput += 1 }
            var noOut = x
            noOut.defaultOutput = nil
            noOut.defaultSysout = nil
            var unresolved = noOut
            unresolved.local = try LocalDevices(
                speaker: LocalIdentity.unresolvedOutput, headphone: LocalIdentity.unresolvedOutput,
                headsetMic: x.local.headsetMic, dmic: x.local.dmic,
                otherLocal: x.local.otherLocal.union([x.local.speaker, x.local.headphone]))
            for y in [noOut, unresolved] {
                XCTAssertEqual(coordinatorAction(y), a, "vector \(v.index)")
                XCTAssertEqual(unavailableInputTarget(y), v.unavailableInput, "vector \(v.index)")
            }
        }
        XCTAssertGreaterThan(droppedOutput, 0)
    }

    /// Property 10 on the Swift side: once the action is applied, the
    /// follow-up property notification (jackChanged false) changes nothing.
    func testAppliedActionIsAFixedPoint() throws {
        for v in try Self.loadVectors() {
            let next = applyAction(v.inputs, reduceRoute(v.inputs))
            XCTAssertTrue(reduceRoute(next).isNoop, "vector \(v.index)")
        }
    }
}
