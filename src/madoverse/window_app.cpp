#include "madoverse/window_app.hpp"

#include "madoverse/frameset.hpp"
#include "madoverse/http.hpp"
#include "madoverse/playback.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/tracking.hpp"
#include "portal/tracking.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#ifndef PORTAL_RESOURCE_ROOT
#define PORTAL_RESOURCE_ROOT "."
#endif

namespace madoverse {
namespace {

std::atomic<bool> gStop{false}, gReload{false};

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string big(uint64_t v) { return '"' + std::to_string(v) + '"'; }

std::string vec(const Vec3& v) {
    std::ostringstream out;
    out << std::setprecision(10) << '[' << v.x << ',' << v.y << ',' << v.z << ']';
    return out.str();
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

HttpResponse json(int status, const std::string& body) { return {status, "application/json", body, {}}; }
HttpResponse error(int status, const std::string& message) { return json(status, "{\"error\":" + jsonQuote(message) + "}"); }

// A rate over a sliding window of event times.
struct RateWindow {
    std::deque<int64_t> times;
    void add(int64_t t) {
        times.push_back(t);
        while (times.size() > 4096) times.pop_front();
    }
    double hz(int64_t now, int64_t windowNs) const {
        size_t n = 0;
        int64_t first = now;
        for (auto it = times.rbegin(); it != times.rend() && now - *it <= windowNs; ++it) {
            ++n;
            first = *it;
        }
        if (n < 2) return 0;
        return double(n - 1) * 1e9 / double(std::max<int64_t>(1, now - first));
    }
    // Interval percentile (ms) between consecutive events inside the window; 0 without data.
    double intervalPercentileMs(int64_t now, int64_t windowNs, double q) const {
        std::vector<double> gaps;
        for (size_t i = 1; i < times.size(); ++i)
            if (now - times[i - 1] <= windowNs) gaps.push_back(double(times[i] - times[i - 1]) / 1e6);
        if (gaps.empty()) return 0;
        std::sort(gaps.begin(), gaps.end());
        return gaps[std::min(gaps.size() - 1, size_t(std::ceil(q * double(gaps.size()))) - 1)];
    }
};

} // namespace

void requestWindowStop() { gStop.store(true); }
void requestWindowReload() { gReload.store(true); }

struct WindowApp::Impl {
    WindowOptions options;
    RuntimeConfig runtime;
    Screens screens;
    uint64_t surfaceSetGeneration = 1, layoutGeneration = 1, calibrationGeneration = 1;
    EyeBox manualVolume{};
    std::unique_ptr<FrameSetPublisher> publisher;
    std::unique_ptr<HttpServer> http;
    std::unique_ptr<RasterSceneRenderer> renderer;
    std::unique_ptr<EyeProvider> provider;
    std::unique_ptr<RenderEyeLog> renderLog;
    std::vector<RenderEye> replay;
    size_t replayIndex = 0;
    std::unique_ptr<portal::CameraTracker> camera;
    std::unique_ptr<LandmarkLog> landmarkLog;
    int64_t startedNs = 0, lastSnapshotNs = 0;
    std::string encoderCpusText;
    static std::string cpuText(const std::vector<int>& cpus) {
        std::string out;
        for (size_t i = 0; i < cpus.size(); ++i) out += (i ? "," : "") + std::to_string(cpus[i]);
        return out;
    }
    uint64_t setNumber = 0, cycles = 0, skippedBusy = 0, beginRejected = 0, reloadsOk = 0, reloadsFailed = 0;
    std::string lastReloadError;
    RateWindow cycleRate, publishRate;
    uint64_t lastPublishedSeen = 0;
    RenderEye lastEye;
    RendererCounters rendererCounters;
    std::string rendererVendor, rendererName, rendererVersion;
    bool rendererSoftware = false;
    std::ofstream manifests;
    // Media (M4).
    std::unique_ptr<PlaybackSession> playback;
    std::unique_ptr<MediaLog> mediaLog;
    std::vector<MediaRecord> mediaReplay;
    MediaSample lastMedia;
    std::optional<std::pair<int64_t, MediaSample>> prepared; // media sampled and uploaded ahead of its slot
    RateWindow videoUpdateRate;
    std::mutex stallMutex;
    std::condition_variable stallCv;
    bool stallDecode = false;
    std::mutex runtimeSaveMutex;
    std::string runtimeSaveError;
    uint64_t runtimeSaves = 0;

    // Shared with HTTP threads.
    mutable std::mutex shared;
    std::string statusJson = "{}", rendererJson = "{}";
    std::set<std::string> knownSurfaces;
    std::optional<std::pair<double, double>> mouse;
    std::atomic<bool> trackingReset{false};
    struct Viewport {
        double width = 0, height = 0, dpr = 0;
        uint64_t generation = 0;
        int64_t lastImageNs = 0;
    };
    std::map<std::string, Viewport> viewports;
    std::mutex cameraMutex;
    std::deque<Observation> cameraQueue;
    uint64_t cameraQueueDropped = 0;

    explicit Impl(WindowOptions o) : options(std::move(o)) {}
    ~Impl() {
        // Also on an exception from run(): the decoder thread may be held by the stall hook,
        // whose mutex and condition variable are destroyed before `playback` otherwise.
        if (http) http->stop();
        releaseStall();
        playback.reset();
    }

    // ---- setup -------------------------------------------------------------------------------
    void loadConfiguration() {
        runtime = loadRuntimeConfig(options.runtimePath);
        if (options.port >= 0) runtime.port = options.port;
        screens = loadScreens(options.screensPath);
        manualVolume = screens.hasObservationVolume
                           ? screens.observationVolume
                           : EyeBox{screens.layout.referenceEye - Vec3{0.2, 0.15, 0.3}, screens.layout.referenceEye + Vec3{0.2, 0.15, 0.3}};
        const std::set<std::string> modes{"fixed", "mouse", "trajectory", "replay", "camera"};
        if (!modes.count(options.mode)) throw std::runtime_error("unknown mode: " + options.mode);
        if (options.mode == "fixed" && !options.fixedEye) throw std::runtime_error("mode fixed needs --eye X,Y,Z");
        if (options.mode == "replay") {
            replay = readRenderEyeLog(options.replayPath);
            if (replay.empty()) throw std::runtime_error("replay log has no render eyes: " + options.replayPath);
        }
        if (!options.mediaReplayPath.empty()) {
            if (options.mode != "replay") throw std::runtime_error("--media-replay needs --mode replay");
            if (options.videoPath.empty()) throw std::runtime_error("--media-replay needs the recorded --video");
            mediaReplay = readMediaLog(options.mediaReplayPath);
            if (mediaReplay.size() != replay.size())
                throw std::runtime_error("media log and render-eye log differ in length (" + std::to_string(mediaReplay.size()) + " vs " +
                                         std::to_string(replay.size()) + " cycles)");
        }
        if (options.webRoot.empty()) options.webRoot = std::string(PORTAL_RESOURCE_ROOT) + "/web";
        rememberSurfaces();
    }

    void rememberSurfaces() {
        std::lock_guard<std::mutex> lock(shared);
        knownSurfaces.clear();
        for (const auto& s : screens.layout.surfaces) knownSurfaces.insert(s.id);
    }

    void makeProvider() {
        EyeProviderConfig config;
        provider = std::make_unique<EyeProvider>(screens, config);
    }

    void startCamera() {
        const CamerasConfig cameras = loadCamerasConfig(options.camerasPath);
        if (cameras.mode != "mono_pnp")
            throw std::runtime_error("camera mode currently runs mono_pnp; the two-camera runtime is not wired yet (SPEC 10.2 software path only)");
        const CameraEntry* primary = nullptr;
        for (const auto& c : cameras.cameras)
            if (c.id == cameras.primaryId) primary = &c;
        const auto calibration = portal::loadTrackingCalibration(primary->trackingCalibration);
        calibrationGeneration = calibration.generation;
        portal::CameraTrackerOptions o;
        o.device = primary->device;
        o.width = primary->width;
        o.height = primary->height;
        o.requestedFps = primary->fps;
        o.modelPath = options.modelPath;
        o.modelManifestPath = options.modelManifestPath;
        o.calibrationPath = primary->trackingCalibration;
        o.referenceEye = screens.layout.referenceEye;
        const std::string cameraId = primary->id;
        o.onObservation = [this, cameraId, generation = calibration.generation](uint64_t sequence, int64_t received, int64_t completed,
                                                                                 const std::vector<portal::EyeCandidate>& candidates) {
            Observation observation{sequence, received, completed, EyeSource::monoPrimary, candidates, generation};
            if (landmarkLog) {
                if (candidates.empty()) {
                    LandmarkObservation none;
                    none.cameraId = cameraId;
                    none.frameSequence = sequence;
                    none.receivedNs = received;
                    none.completedNs = completed;
                    none.candidateIndex = -1;
                    landmarkLog->write(none);
                }
                for (size_t i = 0; i < candidates.size(); ++i) {
                    LandmarkObservation l;
                    l.cameraId = cameraId;
                    l.frameSequence = sequence;
                    l.receivedNs = received;
                    l.completedNs = completed;
                    l.candidateIndex = int(i);
                    l.confidence = candidates[i].confidence;
                    l.rectanglePx = candidates[i].rectanglePx;
                    l.landmarksPx = candidates[i].landmarksPx;
                    landmarkLog->write(l);
                }
            }
            std::lock_guard<std::mutex> lock(cameraMutex);
            cameraQueue.push_back(std::move(observation));
            while (cameraQueue.size() > 8) { // bounded: the newest observations matter
                cameraQueue.pop_front();
                ++cameraQueueDropped;
            }
        };
        camera = std::make_unique<portal::CameraTracker>(o);
        camera->start();
    }

    // ---- media ------------------------------------------------------------------------------
    std::optional<VideoLayer> videoLayer() const {
        if (!playback || !playback->hasVideo()) return std::nullopt;
        const VideoInfo& i = *playback->videoInfo();
        return VideoLayer{i.width, i.height, i.rotationDegrees, i.transferUsed,
                          defaultVideoPlane(screens, i.displayAspect, options.videoPlaneDistanceM, options.videoPlaneFill)};
    }

    void startPlayback() {
        if (options.videoPath.empty() && options.audioPath.empty()) return;
        PlaybackOptions o;
        o.videoPath = options.videoPath;
        o.audioPath = options.audioPath;
        o.loop = options.loop;
        o.startPlaying = !options.startPaused;
        o.transferPolicy = runtime.videoTransferPolicy;
        o.audioBackend = !options.audioBackend.empty() ? options.audioBackend : (runtime.audioEnabled ? runtime.audioBackend : "none");
        if (options.mode == "replay") o.audioBackend = "none"; // a replay reproduces pictures, not sound
        o.volumeDb = runtime.audioVolumeDb;
        o.muted = runtime.audioMuted;
        o.maxCandidates = runtime.maxDecodedCandidateFramesPerAsset;
        o.maxMediaBytes = runtime.maxMediaCpuBytes;
        o.bufferingGraceNs = runtime.renderPeriodNs();
        if (options.testHooks)
            o.beforeDecode = [this] {
                std::unique_lock<std::mutex> lock(stallMutex);
                stallCv.wait(lock, [this] { return !stallDecode || gStop.load(); });
            };
        playback = std::make_unique<PlaybackSession>(o);
        renderer->setVideo(videoLayer());
    }

    void releaseStall() {
        {
            std::lock_guard<std::mutex> lock(stallMutex);
            stallDecode = false;
        }
        stallCv.notify_all();
    }

    // Volume and mute are normal operations kept in runtime.json (SPEC 11.3).
    void saveAudioSettings() {
        if (options.runtimePath.empty() || !playback) return;
        std::lock_guard<std::mutex> lock(runtimeSaveMutex);
        try {
            RuntimeConfig saved = loadRuntimeConfig(options.runtimePath);
            saved.audioVolumeDb = playback->volumeDb();
            saved.audioMuted = playback->muted();
            saveRuntimeConfig(saved, options.runtimePath);
            ++runtimeSaves;
            runtimeSaveError.clear();
        } catch (const std::exception& e) {
            runtimeSaveError = e.what();
        }
    }

    // Half a period before a cycle the render thread is idle: sample the media for that cycle's
    // slot and upload a new picture then, keeping the upload out of the cycle-to-publish path.
    void prepareMedia(int64_t slot) {
        if (!playback || !mediaReplay.empty() || (prepared && prepared->first == slot)) return;
        MediaSample m = mediaFor(slot);
        renderer->uploadVideo(m.frame);
        prepared.emplace(slot, std::move(m));
    }

    MediaSample mediaFor(int64_t now) {
        if (!playback) return {};
        if (mediaReplay.empty()) return playback->sample(now);
        const MediaRecord& r = mediaReplay[replayIndex];
        MediaSample m;
        if (r.frameIndex >= 0) m = playback->replay(r.frameLoopIndex, r.frameStartNs, 3000);
        else m.active = true;
        m.contentTimeNs = r.contentTimeNs; // exactly the logged clock (SPEC 17.3)
        m.loopIndex = r.loopIndex;
        m.contentEpoch = r.contentEpoch;
        m.seekGeneration = r.seekGeneration;
        m.playing = r.playing;
        m.buffering = r.buffering;
        if (r.frameIndex < 0) {
            m.frame.reset();
            m.assets.clear();
        }
        return m;
    }

    // ---- eye --------------------------------------------------------------------------------
    RenderEye eyeFor(int64_t now) {
        if (options.mode == "replay") {
            const int64_t elapsed = now - startedNs;
            while (replayIndex + 1 < replay.size() && replay[replayIndex + 1].renderNs - replay.front().renderNs <= elapsed) ++replayIndex;
            return replay[replayIndex]; // exactly the logged render eye (SPEC 17.3)
        }
        if (options.mode == "fixed") provider->setManualEye(*options.fixedEye, EyeSource::mouse, now);
        else if (options.mode == "trajectory") provider->setManualEye(trajectoryEye(manualVolume, double(now - startedNs) * 1e-9), EyeSource::trajectory, now);
        else if (options.mode == "mouse") {
            std::optional<std::pair<double, double>> m;
            {
                std::lock_guard<std::mutex> lock(shared);
                m = mouse;
            }
            if (m) provider->setManualEye(mouseEye(manualVolume, m->first, m->second), EyeSource::mouse, now);
        } else if (options.mode == "camera") {
            if (trackingReset.exchange(false)) provider->resetTarget(now);
            std::deque<Observation> pending;
            {
                std::lock_guard<std::mutex> lock(cameraMutex);
                pending.swap(cameraQueue);
            }
            for (const auto& o : pending) provider->observe(o);
        }
        return provider->frame(now);
    }

    // ---- render loop ------------------------------------------------------------------------
    // slot: the scheduled time of this cycle. Media is sampled there, not at the (jittery) wake-up
    // time, so a 30 fps video on the 30 Hz cycle shows every frame once instead of skipping one
    // and repeating another whenever wake-ups straddle a frame boundary.
    void cycle(int64_t now, int64_t slot) {
        ++cycles;
        cycleRate.add(now);
        const RenderEye eye = eyeFor(now);
        lastEye = eye;
        if (renderLog) renderLog->write(eye);
        // The media sample advances every cycle, submitted or not, so playback never waits for the GPU.
        MediaSample media;
        if (prepared && prepared->first == slot) media = std::move(prepared->second);
        else media = mediaFor(slot);
        prepared.reset();
        if (media.newFrame) videoUpdateRate.add(now);
        uint64_t submittedSet = 0;
        auto logMedia = [&] {
            if (!mediaLog) return;
            MediaRecord r;
            r.cycle = cycles;
            r.renderNs = now;
            r.frameSetId = submittedSet;
            r.playing = media.playing;
            r.buffering = media.buffering;
            r.contentTimeNs = media.contentTimeNs;
            r.loopIndex = media.loopIndex;
            r.contentEpoch = media.contentEpoch;
            r.seekGeneration = media.seekGeneration;
            if (media.frame) {
                r.frameIndex = int64_t(media.frame->index);
                r.pts = media.frame->pts;
                r.frameLoopIndex = media.frame->loopIndex;
                r.frameStartNs = media.frame->startNs;
                r.frameEndNs = media.frame->endNs;
            }
            mediaLog->write(r);
        };
        lastMedia = media;
        lastMedia.frame.reset();
        if (!renderer->canSubmit()) {
            ++skippedBusy; // GPU back-pressure: skip this cycle rather than queue more work
            logMedia();
            return;
        }
        ViewFamily family;
        family.frameSetNumber = ++setNumber;
        family.startedNs = now;
        family.eye = eye;
        if (media.active) {
            family.mediaActive = true;
            family.contentTimeNs = media.contentTimeNs;
            family.loopIndex = media.loopIndex;
            family.contentEpoch = media.contentEpoch;
            family.playing = media.playing;
            family.buffering = media.buffering;
            family.assets = media.assets;
            family.videoFrame = media.frame;
        }
        family.layoutGeneration = layoutGeneration;
        family.calibrationGeneration = calibrationGeneration;
        family.surfaceSetGeneration = surfaceSetGeneration;
        const ViewPlan plan = planViews(screens, eye.renderEyeWorldM);
        family.targets = plan.targets;
        family.excluded = plan.excluded;
        family.requiredMissing = plan.requiredMissing;
        if (!publisher->begin(headerOf(family))) {
            ++beginRejected;
            logMedia();
            return;
        }
        renderer->submit(family);
        submittedSet = family.frameSetNumber;
        logMedia();
    }

    void collect(bool wait) {
        for (auto& set : renderer->poll(wait)) {
            if (set.surfaceSetGeneration != surfaceSetGeneration) {
                publisher->abandon(set.frameSetNumber);
                continue;
            }
            for (auto& s : set.surfaces) publisher->submit(set.frameSetNumber, std::move(s));
        }
    }

    void reload() {
        try {
            Screens next = loadScreens(options.screensPath);
            const uint64_t generation = surfaceSetGeneration + 1;
            renderer->configure(next, generation);
            publisher->setCurrentGeneration(generation);
            screens = std::move(next);
            renderer->setVideo(videoLayer()); // the plane follows the anchor surface
            surfaceSetGeneration = generation;
            ++layoutGeneration;
            if (screens.hasObservationVolume) manualVolume = screens.observationVolume;
            makeProvider();
            rememberSurfaces();
            ++reloadsOk;
            lastReloadError.clear();
            lastSnapshotNs = 0;
        } catch (const std::exception& e) {
            ++reloadsFailed; // the current configuration keeps running
            lastReloadError = e.what();
            lastSnapshotNs = 0;
        }
    }

    void recordPublished(int64_t now) {
        const auto latest = publisher->latest();
        if (!latest || latest->header.number == lastPublishedSeen) return;
        lastPublishedSeen = latest->header.number;
        publishRate.add(now);
        if (manifests.is_open()) manifests << publisher->manifestJson(*latest) << '\n';
    }

    void writeOutput() {
        if (options.outputDir.empty()) return;
        const auto latest = publisher->latest();
        if (!latest) return;
        for (const auto& [id, image] : latest->images) {
            std::ofstream out(std::filesystem::path(options.outputDir) / (id + ".jpg"), std::ios::binary);
            out.write(reinterpret_cast<const char*>(image->jpeg.data()), std::streamsize(image->jpeg.size()));
        }
        std::ofstream(std::filesystem::path(options.outputDir) / "latest.json") << publisher->manifestJson(*latest) << '\n';
        std::ofstream(std::filesystem::path(options.outputDir) / "status.json") << statusSnapshot() << '\n';
    }

    // ---- status -----------------------------------------------------------------------------
    std::string statusSnapshot() {
        std::ostringstream out;
        const auto latest = publisher->latest();
        const ViewPlan plan = planViews(screens, lastEye.renderEyeWorldM);
        std::map<std::string, std::string> excluded(plan.excluded.begin(), plan.excluded.end());
        std::set<std::string> required(screens.requiredSurfaceIds.begin(), screens.requiredSurfaceIds.end());
        const int64_t now = nowNs();
        out << "{\"app\":\"madoverse-window\",\"version\":\"0.4.0-m4\",\"phase\":1,\"mode\":" << jsonQuote(options.mode)
            << ",\"server_epoch\":" << jsonQuote(publisher->epoch())
            << ",\"latest_frame_set_id\":" << big(latest ? latest->header.number : 0)
            << ",\"eye\":{\"state\":" << jsonQuote(lastEye.state) << ",\"source\":" << jsonQuote(toString(lastEye.source))
            << ",\"selection\":" << jsonQuote(lastEye.selection) << ",\"render_eye_world_m\":" << vec(lastEye.renderEyeWorldM)
            << ",\"rejection_reason\":" << jsonQuote(lastEye.rejectionReason) << "}"
            << ",\"screens\":{\"path\":" << jsonQuote(options.screensPath) << ",\"calibration_status\":" << jsonQuote(screens.layout.calibrationStatus)
            << ",\"layout_generation\":" << big(layoutGeneration) << ",\"surface_set_generation\":" << big(surfaceSetGeneration)
            << ",\"migrated_from_legacy\":" << (screens.migratedFromLegacy ? "true" : "false") << "}"
            << ",\"required_surface_missing\":" << (plan.requiredMissing ? "true" : "false") << ",\"surfaces\":[";
        bool first = true;
        std::lock_guard<std::mutex> lock(shared);
        for (const auto& s : screens.layout.surfaces) {
            const auto reason = excluded.find(s.id);
            const auto viewport = viewports.find(s.id);
            out << (first ? "" : ",") << "{\"id\":" << jsonQuote(s.id) << ",\"enabled\":" << (s.enabled ? "true" : "false")
                << ",\"required\":" << (required.count(s.id) ? "true" : "false")
                << ",\"renderable\":" << (reason == excluded.end() ? "true" : "false")
                << ",\"reason\":" << jsonQuote(reason == excluded.end() ? "" : reason->second) << ",\"output_px\":[" << s.outputWidth << ','
                << s.outputHeight << "],\"view_url\":" << jsonQuote("/view/" + s.id);
            if (viewport != viewports.end()) {
                const auto& v = viewport->second;
                out << ",\"viewport\":{\"css_width\":" << v.width << ",\"css_height\":" << v.height << ",\"dpr\":" << v.dpr
                    << ",\"display_generation\":" << big(v.generation) << ",\"needs_size_check\":" << (v.generation > 1 ? "true" : "false")
                    << "},\"viewer_seen_ms_ago\":" << (v.lastImageNs ? (now - v.lastImageNs) / 1'000'000 : -1);
            }
            out << '}';
            first = false;
        }
        out << "],\"content\":{\"pack_id\":\"foundation_lab\",\"media\":" << (playback ? "\"video_plane\"" : "\"none\"") << '}';
        if (playback) {
            out << ",\"playback\":" << playback->statusJson(now);
            std::lock_guard<std::mutex> saveLock(runtimeSaveMutex);
            out << ",\"audio_settings\":{\"saved_to\":" << jsonQuote(options.runtimePath) << ",\"saves\":" << runtimeSaves
                << ",\"last_error\":" << jsonQuote(runtimeSaveError) << '}';
        }
        out
            << ",\"renderer\":{\"vendor\":" << jsonQuote(rendererVendor) << ",\"renderer\":" << jsonQuote(rendererName)
            << ",\"version\":" << jsonQuote(rendererVersion) << ",\"software_renderer\":" << (rendererSoftware ? "true" : "false") << "}"
            << ",\"reload\":{\"ok\":" << reloadsOk << ",\"failed\":" << reloadsFailed << ",\"last_error\":" << jsonQuote(lastReloadError) << "}"
            << ",\"studio\":\"absent\"";
        if (camera) {
            const auto m = camera->metrics();
            out << ",\"camera\":{\"capture_hz\":" << m.captureHz << ",\"inference_hz\":" << m.inferenceHz << ",\"accepted_hz\":" << m.acceptedHz
                << ",\"pixel_format\":" << jsonQuote(m.pixelFormat) << ",\"diagnostic\":" << jsonQuote(m.diagnostic)
                << ",\"queue_dropped\":" << cameraQueueDropped << "}";
        }
        out << '}';
        return out.str();
    }

    std::string metricsSnapshot(int64_t now) {
        std::ostringstream out;
        out << std::setprecision(6) << "{\"render\":{\"cycles\":" << cycles << ",\"skipped_gpu_busy\":" << skippedBusy
            << ",\"begin_rejected\":" << beginRejected << ",\"cycle_hz_10s\":" << cycleRate.hz(now, 10'000'000'000)
            << ",\"published_hz_10s\":" << publishRate.hz(now, 10'000'000'000)
            << ",\"cycle_interval_p95_ms_10s\":" << cycleRate.intervalPercentileMs(now, 10'000'000'000, 0.95)
            << ",\"cycle_interval_max_ms_10s\":" << cycleRate.intervalPercentileMs(now, 10'000'000'000, 1.0)
            << ",\"published_interval_p50_ms_10s\":" << publishRate.intervalPercentileMs(now, 10'000'000'000, 0.50)
            << ",\"published_interval_p95_ms_10s\":" << publishRate.intervalPercentileMs(now, 10'000'000'000, 0.95)
            << ",\"published_interval_max_ms_10s\":" << publishRate.intervalPercentileMs(now, 10'000'000'000, 1.0)
            << ",\"target_hz\":" << runtime.renderTargetHz
            << ",\"inflight_cycles\":" << rendererCounters.inflightCycles << ",\"max_inflight_cycles\":" << runtime.maxInflightRenderCycles
            << ",\"submitted_cycles\":" << rendererCounters.submittedCycles << ",\"completed_cycles\":" << rendererCounters.completedCycles
            << ",\"discarded_cycles\":" << rendererCounters.discardedCycles << ",\"framebuffers\":" << rendererCounters.framebuffers
            << ",\"pixel_buffers\":" << rendererCounters.pixelBuffers << ",\"last_gpu_ms\":" << rendererCounters.lastGpuMs
            << ",\"last_readback_ms\":" << rendererCounters.lastReadbackMs << ",\"max_readback_ms\":" << rendererCounters.maxReadbackMs
            << ",\"owned_gpu_bytes\":" << rendererCounters.ownedGpuBytes
            << ",\"max_owned_gpu_bytes\":" << runtime.maxOwnedGpuBytes << ",\"encoder_cpus\":" << jsonQuote(encoderCpusText)
            << ",\"video_uploads\":" << rendererCounters.videoUploads << ",\"last_upload_ms\":" << rendererCounters.lastUploadMs
            << ",\"video_texture_bytes\":" << rendererCounters.videoTextureBytes << "},\"publisher\":" << publisher->metricsJson();
        if (playback) {
            // Decoded, newly shown, rendered and published rates are different things (SPEC 11.2, 17.4).
            const PlaybackCounters c = playback->counters();
            out << ",\"media\":{\"video_new_frames_hz_10s\":" << videoUpdateRate.hz(now, 10'000'000'000)
                << ",\"video_new_frames\":" << c.newFrames << ",\"buffering_events\":" << c.bufferingEvents
                << ",\"buffering_ms\":" << c.bufferingNs / 1'000'000 << ",\"late_samples\":" << c.lateSamples
                << ",\"nominal_fps\":" << (playback->hasVideo() ? playback->videoInfo()->averageFps : 0.0) << '}';
        }
        if (http) {
            const HttpStats h = http->stats();
            out << ",\"http\":{\"accepted\":" << h.accepted << ",\"served\":" << h.served << ",\"active\":" << h.active
                << ",\"over_limit\":" << h.overLimit << ",\"bad_requests\":" << h.badRequests << ",\"host_rejected\":" << h.hostRejected
                << ",\"origin_rejected\":" << h.originRejected << ",\"write_failures\":" << h.writeFailures << "}";
        }
        out << '}';
        return out.str();
    }

    // ---- HTTP -------------------------------------------------------------------------------
    HttpResponse handle(const HttpRequest& r) {
        const std::string& path = r.path;
        if (path == "/" && r.method == "GET") {
            std::ostringstream page;
            page << "<!doctype html><meta charset=utf-8><title>Madoverse</title><h1>Madoverse</h1><ul>";
            std::lock_guard<std::mutex> lock(shared);
            for (const auto& id : knownSurfaces) page << "<li><a href=\"/view/" << id << "\">" << id << "</a>";
            page << "</ul>";
            return {200, "text/html; charset=utf-8", page.str(), {}};
        }
        if (path.rfind("/view/", 0) == 0 && r.method == "GET") {
            const std::string id = path.substr(6);
            {
                std::lock_guard<std::mutex> lock(shared);
                if (!knownSurfaces.count(id)) return error(404, "unknown surface " + id);
            }
            const std::string page = readFile(options.webRoot + "/madoverse/view.html");
            if (page.empty()) return error(500, "view page missing");
            return {200, "text/html; charset=utf-8", page, {}};
        }
        if ((path == "/madoverse/view.js" || path == "/madoverse/view.css") && r.method == "GET") {
            const std::string file = readFile(options.webRoot + path);
            if (file.empty()) return error(404, "missing " + path);
            return {200, path.size() > 3 && path.substr(path.size() - 3) == ".js" ? "text/javascript; charset=utf-8" : "text/css; charset=utf-8",
                    file, {}};
        }
        if (path == "/api/v1/frame-sets/latest" && r.method == "GET") {
            uint64_t after = 0;
            int wait = 0;
            try {
                if (r.params.count("after")) after = std::stoull(r.params.at("after"));
                if (r.params.count("wait_ms")) wait = std::clamp(std::stoi(r.params.at("wait_ms")), 0, 1000);
            } catch (...) {
                return error(400, "invalid after or wait_ms");
            }
            const std::string epoch = r.params.count("epoch") ? r.params.at("epoch") : "";
            const auto set = publisher->waitNewer(after, epoch, wait);
            if (!set) return {204, "application/json", "", {{"X-Server-Epoch", publisher->epoch()}}};
            return {200, "application/json", publisher->manifestJson(*set),
                    {{"X-Server-Epoch", publisher->epoch()}, {"X-Frame-Set-Id", std::to_string(set->header.number)}}};
        }
        const std::string prefix = "/api/v1/frame-sets/";
        if (path.rfind(prefix, 0) == 0 && r.method == "GET") {
            // /api/v1/frame-sets/{epoch}/{setId}/{surfaceId}.jpg
            const std::string rest = path.substr(prefix.size());
            const auto a = rest.find('/'), b = rest.find('/', a == std::string::npos ? 0 : a + 1);
            if (a == std::string::npos || b == std::string::npos || rest.size() < 5 || rest.substr(rest.size() - 4) != ".jpg")
                return error(404, "unknown frame-set resource");
            const std::string epoch = rest.substr(0, a), id = rest.substr(b + 1, rest.size() - b - 5);
            uint64_t number = 0;
            try {
                number = std::stoull(rest.substr(a + 1, b - a - 1));
            } catch (...) {
                return error(400, "invalid frame-set id");
            }
            {
                std::lock_guard<std::mutex> lock(shared);
                if (!knownSurfaces.count(id)) return error(404, "unknown surface " + id);
            }
            const ImageLookup found = publisher->image(epoch, number, id);
            if (found.status != 200) return error(found.status, found.status == 410 ? "frame set expired or from another server epoch" : "not in this frame set");
            {
                std::lock_guard<std::mutex> lock(shared);
                viewports[id].lastImageNs = nowNs();
            }
            return {200,
                    "image/jpeg",
                    std::string(found.image->jpeg.begin(), found.image->jpeg.end()),
                    {{"X-Server-Epoch", publisher->epoch()},
                     {"X-Frame-Set-Id", std::to_string(number)},
                     {"X-Surface-Id", id},
                     {"X-Surface-Set-Generation", std::to_string(found.set->header.surfaceSetGeneration)}}};
        }
        if (path == "/api/v1/status" && r.method == "GET") {
            std::lock_guard<std::mutex> lock(shared);
            return json(200, statusJson);
        }
        if (path == "/api/v1/metrics" && r.method == "GET") {
            std::lock_guard<std::mutex> lock(shared);
            return json(200, rendererJson);
        }
        if (path == "/api/v1/eye" && r.method == "POST") {
            if (options.mode != "mouse") return error(409, "mouse input is only accepted in mouse mode");
            try {
                const double u = std::stod(r.params.at("u")), v = std::stod(r.params.at("v"));
                if (!std::isfinite(u) || !std::isfinite(v)) return error(400, "u and v must be finite");
                std::lock_guard<std::mutex> lock(shared);
                mouse = std::make_pair(u, v);
            } catch (...) {
                return error(400, "u and v required");
            }
            return {204, "application/json", "", {}};
        }
        if (path == "/api/v1/playback" && r.method == "POST") {
            if (!playback) return error(409, "no media is loaded (start with --video or --audio)");
            if (!mediaReplay.empty()) return error(409, "playback follows the media log during a replay");
            try {
                bool audioChanged = false;
                if (r.params.count("action")) {
                    const std::string& a = r.params.at("action");
                    if (a == "play") playback->play();
                    else if (a == "pause") playback->pause();
                    else return error(400, "action must be play or pause");
                }
                if (r.params.count("seek_ms")) {
                    const double ms = std::stod(r.params.at("seek_ms"));
                    if (!std::isfinite(ms)) return error(400, "seek_ms must be finite");
                    playback->seek(int64_t(std::llround(ms * 1e6)));
                }
                if (r.params.count("loop")) playback->setLoop(r.params.at("loop") == "1" || r.params.at("loop") == "true");
                if (r.params.count("volume_db")) {
                    playback->setVolume(std::stod(r.params.at("volume_db")));
                    audioChanged = true;
                }
                if (r.params.count("mute")) {
                    playback->setMuted(r.params.at("mute") == "1" || r.params.at("mute") == "true");
                    audioChanged = true;
                }
                if (audioChanged) saveAudioSettings();
            } catch (const std::exception& e) {
                return error(400, e.what());
            }
            return {204, "application/json", "", {}};
        }
        if (path == "/api/v1/debug/decode-stall" && r.method == "POST") {
            if (!options.testHooks || !playback) return error(404, "no such resource");
            const bool on = r.params.count("on") && r.params.at("on") == "1";
            if (on) {
                std::lock_guard<std::mutex> lock(stallMutex);
                stallDecode = true;
            } else releaseStall();
            return {204, "application/json", "", {}};
        }
        if (path == "/api/v1/tracking/reset" && r.method == "POST") {
            if (options.mode != "camera") return error(409, "tracking reset is only available in camera mode");
            trackingReset = true;
            return {204, "application/json", "", {}};
        }
        if (path.rfind("/api/v1/viewport/", 0) == 0 && r.method == "POST") {
            const std::string id = path.substr(17);
            try {
                const double w = std::stod(r.params.at("width")), h = std::stod(r.params.at("height")), dpr = std::stod(r.params.at("dpr"));
                if (!(w > 0 && h > 0 && dpr > 0) || !std::isfinite(w + h + dpr)) return error(400, "invalid viewport");
                std::lock_guard<std::mutex> lock(shared);
                if (!knownSurfaces.count(id)) return error(404, "unknown surface " + id);
                auto& v = viewports[id];
                if (v.width != w || v.height != h || v.dpr != dpr) {
                    v.width = w;
                    v.height = h;
                    v.dpr = dpr;
                    ++v.generation; // a changed image rectangle needs a size check (SPEC 8.5)
                }
            } catch (...) {
                return error(400, "width, height and dpr required");
            }
            return {204, "application/json", "", {}};
        }
        return error(r.method == "GET" || r.method == "POST" ? 404 : 405, "no such resource");
    }

    int run() {
        loadConfiguration();
        startedNs = nowNs();
        PublisherLimits limits;
        limits.jpegQuality = runtime.jpegQuality;
        limits.workers = runtime.encoderWorkers;
        limits.maxBuilding = runtime.maxBuildingFrameSets;
        limits.maxRetained = runtime.maxRetainedFrameSets;
        limits.deadlineNs = runtime.frameSetDeadlineNs();
        limits.maxRetainedBytes = runtime.maxRetainedJpegBytes;
        const auto cpus = resolveEncoderCpus(runtime.encoderCpus);
        limits.encoderCpus = cpus.first;
        encoderCpusText = cpus.first.empty() ? cpus.second : cpuText(cpus.first) + " (" + cpus.second + ")";
        auto pool = std::make_shared<PixelBufferPool>();
        publisher = std::make_unique<FrameSetPublisher>(limits, FrameSetPublisher::Encoder{}, pool);
        publisher->setCurrentGeneration(surfaceSetGeneration);
        renderer = std::make_unique<RasterSceneRenderer>(runtime);
        renderer->setBufferPool(pool);
        renderer->configure(screens, surfaceSetGeneration);
        rendererVendor = renderer->glVendor();
        rendererName = renderer->glRenderer();
        rendererVersion = renderer->glVersion();
        rendererSoftware = renderer->softwareRenderer();
        startPlayback();
        makeProvider();
        if (!options.recordDir.empty()) {
            std::filesystem::create_directories(options.recordDir);
            renderLog = std::make_unique<RenderEyeLog>((std::filesystem::path(options.recordDir) / "render-eye.csv").string());
            if (playback) mediaLog = std::make_unique<MediaLog>((std::filesystem::path(options.recordDir) / "media.csv").string());
            if (options.mode == "camera")
                landmarkLog = std::make_unique<LandmarkLog>((std::filesystem::path(options.recordDir) / "landmarks.csv").string());
        }
        if (!options.outputDir.empty()) {
            std::filesystem::create_directories(options.outputDir);
            manifests.open(std::filesystem::path(options.outputDir) / "manifests.jsonl");
        }
        if (options.mode == "camera") startCamera();
        lastEye = provider->last();
        {
            // The API answers with a real status from the first request on.
            const std::string status = statusSnapshot(), metrics = metricsSnapshot(nowNs());
            std::lock_guard<std::mutex> lock(shared);
            statusJson = status;
            rendererJson = metrics;
        }
        if (options.serve) {
            http = std::make_unique<HttpServer>([this](const HttpRequest& r) { return handle(r); }, runtime.maxHttpConnections,
                                                runtime.httpSendTimeoutMs);
            http->start(uint16_t(runtime.port));
            std::cout << "madoverse-window: listening on http://127.0.0.1:" << http->port() << "/ (mode " << options.mode << ", "
                      << rendererName << ")" << std::endl;
        }
        const int64_t period = runtime.renderPeriodNs();
        int64_t next = nowNs();
        while (!gStop.load()) {
            if (gReload.exchange(false)) reload();
            int64_t now = nowNs();
            if (now >= next - period / 2 && now < next) prepareMedia(next);
            if (now >= next) {
                cycle(now, next);
                next += period;
                if (now - next > period) next = now + period; // never burst to catch up
                if (options.frames > 0 && cycles >= uint64_t(options.frames)) break;
            }
            collect(false);
            now = nowNs();
            publisher->expire(now);
            recordPublished(now);
            rendererCounters = renderer->counters();
            if (now - lastSnapshotNs >= 100'000'000) {
                // Status and metrics are rebuilt every 100 ms, not every loop pass: building them
                // takes the publisher lock and would delay publication.
                lastSnapshotNs = now;
                const std::string status = statusSnapshot(), metrics = metricsSnapshot(now);
                std::lock_guard<std::mutex> lock(shared);
                statusJson = status;
                rendererJson = metrics;
            }
            std::this_thread::sleep_for(std::chrono::nanoseconds(std::clamp<int64_t>(next - nowNs(), 0, 1'000'000)));
        }
        // Finish the work already submitted, then publish what completes.
        collect(true);
        const int64_t until = nowNs() + 1'000'000'000;
        while (nowNs() < until && publisher->stats().building > 0) {
            publisher->expire(nowNs());
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        recordPublished(nowNs());
        writeOutput();
        if (http) http->stop();
        if (camera) camera->stop();
        releaseStall();
        playback.reset(); // joins the decoder and closes the audio device
        return 0;
    }
};

WindowApp::WindowApp(WindowOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}
WindowApp::~WindowApp() = default;
int WindowApp::run() { return impl_->run(); }

} // namespace madoverse
