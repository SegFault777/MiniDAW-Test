// swift-tools-version:5.9
// MiniDAW for macOS (the Apple version): SwiftUI for the windows and controls, AppKit where macOS needs it (file panels, key and scroll events,
// the view that hosts Metal), Metal for the arrangement canvas. The engine is the same C++ as on every platform, reached through the C bridge
// in src/apple. NOT BUILT OR TRIED on the machine that wrote it (it has no Mac): see docs/dev/apple.md.
//
//   swift build -c release            then  .build/release/MiniDAW
//   swift run MiniDAW
//   packaging/macos/make-app.sh       builds MiniDAW.app, a .zip and a .dmg
import PackageDescription

let package = Package(
    name: "MiniDAW",
    platforms: [.macOS(.v13)],
    products: [.executable(name: "MiniDAW", targets: ["MiniDAW"])],
    targets: [
        .target(
            name: "CMiniDAW",
            path: "src",
            exclude: ["vulkan", "ui", "native", "vst3", "apple/README.md", "platform/AudioAlsa.cpp"],
            sources: ["core", "dsp", "platform", "apple/MiniDAWBridge.cpp"],
            publicHeadersPath: "apple/include",
            cxxSettings: [
                .define("MINIDAW_VERSION", to: "\"0.14\""),
                .headerSearchPath("."),
                .unsafeFlags(["-O3", "-fno-math-errno", "-fno-trapping-math"]),
            ],
            linkerSettings: [
                .linkedFramework("CoreAudio"), .linkedFramework("AudioToolbox"), .linkedFramework("CoreMIDI"),
                .linkedFramework("CoreFoundation"), .linkedFramework("AVFoundation"),
            ]
        ),
        .executableTarget(
            name: "MiniDAW",
            dependencies: ["CMiniDAW"],
            path: "apple/MiniDAW",
            exclude: []
        ),
    ],
    cxxLanguageStandard: .cxx20
)
