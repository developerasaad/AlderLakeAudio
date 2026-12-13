//
//  ListenerRegistryTests.swift
//  JackAgentCoreTests
//
//  Task 13.2: every CoreAudio listener the agents add is removed again.
//  A counting fake stands in for CoreAudio; it records every add and remove
//  and which registrations are live, so register/unregister pairs can be
//  counted for the jack agent's and the coordinator's call patterns.
//
//  Validates: Requirement 12.5.
//
import XCTest
@testable import AudioServiceCore

private final class FakeCoreAudio: PropertyListenerBackend {
    final class Token {}
    var adds = 0, removes = 0, failedAdds = 0
    var live: [ListenerKey: Token] = [:]
    var handlers: [ListenerKey: () -> Void] = [:]
    /// Objects whose registrations fail (a device that is gone).
    var refuse: Set<UInt32> = []

    func addListener(_ key: ListenerKey, _ handler: @escaping () -> Void) -> AnyObject? {
        if refuse.contains(key.object) { failedAdds += 1; return nil }
        XCTAssertNil(live[key], "a second registration of \(key) was stacked")
        adds += 1
        let t = Token()
        live[key] = t
        handlers[key] = handler
        return t
    }

    func removeListener(_ key: ListenerKey, token: AnyObject) -> Bool {
        guard let t = live[key], t === token else {
            XCTFail("removal of \(key) with a token that is not the live one")
            return false
        }
        removes += 1
        live[key] = nil
        handlers[key] = nil
        return true
    }

    func fire(_ key: ListenerKey) { handlers[key]?() }
}

private let system: UInt32 = 1   // kAudioObjectSystemObject
private func addr(_ selector: UInt32, _ scope: UInt32 = 0x676C_6F62) -> PropertyAddress {   // 'glob'
    PropertyAddress(selector: selector, scope: scope, element: 0)
}
private let devices = addr(0x6465_7623)           // 'dev#'
private let restarted = addr(0x7A6D_6272)         // 'zmbr'
private let dataSource = addr(0x7373_7263, 0x6F75_7470)   // 'ssrc' / 'outp'
private let jackConnected = addr(0x6A61_636B, 0x6F75_7470) // 'jack' / 'outp'
private let defaults = [addr(0x644F_7574), addr(0x6449_6E20), addr(0x734F_7574)]   // dOut, dIn , sOut

final class ListenerRegistryTests: XCTestCase {
    func testStopRemovesEveryListenerOfTheJackAgentPattern() {
        let fake = FakeCoreAudio()
        let reg = ListenerRegistry(backend: fake)
        // Listener.start: device list + coreaudiod restart on the system object.
        XCTAssertTrue(reg.add(ListenerKey(object: system, address: devices)) {})
        XCTAssertTrue(reg.add(ListenerKey(object: system, address: restarted)) {})
        // 50 device changes: unbind the old combined output, bind the new one
        // (DataSource, plus JackIsConnected on every other device).
        var device: UInt32 = 0
        for i in 0..<50 {
            if device != 0 { reg.removeAll(object: device) }
            device = UInt32(100 + i)
            XCTAssertTrue(reg.add(ListenerKey(object: device, address: dataSource)) {})
            if i % 2 == 0 { reg.add(ListenerKey(object: device, address: jackConnected)) {} }
            XCTAssertEqual(reg.keys, Set(fake.live.keys))
        }
        // A coreaudiod restart re-registers on the same device: replaced, not stacked.
        reg.add(ListenerKey(object: device, address: dataSource)) {}
        XCTAssertEqual(fake.live.count, reg.keys.count)
        // Listener.stop.
        reg.removeAll()
        XCTAssertTrue(reg.isEmpty)
        XCTAssertTrue(fake.live.isEmpty)
        XCTAssertEqual(fake.adds, fake.removes)
        XCTAssertEqual(fake.adds, 2 + 50 + 25 + 1)
    }

    func testCoordinatorPatternWithServiceRestarts() {
        let fake = FakeCoreAudio()
        let reg = ListenerRegistry(backend: fake)
        let watched = defaults + [devices, restarted]
        func start() { for a in watched { reg.add(ListenerKey(object: system, address: a)) {} } }
        start()
        XCTAssertEqual(fake.live.count, 5)
        for _ in 0..<20 { reg.removeAll(); start() }   // CoreAudioSystem stop/start on each restart
        XCTAssertEqual(fake.live.count, 5)
        reg.removeAll()
        XCTAssertTrue(fake.live.isEmpty)
        XCTAssertEqual(fake.adds, fake.removes)
        XCTAssertEqual(fake.adds, 5 * 21)
    }

    func testFailedAddKeepsNothingToRemove() {
        let fake = FakeCoreAudio()
        fake.refuse = [7]
        let reg = ListenerRegistry(backend: fake)
        XCTAssertFalse(reg.add(ListenerKey(object: 7, address: dataSource)) {})
        XCTAssertFalse(reg.isRegistered(ListenerKey(object: 7, address: dataSource)))
        reg.removeAll()
        XCTAssertEqual(fake.failedAdds, 1)
        XCTAssertEqual(fake.removes, 0)
    }

    func testHandlerReachesTheCallerAndDiesWithItsRegistration() {
        let fake = FakeCoreAudio()
        let reg = ListenerRegistry(backend: fake)
        let key = ListenerKey(object: system, address: devices)
        var calls = 0
        reg.add(key) { calls += 1 }
        fake.fire(key)
        reg.remove(key)
        fake.fire(key)
        XCTAssertEqual(calls, 1)
    }

    func testRegistryReleasedRemovesWhatItAdded() {
        let fake = FakeCoreAudio()
        var reg: ListenerRegistry? = ListenerRegistry(backend: fake)
        reg?.add(ListenerKey(object: system, address: devices)) {}
        reg?.add(ListenerKey(object: 42, address: dataSource)) {}
        reg = nil
        XCTAssertTrue(fake.live.isEmpty)
        XCTAssertEqual(fake.adds, fake.removes)
    }

    func testRandomSequencesStayBalanced() {
        var seed: UInt32 = 0x1302
        func rnd(_ n: UInt32) -> UInt32 { seed = seed &* 1_103_515_245 &+ 12_345; return (seed >> 16) % n }
        for _ in 0..<100 {
            let fake = FakeCoreAudio()
            fake.refuse = [3]
            let reg = ListenerRegistry(backend: fake)
            let addrs = [devices, restarted, dataSource, jackConnected]
            for _ in 0..<200 {
                let key = ListenerKey(object: rnd(5), address: addrs[Int(rnd(4))])
                switch rnd(4) {
                case 0, 1: reg.add(key) {}
                case 2: reg.remove(key)
                default: reg.removeAll(object: key.object)
                }
                XCTAssertEqual(reg.keys, Set(fake.live.keys))
                XCTAssertEqual(fake.adds - fake.removes, fake.live.count)
            }
            reg.removeAll()
            XCTAssertTrue(fake.live.isEmpty)
            XCTAssertEqual(fake.adds, fake.removes)
        }
    }
}
