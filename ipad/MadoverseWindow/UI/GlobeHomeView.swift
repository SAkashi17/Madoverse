// The home: travel by globe (the Mac's idea C, IdeaGlobe.dc.html, as the user asked for the iPad on 2026-10-27). The
// night, the stars, the earth with its land (Natural Earth 1:110m), a pin for each scene with a place; tap a pin (or
// its row) and the globe turns to it and its card comes up, "この窓をひらく" opens it. Scenes without a place sit
// below; the card can put them on the globe. Photos are added here, and the settings are here.
import MadoverseWindowKit
import SwiftUI
import UIKit

enum GlobeColors {
    static let sky = Color(red: 0x0B / 255, green: 0x0E / 255, blue: 0x24 / 255)
    static let disc = Color(red: 0x14 / 255, green: 0x1A / 255, blue: 0x52 / 255)
    static let land = Color(red: 0x46 / 255, green: 0x50 / 255, blue: 0xD0 / 255).opacity(0.62)
    static let line = Color(red: 0xC3 / 255, green: 0xC8 / 255, blue: 0xF0 / 255)
    static let accent = Color(red: 0x1F / 255, green: 0x2B / 255, blue: 0xE0 / 255)
    static let text = Color(red: 0xF2 / 255, green: 0xF2 / 255, blue: 0xF0 / 255)
    static let muted = Color(red: 0xB5 / 255, green: 0xB8 / 255, blue: 0xD0 / 255)
    static let lead = Color(red: 0xC9 / 255, green: 0xCC / 255, blue: 0xE0 / 255)
    static let paper = Color(red: 0xFA / 255, green: 0xFA / 255, blue: 0xF8 / 255)
    static let ink = Color(red: 0x14 / 255, green: 0x14 / 255, blue: 0x14 / 255)
    static let inkMuted = Color(red: 0x5E / 255, green: 0x5E / 255, blue: 0x5A / 255)
}

/// The land, read once from the app's bundle (third_party/natural-earth/ne_110m_land.json).
enum SharedLand {
    static let land: Land = {
        guard let url = Bundle.main.url(forResource: "ne_110m_land", withExtension: "json"), let data = try? Data(contentsOf: url),
              let land = try? parseLand(data) else { return Land() }
        return land
    }()
}

/// The earth on a disc of radius r around c (y up on the disc, down on the screen): the land, the graticule, the
/// equator and the design's shading.
func drawEarth(_ ctx: GraphicsContext, centre c: CGPoint, radius r: CGFloat, view: GlobeView) {
    func at(_ p: SIMD2<Double>) -> CGPoint { CGPoint(x: c.x + CGFloat(p.x) * r, y: c.y - CGFloat(p.y) * r) }
    let disc = Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r))
    var g = ctx
    g.clip(to: disc)
    g.fill(disc, with: .color(GlobeColors.disc))
    var land = Path()
    for ring in SharedLand.land.rings {
        let path = globeRing(ring, view)
        guard path.count >= 3 else { continue }
        land.move(to: at(path[0]))
        for p in path.dropFirst() { land.addLine(to: at(p)) }
        land.closeSubpath()
    }
    g.fill(land, with: .color(GlobeColors.land), style: FillStyle(eoFill: true))
    func stroke(_ runs: [DiscPath], _ colour: Color, _ width: CGFloat) {
        var p = Path()
        for run in runs where run.count >= 2 {
            p.move(to: at(run[0]))
            for q in run.dropFirst() { p.addLine(to: at(q)) }
        }
        g.stroke(p, with: .color(colour), lineWidth: width)
    }
    stroke(globeGraticule(view), GlobeColors.line.opacity(0.32), 1)
    stroke(globeEquator(view), GlobeColors.line.opacity(0.6), 1.2)
    // Dark to the lower right, a faint blue light to the upper left.
    let shadeCentre = CGPoint(x: c.x - r * 0.25, y: c.y - r * 0.2)
    g.fill(disc, with: .radialGradient(Gradient(stops: [.init(color: .black.opacity(0), location: 0.55), .init(color: .black.opacity(0.45), location: 1)]),
                                       center: shadeCentre, startRadius: 0, endRadius: r * 1.25))
    let lightCentre = CGPoint(x: c.x - r * 0.45, y: c.y - r * 0.45)
    g.fill(disc, with: .radialGradient(Gradient(colors: [Color(red: 0.47, green: 0.51, blue: 1).opacity(0.18), .clear]),
                                       center: lightCentre, startRadius: 0, endRadius: r * 0.8))
}

struct GlobeHomeView: View {
    @Bindable var model: WindowModel
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private var placed: [(entry: LibraryEntry, place: ScenePlace)] {
        model.entries.compactMap { e in model.place(of: e).map { (e, $0) } }
    }
    private var unplaced: [LibraryEntry] { model.entries.filter { model.place(of: $0) == nil } }
    private var selectedEntry: LibraryEntry? { model.entries.first { $0.packId == model.globe.selected } }

    var body: some View {
        GeometryReader { geo in
            let w = geo.size.width, h = geo.size.height
            let landscape = w >= h
            let usual = landscape ? min(h * 0.36, w * 0.27) : min(w * 0.40, h * 0.25)
            let radius = usual * CGFloat(model.globe.zoom)
            let centre = landscape ? CGPoint(x: w * 0.64, y: h * 0.5) : CGPoint(x: w * 0.5, y: h * 0.42)
            ZStack(alignment: .topLeading) {
                GlobeColors.sky.ignoresSafeArea()
                stars(size: geo.size)
                Circle().fill(GlobeColors.accent).opacity(0.45).frame(width: usual * 1.9, height: usual * 1.9).blur(radius: usual * 0.33)
                    .position(x: centre.x + radius * 0.1, y: centre.y - radius * 0.05)
                globe(centre: centre, radius: radius)
                VStack(alignment: .leading, spacing: 0) {
                    header(landscape: landscape, narrow: w < 500)
                    if model.entries.isEmpty && w < 500 {
                        Text(WindowTexts.noPacks).font(.system(size: 13)).foregroundStyle(GlobeColors.lead).padding(.top, 16)
                    }
                    if landscape {
                        placedList.frame(width: min(w * 0.36, 440)).frame(maxHeight: h * 0.3).padding(.top, 20).padding(.leading, -12)
                    }
                    Spacer(minLength: 12)
                    if !landscape { placedChips.padding(.bottom, 10) }
                    unplacedChips
                }
                .padding(.leading, w < 500 ? 20 : 40).padding(.trailing, w < 500 ? 20 : 0).padding(.top, w < 500 ? 56 : 36).padding(.bottom, 32)
                .frame(maxWidth: landscape ? w * 0.42 : w, maxHeight: .infinity, alignment: .topLeading)
                topRight.frame(maxWidth: .infinity, alignment: .topTrailing).padding(.trailing, w < 500 ? 16 : 32).padding(.top, w < 500 ? 12 : 32)
                if let e = selectedEntry {
                    SceneCard(model: model, entry: e, place: model.place(of: e))
                        .frame(width: min(320, w - 40))
                        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: landscape ? .bottomTrailing : .bottom)
                        .padding(landscape ? 32 : 20)
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                }
            }
        }
        .onAppear { model.globe.reduceMotion = reduceMotion }
        .onChange(of: reduceMotion) { _, v in model.globe.reduceMotion = v }
        .animation(.easeOut(duration: 0.25), value: model.globe.selected)
    }

    private func stars(size: CGSize) -> some View {
        Canvas { ctx, s in
            let t = model.globe.time
            for i in 0..<70 {
                let a = sin(Double(i) * 12.9898) * 43758.5453, b = sin(Double(i) * 78.233) * 12345.678
                let x = (a - a.rounded(.down)) * s.width, y = (b - b.rounded(.down)) * s.height
                let r = Double(1 + i % 3) / 2
                let o = reduceMotion ? 0.45 : 0.3 + 0.3 * sin(t * 1.5 + Double(i))
                ctx.fill(Path(ellipseIn: CGRect(x: x - r, y: y - r, width: 2 * r, height: 2 * r)), with: .color(.white.opacity(max(0.05, o))))
            }
        }
        .allowsHitTesting(false)
    }

    private func globe(centre: CGPoint, radius: CGFloat) -> some View {
        let view = model.globe.view
        let pins = placed
        return Canvas { ctx, _ in
            drawEarth(ctx, centre: centre, radius: radius, view: view)
            for (e, p) in pins {
                let d = globeProject(p.latLon, view)
                guard d.z > 0.02 else { continue }
                let pt = CGPoint(x: centre.x + CGFloat(d.x) * radius, y: centre.y - CGFloat(d.y) * radius)
                let chosen = e.packId == model.globe.selected
                let size: CGFloat = chosen ? 14 : 9, ring: CGFloat = chosen ? 6 : 3
                var g = ctx
                g.opacity = 0.4 + 0.6 * min(1, d.z)
                g.addFilter(.shadow(color: chosen ? GlobeColors.accent : .white.opacity(0.6), radius: 9))
                g.fill(Path(ellipseIn: CGRect(x: pt.x - size / 2 - ring, y: pt.y - size / 2 - ring, width: size + 2 * ring, height: size + 2 * ring)),
                       with: .color(.white.opacity(0.25)))
                var dot = ctx
                dot.opacity = g.opacity
                dot.fill(Path(ellipseIn: CGRect(x: pt.x - size / 2, y: pt.y - size / 2, width: size, height: size)), with: .color(chosen ? GlobeColors.accent : .white))
                if chosen {
                    let label = ctx.resolve(Text(e.title).font(.system(size: 12)).foregroundColor(GlobeColors.ink))
                    let s = label.measure(in: CGSize(width: 400, height: 40))
                    let box = CGRect(x: pt.x + 18, y: pt.y - s.height / 2 - 4, width: s.width + 20, height: s.height + 8)
                    ctx.fill(Path(roundedRect: box, cornerRadius: box.height / 2), with: .color(GlobeColors.paper.opacity(0.95)))
                    ctx.draw(label, at: CGPoint(x: box.minX + 10, y: pt.y), anchor: .leading)
                }
            }
        }
        .contentShape(Circle().path(in: CGRect(x: centre.x - radius, y: centre.y - radius, width: 2 * radius, height: 2 * radius)))
        .gesture(
            DragGesture(minimumDistance: 6)
                .onChanged { v in model.globe.drag(dx: v.translation.width, dy: v.translation.height, radius: radius) }
                .onEnded { v in model.globe.endDrag(velocity: v.velocity, radius: radius) }
        )
        .simultaneousGesture(
            MagnifyGesture()
                .onChanged { v in
                    model.globe.pinch(Double(v.magnification), startPoint: SIMD2(Double(v.startLocation.x - centre.x), Double(centre.y - v.startLocation.y)),
                                      usualRadius: Double(radius) / model.globe.zoom)
                }
                .onEnded { _ in model.globe.endPinch() }
        )
        .onTapGesture(coordinateSpace: .local) { loc in
            model.globe.hold()
            let x = Double((loc.x - centre.x) / radius), y = Double((centre.y - loc.y) / radius)
            let list = placed
            if let i = globeHit(list.map { $0.place.latLon }, model.globe.view, x: x, y: y, radius: Double(28 / radius)) {
                choose(list[i].entry)
            } else if x * x + y * y <= 1 {
                model.globe.selected = nil   // the ocean: let it spin again
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("地球儀。ドラッグで回す")
    }

    private func choose(_ e: LibraryEntry) {
        model.globe.selected = e.packId
        if let p = model.place(of: e) { model.globe.focus(p.latLon) }
    }

    private func header(landscape: Bool, narrow: Bool = false) -> some View {
        VStack(alignment: .leading, spacing: landscape ? 16 : 10) {
            Text("Madoverse").font(.system(size: narrow ? 20 : 26, weight: .heavy)).tracking(-1)
            VStack(alignment: .leading, spacing: landscape ? -10 : -6) {
                Text("Travel")
                Text("by globe.")
            }
            .font(.system(size: landscape ? 72 : narrow ? 38 : 52, weight: .heavy)).tracking(narrow ? -1.5 : -3)
            .padding(.top, landscape ? 26 : 8)
            Text("取り込んだ風景を、撮った場所に置く。地球儀を回して、ひらきたい窓を選ぶ。")
                .font(.system(size: 15)).foregroundStyle(GlobeColors.lead).lineSpacing(6).frame(maxWidth: 420, alignment: .leading)
        }
        .foregroundStyle(GlobeColors.text)
        .allowsHitTesting(false)
        .accessibilityElement(children: .combine)
    }

    private var placedList: some View {
        ScrollView {
            VStack(spacing: 2) {
                ForEach(placed, id: \.entry.id) { item in
                    let chosen = item.entry.packId == model.globe.selected
                    Button { choose(item.entry) } label: {
                        HStack(spacing: 14) {
                            Circle().fill(chosen ? GlobeColors.accent : .white.opacity(0.4)).frame(width: 8, height: 8)
                            Text(item.entry.title).font(.system(size: 14)).lineLimit(1)
                            Spacer()
                            Text(placeText(item.place.latLon)).font(.system(size: 11, design: .monospaced)).foregroundStyle(GlobeColors.muted)
                        }
                        .padding(.horizontal, 12).frame(minHeight: 44)
                        .background(chosen ? Color.white.opacity(0.1) : .clear, in: RoundedRectangle(cornerRadius: 10))
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .foregroundStyle(GlobeColors.text)
                }
            }
            .padding(12)
        }
        .scrollIndicators(.hidden)
    }

    private var placedChips: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                ForEach(placed, id: \.entry.id) { item in chip(item.entry, dot: true) }
            }
        }
    }

    private var unplacedChips: some View {
        VStack(alignment: .leading, spacing: 10) {
            if !unplaced.isEmpty {
                Text("場所のない風景").font(.system(size: 11, design: .monospaced)).foregroundStyle(GlobeColors.muted)
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) { ForEach(unplaced) { chip($0, dot: false) } }
                }
            }
        }
    }

    private func chip(_ e: LibraryEntry, dot: Bool) -> some View {
        let chosen = e.packId == model.globe.selected
        return Button { if dot { choose(e) } else { model.globe.selected = e.packId } } label: {
            HStack(spacing: 6) {
                if dot { Circle().fill(chosen ? GlobeColors.accent : .white.opacity(0.4)).frame(width: 6, height: 6) }
                Text(e.title).font(.system(size: 12)).lineLimit(1)
            }
            .padding(.horizontal, 12).frame(height: 30)
            .overlay(Capsule().stroke(chosen ? GlobeColors.accent : .white.opacity(0.2), lineWidth: 1))
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .foregroundStyle(GlobeColors.text)
    }

    @Environment(\.horizontalSizeClass) private var widthClass

    /// The buttons' words on an iPad, only their pictures on a narrow iPhone.
    @ViewBuilder private func label(_ title: String, _ image: String) -> some View {
        if widthClass == .compact { Image(systemName: image).accessibilityLabel(title) } else { Label(title, systemImage: image) }
    }

    private var topRight: some View {
        VStack(alignment: .trailing, spacing: 14) {
            HStack(spacing: 10) {
                Button { model.openEye() } label: { label("立体視の目", "camera.viewfinder") }
                Button { model.photoImportShown = true } label: { label("写真を追加", "photo.badge.plus") }
                Button { model.settingsShown = true } label: { label("設定", "gearshape") }
            }
            .buttonStyle(.bordered).tint(.white).font(.system(size: 14))
            if widthClass != .compact {
                Text("ドラッグで回す · 2本指で拡大 · 点を押すとその場所へ").font(.system(size: 11, design: .monospaced)).foregroundStyle(GlobeColors.muted)
            }
            if model.entries.isEmpty && widthClass != .compact {
                Text(WindowTexts.noPacks).font(.system(size: 13)).foregroundStyle(GlobeColors.lead).frame(maxWidth: 360, alignment: .trailing)
                    .multilineTextAlignment(.trailing)
            }
        }
    }
}

/// The chosen scene: its picture, its title, its place and where the place came from, "この窓をひらく".
struct SceneCard: View {
    let model: WindowModel
    let entry: LibraryEntry
    let place: ScenePlace?
    @State private var picture: CGImage?

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            ZStack {
                LinearGradient(colors: [Color(red: 0.93, green: 0.94, blue: 0.96), Color(red: 0.42, green: 0.45, blue: 0.85)], startPoint: .top, endPoint: .bottom)
                if let picture { Image(decorative: picture, scale: 1).resizable().scaledToFill() }
            }
            .frame(height: 150).clipShape(RoundedRectangle(cornerRadius: 10))
            VStack(alignment: .leading, spacing: 4) {
                Text(entry.title).font(.system(size: 20, weight: .bold)).lineLimit(2)
                Text(placeLine).font(.system(size: 11, design: .monospaced)).foregroundStyle(GlobeColors.inkMuted)
                if let p = entry.problem { Text("iPadではまだ表示できません（\(p)）").font(.system(size: 11)).foregroundStyle(.orange) }
            }
            Button { model.openWindow(entry) } label: {
                Text("この窓をひらく").font(.system(size: 14, weight: .medium)).frame(maxWidth: .infinity).frame(height: 44)
                    .background(GlobeColors.ink, in: Capsule()).foregroundStyle(GlobeColors.paper)
            }
            .buttonStyle(.plain)
            .disabled(entry.problem != nil)
            HStack {
                Button(place == nil ? "場所を置く" : "場所を変える") { model.placing = entry }
                Spacer()
                if !entry.bundled {
                    Button(role: .destructive) { model.deleting = entry } label: { Label("削除", systemImage: "trash") }
                }
            }
            .font(.system(size: 13))
            .tint(GlobeColors.accent)
        }
        .padding(14)
        .background(GlobeColors.paper.opacity(0.97), in: RoundedRectangle(cornerRadius: 20))
        .shadow(color: .black.opacity(0.35), radius: 40, y: 30)
        .foregroundStyle(GlobeColors.ink)
        .task(id: entry.id) { picture = await model.thumbnail(entry) }
    }

    private var placeLine: String {
        guard let p = place else { return "場所なし · 地球儀に置けます" }
        let source: String
        switch p.source {
        case .exif: source = "写真の位置情報から"
        case .manual: source = "手で指定"
        case .authored: source = "作った風景の既定"
        }
        return "\(placeText(p.latLon)) · 場所は\(source)"
    }
}
