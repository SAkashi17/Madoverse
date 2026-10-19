// FrameSetPublisher tests (SPEC 13.1, 18.1): T22 atomic publication, T23 retention and lookup,
// T26 bounded building/retained sets and bytes, generation checks (T08 publication part).
// A fake encoder writes "set:<n>:<surface>" so every image can be traced to its set.
#include "madoverse/frameset.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>

using namespace madoverse;

namespace {

int checks = 0;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct FakeEncoder {
    std::mutex mutex;
    std::map<std::string, int> delayMs;        // per surface
    std::set<std::pair<uint64_t, std::string>> fail;
    std::atomic<int> calls{0};
    FrameSetPublisher::Encoder function() {
        return [this](const RenderedSurface& s, int, std::vector<uint8_t>& jpeg) {
            ++calls;
            uint64_t number = 0;
            std::memcpy(&number, s.rgba.data(), sizeof(number));
            int delay = 0;
            bool failing = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (delayMs.count(s.id)) delay = delayMs[s.id];
                failing = fail.count({number, s.id}) > 0;
            }
            if (delay) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
            if (failing) return false;
            const std::string text = "set:" + std::to_string(number) + ":" + s.id;
            jpeg.assign(text.begin(), text.end());
            jpeg.resize(std::max<size_t>(jpeg.size(), s.rgba.size() / 4), ' '); // size scales with the image
            return true;
        };
    }
};

RenderedSurface surface(const std::string& id, uint64_t number, int width = 32, int height = 16) {
    RenderedSurface s;
    s.id = id;
    s.width = width;
    s.height = height;
    s.rgba.assign(size_t(width) * height * 4, 0);
    std::memcpy(s.rgba.data(), &number, sizeof(number));
    return s;
}

FrameSetHeader header(uint64_t number, std::vector<std::string> targets, uint64_t generation = 1) {
    FrameSetHeader h;
    h.number = number;
    h.targets = std::move(targets);
    h.surfaceSetGeneration = generation;
    h.packId = "foundation_lab";
    return h;
}

std::string text(const PublishedImage& image) {
    std::string s(image.jpeg.begin(), image.jpeg.end());
    return s.substr(0, s.find(' '));
}

bool waitFor(const std::function<bool()>& condition, int ms = 2000) {
    const int64_t end = nowNs() + int64_t(ms) * 1'000'000;
    while (nowNs() < end) {
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return condition();
}

void publishAll(FrameSetPublisher& p, uint64_t number, const std::vector<std::string>& ids, uint64_t generation = 1) {
    expect(p.begin(header(number, ids, generation)), "begin set " + std::to_string(number));
    for (const auto& id : ids) p.submit(number, surface(id, number));
}

// ---------------------------------------------------------------------------------------------
void t22Atomicity() {
    FakeEncoder fake;
    PublisherLimits limits;
    limits.deadlineNs = 200'000'000;
    FrameSetPublisher p(limits, fake.function());
    p.setCurrentGeneration(1);
    publishAll(p, 1, {"A", "B", "C", "D"});
    expect(waitFor([&] { return p.latest() && p.latest()->header.number == 1; }), "T22 complete set published");
    const auto first = p.latest();
    expect(first->images.size() == 4, "T22 all four images present");
    for (const auto& [id, image] : first->images) expect(text(*image) == "set:1:" + id, "T22 each image belongs to its own set and surface");

    // One surface fails to encode: the whole set is discarded, the previous set stays latest.
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.fail.insert({2, "C"});
    }
    publishAll(p, 2, {"A", "B", "C", "D"});
    expect(waitFor([&] { return p.stats().encodeFailures == 1; }), "T22 encode failure observed");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    expect(p.latest()->header.number == 1 && p.stats().building == 0, "T22 failed set never published, nothing partial left");

    // A slow surface beyond the deadline: the set expires as a whole.
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.delayMs["B"] = 300;
    }
    publishAll(p, 3, {"A", "B"});
    std::this_thread::sleep_for(std::chrono::milliseconds(220));
    p.expire(nowNs());
    expect(p.stats().expired == 1 && p.latest()->header.number == 1, "T22 deadline discards the incomplete set");
    expect(waitFor([&] { return p.stats().discardedLate >= 1; }), "T22 the late image is discarded, not published");
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.delayMs.clear();
    }

    // Completion order: set 5 completes before set 4; set 4 must not replace 5 afterwards.
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.delayMs["slow"] = 80;
    }
    expect(p.begin(header(4, {"slow"})), "T22 begin 4");
    p.submit(4, surface("slow", 4));
    publishAll(p, 5, {"A"});
    expect(waitFor([&] { return p.latest()->header.number == 5; }), "T22 newer set 5 published first");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    expect(p.latest()->header.number == 5, "T22 older set 4 finishing late does not move latest backwards");
    expect(p.stats().rejectedOrder >= 1, "T22 late older set counted as rejected");
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.delayMs.clear();
    }

    // Empty target list: no empty set is published, the last set stays.
    expect(!p.begin(header(6, {})), "T22 empty target list is not begun");
    expect(p.latest()->header.number == 5 && p.stats().emptySkipped == 1, "T22 last valid set kept for empty targets");
    // Numbers must advance.
    expect(!p.begin(header(5, {"A"})), "T22 a number that does not advance is rejected");
    // A surface that is not a target of the set is ignored.
    expect(p.begin(header(7, {"A"})), "T22 begin 7");
    p.submit(7, surface("Z", 7));
    p.submit(7, surface("A", 7));
    expect(waitFor([&] { return p.latest()->header.number == 7; }) && p.latest()->images.size() == 1, "T22 foreign surface ignored");
}

// ---------------------------------------------------------------------------------------------
void t23Retention() {
    FakeEncoder fake;
    FrameSetPublisher p(PublisherLimits{}, fake.function());
    p.setCurrentGeneration(1);
    for (uint64_t n = 1; n <= 6; ++n) {
        publishAll(p, n, {"A", "B"});
        expect(waitFor([&] { return p.latest() && p.latest()->header.number == n; }), "T23 publish " + std::to_string(n));
    }
    expect(p.stats().retained == 4, "T23 four complete sets retained");
    for (uint64_t n = 1; n <= 2; ++n) expect(p.image(p.epoch(), n, "A").status == 410, "T23 expired set answers 410");
    for (uint64_t n = 3; n <= 6; ++n)
        for (const char* id : {"A", "B"}) {
            const auto found = p.image(p.epoch(), n, id);
            expect(found.status == 200 && text(*found.image) == "set:" + std::to_string(n) + ":" + id,
                   "T23 the requested set and surface, never another");
        }
    expect(p.image(p.epoch(), 6, "C").status == 404, "T23 surface not in the set answers 404");
    expect(p.image(p.epoch(), 99, "A").status == 404, "T23 future set answers 404");
    expect(p.image("old-epoch", 6, "A").status == 410, "T23 another server epoch answers 410");
    // Waiting for a newer set: an epoch mismatch returns the current set at once.
    expect(p.waitNewer(0, "other", 0)->header.number == 6, "T23 epoch mismatch returns the current manifest");
    expect(p.waitNewer(6, p.epoch(), 20) == nullptr, "T23 nothing newer within the wait returns none");
    const std::string manifest = p.manifestJson(*p.latest());
    expect(manifest.find("\"frame_set_id\":\"6\"") != std::string::npos &&
               manifest.find("/api/v1/frame-sets/" + p.epoch() + "/6/A.jpg") != std::string::npos,
           "T23 manifest carries the set id as a string and per-surface URLs");
}

// ---------------------------------------------------------------------------------------------
void t26Bounds() {
    FakeEncoder fake;
    PublisherLimits limits;
    limits.maxRetainedBytes = 3 * 32 * 16; // about one and a half sets of two 32x16 images
    limits.deadlineNs = 1'000'000'000;
    FrameSetPublisher p(limits, fake.function());
    p.setCurrentGeneration(1);
    // Begin many sets without submitting: at most two are building; older ones give way.
    for (uint64_t n = 1; n <= 10; ++n) expect(p.begin(header(n, {"A", "B"})), "T26 begin");
    expect(p.stats().building == 2 && p.stats().droppedBuilding == 8 && p.stats().maxBuildingSeen == 2, "T26 at most two building sets");
    p.submit(1, surface("A", 1));
    expect(p.stats().discardedLate == 1, "T26 images for a dropped set are discarded");
    for (uint64_t n = 9; n <= 10; ++n)
        for (const char* id : {"A", "B"}) p.submit(n, surface(id, n));
    expect(waitFor([&] { return p.latest() && p.latest()->header.number == 10; }), "T26 newest set published");
    for (uint64_t n = 11; n <= 15; ++n) {
        publishAll(p, n, {"A", "B"});
        expect(waitFor([&] { return p.latest()->header.number == n; }), "T26 publish");
    }
    const auto s = p.stats();
    expect(s.retained >= 1 && s.retainedBytes <= limits.maxRetainedBytes && s.maxRetainedBytesSeen <= limits.maxRetainedBytes,
           "T26 retained bytes within the limit, newest kept");
    expect(s.retainedEvictedByBytes > 0 && s.queuedJobs == 0, "T26 eviction by bytes happened; queue drained");

    // Generation change: building sets of the old generation never publish.
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.delayMs["A"] = 50;
    }
    expect(p.begin(header(20, {"A"}, 1)), "T26 begin generation 1 set");
    p.submit(20, surface("A", 20));
    p.setCurrentGeneration(2);
    expect(!p.begin(header(21, {"A"}, 1)), "T26 old-generation set rejected after the change");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    expect(p.latest()->header.number == 15 && p.stats().staleGeneration >= 1, "T26 old-generation set not published");
    {
        std::lock_guard<std::mutex> lock(fake.mutex);
        fake.delayMs.clear();
    }
    publishAll(p, 22, {"A", "B", "C"}, 2);
    expect(waitFor([&] { return p.latest()->header.number == 22; }) && p.latest()->header.surfaceSetGeneration == 2,
           "T26 new-generation set published");
}

} // namespace

int main() {
    try {
        t22Atomicity();
        t23Retention();
        t26Bounds();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse frame sets: " << checks << " checks passed (T22 T23 T26-publisher)\n";
    return 0;
}
