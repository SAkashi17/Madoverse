// swift-tools-version: 6.0
// The phone app's link to the Window (SPEC 13.6): pairing, TLS pinned to the QR code's fingerprint, the WebSocket
// messages and their limits. OS frameworks only (Foundation, Network, Security, CryptoKit). The tests run on macOS
// with `swift test` against a mock Window bound to the loopback interface.
import PackageDescription

let package = Package(
    name: "MadoversePhoneKit",
    platforms: [.iOS(.v17), .macOS(.v15)],
    products: [
        .library(name: "MadoversePhoneKit", targets: ["MadoversePhoneKit"]),
    ],
    targets: [
        .target(name: "MadoversePhoneKit"),
        .testTarget(name: "MadoversePhoneKitTests", dependencies: ["MadoversePhoneKit"]),
    ]
)
