// swift-tools-version:5.9
// Copyright (c) 2026 Asaad Khan. All rights reserved.
import PackageDescription

let package = Package(
    name: "AudioService",
    platforms: [.macOS(.v14)],
    products: [
        .library(name: "AudioServiceCore", targets: ["AudioServiceCore"]),
        .executable(name: "audioservice", targets: ["audioservice"]),
    ],
    targets: [
        .target(name: "AudioServiceCore"),
        .executableTarget(
            name: "audioservice",
            dependencies: ["AudioServiceCore"],
            linkerSettings: [
                .linkedFramework("CoreAudio"),
                .linkedFramework("CoreFoundation"),
                .linkedFramework("IOKit"),
            ]
        ),
        .testTarget(name: "AudioServiceCoreTests", dependencies: ["AudioServiceCore"], exclude: ["Fixtures"]),
    ]
)
