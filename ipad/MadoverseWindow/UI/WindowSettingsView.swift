// The settings: head tracking, how the eye's depth is followed, the usual distance, keeping the landscape level,
// the motion, the rain and the sound, and what the app knows about this iPad.
import MadoverseWindowKit
import SwiftUI
import UIKit

struct WindowSettingsView: View {
    @Bindable var model: WindowModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Toggle("頭の追跡（前面のカメラ）", isOn: $model.trackingOn)
                    Picker("奥行きの扱い", selection: $model.depth) {
                        ForEach(DepthSetting.allCases) { Text(WindowTexts.depth($0)).tag($0) }
                    }
                    VStack(alignment: .leading) {
                        Text("普段の目と画面の距離：\(Int(model.distanceCm)) cm")
                        Slider(value: $model.distanceCm, in: 25...70, step: 1)
                    }
                    Toggle("景色を水平に保つ（iPadの傾きに合わせて回す）", isOn: $model.keepLevel)
                } header: { Text("視点") } footer: {
                    Text(WindowTexts.viewpointFooter)
                }
                Section("動きと音") {
                    Toggle("景色の動き（雨の粒、光のゆらぎ）", isOn: $model.motionOn)
                    Toggle("ガラスの雨粒", isOn: $model.glassDropsOn)
                    VStack(alignment: .leading) {
                        Text("雨の量：\(Int((model.rainScale * 100).rounded()))%")
                        Slider(value: $model.rainScale, in: 0...2, step: 0.05)
                    }
                    Toggle("音", isOn: $model.soundOn)
                    VStack(alignment: .leading) {
                        Text("音量")
                        Slider(value: $model.volume, in: 0...1)
                    }
                }
                Section {
                    LabeledContent("機種", value: model.geometry.name + (model.geometry.estimated ? "（表にない機種：大きさは画素から推定）" : ""))
                    LabeledContent("画面", value: String(format: "%.1f × %.1f cm", model.geometry.longM * 100, model.geometry.shortM * 100))
                    LabeledContent("前面カメラ", value: model.geometry.cameraEdge == .portraitTop ? "縦向きの上の辺の中央" : "横向きの上の辺の中央")
                    LabeledContent("カメラの軸", value: WindowTexts.axes(model.status.tracker))
                    Button("カメラの軸を確かめ直す") { model.tracker.resetAxes() }
                } header: { Text("このiPad") } footer: {
                    Text(WindowTexts.axesFooter)
                }
                Section {
                    Text(WindowTexts.addPacks).font(.callout)
                    Button("景色を読み直す") { model.refreshLibrary() }
                    ForEach(model.entries.filter { $0.problem != nil }) { e in
                        VStack(alignment: .leading) {
                            Text(e.title).font(.callout.weight(.semibold))
                            Text(e.problem ?? "").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    if !model.notes.isEmpty {
                        ForEach(model.notes, id: \.self) { Text($0).font(.caption).foregroundStyle(.secondary) }
                    }
                } header: { Text("景色") }
            }
            .navigationTitle("設定")
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("閉じる") { dismiss() } } }
        }
    }
}
