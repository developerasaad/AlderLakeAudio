// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import XCTest
import AudioServiceCore
final class SourceNoWriteTests: XCTestCase {
    private struct Line { let file: String; let number: Int; let text: String }

    private func sourceLines() throws -> [Line] {
        let root = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("Sources")
        let fm = FileManager.default
        var out: [Line] = []
        for module in try fm.contentsOfDirectory(atPath: root.path).sorted() {
            let dir = root.appendingPathComponent(module)
            var isDirectory: ObjCBool = false
            guard fm.fileExists(atPath: dir.path, isDirectory: &isDirectory), isDirectory.boolValue else { continue }
            for name in try fm.contentsOfDirectory(atPath: dir.path).sorted() where name.hasSuffix(".swift") {
                let text = try String(contentsOf: dir.appendingPathComponent(name), encoding: .utf8)
                for (i, raw) in text.components(separatedBy: "\n").enumerated() {
                    let code = raw.range(of: "//").map { String(raw[..<$0.lowerBound]) } ?? raw
                    out.append(Line(file: "\(module)/\(name)", number: i + 1, text: code))
                }
            }
        }
        XCTAssertGreaterThan(out.count, 100, "Sources not found at \(root.path)")
        return out
    }

    private func hits(_ lines: [Line], _ pattern: String) -> [String] {
        let re = try! NSRegularExpression(pattern: pattern)
        return lines.filter {
            re.firstMatch(in: $0.text, range: NSRange($0.text.startIndex..., in: $0.text)) != nil
        }.map { "\($0.file):\($0.number): \($0.text)" }
    }

    /// One SET verb literal in all sources: SET_PIN_WIDGET_CONTROL (0x707) in
    /// VerbClient. Any other SET verb, or a second use, fails.
    func testOnlySetVerbIsTheMicPinControlWrite() throws {
        let sets = hits(try sourceLines(), "0[xX]0*[3457][0-9A-Fa-f]{2}([^0-9A-Fa-f_]|$)")
        XCTAssertEqual(sets.count, 1, "\(sets)")
        XCTAssertTrue(sets.first?.hasPrefix("audioservice/VerbClient.swift:") ?? false, "\(sets)")
        XCTAssertTrue(sets.first?.contains("verb: 0x707,") ?? false, "\(sets)")
    }

    /// The write is bound to the mic pin and takes only a value, which must be
    /// one of the probe's two. Nothing else reaches the transport with a SET.
    func testMicPinWriteIsBoundToNode19() throws {
        XCTAssertEqual(HDANode.headsetMic, 0x19)
        let lines = try sourceLines()
        func code(_ pattern: String) -> [String] {
            hits(lines.filter { $0.file == "audioservice/VerbClient.swift" }, pattern)
                .map { String($0.drop { $0 != " " }).trimmingCharacters(in: .whitespaces) }
        }
        XCTAssertEqual(code("callUserClient\\("), [
            "self?.callUserClient(nid: nid, verb: verb, param: param)",
            "let response = callUserClient(nid: HDANode.headsetMic, verb: 0x707, param: UInt32(value))",
            "private func callUserClient(nid: UInt32, verb: UInt32, param: UInt32) -> UInt32? {",
        ])
        XCTAssertEqual(code("func writeMicPinControl|MicPinProbe\\."), [
            "func writeMicPinControl(_ value: UInt8) -> Bool {",
            "guard value == MicPinProbe.claimedValue || value == MicPinProbe.parkedValue else { return false }",
        ])
        // Declared once, and called once: by the probe's write closure.
        let uses = hits(lines, "writeMicPinControl")
        XCTAssertEqual(uses.count, 2, "\(uses)")
        XCTAssertTrue(uses.first?.hasPrefix("audioservice/JackObserver.swift:") ?? false, "\(uses)")
    }

    func testNoSetIdentifiersPinCtlEAPDOrCoefHelpers() throws {
        XCTAssertEqual(hits(try sourceLines(), "\\bSET_[A-Z_]+|setPinCtl|setEAPD|[Cc][Oo][Ee][Ff]"), [])
    }

    func testOneUserClientCallAndOneConduitBothInVerbClient() throws {
        let lines = try sourceLines()
        let calls = hits(lines, "IOConnectCallScalarMethod\\(")
        XCTAssertEqual(calls.count, 1, "\(calls)")
        XCTAssertTrue(calls.first?.hasPrefix("audioservice/VerbClient.swift:") ?? false)
        XCTAssertEqual(hits(lines, "IOConnectCall(Method|StructMethod|AsyncMethod|AsyncScalarMethod|AsyncStructMethod)"), [])
        let conduits = hits(lines, "ReadOnlyVerbConduit *[({]").filter { !$0.contains("class ReadOnlyVerbConduit") }
        XCTAssertEqual(conduits.count, 1, "\(conduits)")
        XCTAssertTrue(conduits.first?.hasPrefix("audioservice/VerbClient.swift:") ?? false)
    }

    /// AudioService sets one CoreAudio property, the default input, and names
    /// no output default.
    /// **Validates: Requirements 4.8, 5.1**
    func testTheOnlyCoreAudioWriteIsTheDefaultInput() throws {
        let lines = try sourceLines()
        let writes = hits(lines, "AudioObjectSetPropertyData\\(")
        XCTAssertEqual(writes.count, 1, "\(writes)")
        XCTAssertTrue(writes.first?.hasPrefix("audioservice/CoreAudioSystem.swift:") ?? false, "\(writes)")
        XCTAssertEqual(hits(lines, "kAudioHardwarePropertyDefault(System)?OutputDevice"), [])
    }

    /// The AppleALC provider class name is defined once and is the only name
    /// the verb client matches.
    func testProviderClassNameIsAppleALCIdentifier() throws {
        let lines = try sourceLines()
        let literal = hits(lines, "\"ALCUserClientProvider\"")
        XCTAssertEqual(literal.count, 1, "\(literal)")
        XCTAssertTrue(literal.first?.hasPrefix("audioservice/HDAVerb.swift:") ?? false)
        XCTAssertTrue(literal.first?.contains("let alcUserClientProviderClass = ") ?? false)
        let matching = hits(lines, "IOServiceMatching\\(")
        XCTAssertEqual(matching.count, 1, "\(matching)")
        XCTAssertTrue(matching.first?.contains("IOServiceMatching(alcUserClientProviderClass)") ?? false)
        XCTAssertEqual(hits(lines, "ALCVERB_PROVIDER"), [])
    }

    /// The checks themselves catch the known write forms.
    func testPatternsDetectKnownWriteForms() {
        let old = ["let SET_PIN_WIDGET_CONTROL: UInt32 = 0x707", "x = 0x500", "y = 0x0400 ", "0x70c)",
                   "0x300", "writeCoef(0x45, 0xd089)", ".setPinCtl(nid: 0x19, value: 0x24)"]
        let lines = old.enumerated().map { Line(file: "t", number: $0.offset, text: $0.element) }
        let found = Set(hits(lines, "0[xX]0*[3457][0-9A-Fa-f]{2}([^0-9A-Fa-f_]|$)")
                        + hits(lines, "\\bSET_[A-Z_]+|setPinCtl|setEAPD|[Cc][Oo][Ee][Ff]"))
        XCTAssertEqual(found.count, old.count, "\(found)")
        // GET verbs and the values in the sources are not flagged.
        let ok = ["0xF09", "0xF07", "0x8000_0000", "0xE000_02BC", "0x51C8", "0x14", "0x7f"]
            .enumerated().map { Line(file: "t", number: $0.offset, text: $0.element) }
        XCTAssertEqual(hits(ok, "0[xX]0*[3457][0-9A-Fa-f]{2}([^0-9A-Fa-f_]|$)"), [])
    }
}
