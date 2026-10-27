// The window itself: a Metal view over the whole screen, drawn every display frame from WindowModel.frameInputs.
import MadoverseWindowKit
import MetalKit
import SwiftUI
import UIKit

struct WindowView: UIViewRepresentable {
    let model: WindowModel
    var paused = false

    final class Coordinator {
        var renderer: Renderer?
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeUIView(context: Context) -> MTKView {
        let view = MTKView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        view.isUserInteractionEnabled = false   // SwiftUI's gestures above it take the touches
        view.autoResizeDrawable = true
        view.contentScaleFactor = UIScreen.main.nativeScale
        if let renderer = Renderer(view: view) {
            context.coordinator.renderer = renderer
            model.renderer = renderer
            renderer.inputs = { [weak view, weak model] in
                guard let model, let view else { return nil }
                return model.frameInputs(orientation: view.window?.windowScene.map { interfaceOrientation($0) } ?? model.orientation,
                                         region: screenRegion(view))
            }
        }
        return view
    }

    func updateUIView(_ view: MTKView, context: Context) {
        view.isPaused = paused   // under the globe: no drawing, no GPU
        DispatchQueue.main.async { [weak view] in model.applyLaunchOrientation(view?.window?.windowScene) }
    }
}

/// The part of the screen the view covers, as fractions of the screen as displayed, from its top-left.
func screenRegion(_ view: UIView) -> SIMD4<Double> {
    guard let screen = view.window?.windowScene?.screen else { return SIMD4(0, 0, 1, 1) }
    let r = view.convert(view.bounds, to: screen.coordinateSpace), b = screen.bounds
    guard b.width > 0, b.height > 0, r.width > 0, r.height > 0 else { return SIMD4(0, 0, 1, 1) }
    return SIMD4(Double(r.minX / b.width), Double(r.minY / b.height), Double(r.width / b.width), Double(r.height / b.height))
}

func interfaceOrientation(_ scene: UIWindowScene) -> ScreenOrientation {
    switch scene.effectiveGeometry.interfaceOrientation {
    case .portrait: return .portrait
    case .portraitUpsideDown: return .portraitUpsideDown
    case .landscapeLeft: return .landscapeLeft
    case .landscapeRight: return .landscapeRight
    default: return .landscapeRight
    }
}
