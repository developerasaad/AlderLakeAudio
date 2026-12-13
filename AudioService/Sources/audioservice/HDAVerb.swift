// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

import Foundation
/// IOKit class name of AppleALC's verb user-client provider
/// (AppleALC/ALCUserClientProvider). AppleALC defines this identifier.
let alcUserClientProviderClass = "ALCUserClientProvider"

/// Selector of ALCUserClient's execute-verb method, the first entry of the
/// method enum in AppleALC/UserKernelShared.h (3 scalar inputs, 1 scalar output).
let kMethodExecuteVerb: UInt32 = 0
