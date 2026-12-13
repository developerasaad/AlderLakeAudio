//
//  PowerNotifier.swift
//  MSIJackAgent
//
//  Wake handling without AppKit (Req 5.8). Registers for system power
//  notifications via IORegisterForSystemPower and calls back on wake so the
//  agent can reclassify the current plug from pin sense (read-only; the
//  agent writes no codec state). Sleep notifications are acknowledged
//  immediately (the agent holds no resources that must be torn down first).
//

import Foundation
import IOKit
import IOKit.pwr_mgt

// The kIOMessage* values are C macros (iokit_common_msg) that do not import
// into Swift. Define them from the documented formula:
//   iokit_common_msg(x) = sys_iokit(0xE0000000) | sub_iokit_common(0) | x
private let kMsgCanSystemSleep: UInt32     = 0xE000_0270
private let kMsgSystemWillSleep: UInt32    = 0xE000_0280
private let kMsgSystemHasPoweredOn: UInt32 = 0xE000_0300

final class PowerNotifier {
    var onWake: (() -> Void)?
    var onSleep: (() -> Void)?

    private var rootPort: io_connect_t = 0
    private var notifier: IONotificationPortRef?
    private var notifierObject: io_object_t = 0

    func start() {
        guard rootPort == 0, notifier == nil else { return }   // already registered
        let refcon = Unmanaged.passUnretained(self).toOpaque()
        rootPort = IORegisterForSystemPower(refcon, &notifier, { (ctx, _, msgType, msgArg) in
            guard let ctx = ctx else { return }
            let me = Unmanaged<PowerNotifier>.fromOpaque(ctx).takeUnretainedValue()
            me.handle(msgType: msgType, msgArg: msgArg)
        }, &notifierObject)

        if rootPort == 0 {
            Log.shared.error("IORegisterForSystemPower failed; wake re-init unavailable")
            return
        }
        if let notifier = notifier {
            CFRunLoopAddSource(CFRunLoopGetMain(),
                               IONotificationPortGetRunLoopSource(notifier).takeUnretainedValue(),
                               .defaultMode)
        }
    }

    private func handle(msgType: UInt32, msgArg: UnsafeMutableRawPointer?) {
        switch msgType {
        case kMsgCanSystemSleep:
            IOAllowPowerChange(rootPort, Int(bitPattern: msgArg))
        case kMsgSystemWillSleep:
            // Cancel a wake check that has not run yet (task 13.1), then allow
            // sleep immediately; the agent holds no DMA/stream to tear down.
            // The message argument is the notification id to acknowledge.
            onSleep?()
            IOAllowPowerChange(rootPort, Int(bitPattern: msgArg))
        case kMsgSystemHasPoweredOn:
            Log.shared.event("system woke; reclassifying from pin sense after the wake settle")
            onWake?()
        default:
            break
        }
    }

    /// Release the power notification (Req 12.5): run-loop source, the
    /// registration, the root-domain connection and the notification port.
    func stop() {
        if let notifier = notifier {
            CFRunLoopRemoveSource(CFRunLoopGetMain(),
                                  IONotificationPortGetRunLoopSource(notifier).takeUnretainedValue(),
                                  .defaultMode)
            if notifierObject != 0 {
                IODeregisterForSystemPower(&notifierObject)
            }
            IOServiceClose(rootPort)
            IONotificationPortDestroy(notifier)
            self.notifier = nil
        }
        // Task 13.2 (Req 12.5): idempotent; a second stop or a later start
        // finds nothing registered.
        rootPort = 0
        notifierObject = 0
    }
}
