// swift-tools-version:5.5
//
//  Package.swift — MSIJackAgent
//
//  The MSI Modern 14 C12MO Jack_Event_Path user-space agent (task 6.6).
//  Three targets:
//    * JackAgentCore      — pure logic (classification, debounce, MSI gate,
//                           COEF constants). Foundation only; builds and tests
//                           WITHOUT CoreAudio/IOKit and WITHOUT hardware.
//    * MSIJackAgent       — the executable: CoreAudio property listener, the
//                           AppleALC verb user client, IORegistry identity read,
//                           power/wake notifications, and Jack_State publication.
//    * JackAgentCoreTests — unit tests of the pure logic.
//
//  Build:   swift build -c release      (or: make)
//  Test:    swift test                  (core logic only; no hardware)
//
//  The executable links CoreAudio, IOKit, and AudioToolbox — all present in the
//  macOS SDK that the Command Line Tools provide, so `swift build` works under
//  CLT (full Xcode is NOT required for this agent). See README.md.
//

import PackageDescription

let package = Package(
    name: "MSIJackAgent",
    platforms: [.macOS(.v12)],
    products: [
        // JackAgentCore is also used by forks/routing-coordinator (task 11.7)
        // for the one JackState definition and the combined-output identity.
        .library(name: "JackAgentCore", targets: ["JackAgentCore"]),
        .executable(name: "MSIJackAgent", targets: ["MSIJackAgent"]),
    ],
    targets: [
        .target(
            name: "JackAgentCore"
        ),
        .executableTarget(
            name: "MSIJackAgent",
            dependencies: ["JackAgentCore"],
            linkerSettings: [
                .linkedFramework("CoreAudio"),
                .linkedFramework("CoreFoundation"),
                .linkedFramework("IOKit"),
            ]
        ),
        .testTarget(
            name: "JackAgentCoreTests",
            dependencies: ["JackAgentCore"]
        ),
    ]
)
