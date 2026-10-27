// Where each scene sits on the globe (the user's decisions of 2026-10-27): a photo where it was taken when it records
// the place (its GPS, unless the user turns that off when adding it), else wherever the user puts it on the globe; the
// Mac's landscapes where their provenance says (`place`, source authored), or, for packs made before that, the Mac's
// own defaults for them. The places are personal: they are kept only on this iPad, in the app's private Application
// Support (not the shared Documents), rounded to 0.01 degree (about 1 km), never written into a pack or a log.
import Foundation
import ImageIO

public enum PlaceSource: String, Codable, Sendable {
    case exif       // the photo's own GPS
    case manual     // put on the globe by the user
    case authored   // the pack's provenance (a made landscape)
}

public struct ScenePlace: Codable, Sendable, Equatable {
    public var lat: Double
    public var lon: Double
    public var source: PlaceSource
    public init(lat: Double, lon: Double, source: PlaceSource) {
        let r = roundPlace(LatLon(lat: lat, lon: lon))
        self.lat = r.lat
        self.lon = r.lon
        self.source = source
    }
    public var latLon: LatLon { LatLon(lat: lat, lon: lon) }
}

/// The Mac's defaults for its three window-mode landscapes (madoverse-make-miniature, 2026-10-26), for packs made
/// before the provenance carried them: by Lake Kawaguchi, a white cliff town on Santorini, the terraced fields of Asuka.
public let authoredPlaceDefaults: [String: LatLon] = [
    "door_fuji": LatLon(lat: 35.51, lon: 138.76),
    "door_sea": LatLon(lat: 36.46, lon: 25.38),
    "door_rain": LatLon(lat: 34.47, lon: 135.82),
]

/// The place a pack's provenance.json gives (`place`), if any and valid.
public func provenancePlace(_ pack: WindowPack) -> LatLon? {
    guard let data = try? Data(contentsOf: pack.file("provenance.json")), data.count < 1 << 20,
          let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
          let place = root["place"] as? [String: Any],
          let lat = (place["lat"] as? NSNumber)?.doubleValue, let lon = (place["lon"] as? NSNumber)?.doubleValue,
          placeProblem(lat: lat, lon: lon) == nil else { return nil }
    return roundPlace(LatLon(lat: lat, lon: lon))
}

/// The places the user set, by pack id. A pack id mapped to nil had its place taken away (it stays off the globe even
/// when its provenance has one).
public struct PlaceBook: Sendable, Equatable {
    public var places: [String: ScenePlace?] = [:]
    public init() {}

    public static func load(_ url: URL) -> PlaceBook {
        var book = PlaceBook()
        guard let data = try? Data(contentsOf: url), data.count < 4 << 20,
              let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              (root["schema_version"] as? NSNumber)?.intValue == 1,
              let places = root["places"] as? [String: Any] else { return book }
        for (id, value) in places {
            if value is NSNull { book.places[id] = .some(nil); continue }
            guard let o = value as? [String: Any], let lat = (o["lat"] as? NSNumber)?.doubleValue, let lon = (o["lon"] as? NSNumber)?.doubleValue,
                  placeProblem(lat: lat, lon: lon) == nil, let s = o["source"] as? String, let source = PlaceSource(rawValue: s), source != .authored
            else { continue }   // a bad entry is as if there were none
            book.places[id] = ScenePlace(lat: lat, lon: lon, source: source)
        }
        return book
    }

    public func save(_ url: URL) throws {
        var places: [String: Any] = [:]
        for (id, value) in self.places {
            if let p = value { places[id] = ["lat": p.lat, "lon": p.lon, "source": p.source.rawValue] } else { places[id] = NSNull() }
        }
        let data = try JSONSerialization.data(withJSONObject: ["schema_version": 1, "places": places], options: [.sortedKeys])
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url, options: [.atomic, .completeFileProtection])
    }

    public mutating func set(_ id: String, _ place: ScenePlace?) { places[id] = .some(place) }
    public mutating func forget(_ id: String) { places.removeValue(forKey: id) }

    /// The place to show: the user's (or none if they took it away), else the provenance's, else the Mac's default.
    public func place(of pack: WindowPack) -> ScenePlace? {
        if let entry = places[pack.id] { return entry }
        if let p = provenancePlace(pack) { return ScenePlace(lat: p.lat, lon: p.lon, source: .authored) }
        if let p = authoredPlaceDefaults[pack.id] { return ScenePlace(lat: p.lat, lon: p.lon, source: .authored) }
        return nil
    }
}

/// Where a photo was taken, from its GPS (latitude and longitude with their N/S and E/W), rounded to 0.01 degree; nil
/// when it records none.
public func photoPlace(_ data: Data) -> LatLon? {
    guard let source = CGImageSourceCreateWithData(data as CFData, nil), CGImageSourceGetCount(source) > 0,
          let props = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
          let gps = props[kCGImagePropertyGPSDictionary] as? [CFString: Any],
          let lat = (gps[kCGImagePropertyGPSLatitude] as? NSNumber)?.doubleValue,
          let lon = (gps[kCGImagePropertyGPSLongitude] as? NSNumber)?.doubleValue else { return nil }
    let south = (gps[kCGImagePropertyGPSLatitudeRef] as? String)?.uppercased() == "S"
    let west = (gps[kCGImagePropertyGPSLongitudeRef] as? String)?.uppercased() == "W"
    let p = LatLon(lat: south ? -abs(lat) : lat, lon: west ? -abs(lon) : lon)
    guard placeProblem(lat: p.lat, lon: p.lon) == nil, !(p.lat == 0 && p.lon == 0) else { return nil }
    return roundPlace(p)
}
