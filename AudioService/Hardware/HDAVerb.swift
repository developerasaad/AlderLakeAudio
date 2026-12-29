// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
/// IOKit class name of AppleALC's verb user-client provider
/// (AppleALC/ALCUserClientProvider). AppleALC defines this identifier.
let alcUserClientProviderClass = "ALCUserClientProvider"

/// Selector of ALCUserClient's execute-verb method, the first entry of the
/// method enum in AppleALC/UserKernelShared.h (3 scalar inputs, 1 scalar output).
let kMethodExecuteVerb: UInt32 = 0

/// GET_PIN_SENSE bit 31: Presence Detect (HDA specification 7.3.3.15).
let PIN_SENSE_PRESENCE_BIT: UInt32 = 0x8000_0000

/// The value AppleALC's ALCUserClientProvider::sendHdaCommand returns *as the
/// verb response* when it cannot run the verb (provider not ready, no
/// AlcEnabler, no executeVerb route): kIOReturnError. The IPC call itself
/// still succeeds, so this value is the only failure signal.
let ALC_PROVIDER_ERROR_RESPONSE: UInt32 = 0xE000_02BC

/// Presence from one GET_PIN_SENSE response.
///
/// `response` is the 32-bit verb response, or nil if the user-client call
/// failed. Returns nil when the verb did not run (call failed, or AppleALC's
/// error value), which is "unknown", not "unplugged". The response is read
/// as UInt32: a present plug sets bit 31, so a signed Int32 view is negative.
func pinSensePresence(_ response: UInt32?) -> Bool? {
    guard let r = response, r != ALC_PROVIDER_ERROR_RESPONSE else { return nil }
    return (r & PIN_SENSE_PRESENCE_BIT) == PIN_SENSE_PRESENCE_BIT
}
