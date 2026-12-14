// swift-tools-version: 5.10
import PackageDescription

let package = Package(
  name: "DeviceLibrary",
  platforms: [.macOS(.v14), .iOS(.v15)],
  products: [.library(name: "DeviceLibrary", targets: ["DeviceLibrary"])],
  targets: [
    .target(name: "DeviceLibrary", path: "Sources"),
    .testTarget(name: "DeviceLibraryTests", dependencies: ["DeviceLibrary"], path: "Tests")
  ])
