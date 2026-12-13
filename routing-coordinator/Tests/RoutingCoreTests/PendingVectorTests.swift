//
//  PendingVectorTests.swift
//  RoutingCoreTests
//
//  Equivalence with the Python pending-target model (task 13.1): every
//  scenario in Fixtures/pending-vectors.json (written by
//  tools/gen_routing_vectors.py from tools/routing_pending.py) is replayed
//  through beginPending / observePending / expirePending, and the action, the
//  dropped-target notes and the full session state must equal the Python
//  result after every operation. tools/tests/test_routing_vectors.py checks
//  that the fixture is current. Schema /2: input-only (task 11.7 rework).
//
import XCTest
import JackAgentCore
@testable import RoutingCore

final class PendingVectorTests: XCTestCase {
    private typealias J = [String: Any]

    private static func load() throws -> (J, [[J]]) {
        let url = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
            .appendingPathComponent("Fixtures/pending-vectors.json")
        let doc = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(contentsOf: url)) as? J)
        XCTAssertEqual(doc["schema"] as? String, "msi.routing.pending-vectors/2")
        let scenarios = try XCTUnwrap(doc["scenarios"] as? [J])
        XCTAssertEqual(scenarios.count, (doc["count"] as? NSNumber)?.intValue)
        return (doc, try scenarios.map { try XCTUnwrap($0["ops"] as? [J]) })
    }

    private static func s(_ d: J, _ k: String) -> String? { d[k] as? String }
    private static func i(_ d: J, _ k: String) throws -> Int {
        try XCTUnwrap((d[k] as? NSNumber)?.intValue, k)
    }

    private static func local(_ l: J) throws -> LocalDevices {
        try LocalDevices(speaker: try XCTUnwrap(s(l, "speaker")), headphone: try XCTUnwrap(s(l, "headphone")),
                         headsetMic: try XCTUnwrap(s(l, "headset_mic")), dmic: try XCTUnwrap(s(l, "dmic")),
                         otherLocal: Set(try XCTUnwrap(l["other_local"] as? [String])))
    }

    private static func inputs(_ v: J) throws -> RouteInputs {
        RouteInputs(jack: try XCTUnwrap(JackState(rawValue: try XCTUnwrap(s(v, "jack")))),
                    defaultOutput: s(v, "default_output"), defaultInput: s(v, "default_input"),
                    defaultSysout: s(v, "default_sysout"),
                    available: Set(try XCTUnwrap(v["available"] as? [String])),
                    local: try local(try XCTUnwrap(v["local"] as? J)), jackChanged: false)
    }

    private static func watch(_ w: J) throws -> Watch {
        Watch(seen: s(w, "seen"), own: s(w, "own"), manual: try XCTUnwrap(w["manual"] as? Bool))
    }

    private static func pending(_ p: Any?) throws -> Pending? {
        guard let p = p as? J else { return nil }
        return Pending(target: try XCTUnwrap(s(p, "target")), deadlineMs: try i(p, "deadline_ms"))
    }

    private static func step(_ e: J) throws -> PendingStep {
        let a = try XCTUnwrap(e["action"] as? J)
        let ss = try XCTUnwrap(e["session"] as? J)
        let session = PendingSession(
            jack: try XCTUnwrap(JackState(rawValue: try XCTUnwrap(s(ss, "jack")))),
            windowEndMs: try i(ss, "window_end_ms"),
            inp: try watch(try XCTUnwrap(ss["in"] as? J)),
            pendingIn: try pending(ss["pending_in"]))
        XCTAssertEqual(Set(a.keys), ["set_input"])
        XCTAssertNil(ss["out"])
        XCTAssertNil(ss["pending_out"])
        let notes = try XCTUnwrap(e["notes"] as? [J]).map { n -> PendingNote in
            PendingNote(target: try XCTUnwrap(s(n, "target")),
                        reason: try XCTUnwrap(DropReason(rawValue: try XCTUnwrap(s(n, "reason")))),
                        issued: s(n, "issued"))
        }
        return PendingStep(action: CoordinatorAction(setInput: s(a, "set_input")),
                           session: session, notes: notes)
    }

    func testBoundsMatchPythonModel() throws {
        let (doc, _) = try Self.load()
        let b = try XCTUnwrap(doc["bounds_ms"] as? [String: NSNumber])
        XCTAssertEqual(b["start"]?.intValue, PendingBounds.startMs)
        XCTAssertEqual(b["wake"]?.intValue, PendingBounds.wakeMs)
        XCTAssertEqual(b["jack"]?.intValue, PendingBounds.jackMs)
    }

    func testSwiftPendingModelMatchesPythonOnEveryScenario() throws {
        let (_, scenarios) = try Self.load()
        XCTAssertGreaterThanOrEqual(scenarios.count, 200)
        var mismatches = 0, opsChecked = 0
        for (si, ops) in scenarios.enumerated() {
            var session: PendingSession?
            for (oi, op) in ops.enumerated() {
                let now = try Self.i(op, "now_ms")
                let expect = try Self.step(try XCTUnwrap(op["expect"] as? J))
                let got: PendingStep
                switch Self.s(op, "op") {
                case "begin":
                    let kind = try XCTUnwrap(TransitionKind(rawValue: try XCTUnwrap(Self.s(op, "kind"))))
                    got = beginPending(prev: session, try Self.inputs(try XCTUnwrap(op["inputs"] as? J)),
                                       kind: kind, nowMs: now)
                case "observe":
                    got = observePending(try XCTUnwrap(session),
                                         try Self.inputs(try XCTUnwrap(op["inputs"] as? J)), nowMs: now)
                case "expire":
                    got = expirePending(try XCTUnwrap(session), nowMs: now)
                default:
                    XCTFail("scenario \(si) op \(oi): unknown op"); continue
                }
                opsChecked += 1
                if got != expect {
                    mismatches += 1
                    if mismatches <= 5 {
                        XCTFail("scenario \(si) op \(oi) (\(Self.s(op, "op") ?? "?")): swift \(got) != python \(expect)")
                    }
                }
                session = expect.session
            }
        }
        XCTAssertEqual(mismatches, 0)
        XCTAssertGreaterThan(opsChecked, 1000)
    }
}
