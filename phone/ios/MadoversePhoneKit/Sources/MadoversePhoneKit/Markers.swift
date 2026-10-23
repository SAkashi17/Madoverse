// What the phone measures for one camera frame: the markers' ids and image corners, the camera intrinsics, the image
// geometry and the capture time (SPEC 10.7, 13.6). No pixels: the camera image never leaves the detector.
import Foundation

/// Camera intrinsics in pixels of the image the corners refer to (AVFoundation's camera intrinsic matrix).
public struct CameraIntrinsics: Equatable, Sendable {
    public var fx: Double
    public var fy: Double
    public var cx: Double
    public var cy: Double

    public init(fx: Double, fy: Double, cx: Double, cy: Double) {
        self.fx = fx
        self.fy = fy
        self.cx = cx
        self.cy = cy
    }

    /// Pinhole intrinsics from the horizontal field of view, for a camera that does not deliver its matrix.
    public static func fromFieldOfView(degrees: Double, width: Int, height: Int) -> CameraIntrinsics {
        let f = Double(width) / 2 / tan(degrees * .pi / 360)
        return CameraIntrinsics(fx: f, fy: f, cx: Double(width) / 2 - 0.5, cy: Double(height) / 2 - 0.5)
    }

    var isValid: Bool {
        fx.isFinite && fy.isFinite && cx.isFinite && cy.isFinite && fx > 0 && fy > 0
    }
}

/// The image the corners are measured in: the sensor's buffer, not rotated. `orientationDegrees` is how that image is
/// turned (clockwise) to be shown on the phone's screen: 0, 90, 180 or 270.
public struct ImageGeometry: Equatable, Sendable {
    public var width: Int
    public var height: Int
    public var orientationDegrees: Int

    public init(width: Int, height: Int, orientationDegrees: Int) {
        self.width = width
        self.height = height
        self.orientationDegrees = orientationDegrees
    }

    var isValid: Bool {
        width > 0 && height > 0 && width <= 16384 && height <= 16384 && [0, 90, 180, 270].contains(orientationDegrees)
    }
}

/// One detected marker: its id and the four corners of the printed square, in the order top-left, top-right,
/// bottom-right, bottom-left of the printed marker. Pixels, origin at the image's top-left, x right, y down
/// (OpenCV's convention: integer coordinates at pixel centres).
public struct DetectedMarker: Equatable, Sendable {
    public var id: Int
    public var corners: [Point]

    public struct Point: Equatable, Sendable {
        public var x: Double
        public var y: Double

        public init(x: Double, y: Double) {
            self.x = x
            self.y = y
        }
    }

    public init(id: Int, corners: [Point]) {
        self.id = id
        self.corners = corners
    }

    var isValid: Bool {
        id >= 0 && id < 100_000 && corners.count == 4 && corners.allSatisfy { $0.x.isFinite && $0.y.isFinite }
    }

    /// Perimeter in pixels; larger markers are kept first when a frame has more than the protocol allows.
    var perimeter: Double {
        guard corners.count == 4 else { return 0 }
        var sum = 0.0
        for i in 0..<4 {
            let a = corners[i], b = corners[(i + 1) % 4]
            sum += ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)).squareRoot()
        }
        return sum
    }
}

/// Everything the phone sends for one camera frame.
public struct MarkerFrame: Equatable, Sendable {
    public var captureTimeNs: Int64
    public var image: ImageGeometry
    public var intrinsics: CameraIntrinsics
    public var markers: [DetectedMarker]

    public init(captureTimeNs: Int64, image: ImageGeometry, intrinsics: CameraIntrinsics, markers: [DetectedMarker]) {
        self.captureTimeNs = captureTimeNs
        self.image = image
        self.intrinsics = intrinsics
        self.markers = markers
    }
}

/// Keeps at most `limit` markers: valid ones only, the ids of the Window's layout first, then the largest.
public func selectMarkers(_ markers: [DetectedMarker], knownIDs: Set<Int>, limit: Int) -> [DetectedMarker] {
    // A duplicated id is passed on as it is: the Window drops both (duplicate_id) and counts it.
    let valid = markers.filter { $0.isValid }
    if valid.count <= limit { return valid }
    let ranked = valid.enumerated().sorted { lhs, rhs in
        let lk = knownIDs.isEmpty || knownIDs.contains(lhs.element.id)
        let rk = knownIDs.isEmpty || knownIDs.contains(rhs.element.id)
        if lk != rk { return lk }
        let lp = lhs.element.perimeter, rp = rhs.element.perimeter
        if lp != rp { return lp > rp }
        return lhs.offset < rhs.offset
    }
    return ranked.prefix(limit).sorted { $0.offset < $1.offset }.map { $0.element }
}
