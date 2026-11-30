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
        .executable(name: "dv3k-listen", targets: ["dv3k-listen"]),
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
                "src/wav_recorder.cpp",
                "macos/Bridge/DV3KSession.cpp",
            ],
            publicHeadersPath: "macos/Bridge/include",
            cxxSettings: [
                .headerSearchPath("third_party/serialDV"),
                .headerSearchPath("src"),
                .define("serialdv_STATIC"),
            ]
        ),
        .executableTarget(
            name: "dv3k-listen",
            dependencies: ["DV3KCore"],
            path: "macos/Sources/dv3k-listen",
            swiftSettings: [.interoperabilityMode(.Cxx)]
        ),
    ],
    cxxLanguageStandard: .cxx17
)
