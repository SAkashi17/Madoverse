// swift-tools-version: 6.0
// The phone app's PhoneLink against the real Window's PhoneGateway on the loopback interface
// (run-window-interop.py builds and runs this; not part of `swift test`).
import PackageDescription

let package = Package(
    name: "PhoneInterop",
    platforms: [.macOS(.v15)],
    dependencies: [.package(path: "../../MadoversePhoneKit")],
    targets: [.executableTarget(name: "PhoneInterop", dependencies: [.product(name: "MadoversePhoneKit", package: "MadoversePhoneKit")])]
)
