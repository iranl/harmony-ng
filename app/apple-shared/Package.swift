// swift-tools-version: 6.0
import PackageDescription
let package = Package(
    name: "AppleHubKit",
    platforms: [.tvOS(.v17), .visionOS(.v1), .macOS(.v14), .iOS(.v17), .watchOS(.v10)],
    products: [.library(name: "AppleHubKit", targets: ["AppleHubKit"])],
    targets: [.target(name: "AppleHubKit"),
              .testTarget(name: "AppleHubKitTests", dependencies: ["AppleHubKit"], path: "Tests/AppleHubKit")]
)
