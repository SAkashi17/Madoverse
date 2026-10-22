#include "madoverse/frameset.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <pthread.h>
#include <sched.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string quote(const std::string& s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
        else out << c;
    }
    out << '"';
    return out.str();
}

// Integers that may exceed 2^53 travel as strings (SPEC 13.3).
std::string big(uint64_t v) { return '"' + std::to_string(v) + '"'; }
std::string big(int64_t v) { return '"' + std::to_string(v) + '"'; }

bool defaultEncode(const RenderedSurface& s, int quality, std::vector<uint8_t>& jpeg) {
    try {
        const cv::Mat rgba(s.height, s.width, CV_8UC4, const_cast<uint8_t*>(s.rgba.data()));
        // Per-thread scratch images: reallocating them for every frame costs page faults.
        thread_local cv::Mat bgr, flipped;
        cv::cvtColor(rgba, bgr, cv::COLOR_RGBA2BGR);
        cv::flip(bgr, flipped, 0); // OpenGL rows are bottom first; JPEG rows top first
        jpeg.reserve(size_t(s.width) * s.height / 4);
        return cv::imencode(".jpg", flipped, jpeg, {cv::IMWRITE_JPEG_QUALITY, quality});
    } catch (const cv::Exception&) {
        return false;
    }
}

} // namespace

FrameSetHeader headerOf(const ViewFamily& f) {
    FrameSetHeader h;
    h.number = f.frameSetNumber;
    h.startedNs = f.startedNs;
    h.eye = f.eye;
    h.packId = f.packId;
    h.packVersion = f.packVersion;
    h.contentEpoch = f.contentEpoch;
    h.loopIndex = f.loopIndex;
    h.contentTimeNs = f.contentTimeNs;
    h.motionTimeNs = f.motionTimeNs;
    h.notice = f.notice;
    h.mediaActive = f.mediaActive;
    h.playing = f.playing;
    h.buffering = f.buffering;
    h.assets = f.assets;
    h.layoutGeneration = f.layoutGeneration;
    h.calibrationGeneration = f.calibrationGeneration;
    h.surfaceSetGeneration = f.surfaceSetGeneration;
    for (const auto& t : f.targets) h.targets.push_back(t.id);
    h.excluded = f.excluded;
    h.requiredMissing = f.requiredMissing;
    return h;
}

FrameSetPublisher::FrameSetPublisher(PublisherLimits limits, Encoder encoder, std::shared_ptr<PixelBufferPool> pool)
    : limits_(limits), encoder_(encoder ? std::move(encoder) : Encoder(defaultEncode)), pool_(std::move(pool)) {
    if (limits_.jpegQuality < 1 || limits_.jpegQuality > 100 || limits_.workers < 1 || limits_.workers > 8 ||
        limits_.maxBuilding < 1 || limits_.maxRetained < 1 || limits_.deadlineNs <= 0 || limits_.maxRetainedBytes == 0 ||
        limits_.maxJpegBytes == 0)
        throw std::invalid_argument("invalid frame-set publisher limits");
    std::random_device random;
    std::ostringstream id;
    id << std::hex << random() << random() << '-' << nowNs();
    epoch_ = id.str();
    for (int i = 0; i < limits_.workers; ++i) {
        workers_.emplace_back([this] { run(); });
#if defined(__linux__)
        if (!limits_.encoderCpus.empty()) {
            // One core class for every encoder keeps encode times, and so publication, regular.
            cpu_set_t set;
            CPU_ZERO(&set);
            for (int cpu : limits_.encoderCpus) CPU_SET(cpu, &set);
            pthread_setaffinity_np(workers_.back().native_handle(), sizeof(set), &set);
        }
#endif // macOS has no thread affinity; encoder_cpus is ignored there
    }
}

FrameSetPublisher::~FrameSetPublisher() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    work_.notify_all();
    changed_.notify_all();
    for (auto& w : workers_) w.join();
}

void FrameSetPublisher::dropBuilding(uint64_t number) {
    building_.erase(number);
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [&](const Job& j) { return j.number == number; }), jobs_.end());
}

void FrameSetPublisher::setCurrentGeneration(uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    currentGeneration_ = generation;
    for (auto it = building_.begin(); it != building_.end();) {
        if (it->second.header.surfaceSetGeneration != generation) {
            ++stats_.staleGeneration;
            const uint64_t number = it->first;
            ++it;
            dropBuilding(number);
        } else ++it;
    }
}

bool FrameSetPublisher::begin(FrameSetHeader header) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (header.targets.empty()) {
        ++stats_.emptySkipped; // keep the last complete set; status reports why
        return false;
    }
    if (header.number <= highestBegun_ || header.surfaceSetGeneration != currentGeneration_) {
        ++stats_.rejectedOrder;
        return false;
    }
    highestBegun_ = header.number;
    while (building_.size() >= size_t(limits_.maxBuilding)) {
        ++stats_.droppedBuilding;
        dropBuilding(building_.begin()->first); // the oldest unfinished set gives way
    }
    Building b;
    b.header = std::move(header);
    b.begunNs = nowNs();
    const uint64_t number = b.header.number;
    building_.emplace(number, std::move(b));
    ++stats_.begun;
    stats_.maxBuildingSeen = std::max<uint64_t>(stats_.maxBuildingSeen, building_.size());
    return true;
}

void FrameSetPublisher::submit(uint64_t number, RenderedSurface surface) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto b = building_.find(number);
    if (b == building_.end() ||
        std::find(b->second.header.targets.begin(), b->second.header.targets.end(), surface.id) == b->second.header.targets.end()) {
        ++stats_.discardedLate;
        return;
    }
    jobs_.push_back({number, std::move(surface)});
    work_.notify_one();
}

void FrameSetPublisher::abandon(uint64_t number) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (building_.count(number)) {
        ++stats_.discardedLate;
        dropBuilding(number);
    }
}

void FrameSetPublisher::expire(int64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = building_.begin(); it != building_.end();) {
        if (now - it->second.begunNs > limits_.deadlineNs) {
            ++stats_.expired;
            const uint64_t number = it->first;
            ++it;
            dropBuilding(number);
        } else ++it;
    }
}

void FrameSetPublisher::publishLocked(Building&& b) {
    if (b.header.surfaceSetGeneration != currentGeneration_) {
        ++stats_.staleGeneration;
        return;
    }
    if (latest_ && b.header.number <= latest_->header.number) {
        ++stats_.rejectedOrder; // an older set finishing late never replaces a newer one
        return;
    }
    auto set = std::make_shared<PublishedSet>();
    set->header = std::move(b.header);
    set->images = std::move(b.images);
    for (const auto& [id, image] : set->images) set->bytes += image->jpeg.size();
    set->completedNs = set->publishedNs = nowNs();
    publishTimes_.push_back(set->publishedNs);
    while (publishTimes_.size() > 2048) publishTimes_.pop_front();
    if (set->header.startedNs > 0) {
        latenciesMs_.push_back(double(set->publishedNs - set->header.startedNs) / 1e6);
        while (latenciesMs_.size() > 512) latenciesMs_.pop_front();
    }
    retained_.push_back(set);
    latest_ = set;
    ++stats_.published;
    // Retention: count, then bytes; the newest set always stays.
    while (retained_.size() > size_t(limits_.maxRetained)) retained_.pop_front();
    auto total = [&] {
        uint64_t bytes = 0;
        for (const auto& s : retained_) bytes += s->bytes;
        return bytes;
    };
    while (retained_.size() > 1 && total() > limits_.maxRetainedBytes) {
        retained_.pop_front();
        ++stats_.retainedEvictedByBytes;
    }
    stats_.maxRetainedBytesSeen = std::max(stats_.maxRetainedBytesSeen, total());
    changed_.notify_all();
}

void FrameSetPublisher::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            work_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        auto image = std::make_shared<PublishedImage>();
        image->surfaceId = job.surface.id;
        image->width = job.surface.width;
        image->height = job.surface.height;
        const int64_t began = nowNs();
        const bool good = encoder_(job.surface, limits_.jpegQuality, image->jpeg) && !image->jpeg.empty() &&
                          image->jpeg.size() <= limits_.maxJpegBytes;
        image->encodeNs = nowNs() - began;
        if (pool_) pool_->release(std::move(job.surface.rgba));
        std::lock_guard<std::mutex> lock(mutex_);
        auto b = building_.find(job.number);
        if (b == building_.end()) {
            ++stats_.discardedLate; // dropped, expired or superseded while encoding
            continue;
        }
        if (!good) {
            ++stats_.encodeFailures;
            dropBuilding(job.number); // never publish an incomplete set
            continue;
        }
        ++stats_.imagesEncoded;
        encodesMs_.push_back(double(image->encodeNs) / 1e6);
        while (encodesMs_.size() > 512) encodesMs_.pop_front();
        b->second.images[image->surfaceId] = image;
        if (b->second.images.size() == b->second.header.targets.size()) {
            Building done = std::move(b->second);
            building_.erase(b);
            publishLocked(std::move(done));
        }
    }
}

std::shared_ptr<const PublishedSet> FrameSetPublisher::latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
}

std::shared_ptr<const PublishedSet> FrameSetPublisher::waitNewer(uint64_t after, const std::string& epoch, int waitMs) const {
    std::unique_lock<std::mutex> lock(mutex_);
    auto ready = [&] { return stopping_ || (latest_ && (epoch != epoch_ || latest_->header.number > after)); };
    if (!ready() && waitMs > 0) changed_.wait_for(lock, std::chrono::milliseconds(std::min(waitMs, 1000)), ready);
    if (latest_ && (epoch != epoch_ || latest_->header.number > after)) return latest_;
    return nullptr;
}

ImageLookup FrameSetPublisher::image(const std::string& epoch, uint64_t number, const std::string& surfaceId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    ImageLookup out;
    if (epoch != epoch_) {
        out.status = 410; // a previous server run: the client must fetch a new manifest
        return out;
    }
    for (const auto& s : retained_)
        if (s->header.number == number) {
            out.set = s;
            const auto image = s->images.find(surfaceId);
            if (image == s->images.end()) return out; // 404: not a target of this set
            out.status = 200;
            out.image = image->second;
            return out;
        }
    if (latest_ && number <= latest_->header.number) out.status = 410; // expired from retention
    return out;
}

std::string FrameSetPublisher::manifestJson(const PublishedSet& s) const {
    const auto& h = s.header;
    std::ostringstream out;
    out << std::setprecision(17);
    out << "{\"server_epoch\":" << quote(epoch_) << ",\"frame_set_id\":" << big(h.number)
        << ",\"surface_set_generation\":" << big(h.surfaceSetGeneration) << ",\"layout_generation\":" << big(h.layoutGeneration)
        << ",\"calibration_generation\":" << big(h.calibrationGeneration) << ",\"started_ns\":" << big(h.startedNs)
        << ",\"published_ns\":" << big(s.publishedNs) << ",\"eye\":{\"cycle\":" << big(h.eye.cycle)
        << ",\"observation_sequence\":" << big(h.eye.observationSequence) << ",\"render_eye_world_m\":[" << h.eye.renderEyeWorldM.x
        << ',' << h.eye.renderEyeWorldM.y << ',' << h.eye.renderEyeWorldM.z << "],\"state\":" << quote(h.eye.state)
        << ",\"source\":" << quote(toString(h.eye.source)) << ",\"selection\":" << quote(h.eye.selection)
        << ",\"target_generation\":" << big(h.eye.targetGeneration) << ",\"reset_generation\":" << big(h.eye.resetGeneration)
        << ",\"time_base_generation\":" << big(h.eye.timeBaseGeneration) << ",\"real_eye_world_m\":[" << h.eye.realWorldM.x << ','
        << h.eye.realWorldM.y << ',' << h.eye.realWorldM.z << "],\"gain\":[" << h.eye.gain[0] << ',' << h.eye.gain[1] << ',' << h.eye.gain[2]
        << "],\"edge_dim\":{\"direction\":[" << h.eye.edgeDimDirection.x << ',' << h.eye.edgeDimDirection.y << ','
        << h.eye.edgeDimDirection.z << "],\"strength\":" << h.eye.edgeDimStrength << "}},\"content\":{\"pack_id\":" << quote(h.packId)
        << ",\"pack_version\":" << big(h.packVersion) << ",\"content_epoch\":" << big(h.contentEpoch)
        << ",\"loop_index\":" << big(h.loopIndex) << ",\"content_time_ns\":" << big(h.contentTimeNs)
        << ",\"motion_time_ns\":" << big(h.motionTimeNs) << ",\"notice\":" << quote(h.notice)
        << ",\"media\":" << (h.mediaActive ? "true" : "false") << ",\"playing\":" << (h.playing ? "true" : "false")
        << ",\"buffering\":" << (h.buffering ? "true" : "false") << ",\"asset_pts\":{";
    bool firstAsset = true;
    for (const auto& a : h.assets) {
        // The frame shown for each asset: its PTS in the stream time base and its valid interval.
        out << (firstAsset ? "" : ",") << quote(a.id) << ":{\"pts\":" << quote(std::to_string(a.pts)) << ",\"time_base\":\""
            << a.timeBaseNum << '/' << a.timeBaseDen << "\",\"frame_index\":" << big(a.frameIndex) << ",\"loop_index\":" << big(a.loopIndex)
            << ",\"start_ns\":" << quote(std::to_string(a.startNs)) << ",\"end_ns\":" << quote(std::to_string(a.endNs)) << '}';
        firstAsset = false;
    }
    out << "}},\"surfaces\":[";
    bool first = true;
    for (const auto& id : h.targets) {
        const auto image = s.images.at(id);
        out << (first ? "" : ",") << "{\"id\":" << quote(id) << ",\"width\":" << image->width << ",\"height\":" << image->height
            << ",\"bytes\":" << image->jpeg.size() << ",\"url\":" << quote("/api/v1/frame-sets/" + epoch_ + "/" + std::to_string(h.number) + "/" + id + ".jpg")
            << '}';
        first = false;
    }
    out << "],\"excluded\":[";
    first = true;
    for (const auto& [id, reason] : h.excluded) {
        out << (first ? "" : ",") << "{\"id\":" << quote(id) << ",\"reason\":" << quote(reason) << '}';
        first = false;
    }
    out << "],\"required_surface_missing\":" << (h.requiredMissing ? "true" : "false") << '}';
    return out.str();
}

PublisherStats FrameSetPublisher::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    PublisherStats s = stats_;
    s.building = building_.size();
    s.retained = retained_.size();
    s.queuedJobs = jobs_.size();
    s.retainedBytes = 0;
    for (const auto& r : retained_) s.retainedBytes += r->bytes;
    s.queuedBytes = 0;
    for (const auto& j : jobs_) s.queuedBytes += j.surface.rgba.size();
    const int64_t now = nowNs(), window = 10'000'000'000;
    std::vector<double> gaps;
    size_t inWindow = 0;
    int64_t first = now;
    for (size_t i = 0; i < publishTimes_.size(); ++i) {
        if (now - publishTimes_[i] > window) continue;
        ++inWindow;
        first = std::min(first, publishTimes_[i]);
        if (i > 0 && now - publishTimes_[i - 1] <= window) gaps.push_back(double(publishTimes_[i] - publishTimes_[i - 1]) / 1e6);
    }
    if (!gaps.empty()) {
        std::sort(gaps.begin(), gaps.end());
        auto at = [&](double q) { return gaps[std::min(gaps.size() - 1, size_t(std::ceil(q * double(gaps.size()))) - 1)]; };
        s.intervalP50Ms = at(0.5);
        s.intervalP95Ms = at(0.95);
        s.intervalMaxMs = gaps.back();
    }
    if (inWindow >= 2) s.publishedHz = double(inWindow - 1) * 1e9 / double(std::max<int64_t>(1, now - first));
    auto percentiles = [](std::deque<double> values, double& p50, double& p95, double& max) {
        if (values.empty()) return;
        std::sort(values.begin(), values.end());
        auto at = [&](double q) { return values[std::min(values.size() - 1, size_t(std::ceil(q * double(values.size()))) - 1)]; };
        p50 = at(0.5);
        p95 = at(0.95);
        max = values.back();
    };
    percentiles(latenciesMs_, s.latencyP50Ms, s.latencyP95Ms, s.latencyMaxMs);
    percentiles(encodesMs_, s.encodeP50Ms, s.encodeP95Ms, s.encodeMaxMs);
    return s;
}

std::string FrameSetPublisher::metricsJson() const {
    const PublisherStats s = stats();
    std::ostringstream out;
    out << "{\"server_epoch\":" << quote(epoch_) << ",\"limits\":{\"max_building\":" << limits_.maxBuilding
        << ",\"max_retained\":" << limits_.maxRetained << ",\"deadline_ns\":" << big(limits_.deadlineNs)
        << ",\"max_retained_bytes\":" << limits_.maxRetainedBytes << ",\"encoder_workers\":" << limits_.workers << "}"
        << ",\"begun\":" << s.begun << ",\"published\":" << s.published << ",\"empty_skipped\":" << s.emptySkipped
        << ",\"rejected_order\":" << s.rejectedOrder << ",\"dropped_building\":" << s.droppedBuilding << ",\"expired\":" << s.expired
        << ",\"encode_failures\":" << s.encodeFailures << ",\"stale_generation\":" << s.staleGeneration
        << ",\"discarded_late\":" << s.discardedLate << ",\"images_encoded\":" << s.imagesEncoded
        << ",\"retained_evicted_by_bytes\":" << s.retainedEvictedByBytes << ",\"building\":" << s.building
        << ",\"retained\":" << s.retained << ",\"queued_jobs\":" << s.queuedJobs << ",\"retained_bytes\":" << s.retainedBytes
        << ",\"queued_bytes\":" << s.queuedBytes << ",\"max_building_seen\":" << s.maxBuildingSeen
        << ",\"max_retained_bytes_seen\":" << s.maxRetainedBytesSeen << ",\"published_hz_10s\":" << s.publishedHz
        << ",\"publish_interval_ms_10s\":{\"p50\":" << s.intervalP50Ms << ",\"p95\":" << s.intervalP95Ms << ",\"max\":" << s.intervalMaxMs
        << "},\"cycle_to_publish_ms\":{\"p50\":" << s.latencyP50Ms << ",\"p95\":" << s.latencyP95Ms << ",\"max\":" << s.latencyMaxMs
        << "},\"jpeg_encode_ms\":{\"p50\":" << s.encodeP50Ms << ",\"p95\":" << s.encodeP95Ms << ",\"max\":" << s.encodeMaxMs << "}}";
    return out.str();
}

} // namespace madoverse
