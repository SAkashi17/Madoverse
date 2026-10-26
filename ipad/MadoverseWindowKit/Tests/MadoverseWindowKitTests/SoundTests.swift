// The rain bed (SPEC 6.8, 12.8): its gain follows the gust and the rain, and its loop has no joint.
import Foundation
import XCTest
@testable import MadoverseWindowKit

final class SoundTests: XCTestCase {
    func testRainBedGain() throws {
        let sound = try parseSound(try fixture("sound.json"))
        let motion = try parseMotion(try fixture("motion.json"))
        let bed = try XCTUnwrap(sound.beds.first)
        XCTAssertEqual(bed.gainDb, -12)
        XCTAssertEqual(bed.windGainDb, 2)
        // At 100 s the gust is full (0.2 of 0.2: +2 dB) and the rain is 0.609 of 0.85 (20 log10 0.716).
        XCTAssertEqual(bedGainDb(bed, motion: motion, timeS: 100), -12 + 2 + 20 * log10(0.608814505 / 0.85), accuracy: 1e-6)
        XCTAssertLessThan(bedGainDb(bed, motion: motion, timeS: 100, rainScale: 0), -100)
        XCTAssertEqual(bedGainDb(bed, motion: nil, timeS: 100), -12)
    }

    func testSeamlessLoop() {
        let rate = 100
        let frames = 1000
        let samples = (0..<frames * 2).map { Float($0 / 2) }
        let loop = seamlessLoop(samples, channels: 2, rate: rate)
        XCTAssertEqual(loop.count, (frames - rate / 2) * 2)
        // At the head the tail's continuation dominates: frame 0 is the frame right after the loop's end.
        XCTAssertEqual(loop[0], Float(frames - rate / 2), accuracy: 1e-3)
        XCTAssertEqual(loop[(rate / 2) * 2], Float(rate / 2))  // past the crossfade: as recorded
    }
}
