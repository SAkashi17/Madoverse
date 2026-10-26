// The one screen: the camera image, the sight in the centre, the link and marker state at the top, guidance near the
// bottom, and the clear effect. Pairing reads the QR code through the same camera image.
import MadoversePhoneKit
import SwiftUI

struct ContentView: View {
    @Bindable var model: AppModel
    @State private var showSettings = false
    @State private var showCleared = false
    @State private var arrows: [Int] = []

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            CameraPreview(session: model.cameraController.session).ignoresSafeArea()

            if model.scanning {
                ScanFrame()
            } else {
                Sight(hold: model.game?.hold ?? 0, hint: model.game?.hint ?? 0, tracking: model.poseStatus?.ok == true,
                      ready: model.canShoot && model.game?.ready == true)
            }
            ForEach(arrows, id: \.self) { _ in
                ArrowFlight().allowsHitTesting(false)
            }
            // The light arrow: a tap anywhere on the camera image shoots (the user, 2026-10-26: no button of its own,
            // just tap the screen). The bars above still take their own taps.
            if model.canShoot {
                Color.clear
                    .contentShape(Rectangle())
                    .ignoresSafeArea()
                    .onTapGesture { model.shoot() }
                    .accessibilityElement()
                    .accessibilityLabel("光の矢を射る")
                    .accessibilityAddTraits(.isButton)
            }

            VStack(spacing: 10) {
                topBar
                if model.showDiagnostics { DiagnosticsPanel(model: model) }
                Spacer()
                guidance
                bottomBar
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 12)

            if showCleared, let cleared = model.cleared {
                ClearedOverlay(cleared: cleared)
                    .transition(.opacity.combined(with: .scale(scale: 1.08)))
                    .allowsHitTesting(false)
            }
        }
        .statusBarHidden()
        .persistentSystemOverlays(.hidden)
        .sheet(isPresented: $showSettings) { SettingsView(model: model) }
        .onChange(of: model.shotCount) {
            let id = model.shotCount
            arrows.append(id)
            Task {
                try? await Task.sleep(for: .seconds(0.6))
                arrows.removeAll { $0 == id }
            }
        }
        .onChange(of: model.clearedCount) {
            withAnimation(.spring(duration: 0.5)) { showCleared = true }
            Task {
                try? await Task.sleep(for: .seconds(2.6))
                withAnimation(.easeOut(duration: 0.6)) { showCleared = false }
            }
        }
    }

    // MARK: Parts

    private var topBar: some View {
        HStack(spacing: 8) {
            Pill {
                Circle().fill(linkColor).frame(width: 8, height: 8)
                Text(Texts.linkState(model.linkState, paired: model.pairing != nil))
            }
            Spacer(minLength: 8)
            if model.linkState == .connected {
                Pill {
                    Image(systemName: "viewfinder")
                    Text("印 \(model.diagnostics.markersSeen)")
                        .monospacedDigit()
                }
            }
        }
        .font(.footnote.weight(.medium))
    }

    private var linkColor: Color {
        switch model.linkState {
        case .connected: return model.poseStatus?.ok == true ? .green : .yellow
        case .connecting, .waiting: return .orange
        case .unpaired, .stopped: return .red
        }
    }

    @ViewBuilder private var guidance: some View {
        if let (icon, text, tone) = guidanceContent {
            Banner(icon: icon, text: text, tone: tone)
                .transition(.move(edge: .bottom).combined(with: .opacity))
                .animation(.easeOut(duration: 0.25), value: text)
        }
    }

    private var guidanceContent: (String, String, Banner.Tone)? {
        switch model.camera {
        case .denied:
            return ("camera.fill", "カメラが使えません。設定アプリの「Madoverse」でカメラを許可してください。", .warning)
        case .unavailable(let reason):
            return ("exclamationmark.triangle.fill", reason, .warning)
        case .starting, .running:
            break
        }
        if model.scanning {
            return ("qrcode.viewfinder", model.scanMessage ?? "Macの画面に出ているQRコードを映してください", model.scanMessage == nil ? .info : .warning)
        }
        if case .stopped(let reason) = model.linkState, let advice = Texts.stopAdvice(reason) {
            return ("exclamationmark.triangle.fill", advice, .warning)
        }
        if model.pairing == nil {
            return ("qrcode", "MacのMadoverseを立体視モードにして、出てきたQRコードを読んでください", .info)
        }
        if let notice = model.notice {
            return ("exclamationmark.circle.fill", Texts.notice(notice), .warning)
        }
        if model.linkState == .connected && !model.detectorAvailable {
            return ("eye.slash", "印の検出が入っていない版です（OpenCV for iOS がありません）", .warning)
        }
        if let status = model.poseStatus, !status.ok {
            return ("viewfinder", Texts.poseReason(status.reason), .info)
        }
        return nil
    }

    private var bottomBar: some View {
        HStack(spacing: 10) {
            if let game = model.game, game.figuresTotal > 0 {
                Pill {
                    Image(systemName: "sparkles")
                    if let n = game.stageNumber, let m = game.stageCount {
                        Text("ステージ \(n) / \(m)　図形 \(game.figuresCleared) / \(game.figuresTotal)").monospacedDigit()
                    } else {
                        Text("図形 \(game.figuresCleared) / \(game.figuresTotal)").monospacedDigit()
                    }
                }
                .font(.footnote.weight(.medium))
            }
            Spacer()
            if model.canShoot {
                Pill {
                    Image(systemName: "hand.tap")
                    Text("タップで射る")
                }
                .font(.footnote.weight(.medium))
                .foregroundStyle(model.game?.ready == true ? Color(red: 1.0, green: 0.83, blue: 0.42) : Color.white)
                Spacer()
            }
            if model.scanning, model.pairing != nil {
                Button("やめる") { model.cancelScanning() }
                    .buttonStyle(.bordered)
                    .tint(.white)
            }
            Button {
                showSettings = true
            } label: {
                Image(systemName: "gearshape.fill")
                    .font(.title3)
                    .frame(width: 44, height: 44)
                    .background(.ultraThinMaterial, in: Circle())
            }
            .foregroundStyle(.white)
            .accessibilityLabel("設定")
        }
    }
}

// MARK: - Small views

struct Pill<Content: View>: View {
    @ViewBuilder var content: Content

    var body: some View {
        HStack(spacing: 6) { content }
            .padding(.horizontal, 12)
            .padding(.vertical, 7)
            .background(.ultraThinMaterial, in: Capsule())
            .environment(\.colorScheme, .dark)
            .foregroundStyle(.white)
    }
}

struct Banner: View {
    enum Tone { case info, warning }
    let icon: String
    let text: String
    let tone: Tone

    var body: some View {
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: icon)
                .foregroundStyle(tone == .warning ? Color.yellow : Color.white)
            Text(text)
                .fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 0)
        }
        .font(.callout)
        .foregroundStyle(.white)
        .padding(14)
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
        .environment(\.colorScheme, .dark)
    }
}

/// The sight: a thin ring with ticks. The arc fills while the Window counts the hold; the ring glows with the hint.
/// With the light arrow (`clear: shoot`) the ring turns gold while the figure forms in it.
struct Sight: View {
    var hold: Double
    var hint: Double
    var tracking: Bool
    var ready = false
    @State private var pulse = false

    var body: some View {
        ZStack {
            Circle()
                .stroke(Color.white.opacity(0.18 + 0.5 * hint), lineWidth: 10)
                .blur(radius: 6)
                .scaleEffect(pulse && hint > 0.01 ? 1.12 : 1.0)
            Circle()
                .stroke(ready ? Color(red: 1.0, green: 0.83, blue: 0.42) : Color.white.opacity(tracking ? 0.95 : 0.55), lineWidth: ready ? 3 : 1.5)
                .animation(.easeOut(duration: 0.15), value: ready)
            Circle()
                .trim(from: 0, to: max(0, min(1, hold)))
                .stroke(Color(red: 1.0, green: 0.83, blue: 0.42), style: StrokeStyle(lineWidth: 4, lineCap: .round))
                .rotationEffect(.degrees(-90))
                .animation(.linear(duration: 0.12), value: hold)
            ForEach(0..<4) { i in
                Capsule()
                    .fill(Color.white.opacity(0.9))
                    .frame(width: 1.5, height: 12)
                    .offset(y: -48)
                    .rotationEffect(.degrees(Double(i) * 90))
            }
            Circle().fill(Color.white).frame(width: 4, height: 4)
        }
        .frame(width: 72, height: 72)
        .shadow(color: .black.opacity(0.5), radius: 2)
        .allowsHitTesting(false)
        .accessibilityHidden(true)
        .onAppear {
            withAnimation(.easeInOut(duration: 0.9).repeatForever(autoreverses: true)) { pulse = true }
        }
    }
}

/// The phone's own picture of a shot: a streak of light rising from the bottom of the screen into the sight. The
/// Window draws the arrow on the three screens, where it is seen from the phone.
struct ArrowFlight: View {
    @State private var flown = false

    var body: some View {
        GeometryReader { geometry in
            let centre = CGPoint(x: geometry.size.width / 2, y: geometry.size.height / 2)
            Capsule()
                .fill(LinearGradient(colors: [Color(red: 1.0, green: 0.95, blue: 0.75), Color(red: 1.0, green: 0.83, blue: 0.42).opacity(0)],
                                     startPoint: .top, endPoint: .bottom))
                .frame(width: 5, height: flown ? 30 : 110)
                .shadow(color: Color(red: 1.0, green: 0.83, blue: 0.42), radius: 6)
                .position(x: centre.x, y: flown ? centre.y + 15 : geometry.size.height + 60)
                .opacity(flown ? 0 : 1)
        }
        .ignoresSafeArea()
        .onAppear {
            withAnimation(.easeOut(duration: 0.3)) { flown = true }
        }
    }
}

/// Corner brackets while reading the pairing QR code.
struct ScanFrame: View {
    var body: some View {
        CornerBrackets(length: 36)
            .stroke(Color.white.opacity(0.95), style: StrokeStyle(lineWidth: 4, lineCap: .round, lineJoin: .round))
            .frame(width: 250, height: 250)
            .shadow(color: .black.opacity(0.4), radius: 3)
            .allowsHitTesting(false)
            .accessibilityHidden(true)
    }
}

struct CornerBrackets: Shape {
    var length: CGFloat

    func path(in rect: CGRect) -> Path {
        var path = Path()
        let corners: [(CGPoint, CGFloat, CGFloat)] = [
            (CGPoint(x: rect.minX, y: rect.minY), 1, 1), (CGPoint(x: rect.maxX, y: rect.minY), -1, 1),
            (CGPoint(x: rect.maxX, y: rect.maxY), -1, -1), (CGPoint(x: rect.minX, y: rect.maxY), 1, -1),
        ]
        for (corner, dx, dy) in corners {
            path.move(to: CGPoint(x: corner.x, y: corner.y + dy * length))
            path.addLine(to: corner)
            path.addLine(to: CGPoint(x: corner.x + dx * length, y: corner.y))
        }
        return path
    }
}

struct ClearedOverlay: View {
    let cleared: Cleared
    @State private var expand = false

    var body: some View {
        ZStack {
            Color.black.opacity(0.25).ignoresSafeArea()
            ForEach(0..<3) { i in
                Circle()
                    .stroke(Color(red: 1.0, green: 0.83, blue: 0.42).opacity(expand ? 0 : 0.9), lineWidth: 3)
                    .frame(width: 80, height: 80)
                    .scaleEffect(expand ? 5 + Double(i) * 1.5 : 1)
                    .animation(.easeOut(duration: 1.4).delay(Double(i) * 0.18), value: expand)
            }
            VStack(spacing: 8) {
                Text("クリア")
                    .font(.system(size: 44, weight: .bold, design: .rounded))
                if let label = cleared.label, !label.isEmpty {
                    Text(label).font(.title2.weight(.semibold))
                }
                if let done = cleared.figuresCleared, let total = cleared.figuresTotal {
                    Text(done >= total ? "全部の図形を見つけました" : "図形 \(done) / \(total)")
                        .font(.callout)
                        .monospacedDigit()
                }
            }
            .foregroundStyle(.white)
            .shadow(color: .black.opacity(0.6), radius: 6)
        }
        .onAppear { expand = true }
    }
}

struct DiagnosticsPanel: View {
    let model: AppModel

    var body: some View {
        let d = model.diagnostics
        VStack(alignment: .leading, spacing: 3) {
            Text(String(format: "カメラ %.1f fps　検出 %.1f ms（最大 %.1f）", d.cameraFPS, d.detectMs, d.detectMsMax))
            Text("送信 \(d.sentPerSecond) 件/秒　間引き \(d.droppedForRate)・\(d.droppedForBacklog)")
            if let rtt = d.roundTripMs { Text(String(format: "往復 %.1f ms", rtt)) }
            if let k = d.intrinsics {
                Text(String(format: "内部 fx %.1f fy %.1f cx %.1f cy %.1f", k.fx, k.fy, k.cx, k.cy))
            }
            if let status = model.poseStatus {
                Text("姿勢 \(status.ok ? "可" : "不可")　使った印 \(status.markersUsed)" + (status.rmsPx.map { String(format: "　誤差 %.2f px", $0) } ?? ""))
            }
        }
        .font(.caption.monospacedDigit())
        .foregroundStyle(.white)
        .padding(10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(.black.opacity(0.45), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
    }
}
