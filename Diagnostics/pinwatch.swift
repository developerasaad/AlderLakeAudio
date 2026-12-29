// Copyright (c) 2026 Asaad Khan. All rights reserved.
//
// Watches the mic pin, both jack senses, codec power and the CoreAudio state, and prints every
// change. It only sends GET verbs and changes no audio setting.
// usage: pinwatch <seconds>
//
// One loop samples the codec and CoreAudio. Each CHANGE line carries the window in which
// the change happened: from the start of the last read that returned the old value to the
// end of the first read that returned the new one, in ms since the start. Two changes are
// ordered only if their windows do not overlap.
import CoreAudio
import Foundation
import IOKit

// The only verbs this tool can send.
enum GetVerb: UInt64 { case pinControl = 0xF07, pinSense = 0xF09, powerState = 0xF05 }

let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ALCUserClientProvider"))
var connect: io_connect_t = 0
guard service != 0, IOServiceOpen(service, mach_task_self_, 0, &connect) == KERN_SUCCESS else {
    print("verb client unavailable"); exit(1)
}
func get(_ nid: UInt64, _ verb: GetVerb) -> UInt32? {
    let input: [UInt64] = [nid, verb.rawValue, 0]
    var output: [UInt64] = [0]
    var count: UInt32 = 1
    guard IOConnectCallScalarMethod(connect, 0, input, 3, &output, &count) == KERN_SUCCESS else { return nil }
    let v = UInt32(truncatingIfNeeded: output[0])
    return v == 0xE00002BC ? nil : v
}
func presence(_ nid: UInt64) -> String { get(nid, .pinSense).map { "\($0 >> 31)" } ?? "failed" }
func byte(_ nid: UInt64, _ verb: GetVerb) -> String {
    get(nid, verb).map { String(format: "0x%02X", $0 & 0xFF) } ?? "failed"
}

func address(_ selector: AudioObjectPropertySelector,
             _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> AudioObjectPropertyAddress {
    AudioObjectPropertyAddress(mSelector: selector, mScope: scope, mElement: kAudioObjectPropertyElementMain)
}
func value(_ object: AudioObjectID, _ a: AudioObjectPropertyAddress) -> UInt32? {
    var a = a
    var v: UInt32 = 0
    var size: UInt32 = 4
    guard object != 0, AudioObjectGetPropertyData(object, &a, 0, nil, &size, &v) == noErr else { return nil }
    return v
}
func list(_ object: AudioObjectID, _ a: AudioObjectPropertyAddress) -> [UInt32] {
    var a = a
    var size: UInt32 = 0
    guard AudioObjectGetPropertyDataSize(object, &a, 0, nil, &size) == noErr, size > 0 else { return [] }
    var v = [UInt32](repeating: 0, count: Int(size) / 4)
    guard AudioObjectGetPropertyData(object, &a, 0, nil, &size, &v) == noErr else { return [] }
    return Array(v.prefix(Int(size) / 4))
}
func fourCC(_ x: UInt32) -> String {
    String(bytes: [24, 16, 8, 0].map { UInt8(truncatingIfNeeded: x >> $0) }, encoding: .ascii) ?? "\(x)"
}

let system = AudioObjectID(kAudioObjectSystemObject)
let inputSource = address(kAudioDevicePropertyDataSource, kAudioDevicePropertyScopeInput)
let outputSource = address(kAudioDevicePropertyDataSource, kAudioDevicePropertyScopeOutput)
let running = address(kAudioDevicePropertyDeviceIsRunningSomewhere)
let defaultInput = address(kAudioHardwarePropertyDefaultInputDevice)

func now() -> Double { Double(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)) / 1e6 }
let start = now()
let clock = DateFormatter()
clock.dateFormat = "HH:mm:ss.SSS"
let outputLock = NSLock()
func log(_ text: String) {
    outputLock.lock()
    defer { outputLock.unlock() }
    print(clock.string(from: Date()), text)
    fflush(stdout)
}
func stamp(_ t: Double) -> String { String(format: "%.1f", t - start) }

// Device IDs, re-resolved when the device list changes.
struct Devices: Equatable { var line: AudioObjectID = 0, imic: AudioObjectID = 0, output: AudioObjectID = 0 }
let deviceLock = NSLock()
var devices = Devices()
var listened = Set<AudioObjectID>()
let listenerQueue = DispatchQueue(label: "pinwatch.listeners", qos: .userInteractive)

func listen(_ object: AudioObjectID, _ a: AudioObjectPropertyAddress, _ report: @escaping () -> Void) {
    var a = a
    let status = AudioObjectAddPropertyListenerBlock(object, &a, listenerQueue) { _, _ in report() }
    if status != noErr { log("listener not added on object \(object): \(status)") }
}
func text(_ v: UInt32?) -> String { v.map { "\($0)" } ?? "-" }
func source(_ object: AudioObjectID, _ a: AudioObjectPropertyAddress) -> String {
    value(object, a).map(fourCC) ?? "-"
}
func defaultInputName() -> String {
    guard let id = value(system, defaultInput), id != 0 else { return "-" }
    return value(id, inputSource).map(fourCC) ?? "device\(id)"
}

func resolve() {
    var found = Devices()
    for id in list(system, address(kAudioHardwarePropertyDevices)) {
        switch value(id, inputSource).map(fourCC) {
        case "line": found.line = id
        case "imic": found.imic = id
        default: break
        }
        if let s = value(id, outputSource).map(fourCC), s == "ispk" || s == "hdpn" { found.output = id }
    }
    deviceLock.lock()
    let changed = found != devices
    devices = found
    deviceLock.unlock()
    guard changed else { return }
    log("DEVICES line=\(found.line) imic=\(found.imic) output=\(found.output) (0 = not found)")
    for (name, id) in [("lineRun", found.line), ("imicRun", found.imic)] where id != 0 && !listened.contains(id) {
        listened.insert(id)
        listen(id, running) { log("LISTENER \(name)=\(text(value(id, running))) t=\(stamp(now()))") }
    }
    if found.output != 0 && !listened.contains(found.output) {
        listened.insert(found.output)
        listen(found.output, outputSource) { log("LISTENER out=\(source(found.output, outputSource)) t=\(stamp(now()))") }
    }
}

// In sample order. The headset running flag is read next to the pin control it is compared with.
let signals: [(String, (Devices) -> String)] = [
    ("lineRun", { text(value($0.line, running)) }),
    ("ctl19", { _ in byte(0x19, .pinControl) }),
    ("hp21", { _ in presence(0x21) }),
    ("mic19", { _ in presence(0x19) }),
    ("pwr19", { _ in byte(0x19, .powerState) }),
    ("afg", { _ in byte(0x01, .powerState) }),
    ("imicRun", { text(value($0.imic, running)) }),
    ("defIn", { _ in defaultInputName() }),
    ("out", { source($0.output, outputSource) }),
]

let seconds = Double(CommandLine.arguments.dropFirst().first ?? "60") ?? 60
var stop = false
var periods = [Int](repeating: 0, count: 1001) // 0.1 ms buckets up to 100 ms
var longest = 0.0, gaps = 0

func percentile(_ p: Double) -> String {
    let total = periods.reduce(0, +)
    var seen = 0
    for (bucket, n) in periods.enumerated() {
        seen += n
        if total > 0 && Double(seen) >= p * Double(total) { return String(format: "%.1f", Double(bucket) / 10) }
    }
    return "-"
}
func stats() -> String {
    "STATS loop period median=\(percentile(0.5)) ms p99=\(percentile(0.99)) ms max=\(String(format: "%.1f", longest)) ms "
        + "samples=\(periods.reduce(0, +)) gaps_over_50ms=\(gaps)"
}

func sample() {
    var last = [(value: String, readStart: Double)](repeating: ("", 0), count: signals.count)
    let end = Date().addingTimeInterval(seconds)
    var previous = now(), nextStats = previous + 60_000, first = true
    while !stop && Date() < end {
        deviceLock.lock()
        let current = devices
        deviceLock.unlock()
        var changes: [String] = []
        for (i, (name, read)) in signals.enumerated() {
            let readStart = now()
            let v = read(current)
            let readEnd = now()
            if !first && v != last[i].value {
                changes.append("CHANGE \(name) \(last[i].value) -> \(v)  window t=\(stamp(last[i].readStart))..\(stamp(readEnd))")
            }
            last[i] = (v, readStart)
        }
        if first || !changes.isEmpty {
            changes.forEach { log($0) }
            log("STATE " + zip(signals, last).map { "\($0.0)=\($1.value)" }.joined(separator: " "))
            first = false
        }
        usleep(2_000)
        let t = now()
        let period = t - previous
        previous = t
        periods[min(1000, Int(period * 10))] += 1
        longest = max(longest, period)
        if period > 50 {
            gaps += 1
            log(String(format: "GAP %.0f ms without samples (sleep or stall) ending t=%@", period, stamp(t)))
        }
        if t >= nextStats {
            log(stats())
            nextStats = t + 60_000
        }
    }
    log("STATE " + zip(signals, last).map { "\($0.0)=\($1.value)" }.joined(separator: " "))
    log(stats())
    log("END")
    exit(0)
}

signal(SIGPIPE, SIG_IGN)
let signalSources = [SIGINT, SIGTERM, SIGHUP].map { number -> DispatchSourceSignal in
    signal(number, SIG_IGN)
    let s = DispatchSource.makeSignalSource(signal: number, queue: .global())
    s.setEventHandler { stop = true }
    s.resume()
    return s
}
// Keeps the 2 ms sleeps from being coalesced, without preventing idle sleep.
let activity = ProcessInfo.processInfo.beginActivity(
    options: [.userInitiatedAllowingIdleSystemSleep, .latencyCritical], reason: "pinwatch sampling")

log("START pinwatch for \(Int(seconds)) s, GET verbs 0xF07 0xF09 0xF05 only; t is ms since start")
listenerQueue.sync {
    resolve()
    listen(system, address(kAudioHardwarePropertyDevices)) { resolve() }
    listen(system, defaultInput) { log("LISTENER defIn=\(defaultInputName()) t=\(stamp(now()))") }
}
let sampler = Thread { sample() }
sampler.qualityOfService = .userInteractive
sampler.start()
// CoreAudio may deliver its updates on the main run loop, so keep it running.
Timer.scheduledTimer(withTimeInterval: 3600, repeats: true) { _ in }
RunLoop.main.run()
