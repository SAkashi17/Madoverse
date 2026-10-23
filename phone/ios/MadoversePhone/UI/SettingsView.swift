// Pairing, the detector, diagnostics and what the app does with the camera.
import MadoversePhoneKit
import SwiftUI

struct SettingsView: View {
    @Bindable var model: AppModel
    @Environment(\.dismiss) private var dismiss
    @State private var confirmForget = false

    var body: some View {
        NavigationStack {
            Form {
                Section("接続先") {
                    if let pairing = model.pairing {
                        LabeledContent("Mac", value: pairing.windowName ?? "Madoverse")
                        LabeledContent("アドレス", value: "\(pairing.host):\(pairing.port)")
                        LabeledContent("証明書", value: String(pairing.certSHA256.prefix(16)) + "…")
                            .font(.footnote.monospaced())
                        LabeledContent("状態", value: Texts.linkState(model.linkState, paired: true))
                        if case .stopped = model.linkState {
                            Button("つなぎ直す") { model.reconnect() }
                        }
                    } else {
                        Text("まだペアリングしていません")
                            .foregroundStyle(.secondary)
                    }
                    Button(model.pairing == nil ? "QRコードを読む" : "QRコードを読み直す") {
                        model.startScanning()
                        dismiss()
                    }
                    if model.pairing != nil {
                        Button("ペアリングを解除", role: .destructive) { confirmForget = true }
                    }
                }

                Section("印の検出") {
                    LabeledContent("検出器", value: model.detectorLabel)
                    if let welcome = model.welcome {
                        LabeledContent("辞書", value: welcome.dictionary)
                        LabeledContent("配置の印", value: "\(welcome.markerIDs.count) 枚")
                    }
                    if case .running(let info) = model.camera {
                        LabeledContent("画像", value: "\(info.width)×\(info.height)、\(Int(info.frameRate)) fps")
                        LabeledContent("カメラの内部", value: info.intrinsicsFromCamera ? "カメラから毎フレーム" : "画角から推定")
                    }
                }

                Section {
                    Toggle("診断を画面に出す", isOn: $model.showDiagnostics)
                } footer: {
                    Text("フレームの頻度、検出の時間、送信の件数、往復時間を出します（記録はしません）。")
                }

                Section("プライバシー") {
                    Text("カメラの映像はこのiPhoneの中で印を探すのに使うだけです。Macへは、印の番号と画像の上の角の座標、カメラの内部、撮った時刻だけを送ります。映像と位置は保存しません。ペアリングの端末トークンはキーチェーンに置きます。")
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                }

                Section {
                    LabeledContent("アプリの版", value: model.appVersion)
                }
            }
            .navigationTitle("設定")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) { Button("閉じる") { dismiss() } }
            }
            .confirmationDialog("ペアリングを解除しますか？", isPresented: $confirmForget, titleVisibility: .visible) {
                Button("解除する", role: .destructive) { model.forgetPairing() }
            } message: {
                Text("もう一度使うには、Macの画面のQRコードを読み直します。")
            }
        }
    }
}
