// The replaceable marker detector. With OpenCV for iOS linked (scripts/fetch-opencv-ios.sh) it is OpenCV's ArUco;
// without it the app still runs, sends empty `markers` and says on screen that detection is missing.
import CoreVideo
import MadoversePhoneKit

protocol MarkerDetecting: AnyObject {
    var isAvailable: Bool { get }
    /// What the settings screen shows ("OpenCV 5.0.0" or why there is no detection).
    var label: String { get }
    /// Called on the camera's queue; false for a dictionary the detector does not know.
    func setDictionary(_ name: String) -> Bool
    /// Called on the camera's queue for every frame. The buffer is read in place and not kept.
    func detect(_ pixelBuffer: CVPixelBuffer) -> [DetectedMarker]
}

func makeMarkerDetector() -> MarkerDetecting {
    MDVArucoDetector.isAvailable() ? OpenCVMarkerDetector() : NoMarkerDetector()
}

final class OpenCVMarkerDetector: MarkerDetecting {
    private static let capacity = 64
    // The default search: on synthetic images it finds every marker of 25 px and more (the faster ArUco 3 search
    // missed 4 in 10; DetectorTests, docs/madoverse/phone-app.md).
    private var detector = MDVArucoDetector(dictionary: PhoneProtocol.defaultDictionary, fast: false)
    private var dictionary = PhoneProtocol.defaultDictionary
    private var ids = [Int32](repeating: 0, count: OpenCVMarkerDetector.capacity)
    private var corners = [Float](repeating: 0, count: OpenCVMarkerDetector.capacity * 8)

    let isAvailable = true
    var label: String { "OpenCV \(MDVArucoDetector.openCVVersion())（ArUco）" }

    func setDictionary(_ name: String) -> Bool {
        guard name != dictionary else { return true }
        guard let replacement = MDVArucoDetector(dictionary: name, fast: false) else { return false }
        detector = replacement
        dictionary = name
        return true
    }

    func detect(_ pixelBuffer: CVPixelBuffer) -> [DetectedMarker] {
        guard let detector else { return [] }
        let count = ids.withUnsafeMutableBufferPointer { idp in
            corners.withUnsafeMutableBufferPointer { cp in
                detector.detect(in: pixelBuffer, ids: idp.baseAddress!, corners: cp.baseAddress!, capacity: Self.capacity)
            }
        }
        return (0..<count).map { i in
            DetectedMarker(id: Int(ids[i]), corners: (0..<4).map { k in
                DetectedMarker.Point(x: Double(corners[i * 8 + k * 2]), y: Double(corners[i * 8 + k * 2 + 1]))
            })
        }
    }
}

final class NoMarkerDetector: MarkerDetecting {
    let isAvailable = false
    let label = "なし（OpenCV for iOS が入っていません）"

    func setDictionary(_ name: String) -> Bool { MDVArucoDetector.isKnownDictionary(name) }
    func detect(_ pixelBuffer: CVPixelBuffer) -> [DetectedMarker] { [] }
}
