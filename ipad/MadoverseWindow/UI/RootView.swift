// The screens: the globe (the home, 2026-10-27) over the window, which stays underneath with its drawing paused so a
// scene opens at once; in the window a tap shows or hides the scenes and the buttons (and the way back to the globe),
// the processing view sits at the top left when it is on, and without face tracking a finger moves the eye.
import MadoverseWindowKit
import SwiftUI

struct RootView: View {
    @Bindable var model: WindowModel

    var body: some View {
        ZStack {
            WindowScreen(model: model)
            if model.screen == .globe {
                GlobeHomeView(model: model).transition(.opacity)
            }
            if model.screen == .eye, let eye = model.eye {
                // The phone app's screen as it is; the way home above its settings button.
                ContentView(model: eye)
                    .overlay(alignment: .bottomTrailing) {
                        Button { model.goHome() } label: {
                            Image(systemName: "globe.asia.australia").font(.title3).frame(width: 44, height: 44)
                                .background(.ultraThinMaterial, in: Circle())
                        }
                        .foregroundStyle(.white)
                        .padding(.trailing, 16).padding(.bottom, 76)
                        .accessibilityLabel("地球儀へ")
                    }
                    .transition(.opacity)
            }
        }
        .animation(.easeInOut(duration: 0.35), value: model.screen)
        .background(Color.black)
        .statusBarHidden(true)
        .persistentSystemOverlays(.hidden)
        .sheet(isPresented: $model.settingsShown) { WindowSettingsView(model: model) }
        .sheet(isPresented: $model.photoImportShown) { PhotoImportView(model: model) }
        .sheet(item: $model.placing) { PlacePickerView(model: model, entry: $0) }
        .confirmationDialog(model.deleting.map { "「\($0.title)」を削除しますか？" } ?? "", isPresented: Binding(get: { model.deleting != nil }, set: { if !$0 { model.deleting = nil } }),
                            titleVisibility: .visible) {
            Button("削除", role: .destructive) { if let e = model.deleting { model.delete(e) }; model.deleting = nil }
            Button("やめる", role: .cancel) { model.deleting = nil }
        } message: { Text("このiPadの書類フォルダから、この景色のパックを消します。元の写真は消えません。") }
    }
}

/// The window: the scene drawn for the eye, and what a tap brings up over it.
struct WindowScreen: View {
    @Bindable var model: WindowModel
    @State private var hideTask: Task<Void, Never>?

    var body: some View {
        GeometryReader { geo in
            ZStack {
                WindowView(model: model, paused: model.screen != .window)
                    .ignoresSafeArea()
                    .contentShape(Rectangle())
                    .gesture(
                        DragGesture(minimumDistance: 8)
                            .onChanged { v in
                                if !model.trackingOn || !model.faceTrackingSupported { model.moveManualEye(to: v.location, in: geo.size) }
                            }
                    )
                    .onTapGesture { toggleControls() }

                if model.processingView {
                    ProcessingView(model: model)
                        .padding(.leading, 16)
                        .padding(.top, 16)
                        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                        .allowsHitTesting(false)
                }

                if let title = model.loading {
                    Label("\(title) を読み込んでいます…", systemImage: "hourglass")
                        .padding(14)
                        .background(.black.opacity(0.6), in: RoundedRectangle(cornerRadius: 12))
                        .foregroundStyle(.white)
                } else if let problem = model.problem {
                    Text(problem)
                        .padding(14)
                        .background(.black.opacity(0.7), in: RoundedRectangle(cornerRadius: 12))
                        .foregroundStyle(.white)
                        .frame(maxWidth: 520)
                } else if model.entries.isEmpty {
                    VStack(spacing: 8) {
                        Text("景色のパックがありません").font(.headline)
                        Text(WindowTexts.noPacks).font(.callout).multilineTextAlignment(.center)
                    }
                    .padding(18)
                    .background(.black.opacity(0.7), in: RoundedRectangle(cornerRadius: 12))
                    .foregroundStyle(.white)
                    .frame(maxWidth: 560)
                }

                if model.controlsShown && model.screen == .window {
                    ControlStrip(model: model, interacted: scheduleHide)
                        .frame(maxHeight: .infinity, alignment: .bottom)
                        .padding(.bottom, 20)
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                }
            }
        }
        .background(Color.black)
        .onChange(of: model.screen) { _, s in if s == .window { model.controlsShown = false } }
    }

    private func toggleControls() {
        withAnimation(.easeInOut(duration: 0.2)) { model.controlsShown.toggle() }
        if model.controlsShown { scheduleHide() }
    }

    private func scheduleHide() {
        hideTask?.cancel()
        hideTask = Task { @MainActor in
            try? await Task.sleep(for: .seconds(8))
            if !Task.isCancelled, !model.settingsShown { withAnimation(.easeInOut(duration: 0.3)) { model.controlsShown = false } }
        }
    }
}

/// The scenes and the buttons, at the bottom.
struct ControlStrip: View {
    @Bindable var model: WindowModel
    let interacted: () -> Void
    @Environment(\.horizontalSizeClass) private var widthClass

    var body: some View {
        VStack(spacing: 10) {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 10) {
                    ForEach(model.entries) { entry in
                        Button {
                            interacted()
                            model.show(entry)
                        } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(entry.title).font(.callout.weight(.semibold)).lineLimit(1)
                                Text(entry.problem == nil ? (entry.bundled ? "アプリに入っている景色" : entry.packId.hasPrefix("photo_") ? "写真（遠くの景色）" : "書類フォルダの景色")
                                     : "iPadではまだ表示できません")
                                    .font(.caption2).lineLimit(1)
                                    .foregroundStyle(entry.problem == nil ? Color.white.opacity(0.7) : Color.orange)
                            }
                            .padding(.horizontal, 14).padding(.vertical, 9)
                            .background(entry == model.current ? Color.white.opacity(0.28) : Color.white.opacity(0.1), in: RoundedRectangle(cornerRadius: 10))
                        }
                        .buttonStyle(.plain)
                        .contextMenu {
                            if !entry.bundled {
                                Button(role: .destructive) { model.deleting = entry } label: { Label("この景色を削除", systemImage: "trash") }
                            }
                        }
                    }
                }
                .padding(.horizontal, 16)
            }
            HStack(spacing: 12) {
                Button { interacted(); model.goHome() } label: { Label("地球儀へ", systemImage: "globe.asia.australia") }
                Toggle(isOn: $model.processingView) { Label("処理の様子", systemImage: "waveform.path.ecg.rectangle") }
                    .toggleStyle(.button)
                Button { interacted(); model.settingsShown = true } label: { Label("設定", systemImage: "gearshape") }
                Button { interacted(); model.refreshLibrary() } label: { Label("景色を読み直す", systemImage: "arrow.clockwise") }
                if (!model.trackingOn || !model.faceTrackingSupported) && widthClass != .compact {
                    Text(model.faceTrackingSupported ? "頭の追跡は切ってあります。指でなぞると視点が動きます" : "この端末では顔を追えません。指でなぞると視点が動きます")
                        .font(.caption).foregroundStyle(.white.opacity(0.8))
                }
            }
            .buttonStyle(.bordered)
            .tint(.white)
            .labelStyle(AdaptiveLabelStyle(compact: widthClass == .compact))
        }
        .padding(.vertical, 12)
        .background(.black.opacity(0.55), in: RoundedRectangle(cornerRadius: 16))
        .padding(.horizontal, 16)
        .foregroundStyle(.white)
        .onTapGesture { interacted() }
    }
}

/// Words and picture on an iPad; the picture only on a narrow iPhone (the words go to VoiceOver).
struct AdaptiveLabelStyle: LabelStyle {
    let compact: Bool
    func makeBody(configuration: Configuration) -> some View {
        if compact {
            configuration.icon
        } else {
            HStack(spacing: 6) { configuration.icon; configuration.title }
        }
    }
}
