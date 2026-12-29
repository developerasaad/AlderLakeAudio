// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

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
        // A line repeated every 0.3 s for an hour:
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

    func testFullTableForgetsTheOldestKey() {
        var l = LogRateLimiter(capacity: 2)
        XCTAssertTrue(l.check("a", now: 0).emit)
        XCTAssertTrue(l.check("b", now: 1).emit)
        XCTAssertTrue(l.check("c", now: 2).emit)
        XCTAssertFalse(l.check("b", now: 3).emit)   // still remembered
        XCTAssertTrue(l.check("a", now: 4).emit)    // evicted, so written again
    }
}
