// swift-tools-version: 5.10
import PackageDescription

let package = Package(
  name: "HarmonyMac", platforms: [.macOS(.v14)],
  dependencies: [.package(path: "../apple-shared"), .package(path: "../device-library")],
  targets: [
    .executableTarget(
      name: "HarmonyMac", dependencies: [.product(name: "AppleHubKit", package: "apple-shared"),
        .product(name: "DeviceLibrary", package: "device-library")],
      path: "Sources"),
    .testTarget(
      name: "HarmonyMacTests",
      dependencies: ["HarmonyMac", .product(name: "DeviceLibrary", package: "device-library")],
      path: "Tests", exclude: ["fixture.py"]),
  ])
