// Copyright (c) 2026 Asaad Khan.
// All rights reserved.
// open(), close(), providerService and callUserClient were reimplemented in
// 0.1.3 from AppleALC's user-client interface. See NOTICE.

import Foundation
import IOKit
import AudioServiceCore
final class VerbClient {
    /// The ALCUserClientProvider service (one owned reference), or 0.
    private var service: io_service_t = 0
    /// The ALCUserClient connection, or 0.
    private var connection: io_connect_t = 0

    private lazy var conduit: ReadOnlyVerbConduit = {
        let c = ReadOnlyVerbConduit { [weak self] nid, verb, param in
            self?.callUserClient(nid: nid, verb: verb, param: param)
        }
        c.onRefused = { command, why in
            Log.shared.error(String(format: "refused HDA command 0x%08X (%@): only GET 0xF09/0xF07/0xF1C are allowed",
                                    command, "\(why)"))
        }
        return c
    }()

    deinit { close() }

    enum OpenResult: Equatable {
        case opened
        /// ALCUserClientProvider is not in the IORegistry (yet), or AppleALC
        /// runs without `alc-verbs` / `alcverbs=1`.
        case notPublished
        case openFailed(kern_return_t)
    }

    /// One attempt to find ALCUserClientProvider and open a user-client
    /// connection to it. Never sleeps or retries; the caller owns the retry
    /// schedule.
    func open() -> OpenResult {
        close()

        var iterator: io_iterator_t = 0
        let matching = IOServiceMatching(alcUserClientProviderClass)
        guard IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) == KERN_SUCCESS else {
            return .notPublished
        }
        let first = IOIteratorNext(iterator)
        IOObjectRelease(iterator)
        guard first != 0 else { return .notPublished }

        var connect: io_connect_t = 0
        let kr = IOServiceOpen(first, mach_task_self_, 0, &connect)
        guard kr == KERN_SUCCESS, connect != 0 else {
            if connect != 0 { IOServiceClose(connect) }
            IOObjectRelease(first)
            return .openFailed(kr)
        }
        service = first
        connection = connect
        return .opened
    }

    /// Idempotent: closes the connection, then releases the service.
    func close() {
        if connection != 0 {
            IOServiceClose(connection)
            connection = 0
        }
        if service != 0 {
            IOObjectRelease(service)
            service = 0
        }
    }

    /// The held provider service, or 0. Owned by this client; do not release.
    var providerService: io_service_t { service }

    // MARK: - The one write

    /// SET_PIN_WIDGET_CONTROL on the mic pin, the only SET verb AudioService
    /// sends. The node and verb are fixed here, and only the two values of
    /// MicPinProbe are accepted. False if the write was not sent or failed.
    func writeMicPinControl(_ value: UInt8) -> Bool {
        guard value == MicPinProbe.claimedValue || value == MicPinProbe.parkedValue else { return false }
        let response = callUserClient(nid: HDANode.headsetMic, verb: 0x707, param: UInt32(value))
        return response != nil && response != ALC_PROVIDER_ERROR_RESPONSE
    }

    // MARK: - Verb conduit (GET verbs only)

    /// Send one command through the GET-verb allowlist. nil if the command
    /// is refused (never sent), the call failed, or AppleALC returned its
    /// error value.
    func sendVerbRaw(_ command: UInt32) -> UInt32? {
        conduit.sendVerbRaw(command)
    }

    /// GET_PIN_SENSE on `nid`: the raw 32-bit response, or nil.
    func pinSense(_ nid: UInt32) -> UInt32? {
        conduit.get(nid, .pinSense)
    }

    /// GET_PIN_WIDGET_CONTROL on `nid` (logging only), or nil.
    func pinControl(_ nid: UInt32) -> UInt32? {
        conduit.get(nid, .pinWidgetControl)
    }

    /// The only transport to the codec. GET verbs reach it through the
    /// ReadOnlyVerbConduit after its allowlist check; the one other caller is
    /// writeMicPinControl.
    private func callUserClient(nid: UInt32, verb: UInt32, param: UInt32) -> UInt32? {
        guard connection != 0 else { return nil }

        let input: [UInt64] = [UInt64(nid), UInt64(verb), UInt64(param)]
        var output: [UInt64] = [0]
        var outputCount: UInt32 = 1
        let kr = IOConnectCallScalarMethod(connection, kMethodExecuteVerb,
                                           input, UInt32(input.count),
                                           &output, &outputCount)
        guard kr == KERN_SUCCESS else {
            Log.shared.error("HDA verb failed (kr=\(kr))")
            return nil
        }
        let value = UInt32(truncatingIfNeeded: output[0])
        if value == ALC_PROVIDER_ERROR_RESPONSE {
            Log.shared.error("HDA verb not executed: AppleALC provider not ready for verbs")
        }
        return value
    }
}
