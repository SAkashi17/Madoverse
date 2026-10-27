// Putting a scene on the globe by hand (the Mac's place picker in the library's panel): a small globe to turn until
// the cross is over the place, "ここにする" keeps it (to 0.01 degree, on this iPad only), "場所を消す" takes it away.
import MadoverseWindowKit
import SwiftUI

struct PlacePickerView: View {
    let model: AppModel
    let entry: LibraryEntry
    @Environment(\.dismiss) private var dismiss
    @State private var view = GlobeView(lat0: 35, lon0: 138)
    @State private var start: GlobeView?

    var body: some View {
        NavigationStack {
            VStack(spacing: 18) {
                Text(entry.title).font(.headline)
                GeometryReader { geo in
                    let r = min(geo.size.width, geo.size.height) / 2 - 8
                    let c = CGPoint(x: geo.size.width / 2, y: geo.size.height / 2)
                    Canvas { ctx, _ in
                        drawEarth(ctx, centre: c, radius: r, view: view)
                        // The cross: the place under it is the middle of the disc.
                        var cross = Path()
                        cross.move(to: CGPoint(x: c.x - 14, y: c.y)); cross.addLine(to: CGPoint(x: c.x + 14, y: c.y))
                        cross.move(to: CGPoint(x: c.x, y: c.y - 14)); cross.addLine(to: CGPoint(x: c.x, y: c.y + 14))
                        ctx.stroke(cross, with: .color(.white.opacity(0.9)), lineWidth: 2)
                        ctx.stroke(Path(ellipseIn: CGRect(x: c.x - 5, y: c.y - 5, width: 10, height: 10)), with: .color(GlobeColors.accent), lineWidth: 2)
                    }
                    .contentShape(Rectangle())
                    .gesture(
                        DragGesture(minimumDistance: 2)
                            .onChanged { v in
                                if start == nil { start = view }
                                // 2.5 times finer than the home's globe, nearly to the poles.
                                view = globeDrag(start!, dx: v.translation.width, dy: v.translation.height, radiusPoints: r * 2.5, latMin: -89, latMax: 89)
                            }
                            .onEnded { _ in start = nil }
                    )
                }
                .frame(width: 380, height: 380)
                .background(GlobeColors.sky, in: RoundedRectangle(cornerRadius: 20))
                Text("十字の下 · \(placeText(LatLon(lat: view.lat0, lon: view.lon0)))").font(.system(size: 13, design: .monospaced))
                Text("場所は約1 kmに丸めて、このiPadの中にだけ置きます。").font(.caption).foregroundStyle(.secondary)
                HStack(spacing: 14) {
                    if model.place(of: entry) != nil {
                        Button("場所を消す", role: .destructive) {
                            model.setPlace(entry, nil)
                            if model.globe.selected == entry.packId { model.globe.selected = entry.packId }
                            dismiss()
                        }
                    }
                    Button {
                        let p = ScenePlace(lat: view.lat0, lon: wrapLongitude(view.lon0), source: .manual)
                        model.setPlace(entry, p)
                        model.globe.selected = entry.packId
                        model.globe.focus(p.latLon)
                        dismiss()
                    } label: { Text("ここにする").fontWeight(.semibold).frame(minWidth: 120) }
                    .buttonStyle(.borderedProminent)
                }
            }
            .padding(24)
            .navigationTitle("地球儀に置く")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("やめる") { dismiss() } } }
        }
        .onAppear {
            if let p = model.place(of: entry) { view = GlobeView(lat0: p.lat, lon0: p.lon) }
        }
    }
}
