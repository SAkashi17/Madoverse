// swift-tools-version: 6.0
// The iPad's window mode (SPEC 2.4, 3.3; the user's decision of 2026-10-27): reading a window-mode pack (manifest,
// GLB meshes, images to linear light), the window projection from the tracked eye, the eye's filter and z rules, the
// front camera's frame on the screen, and the rain (particles, drops on the glass, the bed's loop). OS frameworks only
// (Foundation, simd, CoreGraphics, ImageIO). The tests run on macOS with `swift test`; no camera, window or device.
import PackageDescription

let package = Package(
    name: "MadoverseWindowKit",
    platforms: [.iOS(.v17), .macOS(.v15)],
    products: [
        .library(name: "MadoverseWindowKit", targets: ["MadoverseWindowKit"]),
    ],
    targets: [
        // Always optimised: a pack's 7680 x 4320 image takes about 1 s to convert optimised, 17 s without (2026-10-27).
        .target(name: "MadoverseWindowKit", swiftSettings: [.unsafeFlags(["-O"])]),
        .testTarget(name: "MadoverseWindowKitTests", dependencies: ["MadoverseWindowKit"], resources: [.copy("Fixtures")]),
    ]
)
