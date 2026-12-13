//
//  VerbClient.swift
//  MSIJackAgent
//
//  Read-only connection to AppleALC's HDA-verb user client
//  (ALCUserClientProvider / kMethodExecuteVerb -> sendHdaCommand ->
//  IOHDACodecDevice::executeVerb).
//
//  The IOServiceOpen / IOConnectCallScalarMethod conduit is DERIVED FROM
//  MicFix (upstream/MicFix/Sources/MicFix/MicFix.swift). MicFix (c) WingLim,
//  attribution in ../../NOTICE.
//
//  Task 6.6, observational agent (owner direction): this client sends GET
//  verbs only. The single IOConnectCallScalarMethod call is the transport of
//  JackAgentCore.ReadOnlyVerbConduit, which refuses any command that is not
//  GET_PIN_SENSE (0xF09), GET_PIN_WIDGET_CONTROL (0xF07) or
//  GET_CONFIGURATION_DEFAULT (0xF1C) with payload 0, before the transport is
//  called. The COEF/COEFEX write helpers, the pin-control and EAPD writes and
//  the combo-jack program that earlier versions had are deleted.
//
//  Validates: Requirements 5.11 (no sample data), 4.10, 7.1.
//

import Foundation
import IOKit
import AudioServiceCore

final class VerbClient {
    private var service: io_service_t = 0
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

    /// One attempt to open the ALCUserClientProvider user client. The agent
    /// retries on a bounded schedule (LifecycleTiming.verbOpenOffsetsMs);
    /// this method itself never waits or loops.
    func open() -> OpenResult {
        close()
        var iterator: io_iterator_t = 0
        let matching = IOServiceMatching(ALCVERB_PROVIDER)
        guard IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) == KERN_SUCCESS else {
            return .notPublished
        }
        defer { IOObjectRelease(iterator) }

        let svc = IOIteratorNext(iterator)
        guard svc != 0 else { return .notPublished }
        service = svc

        let kr = IOServiceOpen(service, mach_task_self_, 0, &connection)
        guard kr == KERN_SUCCESS, connection != 0 else {
            connection = 0
            IOObjectRelease(service)
            service = 0
            return .openFailed(kr)
        }
        return .opened
    }

    func close() {
        if connection != 0 { IOServiceClose(connection); connection = 0 }
        if service != 0 { IOObjectRelease(service); service = 0 }
    }

    /// The io_service_t of the provider, so Identity can walk up the IORegistry
    /// (ALCUserClientProvider -> IOHDACodecDevice -> AppleHDAController -> HDEF).
    var providerService: io_service_t { service }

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

    /// The transport: reached only from ReadOnlyVerbConduit after the
    /// allowlist check.
    private func callUserClient(nid: UInt32, verb: UInt32, param: UInt32) -> UInt32? {
        guard connection != 0 else { return nil }
        var input: [UInt64] = [UInt64(nid), UInt64(verb), UInt64(param)]
        var output: UInt64 = 0
        var outputCount: UInt32 = 1
        let kr = IOConnectCallScalarMethod(connection, kMethodExecuteVerb, &input, 3, &output, &outputCount)
        if kr != KERN_SUCCESS {
            Log.shared.error("HDA GET verb failed (kr=\(kr))")
            return nil
        }
        let r = UInt32(truncatingIfNeeded: output)
        if r == ALC_PROVIDER_ERROR_RESPONSE {
            Log.shared.error("HDA GET verb not executed: AppleALC provider not ready for verbs")
        }
        return r
    }
}
