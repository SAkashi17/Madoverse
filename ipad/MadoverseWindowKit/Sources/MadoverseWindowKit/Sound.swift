// Ambient sound (SPEC 6.8, 12.8; src/madoverse/sound.cpp) for the iPad: the beds of sound.json, each a recording
// looped with its last half second mixed (equal power) into its head, at its gain plus the wind's gust and, for a
// rain sound in rain_link, the rain's strength. Point sources and cues are read and listed as not played yet.
import Foundation

public struct SoundBed: Sendable, Equatable {
    public var id: String
    public var assetId: String
    public var gainDb = 0.0
    public var windGainDb = 0.0
    public var enabled = true
}

public struct SoundSpec: Sendable {
    public var beds: [SoundBed] = []
    public var notPlayed: [String] = []
}

public func parseSound(_ data: Data) throws -> SoundSpec {
    guard let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { throw PackError("sound.json がJSONのオブジェクトではありません") }
    guard (root["schema_version"] as? NSNumber)?.intValue == 1 else { throw PackError("sound.json: schema_version が1ではありません") }
    var s = SoundSpec()
    for (i, item) in ((root["beds"] as? [Any]) ?? []).enumerated() {
        guard let b = item as? [String: Any], let id = b["id"] as? String, let asset = b["asset_id"] as? String else {
            throw PackError("sound.json: beds[\(i)] に id と asset_id がありません")
        }
        var bed = SoundBed(id: id, assetId: asset)
        if let g = b["gain_db"] as? NSNumber {
            guard (-60...6).contains(g.doubleValue) else { throw PackError("sound.json: beds[\(i)].gain_db が -60〜6 ではありません") }
            bed.gainDb = g.doubleValue
        }
        if let g = b["wind_gain_db"] as? NSNumber {
            guard (0...12).contains(g.doubleValue) else { throw PackError("sound.json: beds[\(i)].wind_gain_db が 0〜12 ではありません") }
            bed.windGainDb = g.doubleValue
        }
        if let e = b["enabled"] as? Bool { bed.enabled = e }
        s.beds.append(bed)
    }
    for key in ["point_sources", "cues"] {
        for item in (root[key] as? [Any]) ?? [] {
            if let o = item as? [String: Any], let id = o["id"] as? String { s.notPlayed.append(id) }
        }
    }
    return s
}

public func dbToGain(_ db: Double) -> Double { pow(10, db / 20) }

/// A bed's gain at a time (dB): its own, the gust's share and the rain's (20 log10 of the share, silent with no rain).
public func bedGainDb(_ bed: SoundBed, motion: MotionSpec?, timeS: Double, rainScale: Double = 1) -> Double {
    var db = bed.gainDb
    if let m = motion {
        if m.wind.gustStrength > 0 { db += bed.windGainDb * windGust(m.wind, timeS) / m.wind.gustStrength }
        let share = rainLinkScale(m, bed.id, timeS, rainScale)
        db += share <= 1e-6 ? -120 : 20 * log10(max(0.05, share))
    }
    return db
}

/// The bed's loop: the recording's frames minus the crossfade, whose head has the tail mixed in (equal power), so it
/// repeats without a joint. Interleaved samples, `channels` per frame; the crossfade is min(rate / 2, frames / 4).
public func seamlessLoop(_ samples: [Float], channels: Int, rate: Int) -> [Float] {
    let n = samples.count / channels
    let fade = min(rate / 2, n / 4)
    let loop = n - fade
    guard fade > 0, loop > 0 else { return samples }
    var out = Array(samples[0..<(loop * channels)])
    for x in 0..<fade {
        let a = Double(x) / Double(fade) * Double.pi / 2
        let head = Float(sin(a)), tail = Float(cos(a))
        for c in 0..<channels {
            out[x * channels + c] = samples[x * channels + c] * head + samples[(loop + x) * channels + c] * tail
        }
    }
    return out
}
