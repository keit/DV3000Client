// swift-tools-version: 6.0

// The macOS build. It compiles the same C++ core the Linux CMake build uses
// (listed file by file below, since SwiftPM only takes sources from inside
// the package folder) plus the Swift front end in macos/. The Linux build
// ignores this file.

import PackageDescription

let package = Package(
    name: "DV3KClient",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "DV3KClient", targets: ["DV3KClient"]),
        .executable(name: "dv3k-cli", targets: ["dv3k-cli"]),
    ],
    targets: [
        .target(
            name: "DV3KCore",
            path: ".",
            sources: [
                "third_party/serialDV/datacontroller.cpp",
                "third_party/serialDV/dvcontroller.cpp",
                "third_party/serialDV/serialdatacontroller.cpp",
                "third_party/serialDV/udpdatacontroller.cpp",
                "src/vocoder_pipeline.cpp",
                "src/dextra_client.cpp",
                "src/dmr_rewind.cpp",
                "src/dmr_transport.cpp",
                "src/sha256.cpp",
                "src/wav_recorder.cpp",
                "src/auto_level.cpp",
                "src/xlx_directory.cpp",
                "src/http_get.cpp",
                "macos/Bridge/DV3KSession.cpp",
            ],
            publicHeadersPath: "macos/Bridge/include",
            cxxSettings: [
                .headerSearchPath("third_party/serialDV"),
                .headerSearchPath("src"),
                .define("serialdv_STATIC"),
            ]
        ),
        // Core Audio plumbing shared by the app and the CLI.
        .target(
            name: "DV3KAudio",
            dependencies: ["DV3KCore"],
            path: "macos/Sources/DV3KAudio",
            swiftSettings: [.interoperabilityMode(.Cxx)]
        ),
        // The SwiftUI app.
        .executableTarget(
            name: "DV3KClient",
            dependencies: ["DV3KCore", "DV3KAudio"],
            path: "macos/Sources/DV3KClient",
            resources: [.copy("Resources/DExtra_Hosts.txt")],
            swiftSettings: [.interoperabilityMode(.Cxx)]
        ),
        .executableTarget(
            name: "dv3k-cli",
            dependencies: ["DV3KCore", "DV3KAudio"],
            path: "macos/Sources/dv3k-cli",
            swiftSettings: [.interoperabilityMode(.Cxx)]
        ),
    ],
    cxxLanguageStandard: .cxx17
)
