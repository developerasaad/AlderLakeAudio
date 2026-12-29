// Copyright (c) 2026 Asaad Khan. All rights reserved.
//
// Guided test of whether 0x19 senses the mic itself or only copies the jack switch. A headset
// inserted with its centre button held stands in for headphones without a mic.
// The only codec write is SET_PIN_WIDGET_CONTROL (0x707) on node 0x19, with 0x22, 0x24 or the
// parked value 0x02. Everything else is GET. No audio is played or recorded.
//
// usage: discriminate                        guided test
//        discriminate --dry-run              GET reads and precondition checks only, no writes
//        discriminate --nothing-only         only the two nothing-plugged cases, nothing to do by hand
//        discriminate --simulate ok|jack|stale   run the whole flow against an in-memory codec
import CoreAudio
import Foundation
import IOKit

let parked: UInt8 = 0x02
let enableValues: [UInt8] = [0x22, 0x24] // VREF ground, VREF 80%

let arguments = Array(CommandLine.arguments.dropFirst())
let dryRun = arguments == ["--dry-run"]
let nothingOnly = arguments == ["--nothing-only"]
let simulation = arguments.first == "--simulate" ? (arguments.count > 1 ? arguments[1] : "ok") : nil
guard arguments.isEmpty || dryRun || nothingOnly || ["ok", "jack", "stale"].contains(simulation ?? "") else {
    print("usage: discriminate [--dry-run | --nothing-only | --simulate ok|jack|stale]"); exit(2)
}

// Seconds. The simulation only shortens the quiet wait.
let quietNeeded = simulation == nil ? 16.0 : 0.3 // AppleHDA goes idle up to 15 s after an unplug
let settle = 1.0                                 // after 0x21 turns present, before the write
let window = 3.0                                 // sampling time after the write
let stepTimeout = 300.0

// MARK: - Log

func now() -> Double { Double(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)) / 1e9 }
let clock = DateFormatter()
clock.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
let fileStamp = DateFormatter()
fileStamp.dateFormat = "HHmmss"
let logDirectory = simulation == nil
    ? URL(fileURLWithPath: CommandLine.arguments[0]).standardizedFileURL.deletingLastPathComponent()
    : URL(fileURLWithPath: NSTemporaryDirectory())
let logURL = logDirectory.appendingPathComponent(
    "discriminate-\(fileStamp.string(from: Date()))\(dryRun ? "-dryrun" : nothingOnly ? "-nothing" : simulation.map { "-sim-\($0)" } ?? "").log")
FileManager.default.createFile(atPath: logURL.path, contents: nil)
let logFile = FileHandle(forWritingAtPath: logURL.path)
let logLock = NSLock()

/// Goes to the log file only.
func record(_ text: String) {
    logLock.lock()
    defer { logLock.unlock() }
    try? logFile?.write(contentsOf: Data("\(clock.string(from: Date())) \(text)\n".utf8))
}
/// Goes to the screen and the log file.
func say(_ text: String) {
    print(text)
    fflush(stdout)
    record(text)
}
func banner(_ title: String, _ lines: [String]) {
    let rule = String(repeating: "=", count: 68)
    say("\n\(rule)\n  \(title)\n\(rule)")
    lines.forEach { say("\n    >>>  \($0)") }
    say("")
}

// MARK: - Hardware

enum Action { case insert(held: Bool), unplug }

struct Hardware {
    var control: () -> UInt8?            // 0x19 pin widget control
    var sense: (UInt64) -> Bool?         // presence bit of 0x19 or 0x21
    var power: () -> UInt8?              // 0x19 power state
    var write: (UInt8) -> Bool           // 0x19 pin widget control
    var headsetRunning: () -> Bool?      // headset input DeviceIsRunningSomewhere
    var serviceRunning: () -> Bool
    var asked: (Action) -> Void     // used by the simulation only
}

func realHardware() -> Hardware {
    let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ALCUserClientProvider"))
    var connect: io_connect_t = 0
    guard service != 0, IOServiceOpen(service, mach_task_self_, 0, &connect) == KERN_SUCCESS else {
        say("verb client unavailable"); exit(1)
    }
    func send(_ nid: UInt64, _ verb: UInt64, _ param: UInt64) -> UInt32? {
        let input: [UInt64] = [nid, verb, param]
        var output: [UInt64] = [0]
        var count: UInt32 = 1
        guard IOConnectCallScalarMethod(connect, 0, input, 3, &output, &count) == KERN_SUCCESS else { return nil }
        let v = UInt32(truncatingIfNeeded: output[0])
        return v == 0xE00002BC ? nil : v
    }
    // The only three GET verbs.
    enum Get: UInt64 { case pinControl = 0xF07, pinSense = 0xF09, powerState = 0xF05 }
    func get(_ nid: UInt64, _ verb: Get) -> UInt32? { send(nid, verb.rawValue, 0) }

    func property(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector,
                  _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> UInt32? {
        var a = AudioObjectPropertyAddress(mSelector: selector, mScope: scope,
                                           mElement: kAudioObjectPropertyElementMain)
        var v: UInt32 = 0
        var size: UInt32 = 4
        guard AudioObjectGetPropertyData(object, &a, 0, nil, &size, &v) == noErr else { return nil }
        return v
    }
    func headsetInput() -> AudioObjectID? {
        let system = AudioObjectID(kAudioObjectSystemObject)
        var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDevices,
                                           mScope: kAudioObjectPropertyScopeGlobal,
                                           mElement: kAudioObjectPropertyElementMain)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(system, &a, 0, nil, &size) == noErr, size > 0 else { return nil }
        var ids = [AudioObjectID](repeating: 0, count: Int(size) / 4)
        guard AudioObjectGetPropertyData(system, &a, 0, nil, &size, &ids) == noErr else { return nil }
        let line: UInt32 = 0x6C69_6E65 // 'line'
        return ids.first { property($0, kAudioDevicePropertyDataSource, kAudioDevicePropertyScopeInput) == line }
    }
    let device = headsetInput()

    return Hardware(
        control: { get(0x19, .pinControl).map { UInt8($0 & 0xFF) } },
        sense: { get($0, .pinSense).map { $0 & 0x8000_0000 != 0 } },
        power: { get(0x19, .powerState).map { UInt8($0 & 0xFF) } },
        write: { value in
            // Node and verb are fixed here; only these three values can be sent.
            guard value == parked || enableValues.contains(value) else { return false }
            return send(0x19, 0x707, UInt64(value)) != nil
        },
        headsetRunning: {
            device.flatMap { property($0, kAudioDevicePropertyDeviceIsRunningSomewhere) }.map { $0 != 0 }
        },
        serviceRunning: {
            let p = Process()
            p.executableURL = URL(fileURLWithPath: "/usr/bin/pgrep")
            p.arguments = ["-x", "audioservice"]
            p.standardOutput = FileHandle.nullDevice
            guard (try? p.run()) != nil else { return true }
            p.waitUntilExit()
            return p.terminationStatus != 1
        },
        asked: { _ in })
}

/// In-memory codec for --simulate. "jack": sense ignores the button. "stale": an unplug with
/// input disabled leaves the 0x19 sense latched.
func simulatedHardware(_ scenario: String) -> Hardware {
    let lock = NSLock()
    var control = parked, plugged = false, held = false, latched = false
    var enabledAt: Double?
    var pending: (at: Double, action: Action)?
    func update() {
        if let p = pending, now() >= p.at {
            pending = nil
            switch p.action {
            case .insert(let h): plugged = true; held = h
            case .unplug:
                plugged = false; held = false
                if scenario != "stale" || control & 0x20 != 0 { latched = false }
            }
        }
        if let t = enabledAt, now() - t >= 0.6 { latched = plugged && (!held || scenario == "jack") }
    }
    func locked<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; update(); return body() }
    return Hardware(
        control: { locked { control } },
        sense: { nid in locked { nid == 0x21 ? plugged : latched } },
        power: { 0x33 },
        write: { value in locked {
            control = value
            enabledAt = value & 0x20 != 0 ? now() : nil
            record("SIM pin control = \(String(format: "0x%02X", value))")
            return true
        } },
        headsetRunning: { false },
        serviceRunning: { false },
        asked: { action in locked { pending = (now() + 0.4, action) } })
}

let hw = simulation.map(simulatedHardware) ?? realHardware()

// MARK: - The write and its restore

func hex(_ v: UInt8?) -> String { v.map { String(format: "0x%02X", $0) } ?? "read failed" }
func word(_ b: Bool?) -> String { b.map { $0 ? "present" : "absent" } ?? "read failed" }

let pinLock = NSLock()
var written: UInt8?   // non-nil while this tool owns the pin
var stopping = false

/// Restores 0x02, but only if the pin still reads the value this tool wrote. Safe to call twice.
func restore() {
    pinLock.lock()
    defer { pinLock.unlock() }
    guard let value = written else { return }
    var current = hw.control()
    for _ in 0..<10 where current == nil { usleep(50_000); current = hw.control() }
    guard let current else {
        say("!!! PIN NOT RESTORED: cannot read pin control. Last written \(hex(value)). !!!")
        return
    }
    written = nil
    if current == value {
        let sent = hw.write(parked)
        let after = hw.control()
        record("RESTORE \(hex(value)) -> \(hex(parked)), sent=\(sent), reads \(hex(after))")
        if after != parked { say("!!! Restore not confirmed: pin control reads \(hex(after)). !!!") }
    } else {
        record("RESTORE skipped: pin reads \(hex(current)), not the written \(hex(value)); another writer owns it")
    }
}

/// Writes the enable value only from the parked, idle state. Returns why not, or nil on success.
func claim(_ value: UInt8) -> String? {
    if hw.serviceRunning() { return "an audioservice process is running" }
    pinLock.lock()
    defer { pinLock.unlock() }
    if stopping { return "stopping" }
    switch hw.headsetRunning() {
    case .some(false): break
    case .some(true): return "the headset input is in use (something is recording)"
    case .none: return "cannot read whether the headset input is in use"
    }
    let before = hw.control()
    if before != parked { return "pin control is \(hex(before)), not \(hex(parked))" }
    written = value
    let sent = hw.write(value)
    let after = hw.control()
    record("WRITE \(hex(parked)) -> \(hex(value)), sent=\(sent), reads \(hex(after))")
    return after == value ? nil : "the write was not confirmed (pin reads \(hex(after)))"
}

// MARK: - Trials and verdicts

enum Kind: String {
    case nothing = "nothing plugged", normal = "headset normal", held = "headset button-held"
}
struct Trial {
    var vref: UInt8
    var kind: Kind
    var pre: Bool          // 0x19 present before the write
    var firstMs: Int?      // first present sample after the write
    var atEnd: Bool        // last sample of the window
    var note: String
    var everPresent: Bool { pre || firstMs != nil }
}

let resultLock = NSLock()
var trials: [Trial] = []
var latchCount = 0
var finished = false

func verdict(_ vref: UInt8, _ all: [Trial]) -> (String, String) {
    let mine = all.filter { $0.vref == vref }
    let nothing = mine.filter { $0.kind == .nothing }
    let normal = mine.filter { $0.kind == .normal }
    let held = mine.filter { $0.kind == .held }
    let heldPresent = held.filter(\.everPresent).count
    // A value latched from an earlier plug does not count if the enable cleared it.
    let nothingPresent = nothing.filter { $0.pre ? $0.atEnd : $0.firstMs != nil }.count
    var fails: [String] = []
    if heldPresent > 0 { fails.append("button-held read PRESENT in \(heldPresent) of \(held.count)") }
    if nothingPresent > 0 { fails.append("read PRESENT with nothing plugged") }
    if normal.count >= 3 && !normal.contains(where: \.everPresent) { fails.append("normal headset never detected") }
    if !fails.isEmpty { return ("DOES NOT DISTINGUISH", fails.joined(separator: "; ")) }

    var open: [String] = []
    if nothing.isEmpty { open.append("no nothing-plugged trial") }
    if normal.count < 3 { open.append("only \(normal.count) of 3 normal trials") }
    if held.count < 3 { open.append("only \(held.count) of 3 button-held trials") }
    let early = normal.filter(\.pre).count
    if early > 0 { open.append("\(early) normal trial(s) read present BEFORE the write") }
    let missed = normal.filter { !$0.everPresent }.count
    if missed > 0 { open.append("\(missed) normal trial(s) not detected in \(Int(window)) s") }
    if !open.isEmpty { return ("INCONCLUSIVE", open.joined(separator: "; ")) }
    return ("DISTINGUISHES", "all \(normal.count) normal present, all \(held.count) button-held absent, nothing absent")
}

func pad(_ s: String, _ n: Int) -> String { s.padding(toLength: n, withPad: " ", startingAt: 0) }
func summary() {
    resultLock.lock()
    defer { resultLock.unlock() }
    say("\n\(String(repeating: "=", count: 68))\n  SUMMARY\(simulation.map { " (SIMULATION \($0), not hardware)" } ?? "")")
    say(String(repeating: "=", count: 68))
    say("value  case                 before   first present  after 3 s  note")
    for t in trials {
        say("\(hex(t.vref))   \(pad(t.kind.rawValue, 20)) \(pad(word(t.pre), 8)) "
            + "\(pad(t.firstMs.map { "\($0) ms" } ?? "never", 14)) \(pad(word(t.atEnd), 10)) \(t.note)")
    }
    say("")
    for vref in enableValues {
        let (result, why) = verdict(vref, trials)
        say("VREF \(vref == 0x22 ? "ground (0x22)" : "80%    (0x24)"): \(result) - \(why)")
    }
    if latchCount > 0 {
        say("NOTE: 0x19 still read present with nothing plugged \(latchCount) time(s), before any write.")
    }
    if trials.contains(where: { $0.kind == .held && $0.everPresent }) {
        say("STOP: a button-held insertion read present, so 0x19 does not tell the two apart.")
    }
    say("Log: \(logURL.path)")
}

// MARK: - Waiting and input

/// Polls until the condition has held for `hold` seconds. False after stepTimeout.
func wait(_ what: String, hold: Double = 0, _ condition: () -> Bool) -> Bool {
    let start = now()
    var since: Double?, report = start + 5
    while now() - start < stepTimeout {
        let t = now()
        if condition() {
            if since == nil { since = t }
            if t - since! >= hold { return true }
        } else {
            since = nil
        }
        if t >= report {
            report = t + 5
            say("    ... waiting \(what)  (jack \(word(hw.sense(0x21))), pin \(hex(hw.control())), "
                + "\(Int(stepTimeout - (t - start))) s left)")
        }
        usleep(10_000)
    }
    say("TIMED OUT waiting \(what).")
    return false
}
func unplugged() -> Bool { hw.sense(0x21) == false }
func idle() -> Bool { unplugged() && hw.control() == parked }

/// One line from the terminal, or nil after stepTimeout or end of input.
func answer() -> String? {
    if isatty(0) != 0 { tcflush(0, TCIFLUSH) }
    var line: [UInt8] = []
    let end = now() + stepTimeout
    while now() < end {
        var p = pollfd(fd: 0, events: Int16(POLLIN), revents: 0)
        if poll(&p, 1, 200) <= 0 { continue }
        var c: UInt8 = 0
        if read(0, &c, 1) != 1 { return nil }
        if c == 10 { return String(decoding: line, as: UTF8.self).trimmingCharacters(in: .whitespaces) }
        line.append(c)
    }
    return nil
}

struct Stop: Error { let reason: String }

struct Sampled {
    var firstMs: Int?
    var atEnd: Bool
    var problem: String?
}

/// Writes the value, samples 0x19 sense every 10 ms for the window, then restores.
func probe(_ value: UInt8, pluggedIn: Bool) -> Sampled {
    let start = now()
    if let why = claim(value) {
        restore()
        return Sampled(firstMs: nil, atEnd: false, problem: why)
    }
    defer { restore() }
    var result = Sampled(firstMs: nil, atEnd: false, problem: nil)
    var last: Bool?, samples = 0
    var next = now()
    while now() - start < window {
        let sense = hw.sense(0x19)
        let ms = Int((now() - start) * 1000)
        let control = hw.control()
        if control != value {
            result.problem = "pin control changed to \(hex(control)) during sampling"
            if control != nil { // another writer: ownership is lost for good
                pinLock.lock(); written = nil; pinLock.unlock()
            }
            break
        }
        if hw.sense(0x21) != pluggedIn { result.problem = "the jack changed during sampling"; break }
        if hw.headsetRunning() != false { result.problem = "the headset input started running during sampling"; break }
        guard let sense else { result.problem = "sense read failed"; break }
        samples += 1
        if sense != last { record("  sense19 \(word(sense)) at \(ms) ms"); last = sense }
        if sense && result.firstMs == nil { result.firstMs = ms }
        result.atEnd = sense
        next += 0.010
        let remaining = next - now()
        if remaining > 0 { usleep(useconds_t(remaining * 1e6)) }
    }
    record("  \(samples) samples")
    return result
}

/// Runs one attempt. Returns nil if it must be repeated.
func attempt(_ kind: Kind, _ vref: UInt8) throws -> Trial? {
    say("Please wait. Keep the earphone UNPLUGGED. The codec must be idle for \(Int(quietNeeded)) s.")
    guard wait("for the codec to go idle", hold: quietNeeded, idle) else {
        throw Stop(reason: "codec did not go idle (unplug the earphone, close anything using audio)")
    }
    var baseline = hw.sense(0x19)
    record("idle: sense19=\(word(baseline)) power19=\(hex(hw.power()))")

    if kind == .nothing {
        guard let pre = baseline else { throw Stop(reason: "sense read failed") }
        if pre { resultLock.lock(); latchCount += 1; resultLock.unlock() }
        say("Nothing plugged: do not touch anything for \(Int(window)) s.")
        let r = probe(vref, pluggedIn: false)
        if let problem = r.problem { say("TRIAL DISCARDED: \(problem)."); return nil }
        return Trial(vref: vref, kind: kind, pre: pre, firstMs: r.firstMs, atEnd: r.atEnd,
                     note: pre ? "latched before write" : "")
    }

    if baseline == true {
        say("0x19 still reads present with nothing plugged. Clearing it; do not plug in yet.")
        resultLock.lock(); latchCount += 1; resultLock.unlock()
        let r = probe(vref, pluggedIn: false)
        baseline = hw.sense(0x19)
        record("latch clear: problem=\(r.problem ?? "none") sense19 now \(word(baseline))")
        if let problem = r.problem { say("TRIAL DISCARDED: \(problem)."); return nil }
        if baseline != false { throw Stop(reason: "0x19 stays present with nothing plugged") }
        guard wait("for the codec to go idle", hold: 1, idle) else { throw Stop(reason: "codec did not go idle") }
    }
    guard baseline == false else { throw Stop(reason: "sense read failed") }

    let held = kind == .held
    banner(held ? "BUTTON-HELD INSERTION" : "NORMAL INSERTION", held
        ? ["HOLD THE CENTRE BUTTON DOWN NOW", "INSERT THE EARPHONE FULLY, STILL HOLDING", "KEEP HOLDING until the screen says RELEASE"]
        : ["INSERT THE EARPHONE FULLY NOW", "DO NOT TOUCH THE BUTTON"])
    hw.asked(.insert(held: held))
    var present = false
    for _ in 0..<5 where !present {
        guard wait("for you to insert the earphone", { hw.sense(0x21) == true }) else {
            throw Stop(reason: "no insertion")
        }
        say("Plug seen. \(held ? "KEEP HOLDING." : "Hands off.") Waiting \(settle) s ...")
        let end = now() + settle
        present = true
        while now() < end && present { present = hw.sense(0x21) == true; usleep(10_000) }
    }
    var trial: Trial?
    var problem: String? = present ? nil : "the plug did not stay in"
    if problem == nil {
        let pre = hw.sense(0x19)
        record("inserted: sense19 before write=\(word(pre)) control=\(hex(hw.control())) power19=\(hex(hw.power()))")
        if let pre {
            say("Measuring for \(Int(window)) s. \(held ? "KEEP HOLDING." : "Hands off.")")
            let r = probe(vref, pluggedIn: true)
            problem = r.problem
            if problem == nil {
                trial = Trial(vref: vref, kind: kind, pre: pre, firstMs: r.firstMs, atEnd: r.atEnd,
                              note: pre ? "present before write" : "")
            }
        } else {
            problem = "sense read failed"
        }
    }
    if let problem { say("TRIAL DISCARDED: \(problem). It will be repeated.") }
    banner("DONE", held ? ["RELEASE THE BUTTON NOW", "THEN UNPLUG THE EARPHONE"] : ["UNPLUG THE EARPHONE NOW"])
    hw.asked(.unplug)
    guard wait("for you to unplug", unplugged) else {
        if let trial { resultLock.lock(); trials.append(trial); resultLock.unlock() }
        throw Stop(reason: "earphone was not unplugged")
    }
    guard trial != nil else { return nil }
    say(held
        ? "Did you HOLD the button from before insertion until the screen said RELEASE?"
        : "Did you insert it fully and NOT touch the button?")
    say("    Press RETURN for yes. Type n then RETURN to discard and repeat.")
    guard let reply = answer() else { throw Stop(reason: "no answer to the confirmation question") }
    record("answered '\(reply)'")
    if reply.lowercased().hasPrefix("n") { say("Discarded at your request. It will be repeated."); return nil }
    return trial
}

func run() throws {
    let plan: [Kind] = nothingOnly ? [.nothing] : [.nothing, .normal, .held, .normal, .held, .normal, .held]
    var number = 0
    for vref in enableValues {
        for kind in plan {
            number += 1
            banner("STEP \(number) of \(plan.count * enableValues.count): \(kind.rawValue.uppercased()), value \(hex(vref))", [])
            var done = false
            for _ in 0..<3 where !done {
                if let trial = try attempt(kind, vref) {
                    resultLock.lock(); trials.append(trial); resultLock.unlock()
                    record("TRIAL \(trial)")
                    say("Recorded.")
                    done = true
                }
            }
            if !done { throw Stop(reason: "three attempts in a row were discarded") }
        }
    }
}

// MARK: - Start

func shutdown(_ code: Int32) -> Never {
    pinLock.lock(); stopping = true; pinLock.unlock()
    restore()
    exit(code)
}
atexit { restore() }
signal(SIGPIPE, SIG_IGN)
signal(SIGTSTP, SIG_IGN) // a suspended tool could leave the pin written
let signalSources = [SIGINT, SIGTERM, SIGHUP, SIGQUIT].map { number -> DispatchSourceSignal in
    signal(number, SIG_IGN)
    let source = DispatchSource.makeSignalSource(signal: number, queue: .global())
    source.setEventHandler {
        pinLock.lock(); stopping = true; pinLock.unlock()
        restore()
        say("\nInterrupted by signal \(number). Pin control reads \(hex(hw.control())).")
        if !dryRun && !finished { summary() }
        exit(3)
    }
    source.resume()
    return source
}

record("START discriminate \(arguments.joined(separator: " ")) pid=\(getpid())")
let start = (jack: hw.sense(0x21), mic: hw.sense(0x19), control: hw.control(), power: hw.power(),
             running: hw.headsetRunning(), service: hw.serviceRunning())
say("Now: jack(0x21) \(word(start.jack)), mic(0x19) \(word(start.mic)), pin control \(hex(start.control)), "
    + "power \(hex(start.power)), headset input in use: \(start.running.map { "\($0)" } ?? "unknown"), "
    + "audioservice running: \(start.service)")
if start.jack == nil || start.control == nil || start.mic == nil { say("Codec reads fail. Nothing written."); exit(1) }
if start.service { say("Stop audioservice first. Nothing written."); exit(1) }
if start.running == nil { say("Headset input not found. Nothing written."); exit(1) }

if dryRun {
    let ready = idle() && start.running == false
    say("DRY RUN, no writes. A trial could start now: \(ready ? "yes" : "no (needs jack absent, pin 0x02, input not in use)")")
    say("Log: \(logURL.path)")
    exit(0)
}

let activity = ProcessInfo.processInfo.beginActivity(
    options: [.userInitiated, .latencyCritical], reason: "discrimination test")
banner(nothingOnly ? "NOTHING-PLUGGED CASES ONLY" : "HEADSET MIC TEST (about 8 minutes)", [
    "UNPLUG the earphone now and keep it unplugged until asked",
    "Do not play or record any audio until the test ends",
    "Press Control-C at any time to stop safely"])
hw.asked(.unplug)
var status: Int32 = 0
do {
    try run()
} catch let stop as Stop {
    say("\nSTOPPED: \(stop.reason).")
    status = 1
}
restore()
finished = true
summary()
say("Pin control now reads \(hex(hw.control())). You may close this window.")
shutdown(status)
