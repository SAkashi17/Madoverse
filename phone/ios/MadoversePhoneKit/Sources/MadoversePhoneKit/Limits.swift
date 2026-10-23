// Send and receive limits, reconnection back-off and the phone's clock.
import Darwin

/// At most `limit` events in any `window` seconds.
public struct SlidingWindowLimiter: Sendable {
    public let limit: Int
    public let window: Double
    private var stamps: [Double] = []
    private var head = 0

    public init(limit: Int, window: Double = 1.0) {
        self.limit = limit
        self.window = window
    }

    private mutating func expire(now: Double) {
        while head < stamps.count, now - stamps[head] >= window { head += 1 }
        if head > 256 {
            stamps.removeFirst(head)
            head = 0
        }
    }

    public mutating func wouldAllow(now: Double) -> Bool {
        expire(now: now)
        return stamps.count - head < limit
    }

    public mutating func record(now: Double) {
        stamps.append(now)
    }

    /// Records the event if it fits.
    public mutating func allow(now: Double) -> Bool {
        guard wouldAllow(now: now) else { return false }
        record(now: now)
        return true
    }

    public mutating func reset() {
        stamps.removeAll()
        head = 0
    }
}

/// 0.5 s, doubling up to 5 s, with ±20 % jitter so a restarted Window is not hit by every retry at once.
public struct Backoff: Sendable {
    public var initial: Double
    public var maximum: Double
    public var jitter: Double
    private(set) var attempt = 0

    public init(initial: Double = 0.5, maximum: Double = 5.0, jitter: Double = 0.2) {
        self.initial = initial
        self.maximum = maximum
        self.jitter = jitter
    }

    public mutating func next(random: Double = Double.random(in: 0...1)) -> Double {
        let base = min(maximum, initial * Double(1 << min(attempt, 16)))
        attempt += 1
        return max(0.05, base * (1 + jitter * (2 * random - 1)))
    }

    public mutating func reset() { attempt = 0 }
}

/// The host clock that AVFoundation's sample buffers are stamped with (mach_absolute_time), in nanoseconds.
/// `t_capture_ns` and `t_phone_ns` both use it, so the Window's clock offset applies to both.
public enum HostClock {
    private static let timebase: mach_timebase_info_data_t = {
        var info = mach_timebase_info_data_t()
        mach_timebase_info(&info)
        return info
    }()

    public static func nowNs() -> Int64 {
        let ticks = mach_absolute_time()
        return Int64(ticks.multipliedReportingOverflow(by: UInt64(timebase.numer)).partialValue / UInt64(timebase.denom))
    }

    public static func seconds() -> Double { Double(nowNs()) / 1e9 }
}
