// The scene's beds (SPEC 6.8, 12.8): each recording looped without a joint (seamlessLoop), its gain following the
// gust and the rain (bedGainDb), updated a few times a second. Through the system's ambient category, so other
// sounds are not stopped.
import AVFoundation
import MadoverseWindowKit

final class BedPlayer {
    private let engine = AVAudioEngine()
    private var players: [(SoundBed, AVAudioPlayerNode)] = []
    private var motion: MotionSpec?
    private(set) var failure: String?
    var volume: Float = 1

    func load(_ scene: BuiltScene) {
        stop()
        failure = nil
        guard let sound = scene.sound else { return }
        motion = scene.motion
        do {
            try AVAudioSession.sharedInstance().setCategory(.ambient, mode: .default)
            try AVAudioSession.sharedInstance().setActive(true)
            for bed in sound.beds where bed.enabled {
                guard let asset = scene.pack.asset(bed.assetId) else { continue }
                let file = try AVAudioFile(forReading: scene.pack.file(asset.path))
                let format = file.processingFormat   // deinterleaved float
                let frames = AVAudioFrameCount(file.length)
                guard let raw = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: frames) else { continue }
                try file.read(into: raw)
                let channels = Int(format.channelCount), n = Int(raw.frameLength)
                var interleaved = [Float](repeating: 0, count: n * channels)
                for c in 0..<channels {
                    let p = raw.floatChannelData![c]
                    for i in 0..<n { interleaved[i * channels + c] = p[i] }
                }
                let looped = seamlessLoop(interleaved, channels: channels, rate: Int(format.sampleRate))
                let m = looped.count / channels
                guard let loop = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(m)) else { continue }
                loop.frameLength = AVAudioFrameCount(m)
                for c in 0..<channels {
                    let p = loop.floatChannelData![c]
                    for i in 0..<m { p[i] = looped[i * channels + c] }
                }
                let player = AVAudioPlayerNode()
                engine.attach(player)
                engine.connect(player, to: engine.mainMixerNode, format: format)
                player.scheduleBuffer(loop, at: nil, options: .loops)
                player.volume = 0
                players.append((bed, player))
            }
            if !players.isEmpty {
                try engine.start()
                for (_, p) in players { p.play() }
            }
        } catch {
            failure = "音を鳴らせません：\(error.localizedDescription)"
            stop()
        }
    }

    /// The beds' gains at a motion time.
    func update(timeS: Double, rainScale: Double, on: Bool) {
        for (bed, player) in players {
            let gain = on ? Float(dbToGain(bedGainDb(bed, motion: motion, timeS: timeS, rainScale: rainScale))) * volume : 0
            player.volume = gain
        }
    }

    func stop() {
        for (_, p) in players {
            p.stop()
            engine.detach(p)
        }
        players.removeAll()
        engine.stop()
    }

    var playing: Bool { !players.isEmpty }
}
