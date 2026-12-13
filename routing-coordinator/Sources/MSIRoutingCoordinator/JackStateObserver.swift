//
//  JackStateObserver.swift
//  MSIRoutingCoordinator
//
//  Jack_State notifications (Req 10.11): observes the Darwin notification
//  "com.msi.jackagent.jackstate" that MSIJackAgent posts on every transition,
//  and reads the payload it wrote before posting
//  (evidence/jack-agent-design.md §7). No polling: the state file is read only
//  when a notification arrives, and once at start and after wake.
//
//  Validates: Requirements 10.11, 12.5.
//
import Foundation
import JackAgentCore
import RoutingCore

final class JackStateObserver {
    /// A Jack_State notification arrived (main queue).
    var onNotification: (() -> Void)?
    private var observing = false

    func start() {
        guard !observing else { return }
        let center = CFNotificationCenterGetDarwinNotifyCenter()
        let me = Unmanaged.passUnretained(self).toOpaque()
        CFNotificationCenterAddObserver(center, me, { _, observer, _, _, _ in
            guard let observer = observer else { return }
            let o = Unmanaged<JackStateObserver>.fromOpaque(observer).takeUnretainedValue()
            DispatchQueue.main.async { o.onNotification?() }
        }, JackChannel.notification as CFString, nil, .deliverImmediately)
        observing = true
    }

    /// Remove the Darwin observer (Req 12.5).
    func stop() {
        guard observing else { return }
        CFNotificationCenterRemoveObserver(CFNotificationCenterGetDarwinNotifyCenter(),
                                           Unmanaged.passUnretained(self).toOpaque(),
                                           CFNotificationName(JackChannel.notification as CFString), nil)
        observing = false
    }

    /// The Jack_State to route on: the newest payload of this boot, else Unknown.
    func currentState() -> (state: JackState, payload: JackStatePayload?) {
        let home = FileManager.default.homeDirectoryForCurrentUser
        let paths = [home.appendingPathComponent(JackChannel.userStateFile),
                     URL(fileURLWithPath: JackChannel.rootStateFile)]
        let payloads = paths.compactMap { url -> JackStatePayload? in
            guard let data = try? Data(contentsOf: url) else { return nil }
            return parseJackStatePayload(data)
        }
        let newest = newestPayload(payloads)
        return (effectiveJackState(newest, bootTime: JackStateObserver.bootTime), newest)
    }

    /// kern.boottime, read once.
    static let bootTime: Date? = {
        var tv = timeval()
        var size = MemoryLayout<timeval>.size
        var mib: [Int32] = [CTL_KERN, KERN_BOOTTIME]
        guard sysctl(&mib, 2, &tv, &size, nil, 0) == 0, tv.tv_sec > 0 else { return nil }
        return Date(timeIntervalSince1970: TimeInterval(tv.tv_sec) + TimeInterval(tv.tv_usec) / 1e6)
    }()
}
