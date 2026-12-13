//
//  LogRateLimiterTests.swift
//  JackAgentCoreTests
//
//  Task 13.2: the agents' log rate limit. An identical line is written at
//  most once per 60 s; a line with new text at once; the table stays bounded.
//
//  Validates: Requirements 12.4, 12.5.
//
import XCTest
@testable import AudioServiceCore

final class LogRateLimiterTests: XCTestCase {
    func testIdenticalLineAtMostOncePerMinute() {
        var l = LogRateLimiter()
        let line = "jackEvent check (dataSource): pinSense=present dataSource='hdpn' jackIsConnected=n/a device=X"
        XCTAssertTrue(l.check(line, now: 100).emit)
        for t in stride(from: 100.5, to: 160, by: 0.5) { XCTAssertFalse(l.check(line, now: t).emit) }
        let d = l.check(line, now: 160)
        XCTAssertTrue(d.emit)
        XCTAssertEqual(d.suppressed, 119)
        XCTAssertFalse(l.check(line, now: 160.1).emit)
        // New text is never held back.
        XCTAssertTrue(l.check(line + " (changed)", now: 160.2).emit)
    }

    func testBouncingJackOverAnHour() {
        // A line repeated every 0.3 s (the Debounce_Window) for an hour:
        // one line per minute, gaps of at least 60 s.
        var l = LogRateLimiter()
        var written: [Double] = []
        var t = 0.0
        while t < 3600 {
            if l.check("published Jack_State=Headphones", now: t).emit { written.append(t) }
            t += 0.3
        }
        XCTAssertEqual(written.count, 60)
        for (a, b) in zip(written, written.dropFirst()) { XCTAssertGreaterThanOrEqual(b - a, 60 - 1e-9) }
    }

    func testBackwardsClockReallows() {
        var l = LogRateLimiter()
        XCTAssertTrue(l.check("x", now: 500).emit)
        XCTAssertTrue(l.check("x", now: 10).emit)
    }

    func testTableIsBoundedAndPrefersExpiredKeys() {
        var l = LogRateLimiter(capacity: 8)
        for i in 0..<8 { XCTAssertTrue(l.check("k\(i)", now: Double(i)).emit) }
        XCTAssertEqual(l.count, 8)
        // At t=100 every window has passed: the expired keys are dropped, no eviction.
        XCTAssertTrue(l.check("new", now: 100).emit)
        XCTAssertEqual(l.count, 1)
        XCTAssertEqual(l.evictions, 0)
        // Full of open windows: the oldest is evicted, the new line still written.
        for i in 0..<7 { XCTAssertTrue(l.check("m\(i)", now: 101 + Double(i)).emit) }
        XCTAssertEqual(l.count, 8)
        XCTAssertTrue(l.check("overflow", now: 110).emit)
        XCTAssertEqual(l.count, 8)
        XCTAssertEqual(l.evictions, 1)
        XCTAssertFalse(l.check("m6", now: 111).emit)   // still limited
    }

    func testManyDistinctLinesNeverGrowPastCapacity() {
        // Lines with a sequence number are all distinct (published ... seq=N).
        var l = LogRateLimiter(capacity: 64)
        for i in 0..<10_000 {
            XCTAssertTrue(l.check("published Jack_State=Unplugged seq=\(i)", now: Double(i) * 0.01).emit)
            XCTAssertLessThanOrEqual(l.count, 64)
        }
    }
}
