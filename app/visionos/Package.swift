// swift-tools-version: 5.10
import PackageDescription

// Host-side tests exercise the same session model compiled into the SwiftUI target.
let package = Package(
    name: "HarmonyVisionCore",
    platforms: [.macOS(.v14)],
    dependencies: [.package(path: "../apple-shared")],
    targets: [
        .target(name: "VisionCore", dependencies: [.product(name: "AppleHubKit", package: "apple-shared")],
                path: "Vision/Core"),
        .testTarget(name: "VisionCoreTests", dependencies: ["VisionCore"], path: "Tests")
    ]
)
