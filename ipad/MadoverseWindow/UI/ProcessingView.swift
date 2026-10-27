// The processing view (SPEC 14.1, as the Window's top-left inset): what the window is drawn from, step by step - the
// front camera's view with the eye ARKit found, where that eye is in front of the screen (from the front and from
// above: the measured eye, the eye after the depth rule, the eye drawn for), and the numbers. Shown only while on;
// the camera picture is never kept.
import MadoverseWindowKit
import SwiftUI
import simd

struct ProcessingView: View {
    let model: WindowModel

    var body: some View {
        let s = model.status
        VStack(alignment: .leading, spacing: 8) {
            Text("処理の様子").font(.headline)
            HStack(alignment: .top, spacing: 10) {
                cameraPicture(s.tracker)
                VStack(spacing: 6) {
                    EyeDiagram(status: s, view: .front).frame(width: 150, height: 110)
                    EyeDiagram(status: s, view: .top).frame(width: 150, height: 110)
                }
            }
            Group {
                line("① カメラ", s.tracker.running ? String(format: "%.0f fps・顔%@", s.tracker.cameraFps, s.tracker.faceSeen ? "あり" : "なし")
                     : s.tracker.supported ? (s.tracker.failure ?? "止まっています") : "この端末では顔を追えません")
                line("② 測った目", s.tracker.measuredEye.map(cm) ?? "—")
                line("③ 奥行き", "\(WindowTexts.zMode(s.zMode))（\(s.zSource)）")
                line("④ 描く目", "\(cm(s.drawnEye))・\(s.manual ? "指で決めた視点" : WindowTexts.eyeState(s.eyeState))")
                line("⑤ 窓", String(format: "%.1f × %.1f cm・カメラ (%.1f, %.1f) cm", s.surface.width * 100, s.surface.height * 100, s.camera.x * 100, s.camera.y * 100))
                line("⑥ 傾き", s.tiltDeg.map { String(format: "水平に保つ（%.1f°回す）", $0) } ?? "画面に固定")
                line("⑦ 描画", String(format: "%.0f fps・GPU %.1f ms・雨の粒 %d・雨粒 %d", s.fps, s.report.gpuMs, s.report.particles, s.report.drops))
                line("カメラの軸", WindowTexts.axes(s.tracker))
            }
            .font(.system(size: 12).monospacedDigit())
        }
        .padding(12)
        .frame(width: 430, alignment: .leading)
        .background(Color(white: 0.08).opacity(0.94), in: RoundedRectangle(cornerRadius: 12))
        .foregroundStyle(.white)
    }

    private func line(_ label: String, _ value: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            Text(label).foregroundStyle(.white.opacity(0.65)).frame(width: 76, alignment: .leading)
            Text(value).lineLimit(2)
        }
    }

    private func cm(_ p: SIMD3<Double>) -> String { String(format: "x %+.1f  y %+.1f  z %.1f cm", p.x * 100, p.y * 100, p.z * 100) }

    @ViewBuilder
    private func cameraPicture(_ t: FaceTracker.Snapshot) -> some View {
        if let image = t.picture {
            let w = CGFloat(image.width), h = CGFloat(image.height)
            let side: CGFloat = 230
            let size = w >= h ? CGSize(width: side, height: side * h / w) : CGSize(width: side * w / h, height: side)
            ZStack(alignment: .topLeading) {
                Image(decorative: image, scale: 1).resizable().frame(width: size.width, height: size.height)
                ForEach(Array(t.pictureEyes.enumerated()), id: \.offset) { _, p in
                    Circle().stroke(Color.yellow, lineWidth: 2).frame(width: 14, height: 14)
                        .position(x: p.x * size.width, y: p.y * size.height)
                }
            }
            .frame(width: size.width, height: size.height)
            .clipShape(RoundedRectangle(cornerRadius: 6))
        } else {
            RoundedRectangle(cornerRadius: 6).fill(Color.white.opacity(0.08)).frame(width: 230, height: 150)
                .overlay(Text(t.running ? "カメラの絵を待っています" : "カメラは使っていません").font(.caption).foregroundStyle(.white.opacity(0.6)))
        }
    }
}

/// The eye in front of the screen: from the front (x, y) or from above (x, z).
struct EyeDiagram: View {
    enum Kind { case front, top }
    let status: ProcessingStatus
    let view: Kind

    var body: some View {
        Canvas { ctx, size in
            let s = status.surface
            // Metres to points: the window and room around it.
            let spanX = 0.6, spanY = view == .front ? 0.45 : 0.9
            let k = min(size.width / spanX, size.height / spanY)
            func at(_ x: Double, _ y: Double) -> CGPoint {
                view == .front ? CGPoint(x: size.width / 2 + x * k, y: size.height / 2 - y * k) : CGPoint(x: size.width / 2 + x * k, y: size.height - 8 - y * k)
            }
            ctx.fill(Path(CGRect(origin: .zero, size: size)), with: .color(.white.opacity(0.05)))
            if view == .front {
                let r = CGRect(x: at(-s.width / 2, s.height / 2).x, y: at(-s.width / 2, s.height / 2).y, width: s.width * k, height: s.height * k)
                ctx.stroke(Path(r), with: .color(.white.opacity(0.8)), lineWidth: 1.5)
                dot(ctx, at(status.camera.x, status.camera.y), .gray, 4)
            } else {
                var p = Path()
                p.move(to: at(-s.width / 2, 0))
                p.addLine(to: at(s.width / 2, 0))
                ctx.stroke(p, with: .color(.white.opacity(0.8)), lineWidth: 2)
            }
            func place(_ e: SIMD3<Double>) -> CGPoint { view == .front ? at(e.x, e.y) : at(e.x, e.z) }
            if let m = status.tracker.measuredEye { dot(ctx, place(m), .yellow, 4) }
            if let r = status.ruleEye { dot(ctx, place(r), .orange, 4) }
            dot(ctx, place(status.drawnEye), .green, 6)
            let label = view == .front ? "正面から" : "上から"
            ctx.draw(Text(label).font(.system(size: 10)).foregroundColor(.white.opacity(0.6)), at: CGPoint(x: 4, y: 4), anchor: .topLeading)
        }
    }

    private func dot(_ ctx: GraphicsContext, _ p: CGPoint, _ c: Color, _ r: CGFloat) {
        ctx.fill(Path(ellipseIn: CGRect(x: p.x - r, y: p.y - r, width: 2 * r, height: 2 * r)), with: .color(c))
    }
}
