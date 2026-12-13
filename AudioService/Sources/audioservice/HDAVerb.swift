//
//  HDAVerb.swift
//  MSIJackAgent
//
//  Identifiers of AppleALC's HDA-verb user client. The conduit mechanism
//  (ALCUserClientProvider, selector 0, three scalars nid/verb/param, one
//  output) is DERIVED FROM MicFix (upstream/MicFix/Sources/MicFix); MicFix is
//  authored by WingLim, attribution in ../../NOTICE and README.md.
//
//  No verb opcode is defined here. The agent's only verbs are the GET verbs
//  of JackAgentCore.GetVerb (0xF09, 0xF07, 0xF1C), sent through
//  JackAgentCore.ReadOnlyVerbConduit, which refuses everything else
//  (task 6.6, observational agent).
//

import Foundation

// The AppleALC verb user client provider class.
let ALCVERB_PROVIDER = "ALCUserClientProvider"

// kMethodExecuteVerb selector on ALCUserClient (3 scalar in, 1 scalar out).
let kMethodExecuteVerb: UInt32 = 0
