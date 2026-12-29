// swift-tools-version:5.9
// Copyright (c) 2026 Asaad Khan. All rights reserved.

import PackageDescription

let package = Package(
    name: "AlderLakeAudio",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "audioservice", targets: ["audioservice"]),
    ],
    targets: [
        .executableTarget(
            name: "audioservice",
            path: "AudioService",
            linkerSettings: [
                .linkedFramework("CoreAudio"),
                .linkedFramework("CoreFoundation"),
                .linkedFramework("IOKit"),
            ]
        ),
        .testTarget(name: "AudioServiceTests", dependencies: ["audioservice"], path: "Tests"),
    ]
)
