// Haptics and the soft hint sound (SPEC 6.10: near a figure the phone's sound rises; clearing it gives a chime and
// a vibration). The sound uses the ambient category, so the silent switch mutes it and other audio keeps playing.
import AVFoundation
import UIKit

@MainActor
final class Feedback {
    private let notification = UINotificationFeedbackGenerator()
    private let light = UIImpactFeedbackGenerator(style: .light)
    private let rigid = UIImpactFeedbackGenerator(style: .rigid)
    private let tone = Tone()
    private var hintTimer: Timer?
    private var hintStrength = 0.0

    func tap() { light.impactOccurred() }
    func success() { notification.notificationOccurred(.success) }
    func warning() { notification.notificationOccurred(.warning) }
    func holdStep() { rigid.impactOccurred(intensity: 0.6) }
    /// The figure forms in the sight: a shot now would hit it.
    func ready() { light.impactOccurred(intensity: 0.8) }

    /// The light arrow leaves: a firm tap and a short rising sweep.
    func shoot() {
        rigid.impactOccurred(intensity: 1.0)
        tone.sweep(from: 420, to: 1500, seconds: 0.16, volume: 0.22)
    }

    /// The arrow hit nothing (its clear, on a hit, comes with `cleared`).
    func miss() { light.impactOccurred(intensity: 0.4) }

    func cleared() {
        notification.notificationOccurred(.success)
        tone.chime()
    }

    /// A short ping that rises by up to an octave and repeats faster as the hint grows; silent at 0.
    func hint(_ strength: Double) {
        hintStrength = strength
        if strength <= 0.01 {
            stopHint()
            return
        }
        guard hintTimer == nil else { return }
        scheduleNextPing(after: 0.05)
    }

    func stopHint() {
        hintTimer?.invalidate()
        hintTimer = nil
        hintStrength = 0
    }

    private func scheduleNextPing(after delay: Double) {
        hintTimer = Timer.scheduledTimer(withTimeInterval: delay, repeats: false) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.hintStrength > 0.01 else {
                    self?.hintTimer = nil
                    return
                }
                self.tone.ping(frequency: 523.25 * pow(2, self.hintStrength), volume: 0.12 + 0.18 * self.hintStrength)
                self.scheduleNextPing(after: 1.0 - 0.6 * self.hintStrength)
            }
        }
    }
}

/// Synthesised tones (no sound files).
@MainActor
private final class Tone {
    private let engine = AVAudioEngine()
    private let player = AVAudioPlayerNode()
    private let format = AVAudioFormat(standardFormatWithSampleRate: 44_100, channels: 1)!
    private var started = false

    private func ensureStarted() -> Bool {
        if started { return true }
        do {
            try AVAudioSession.sharedInstance().setCategory(.ambient, mode: .default, options: [.mixWithOthers])
            try AVAudioSession.sharedInstance().setActive(true)
            engine.attach(player)
            engine.connect(player, to: engine.mainMixerNode, format: format)
            try engine.start()
            player.play()
            started = true
        } catch {
            started = false
        }
        return started
    }

    func ping(frequency: Double, volume: Double) {
        guard ensureStarted(), let buffer = makeBuffer(notes: [(frequency, 0.14)], volume: volume) else { return }
        player.scheduleBuffer(buffer)
    }

    func chime() {
        guard ensureStarted(), let buffer = makeBuffer(notes: [(783.99, 0.16), (1046.5, 0.16), (1567.98, 0.5)], volume: 0.35) else { return }
        player.scheduleBuffer(buffer)
    }

    func sweep(from start: Double, to end: Double, seconds: Double, volume: Double) {
        let rate = format.sampleRate
        let n = Int(seconds * rate)
        guard ensureStarted(), let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(n)),
              let samples = buffer.floatChannelData?[0] else { return }
        var phase = 0.0
        for j in 0..<n {
            let t = Double(j) / rate, u = t / seconds
            phase += 2 * .pi * (start + (end - start) * u * u) / rate
            samples[j] = Float(volume * min(1, t / 0.004) * (1 - u) * sin(phase))
        }
        buffer.frameLength = AVAudioFrameCount(n)
        player.scheduleBuffer(buffer)
    }

    private func makeBuffer(notes: [(Double, Double)], volume: Double) -> AVAudioPCMBuffer? {
        let rate = format.sampleRate
        let total = notes.reduce(0) { $0 + Int($1.1 * rate) }
        guard let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(total)),
              let samples = buffer.floatChannelData?[0] else { return nil }
        var i = 0
        for (frequency, seconds) in notes {
            let n = Int(seconds * rate)
            for j in 0..<n {
                let t = Double(j) / rate
                let envelope = min(1, t / 0.005) * exp(-t * 9 / max(seconds, 0.1))
                samples[i] = Float(volume * envelope * sin(2 * .pi * frequency * t))
                i += 1
            }
        }
        buffer.frameLength = AVAudioFrameCount(total)
        return buffer
    }
}
