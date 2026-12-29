// Copyright (c) 2026 Asaad Khan. All rights reserved.
//
// Level meter for one input device. It writes no audio to disk and changes no setting.
// usage: mictest internal | headset | default [seconds]   record and report a verdict
//        mictest show                                     list inputs, gain and mute; no recording
import AVFoundation
import CoreAudio
import Foundation

// Below this peak the stream carries no analogue signal: even one 16-bit step is about -90 dBFS.
let silenceThreshold = -120.0
let inputScope = kAudioDevicePropertyScopeInput

func address(_ selector: AudioObjectPropertySelector,
             _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal,
             _ element: AudioObjectPropertyElement = kAudioObjectPropertyElementMain) -> AudioObjectPropertyAddress {
    AudioObjectPropertyAddress(mSelector: selector, mScope: scope, mElement: element)
}
func values(_ object: AudioObjectID, _ a: AudioObjectPropertyAddress) -> [UInt32] {
    var a = a
    var size: UInt32 = 0
    guard AudioObjectHasProperty(object, &a),
          AudioObjectGetPropertyDataSize(object, &a, 0, nil, &size) == noErr, size > 0 else { return [] }
    var v = [UInt32](repeating: 0, count: Int(size) / 4)
    guard AudioObjectGetPropertyData(object, &a, 0, nil, &size, &v) == noErr else { return [] }
    return v
}
func string(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector) -> String {
    var a = address(selector)
    var value: Unmanaged<CFString>?
    var size = UInt32(MemoryLayout<CFString?>.size)
    AudioObjectGetPropertyData(object, &a, 0, nil, &size, &value)
    return value.map { $0.takeRetainedValue() as String } ?? "?"
}
func fourCC(_ x: UInt32) -> String {
    String(bytes: [24, 16, 8, 0].map { UInt8(truncatingIfNeeded: x >> $0) }, encoding: .ascii) ?? "\(x)"
}

let system = AudioObjectID(kAudioObjectSystemObject)
func inputs() -> [AudioObjectID] {
    values(system, address(kAudioHardwarePropertyDevices)).filter {
        !values($0, address(kAudioDevicePropertyStreams, inputScope)).isEmpty
    }
}
func defaultInput() -> AudioObjectID? { values(system, address(kAudioHardwarePropertyDefaultInputDevice)).first }
func dataSource(_ id: AudioObjectID) -> String {
    values(id, address(kAudioDevicePropertyDataSource, inputScope)).first.map(fourCC) ?? "none"
}
func role(_ source: String) -> String {
    ["imic": "INTERNAL mic", "line": "HEADSET mic"][source] ?? "other input"
}
func gain(_ id: AudioObjectID) -> String {
    var parts: [String] = []
    for element in AudioObjectPropertyElement(0)...2 {
        var volume = address(kAudioDevicePropertyVolumeScalar, inputScope, element)
        if AudioObjectHasProperty(id, &volume) {
            var x: Float32 = 0
            var size = UInt32(MemoryLayout<Float32>.size)
            if AudioObjectGetPropertyData(id, &volume, 0, nil, &size, &x) == noErr {
                parts.append(String(format: "volume[%u]=%.3f", element, x))
            }
        }
        if let mute = values(id, address(kAudioDevicePropertyMute, inputScope, element)).first {
            parts.append("mute[\(element)]=\(mute)")
        }
    }
    return parts.isEmpty ? "no volume or mute control" : parts.joined(separator: " ")
}
func describe(_ id: AudioObjectID) -> String {
    let source = dataSource(id)
    return """
    \(role(source)): \(string(id, kAudioObjectPropertyName))
      uid \(string(id, kAudioDevicePropertyDeviceUID))
      data source '\(source)', current default input: \(id == defaultInput() ? "YES" : "no")
      \(gain(id))
    """
}

let arguments = CommandLine.arguments.dropFirst()
let which = arguments.first ?? "default"
let seconds = max(1, arguments.dropFirst().first.flatMap { Int($0) } ?? 8)

if which == "show" {
    inputs().forEach { print(describe($0)) }
    exit(0)
}
let found: AudioObjectID?
if which == "default" {
    found = defaultInput()
} else if let source = ["internal": "imic", "headset": "line"][which] {
    found = inputs().first { dataSource($0) == source }
} else {
    print("usage: mictest internal | headset | default [seconds] | show")
    exit(2)
}
guard let id = found else { print("no \(which) input device"); exit(1) }

if AVCaptureDevice.authorizationStatus(for: .audio) == .notDetermined {
    let answered = DispatchSemaphore(value: 0)
    AVCaptureDevice.requestAccess(for: .audio) { _ in answered.signal() }
    answered.wait()
}
guard AVCaptureDevice.authorizationStatus(for: .audio) == .authorized else {
    print("VERDICT: NOT RUN. Terminal has no microphone permission (System Settings > Privacy & Security > Microphone).")
    exit(1)
}

let lock = NSLock()
var sum = 0.0, peak = 0.0, count = 0
var ioProc: AudioDeviceIOProcID?
let status = AudioDeviceCreateIOProcIDWithBlock(&ioProc, id, nil) { _, input, _, _, _ in
    let buffers = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: input))
    lock.lock()
    defer { lock.unlock() }
    for buffer in buffers {
        guard let data = buffer.mData else { continue }
        let n = Int(buffer.mDataByteSize) / 4
        let samples = data.bindMemory(to: Float32.self, capacity: n)
        for i in 0..<n {
            let x = Double(samples[i])
            sum += x * x
            peak = max(peak, abs(x))
        }
        count += n
    }
}
guard status == noErr, AudioDeviceStart(id, ioProc) == noErr else {
    print("VERDICT: FAILED. Cannot record from \(string(id, kAudioObjectPropertyName)).")
    exit(1)
}
func dB(_ x: Double) -> String { x > 0 ? String(format: "%7.1f", 20 * log10(x)) : "   -inf" }
print(describe(id))
print("Recording \(seconds) s. Speak, then tap next to one mic at a time.")
var highest = 0.0, total = 0
for second in 1...seconds {
    Thread.sleep(forTimeInterval: 1)
    lock.lock()
    let rms = count > 0 ? (sum / Double(count)).squareRoot() : 0
    let top = peak
    let samples = count
    sum = 0; peak = 0; count = 0
    lock.unlock()
    highest = max(highest, top)
    total += samples
    print(String(format: "%2d s", second), " rms \(dB(rms)) dBFS   peak \(dB(top)) dBFS")
}
AudioDeviceStop(id, ioProc)

let summary = "\(role(dataSource(id))), highest peak \(dB(highest).trimmingCharacters(in: .whitespaces)) dBFS, \(total) samples"
if total == 0 {
    print("VERDICT: NO SAMPLES. \(summary)")
} else if highest == 0 || 20 * log10(highest) < silenceThreshold {
    print("VERDICT: DIGITAL SILENCE. \(summary)")
} else {
    print("VERDICT: SIGNAL PRESENT. \(summary). Check that the peaks followed your taps.")
}
