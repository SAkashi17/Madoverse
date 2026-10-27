// Adding a photo as a distant view (SPEC 5.0, 15.5): the photo from the Photos library or from Files, its rights (as the
// Mac's import asks them: own or licensed, the confirmation, the author or a URL, the terms), its name and field of view,
// then makeFlatPhotoPack into the app's Documents and the new view shown. The picker runs outside the app, so no access
// to the whole library is asked for.
import MadoverseWindowKit
import PhotosUI
import SwiftUI
import UniformTypeIdentifiers

struct PhotoImportView: View {
    @Bindable var model: WindowModel
    @Environment(\.dismiss) private var dismiss
    @State private var item: PhotosPickerItem?
    @State private var data: Data?
    @State private var fileName = ""
    @State private var info: PhotoInfo?
    @State private var preview: UIImage?
    @State private var title = ""
    @State private var rights = PhotoRights(author: UserDefaults.standard.string(forKey: "photo_author") ?? "")
    @State private var hfov = defaultPhotoHfovDeg
    @State private var gps: LatLon?
    @State private var useGPS = true
    @State private var working = false
    @State private var problem: String?
    @State private var filesShown = false

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    PhotosPicker(selection: $item, matching: .images) { Label("写真から選ぶ", systemImage: "photo.on.rectangle") }
                    Button { filesShown = true } label: { Label("ファイルから選ぶ", systemImage: "folder") }
                    if let preview, let info {
                        HStack(alignment: .top, spacing: 14) {
                            Image(uiImage: preview).resizable().scaledToFit().frame(maxWidth: 260, maxHeight: 180)
                                .clipShape(RoundedRectangle(cornerRadius: 6))
                            Text("\(info.width) × \(info.height)\(fileName.isEmpty ? "" : "\n\(fileName)")").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                } header: { Text("① 写真") }

                Section {
                    Picker("素材", selection: $rights.own) {
                        Text("自分で撮影した素材").tag(true)
                        Text("利用の許諾を得た素材").tag(false)
                    }
                    .pickerStyle(.segmented)
                    Toggle("自分で撮影した、または利用が許諾されている素材です", isOn: $rights.confirmed)
                    TextField("作者（あなたの名前）", text: $rights.author)
                    TextField("利用の条件（例：自分で撮影、CC BY 4.0）", text: $rights.license)
                    TextField("出典のURL（あれば）", text: $rights.url).keyboardType(.URL).textInputAutocapitalization(.never)
                } header: { Text("② 権利") } footer: {
                    Text("景色のパックの来歴に記録します（作者か出典のURLのどちらかが要ります）。")
                }

                Section {
                    if let gps {
                        Toggle("撮った場所に置く（写真の位置情報）", isOn: $useGPS)
                        Text("撮影場所 \(placeText(gps))").font(.system(size: 12, design: .monospaced)).foregroundStyle(.secondary)
                    } else if data != nil {
                        Text("この写真には撮影場所の記録がありません。取り込んだあと、地球儀のカードの「場所を置く」で置けます。").font(.callout)
                    }
                } header: { Text("③ 地球儀の場所") } footer: {
                    Text("場所は約1 kmに丸めて、このiPadの中にだけ置きます。景色のパックや来歴には書きません。")
                }

                Section {
                    TextField("名前", text: $title)
                    VStack(alignment: .leading) {
                        Text(hfovText)
                        Slider(value: $hfov, in: 10...150, step: 1)
                        HStack {
                            Button("写真の記録どおり") { if let info { hfov = info.hfovDeg.rounded() } }
                            Button("窓に収める") { hfov = fittingHfov.rounded() }
                        }
                        .buttonStyle(.bordered)
                        .disabled(info == nil)
                    }
                } header: { Text("④ 見せ方") } footer: {
                    Text("遠くの景色として、窓の約1.5 km先に1枚の絵として置きます（奥行きは推定しません）。写真の位置情報やカメラの情報はパックに写しません。")
                }

                Section {
                    Button {
                        make()
                    } label: {
                        HStack {
                            Text("景色にする").fontWeight(.semibold)
                            if working { Spacer(); ProgressView() }
                        }
                    }
                    .disabled(data == nil || rights.problem != nil || working)
                    if let p = problem ?? (data == nil ? "写真を選んでください" : rights.problem) {
                        Text(p).font(.callout).foregroundStyle(problem == nil ? Color.secondary : Color.red)
                    }
                }
            }
            .navigationTitle("写真を景色にする")
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("やめる") { dismiss() }.disabled(working) } }
            .onChange(of: item) { _, picked in
                guard let picked else { return }
                Task {
                    if let d = try? await picked.loadTransferable(type: Data.self) { use(d, name: "") } else { problem = "写真を読めませんでした" }
                }
            }
            .onChange(of: rights.own) { _, own in
                if own && rights.license.isEmpty { rights.license = "自分で撮影" }
                if !own && rights.license == "自分で撮影" { rights.license = "" }
            }
            .fileImporter(isPresented: $filesShown, allowedContentTypes: [.image]) { result in
                guard case let .success(url) = result else { return }
                let scoped = url.startAccessingSecurityScopedResource()
                defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                if let d = try? Data(contentsOf: url) { use(d, name: url.lastPathComponent) } else { problem = "ファイルを読めませんでした" }
            }
            .interactiveDismissDisabled(working)
        }
    }

    private var hfovText: String {
        guard let info else { return "画角：\(Int(hfov))°" }
        if abs(hfov - info.hfovDeg) > 0.5 { return "画角：\(Int(hfov))°（変更）" }
        return info.hfovSource == "metadata" ? "画角：\(Int(hfov))°（写真の記録から）" : "画角：\(Int(hfov))°（記録がないので推定。広く写っていれば大きく）"
    }

    /// The field of view that shows the whole photo in the window from the usual distance (the photo then looks as
    /// large as the screen; with its own field of view it is as large as it was in front of the camera).
    private var fittingHfov: Double {
        guard let info else { return hfov }
        let s = model.geometry.surface(model.orientation), d = model.distanceCm / 100
        let aspect = Double(info.width) / Double(max(info.height, 1))
        let t = min(s.width / 2 / d, s.height / 2 / d * aspect)
        return min(max(2 * atan(t) * 180 / .pi, 10), 150)
    }

    private func use(_ d: Data, name: String) {
        do {
            let i = try photoInfo(d)
            data = d
            info = i
            gps = photoPlace(d)
            useGPS = gps != nil
            fileName = name
            hfov = i.hfovDeg.rounded()
            problem = nil
            if title.isEmpty { title = name.isEmpty ? WindowTexts.photoTitle(Date()) : (name as NSString).deletingPathExtension }
            preview = UIImage(data: d)?.preparingThumbnail(of: CGSize(width: 520, height: 520 * Double(i.height) / Double(max(i.width, 1))))
        } catch {
            problem = "\(error)"
        }
    }

    private func make() {
        guard let data, let info else { return }
        working = true
        problem = nil
        UserDefaults.standard.set(rights.author, forKey: "photo_author")
        var options = FlatPhotoOptions(title: title, fileName: fileName, rights: rights, hfovDeg: abs(hfov - info.hfovDeg.rounded()) < 0.5 ? nil : hfov)
        options.eyeDistanceM = model.distanceCm / 100
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                Result { try makeFlatPhotoPack(data, options: options, library: PackLibrary.documents) }
            }.value
            working = false
            switch result {
            case let .success(made):
                model.refreshLibrary()
                if let entry = model.entries.first(where: { $0.directory.resolvingSymlinksInPath().path == made.directory.resolvingSymlinksInPath().path }) {
                    if useGPS, let gps { model.setPlace(entry, ScenePlace(lat: gps.lat, lon: gps.lon, source: .exif)) }
                    // On the globe: the new scene chosen, turned to its place (or among the scenes without one).
                    model.globe.selected = entry.packId
                    if let p = model.place(of: entry) { model.globe.focus(p.latLon) }
                    if model.screen == .window { model.openWindow(entry) }
                }
                dismiss()
            case let .failure(error):
                problem = "\(error)"
            }
        }
    }
}
