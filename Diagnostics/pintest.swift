// Copyright (c) 2026 Asaad Khan. All rights reserved.
//
// Reproduces the missed headset mic. With a headset in and 0x19 not reporting it, this enables
// input on the pin, times how long presence takes and restores the old value. The only write is
// SET_PIN_WIDGET_CONTROL (0x707) on node 0x19. Stop audioservice and close anything using audio
// first.
import Foundation
import IOKit

let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ALCUserClientProvider"))
var connect: io_connect_t = 0
guard service != 0, IOServiceOpen(service, mach_task_self_, 0, &connect) == KERN_SUCCESS else {
    print("verb client unavailable"); exit(1)
}
func verb(_ nid: UInt64, _ id: UInt64, _ param: UInt64 = 0) -> UInt32? {
    let input: [UInt64] = [nid, id, param]
    var output: [UInt64] = [0]
    var count: UInt32 = 1
    guard IOConnectCallScalarMethod(connect, 0, input, 3, &output, &count) == KERN_SUCCESS else { return nil }
    let v = UInt32(truncatingIfNeeded: output[0])
    return v == 0xE00002BC ? nil : v
}
func present(_ nid: UInt64) -> Bool? { verb(nid, 0xF09).map { $0 & 0x8000_0000 != 0 } }
func control() -> UInt32? { verb(0x19, 0xF07).map { $0 & 0xFF } }
func power() -> String { verb(0x19, 0xF05).map { String(format: "0x%02X", $0 & 0xFF) } ?? "failed" }
func hex(_ v: UInt32?) -> String { v.map { String(format: "0x%02X", $0) } ?? "failed" }
func word(_ b: Bool?) -> String { b.map { $0 ? "present" : "absent" } ?? "failed" }
func state(_ label: String) {
    print("\(label): ctl19=\(hex(control())) power19=\(power()) sense19=\(word(present(0x19))) sense21=\(word(present(0x21)))")
}

state("before")
guard present(0x21) == true else { print("NO WRITE: nothing is plugged in (0x21 absent)"); exit(2) }
guard let original = control(), original & 0x20 == 0 else {
    print("NO WRITE: input is already enabled on 0x19, so this is not the failing state"); exit(2)
}
// The miss must be stable, not just slow detection.
for _ in 0..<20 {
    guard present(0x19) == false else { print("NO WRITE: 0x19 is not stably absent"); exit(2) }
    usleep(100_000)
}
print("stable miss confirmed for 2 s")

var restored = false
func restore() {
    if restored { return }
    restored = true
    _ = verb(0x19, 0x707, UInt64(original))
    state("after restore")
}
for s in [SIGINT, SIGTERM, SIGHUP] {
    signal(s, SIG_IGN)
    let source = DispatchSource.makeSignalSource(signal: s, queue: .global())
    source.setEventHandler { restore(); exit(3) }
    source.resume()
    _ = Unmanaged.passRetained(source as AnyObject)
}

let wanted = original | 0x20
print("write 0x19 pin control \(hex(original)) -> \(hex(wanted))")
let start = DispatchTime.now()
_ = verb(0x19, 0x707, UInt64(wanted))
state("after write")
var found = false
while DispatchTime.now().uptimeNanoseconds - start.uptimeNanoseconds < 3_000_000_000 {
    if present(0x19) == true {
        let ms = (DispatchTime.now().uptimeNanoseconds - start.uptimeNanoseconds) / 1_000_000
        print("RESULT: 0x19 present \(ms) ms after the write")
        found = true
        break
    }
    usleep(10_000)
}
if !found { print("RESULT: 0x19 still absent 3 s after the write") }
state("with input enabled")
restore()
for ms in [100, 500, 1000, 2000] {
    usleep(useconds_t(ms) * 1000)
    state("after restore +\(ms) ms step")
}
IOServiceClose(connect)
