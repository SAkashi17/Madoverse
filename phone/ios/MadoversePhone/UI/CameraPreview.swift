// The camera image on the whole screen. Aspect fill crops the image evenly, so the screen's centre is the image's
// centre: the sight the Window judges with (SPEC 6.10, "照準（画像の中心）").
import AVFoundation
import SwiftUI
import UIKit

struct CameraPreview: UIViewRepresentable {
    let session: AVCaptureSession

    func makeUIView(context: Context) -> PreviewView {
        let view = PreviewView()
        view.previewLayer.session = session
        view.previewLayer.videoGravity = .resizeAspectFill
        view.backgroundColor = .black
        return view
    }

    func updateUIView(_ view: PreviewView, context: Context) {
        view.applyRotation()
    }

    final class PreviewView: UIView {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
        var previewLayer: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }

        override func layoutSubviews() {
            super.layoutSubviews()
            applyRotation()
        }

        /// Portrait only: the back camera's landscape image turned 90° clockwise (`orientation_deg` 90).
        /// No video stabilisation here: on the iPhone 17 Pro Max (iOS 26.6.1, 2026-10-26) stabilising the preview's
        /// connection also cropped and warped the frames the markers are found in (their focal length changed frame
        /// by frame, 1274 to 1349-1408 px, and markers of one screen disagreed by 6-15 px), so the pose broke.
        func applyRotation() {
            if let connection = previewLayer.connection, connection.isVideoRotationAngleSupported(90) {
                connection.videoRotationAngle = 90
            }
        }
    }
}
