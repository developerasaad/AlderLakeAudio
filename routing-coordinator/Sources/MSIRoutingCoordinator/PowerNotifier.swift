//
//  PowerNotifier.swift
//  MSIRoutingCoordinator
//
//  Wake notification without AppKit, so the coordinator re-applies the
//  routing table to the current physical jack state after wake (Req 12.2;
//  tools/routing.py passes jack_changed=True "once ... after wake"). Sleep is
//  acknowledged at once: the coordinator holds no stream or DMA (Req 10.13).
//  Same mechanism as forks/jack-agent/Sources/MSIJackAgent/PowerNotifier.swift.
//
import Foundation
import IOKit
import IOKit.pwr_mgt

// kIOMessage* are C macros: iokit_common_msg(x) = 0xE0000000 | x.
private let kMsgCanSystemSleep: UInt32 = 0xE000_0270
private let kMsgSystemWillSleep: UInt32 = 0xE000_0280
private let kMsgSystemHasPoweredOn: UInt32 = 0xE000_0300

final class PowerNotifier {
    var onWake: (() -> Void)?
    private var rootPort: io_connect_t = 0
    private var notifier: IONotificationPortRef?
    private var notifierObject: io_object_t = 0

    func start() {
        guard rootPort == 0, notifier == nil else { return }   // already registered
        let refcon = Unmanaged.passUnretained(self).toOpaque()
        rootPort = IORegisterForSystemPower(refcon, &notifier, { ctx, _, msgType, msgArg in
            guard let ctx = ctx else { return }
            Unmanaged<PowerNotifier>.fromOpaque(ctx).takeUnretainedValue()
                .handle(msgType: msgType, msgArg: msgArg)
        }, &notifierObject)
        guard rootPort != 0, let notifier = notifier else {
            Log.shared.error("IORegisterForSystemPower failed; no re-route after wake")
            return
        }
        CFRunLoopAddSource(CFRunLoopGetMain(),
                           IONotificationPortGetRunLoopSource(notifier).takeUnretainedValue(),
                           .defaultMode)
    }

    private func handle(msgType: UInt32, msgArg: UnsafeMutableRawPointer?) {
        switch msgType {
        case kMsgCanSystemSleep, kMsgSystemWillSleep:
            IOAllowPowerChange(rootPort, Int(bitPattern: msgArg))
        case kMsgSystemHasPoweredOn:
            onWake?()
        default:
            break
        }
    }

    /// Release the power notification (Req 12.5).
    func stop() {
        guard let notifier = notifier else { return }
        CFRunLoopRemoveSource(CFRunLoopGetMain(),
                              IONotificationPortGetRunLoopSource(notifier).takeUnretainedValue(),
                              .defaultMode)
        if notifierObject != 0 { IODeregisterForSystemPower(&notifierObject) }
        IOServiceClose(rootPort)
        IONotificationPortDestroy(notifier)
        self.notifier = nil
        rootPort = 0
        notifierObject = 0
    }
}
