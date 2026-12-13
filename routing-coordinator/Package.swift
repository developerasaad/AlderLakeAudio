// swift-tools-version:5.5
//
//  Package.swift — MSIRoutingCoordinator
//
//  The MSI Modern 14 C12MO Routing_Coordinator (task 11.7). Task 11.1 showed
//  that native CoreAudio cannot switch the default input between the DMIC
//  (TGLDmic HAL) and the headset mic (AppleHDA), and cannot provide the
//  Req 10.7 fallback, so the coordinator is required.
//
//  Targets:
//    * RoutingCore           — pure logic: a Swift mirror of tools/routing.py
//                              (reduceRoute, unavailableTargets), local-device
//                              resolution by UID, the bounded retry plan, the
//                              Jack_State payload reader. Foundation +
//                              JackAgentCore only; tests run without hardware.
//    * MSIRoutingCoordinator — the executable: CoreAudio property listeners,
//                              the com.msi.jackagent.jackstate Darwin observer,
//                              wake notification, default-device setter.
//    * RoutingCoreTests      — unit tests + equivalence with the Python
//                              reducer on Tests/RoutingCoreTests/Fixtures/
//                              routing-vectors.json.
//
//  Build:  swift build -c release      (or: make)
//  Test:   swift test                  (or: make test)
//
import PackageDescription
let package = Package(
    name: "MSIRoutingCoordinator",
    platforms: [.macOS(.v12)],
    products: [
        .executable(name: "MSIRoutingCoordinator", targets: ["MSIRoutingCoordinator"]),
    ],
    dependencies: [
        .package(name: "MSIJackAgent", path: "../jack-agent"),
    ],
    targets: [
        .target(
            name: "RoutingCore",
            dependencies: [.product(name: "JackAgentCore", package: "MSIJackAgent")]
        ),
        .executableTarget(
            name: "MSIRoutingCoordinator",
            dependencies: [
                "RoutingCore",
                .product(name: "JackAgentCore", package: "MSIJackAgent"),
            ],
            linkerSettings: [
                .linkedFramework("CoreAudio"),
                .linkedFramework("CoreFoundation"),
                .linkedFramework("IOKit"),
            ]
        ),
        .testTarget(
            name: "RoutingCoreTests",
            dependencies: [
                "RoutingCore",
                .product(name: "JackAgentCore", package: "MSIJackAgent"),
            ],
            exclude: ["Fixtures"]
        ),
    ]
)
