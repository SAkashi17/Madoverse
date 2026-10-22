#include "madoverse/window_app.hpp"

#include "madoverse/frameset.hpp"
#include "madoverse/http.hpp"
#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/playback.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/studio_relay.hpp"
#include "madoverse/tracking.hpp"
#include "madoverse/viewpoint.hpp"
#include "portal/geometry.hpp"
#include "portal/tracking.hpp"

#include <opencv2/core.hpp>

#include <malloc.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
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

// 128 random bits from the OS for the session token (SPEC 7.2).
std::string randomToken() {
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    unsigned char bytes[16];
    if (!urandom.read(reinterpret_cast<char*>(bytes), sizeof(bytes))) throw std::runtime_error("cannot read /dev/urandom for the session token");
    std::ostringstream out;
    for (unsigned char b : bytes) out << std::hex << std::setw(2) << std::setfill('0') << int(b);
    return out.str();
}

std::string stateFilePath() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const std::string base = state && *state ? std::string(state) : expandHome("~/.local/state");
    return (std::filesystem::path(base) / "madoverse" / "window-state.json").string();
}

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

// The timeline of a pack whose only time-dependent content is procedural motion: 100 days, so the
// clock does not wrap in practice (motion phases are evaluated in double precision, SPEC 12.7).
constexpr int64_t kClockOnlyTimelineNs = 100LL * 86400 * 1'000'000'000;

// What to show next: the built-in scene, a library pack, a pack directory, or a single video.
struct SceneRequest {
    enum Kind { builtin, library, path, video } kind = builtin;
    std::string packId, directory, videoPath, audioPath;
    uint64_t version = 0, id = 0;
};

// A scene ready to commit: everything loaded, checked and decoded up to its first pictures.
struct Incoming {
    SceneRequest request;
    std::shared_ptr<const PackManifest> pack;          // null: foundation_lab
    std::shared_ptr<const PreparedScene> scene;        // null: foundation_lab
    std::shared_ptr<PlaybackSession> playback;         // may be null
    std::vector<PackIssue> warnings;
    ZModeChoice zChoice{ZAxisMode::tracked, "builtin"}; // SPEC 10.6, decided while preparing
};

} // namespace

void requestWindowStop() { gStop.store(true); }
void requestWindowReload() { gReload.store(true); }

struct WindowApp::Impl {
    WindowOptions options;
    RuntimeConfig runtime;
    std::optional<double> viewerZRef;                  // viewer.json eye_z_ref_m (SPEC 10.6)
    std::optional<TrackingRange> trackingRange;        // viewer.json, this camera configuration (SPEC 10.5; camera mode)
    portal::TrackingConfig trackingConfig;             // states and One Euro (--tracking-config; SPEC 10.4 tuning)
    Screens screens;
    uint64_t surfaceSetGeneration = 1, layoutGeneration = 1, calibrationGeneration = 1;
    EyeBox manualVolume{};
    std::unique_ptr<FrameSetPublisher> publisher;
    std::unique_ptr<HttpServer> http;
    std::unique_ptr<StudioRelay> studio; // /studio/api/v1 relay (with --serve)
    std::thread studioProbe;
    std::mutex studioProbeMutex;
    std::condition_variable studioProbeCv;
    bool stopStudioProbe = false;
    std::unique_ptr<RasterSceneRenderer> renderer;
    std::unique_ptr<EyeProvider> provider;
    std::unique_ptr<RenderEyeLog> renderLog;
    std::vector<RenderEye> replay;
    size_t replayIndex = 0;
    std::unique_ptr<portal::CameraTracker> camera; // replaced by the supervisor after a disconnection (cameraPtrMutex)
    portal::CameraTrackerOptions cameraOptions;
    std::mutex cameraPtrMutex;
    std::thread cameraSupervisor;
    std::atomic<bool> stopCameraSupervisor{false};
    std::string cameraState = "off", cameraLastError;       // off | running | reconnecting (cameraPtrMutex)
    uint64_t cameraLosses = 0, cameraReconnects = 0, cameraAttempts = 0;
    // Short notices for the windows (SPEC 14.1): shown for a few seconds in every frame set.
    std::mutex noticeMutex;
    std::string noticeText;
    int64_t noticeUntilNs = 0;
    uint64_t noticeCount = 0;
    std::set<std::string> seenReady, seenDecide;            // Studio jobs already announced (probe thread)
    bool attentionPrimed = false;
    std::unique_ptr<LandmarkLog> landmarkLog;
    int64_t startedNs = 0, lastSnapshotNs = 0;
    std::string encoderCpusText, sessionToken, libraryDir;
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
    std::vector<RenderedSurface> lastRaw;

    // ---- the active scene (render thread writes; HTTP threads read under sceneMutex) ----------
    mutable std::mutex sceneMutex;
    std::shared_ptr<const PackManifest> activePack;    // null: foundation_lab
    std::shared_ptr<const PreparedScene> activeScene;  // null: foundation_lab
    ZModeChoice sceneZ{ZAxisMode::tracked, "builtin"}; // the active scene's depth-axis mode (render thread)
    std::shared_ptr<PlaybackSession> playback;         // the active scene's clock, videos and audio
    SceneRequest activeRequest;
    uint64_t sceneCommits = 0, contentEpochBase = 0, lastContentEpoch = 1;
    std::vector<PackIssue> activeWarnings;
    // Transition state (render thread).
    enum class Phase { idle, fadingOut, fadingIn } phase = Phase::idle;
    int64_t phaseStartNs = 0;
    int64_t buildSlot = -1; // the render slot whose period last gave the incoming scene a build slice
    std::unique_ptr<Incoming> incoming;
    // Preparation in the background (one at a time; the latest request wins).
    std::thread preparer;
    std::condition_variable prepareCv;
    std::optional<SceneRequest> requested;
    std::unique_ptr<Incoming> ready;
    bool preparing = false, stopPreparer = false;
    uint64_t nextRequestId = 1;
    std::string lastActivationError, pendingDescription;
    std::vector<std::thread> cleanup;                  // retired sessions are closed off the render thread

    // Media.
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
    Screens screensForChecks;
    std::optional<std::pair<double, double>> mouse;
    // POST /api/v1/viewpoint, applied by the render thread.
    struct ViewpointChange {
        std::optional<std::string> zMode;
        std::optional<std::array<double, 3>> gain;
        std::optional<double> edgeDim;
    };
    std::optional<ViewpointChange> pendingViewpoint;
    std::atomic<bool> trackingReset{false}, trackingEnabled{true};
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
        // Also on an exception from run(): decoder threads may be held by the stall hook, whose
        // mutex and condition variable would otherwise be destroyed before the sessions.
        if (http) http->stop();
        stopBackground();
        releaseStall();
        playback.reset();
        incoming.reset();
        ready.reset();
        for (auto& t : cleanup)
            if (t.joinable()) t.join();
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
        const int sources = int(!options.videoPath.empty() || !options.audioPath.empty()) + int(!options.packDir.empty()) + int(!options.scene.empty());
        if (sources > 1) throw std::runtime_error("choose one of --video/--audio, --pack and --scene");
        if (!options.mediaReplayPath.empty()) {
            if (options.mode != "replay") throw std::runtime_error("--media-replay needs --mode replay");
            if (options.videoPath.empty() && options.packDir.empty() && options.scene.empty())
                throw std::runtime_error("--media-replay needs the recorded --video, --pack or --scene");
            mediaReplay = readMediaLog(options.mediaReplayPath);
            if (mediaReplay.size() != replay.size())
                throw std::runtime_error("media log and render-eye log differ in length (" + std::to_string(mediaReplay.size()) + " vs " +
                                         std::to_string(replay.size()) + " cycles)");
        }
        libraryDir = expandHome(!options.libraryDir.empty() ? options.libraryDir : runtime.libraryDir);
        if (!options.viewerPath.empty()) {
            const ViewerConfig viewer = loadViewerConfig(options.viewerPath);
            viewerZRef = viewer.eyeZRefM;
            // The range measured with this camera configuration (none: no boundary to move to).
            if (options.mode == "camera")
                if (const TrackingRange* r = findTrackingRange(viewer, cameraConfigurationKey(loadCamerasConfig(options.camerasPath))))
                    trackingRange = *r;
        }
        if (!options.trackingConfigPath.empty()) trackingConfig = portal::loadTrackingConfig(options.trackingConfigPath);
        if (options.webRoot.empty()) options.webRoot = std::string(PORTAL_RESOURCE_ROOT) + "/web";
        rememberSurfaces();
    }

    void rememberSurfaces() {
        std::lock_guard<std::mutex> lock(shared);
        knownSurfaces.clear();
        for (const auto& s : screens.layout.surfaces) knownSurfaces.insert(s.id);
        screensForChecks = screens;
    }

    // SPEC 10.6: the runtime setting wins over the scene; auto follows the scene.
    ZAxisMode effectiveZMode() const { return runtime.eyeZMode == "auto" ? sceneZ.mode : zAxisModeFromString(runtime.eyeZMode); }

    void makeProvider() {
        EyeProviderConfig config;
        config.tracking = trackingConfig;
        config.zMode = effectiveZMode();
        config.eyeZRefM = viewerZRef;
        config.gain = runtime.viewpointGain;
        config.edgeDim = runtime.edgeDim;
        if (trackingRange) config.trackingRange = trackingRange->box;
        config.extrapolationCapNs = int64_t(std::llround(runtime.renderTimeExtrapolationMs * 1e6));
        provider = std::make_unique<EyeProvider>(screens, config);
        if (activePack) provider->setMaterialVolumes({activePack->supportedEyeVolume});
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
        o.decodeScale = primary->decodeScale;
        o.requestedFps = primary->fps;
        o.pixelFormat = primary->pixelFormat;
        o.exposureMode = primary->exposure;
        o.exposureAbsolute = primary->exposureAbsolute;
        o.keepFrameRate = primary->keepFrameRate;
        o.detectInterval = primary->detectInterval;
        o.warmStartPose = primary->warmStartPose;
        o.modelPath = options.modelPath;
        o.modelManifestPath = options.modelManifestPath;
        o.calibrationPath = primary->trackingCalibration;
        o.referenceEye = screens.layout.referenceEye;
        o.tracking = trackingConfig;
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
                    l.visibleMask = 0;
                    for (int k = 0; k < 5; ++k) l.visibleMask |= uint8_t(candidates[i].landmarkVisible[size_t(k)] ? 1 << k : 0);
                    l.fromFlow = candidates[i].landmarksFromFlow;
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
        cameraOptions = o;
        try {
            auto tracker = std::make_unique<portal::CameraTracker>(o);
            tracker->start();
            std::lock_guard<std::mutex> lock(cameraPtrMutex);
            camera = std::move(tracker);
            cameraState = "running";
        } catch (const std::exception& e) {
            // An unplugged camera is waited for (SPEC 14.5); anything else is a setup error.
            if (std::filesystem::exists(o.device)) throw;
            {
                std::lock_guard<std::mutex> lock(cameraPtrMutex);
                cameraState = "reconnecting";
                cameraLastError = e.what();
                ++cameraLosses;
            }
            notify("カメラが見つかりません。接続を待っています");
        }
        startCameraSupervisor();
    }

    void notify(const std::string& text) {
        std::lock_guard<std::mutex> lock(noticeMutex);
        noticeText = text;
        noticeUntilNs = nowNs() + 6'000'000'000;
        ++noticeCount;
    }
    std::string currentNotice(int64_t now) {
        std::lock_guard<std::mutex> lock(noticeMutex);
        return now < noticeUntilNs ? noticeText : std::string();
    }

    // SPEC 14.5: a camera that stops (unplugged, failed) is opened again every 3 s; meanwhile the
    // eye holds and then waits as when the face is lost.
    void startCameraSupervisor() {
        cameraSupervisor = std::thread([this] {
            int64_t lastAttempt = 0;
            while (!stopCameraSupervisor) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                bool down = false;
                {
                    std::lock_guard<std::mutex> lock(cameraPtrMutex);
                    down = !camera || camera->failed();
                    if (down && cameraState == "running") {
                        cameraState = "reconnecting";
                        cameraLastError = camera ? camera->metrics().diagnostic : "camera stopped";
                        ++cameraLosses;
                        notify("カメラが切断されました。再接続しています");
                    }
                }
                const int64_t now = nowNs();
                if (!down || now - lastAttempt < 3'000'000'000) continue;
                lastAttempt = now;
                std::unique_ptr<portal::CameraTracker> old;
                {
                    std::lock_guard<std::mutex> lock(cameraPtrMutex);
                    old = std::move(camera);
                    ++cameraAttempts;
                }
                if (old) old->stop();
                old.reset();
                try {
                    auto tracker = std::make_unique<portal::CameraTracker>(cameraOptions);
                    tracker->start();
                    std::lock_guard<std::mutex> lock(cameraPtrMutex);
                    camera = std::move(tracker);
                    cameraState = "running";
                    ++cameraReconnects;
                    notify("カメラにつながりました");
                } catch (const std::exception& e) {
                    std::lock_guard<std::mutex> lock(cameraPtrMutex);
                    cameraLastError = e.what();
                }
            }
        });
    }

    // ---- scenes: preparation ------------------------------------------------------------------
    PlaybackOptions mediaOptions() {
        PlaybackOptions o;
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
        return o;
    }

    // Loads, checks and decodes a scene up to its first pictures. Runs off the render thread
    // (except at startup); throws with the reason when the scene cannot be shown.
    std::unique_ptr<Incoming> prepareIncoming(const SceneRequest& request) {
        auto in = std::make_unique<Incoming>();
        in->request = request;
        if (request.kind == SceneRequest::builtin) return in;
        Screens checkScreens;
        {
            std::lock_guard<std::mutex> lock(shared);
            checkScreens = screensForChecks;
        }
        if (request.kind == SceneRequest::video) {
            PlaybackOptions o = mediaOptions();
            if (!request.videoPath.empty()) o.videos.push_back({"video", request.videoPath});
            o.audioPath = request.audioPath;
            in->playback = std::make_shared<PlaybackSession>(o);
            if (in->playback->hasVideo()) {
                if (!in->playback->waitFirstFrames(5000)) throw std::runtime_error("the first picture of " + request.videoPath + " was not decoded");
                const VideoInfo& v = *in->playback->firstVideo();
                auto pack = std::make_shared<PackManifest>(planarVideoPack(checkScreens, request.videoPath, v.displayAspect, request.audioPath,
                                                                           in->playback->durationNs(), options.loop, options.videoPlaneDistanceM,
                                                                           options.videoPlaneFill));
                in->scene = std::make_shared<PreparedScene>(prepareScene(*pack, in->playback->videoInfos()));
                in->pack = pack;
            }
            return in;
        }
        const std::string dir = request.directory;
        auto pack = std::make_shared<PackManifest>(loadPackManifest(dir));
        if (request.kind == SceneRequest::library && (pack->id != request.packId || pack->version != request.version))
            throw std::runtime_error("manifest id/version differ from the library entry");
        if (request.kind == SceneRequest::library) pack->switches = readPackSwitches(std::filesystem::path(dir).parent_path().string());
        const PackCheck check = checkPackContent(*pack, &checkScreens);
        std::string errors;
        for (const auto& i : check.issues) {
            if (i.severity == "error") errors += (errors.empty() ? "" : "; ") + i.where + ": " + i.message;
            else in->warnings.push_back(i);
        }
        if (!errors.empty()) throw std::runtime_error("pack " + pack->id + " failed its checks: " + errors);
        PlaybackOptions o = mediaOptions();
        for (const auto& a : pack->assets) {
            const std::string file = (std::filesystem::path(pack->directory) / a.path).string();
            if (a.kind == "video") o.videos.push_back({a.id, file});
            if (a.kind == "audio" && pack->soundFile.empty()) o.audioPath = file;
        }
        // sound.json (SPEC 6.8, F56): its assets decoded once, mixed on the content clock.
        if (!pack->soundFile.empty()) {
            const auto path = [&](const std::string& rel) { return (std::filesystem::path(pack->directory) / rel).string(); };
            SoundSpec spec = loadSound(path(pack->soundFile));
            for (auto& b : spec.beds) // the user's On/Off from the library (SPEC 5.9)
                if (const auto sw = pack->switches.find(b.id); sw != pack->switches.end()) b.enabled = sw->second;
            for (auto& s : spec.points)
                if (const auto sw = pack->switches.find(s.id); sw != pack->switches.end()) s.enabled = sw->second;
            std::shared_ptr<const MotionSpec> motion;
            if (!pack->motionFile.empty()) {
                MotionSpec m = loadMotion(path(pack->motionFile));
                for (auto& e : m.effects) // switched-off birds make no calls
                    if (const auto sw = pack->switches.find(e.id); sw != pack->switches.end()) e.enabled = sw->second;
                motion = std::make_shared<const MotionSpec>(std::move(m));
            }
            std::map<std::string, std::shared_ptr<const AudioClip>> clips;
            uint64_t budget = runtime.maxMediaCpuBytes / 2;
            for (const auto& a : pack->assets)
                if (a.kind == "audio") {
                    auto clip = std::make_shared<const AudioClip>(loadAudioClip(path(a.path), 48000, budget));
                    budget -= std::min<uint64_t>(budget, clip->samples.size() * sizeof(float));
                    clips[a.id] = clip;
                }
            o.sound = std::make_shared<const SoundScene>(spec, clips, motion, pack->toWorld({0, 0, 0}), soundViewOf(checkScreens));
        }
        o.durationNs = pack->durationNs;
        o.loop = pack->loop && options.loop;
        o.loopTrimLastFrame = pack->loopTrimLastFrame;
        // A pack with procedural motion and no media still needs a running clock (SPEC F55).
        const bool clockOnly = o.videos.empty() && o.audioPath.empty() && (!pack->motionFile.empty() || o.sound);
        if (clockOnly && o.durationNs <= 0) {
            o.durationNs = kClockOnlyTimelineNs;
            o.loop = true;
        }
        if (!o.videos.empty() || !o.audioPath.empty() || clockOnly) {
            in->playback = std::make_shared<PlaybackSession>(o);
            if (!in->playback->waitFirstFrames(5000)) throw std::runtime_error("the first pictures of " + pack->id + " were not decoded");
        }
        in->scene = std::make_shared<PreparedScene>(prepareScene(*pack, in->playback ? in->playback->videoInfos() : std::map<std::string, VideoInfo>{}));
        in->pack = pack;
        return in;
    }

    void startBackground() {
        preparer = std::thread([this] {
            for (;;) {
                SceneRequest request;
                {
                    std::unique_lock<std::mutex> lock(sceneMutex);
                    prepareCv.wait(lock, [this] { return stopPreparer || requested; });
                    if (stopPreparer) return;
                    request = *requested;
                    requested.reset();
                    preparing = true;
                }
                std::unique_ptr<Incoming> result;
                std::string failure;
                try {
                    result = prepareIncoming(request);
                    Screens checkScreens;
                    {
                        std::lock_guard<std::mutex> lock(shared);
                        checkScreens = screensForChecks;
                    }
                    result->zChoice = chooseZMode(result->pack.get(), result->scene.get(), checkScreens);
                } catch (const std::exception& e) {
                    failure = e.what();
                }
                std::unique_ptr<Incoming> dropped;
                {
                    std::lock_guard<std::mutex> lock(sceneMutex);
                    preparing = false;
                    if (!failure.empty()) {
                        lastActivationError = failure; // the current scene stays (SPEC 11.4, 14.5)
                        notify("風景を開けませんでした。今の風景を続けます（理由はコントロールに出ます）");
                        pendingDescription.clear();
                    } else if (requested) {
                        dropped = std::move(result); // a newer request arrived meanwhile: prepare that one
                    } else {
                        dropped = std::move(ready);
                        ready = std::move(result);
                    }
                }
                retire(std::move(dropped));
                malloc_trim(0); // the previous scene's images and meshes, released while preparing this one
            }
        });
    }

    void stopBackground() {
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            stopPreparer = true;
        }
        prepareCv.notify_all();
        if (preparer.joinable()) preparer.join();
        {
            std::lock_guard<std::mutex> lock(studioProbeMutex);
            stopStudioProbe = true;
        }
        studioProbeCv.notify_all();
        if (studioProbe.joinable()) studioProbe.join();
    }

    // Whether the Studio answers, every 5 s on its own thread (the status page shows it; the
    // control page disables import and library edits while it is down).
    void startStudioProbe() {
        studioProbe = std::thread([this] {
            std::unique_lock<std::mutex> lock(studioProbeMutex);
            while (!stopStudioProbe) {
                lock.unlock();
                if (studio->probe()) {
                    // A finished import or a question waiting is announced once (SPEC 14.1).
                    const StudioAttention a = studio->attention();
                    const std::set<std::string> ready(a.ready.begin(), a.ready.end()), decide(a.decide.begin(), a.decide.end());
                    if (attentionPrimed) {
                        for (const auto& id : ready)
                            if (!seenReady.count(id)) notify("取込が終わりました。コントロールでプレビューを確認できます");
                        for (const auto& id : decide)
                            if (!seenDecide.count(id)) notify("取込で確認が必要です。コントロールを開いてください");
                    }
                    seenReady = ready;
                    seenDecide = decide;
                    attentionPrimed = true;
                }
                lock.lock();
                studioProbeCv.wait_for(lock, std::chrono::seconds(5), [this] { return stopStudioProbe; });
            }
        });
    }

    void retire(std::unique_ptr<Incoming> in) {
        if (in) retire(std::move(in->playback));
    }
    void retire(std::shared_ptr<PlaybackSession> session) {
        if (!session) return;
        // Closing decoders and the audio device can take tens of ms: not on the render thread.
        cleanup.emplace_back([s = std::move(session)]() mutable {
            s.reset();
            malloc_trim(0); // give the freed decoder and audio buffers back (M11: RSS stays near the scenes in use)
        });
        if (cleanup.size() > 8) {
            for (auto& t : cleanup)
                if (t.joinable()) t.join();
            cleanup.clear();
        }
    }

    uint64_t request(SceneRequest r) {
        std::lock_guard<std::mutex> lock(sceneMutex);
        r.id = nextRequestId++;
        pendingDescription = r.kind == SceneRequest::builtin ? "foundation_lab" : r.packId + "@" + std::to_string(r.version);
        requested = r;
        prepareCv.notify_all();
        return r.id;
    }

    std::shared_ptr<PlaybackSession> activePlayback() const {
        std::lock_guard<std::mutex> lock(sceneMutex);
        return playback;
    }

    // ---- scenes: transition on the render thread ------------------------------------------------
    double fadeNs() const { return runtime.sceneTransition == "none" ? 0.0 : 250'000'000.0; }

    double fadeAt(int64_t now) const {
        if (phase == Phase::idle || fadeNs() == 0) return 1;
        const double t = std::clamp(double(now - phaseStartNs) / fadeNs(), 0.0, 1.0);
        return phase == Phase::fadingOut ? 1 - t : t;
    }

    void commit(int64_t now) {
        collect(true); // publish what is in flight before the old scene's resources go
        renderer->commitScene();
        std::shared_ptr<PlaybackSession> old;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            old = std::move(playback);
            playback = incoming->playback;
            activePack = incoming->pack;
            activeScene = incoming->scene;
            activeRequest = incoming->request;
            activeWarnings = incoming->warnings;
            ++sceneCommits;
            pendingDescription.clear();
            lastActivationError.clear();
        }
        retire(std::move(old));
        contentEpochBase = lastContentEpoch; // the next scene's epochs continue after the last one used
        prepared.reset();
        provider->setMaterialVolumes(activePack ? std::vector<EyeBox>{activePack->supportedEyeVolume} : std::vector<EyeBox>{});
        // The new scene's depth-axis mode: at once while the picture is black, else over 0.5 s.
        sceneZ = incoming->zChoice;
        provider->setZMode(effectiveZMode(), now, fadeNs() > 0);
        if (playback) playback->setAudioTransition(0, 0);
        if (playback) playback->setAudioTransition(1, fadeNs() / 1e6);
        if (incoming->request.kind == SceneRequest::library) saveLastScene(incoming->request);
        incoming.reset();
        phase = fadeNs() > 0 ? Phase::fadingIn : Phase::idle;
        phaseStartNs = now;
        lastSnapshotNs = 0;
    }

    // Starts, builds and finishes scene changes, on every pass of the render loop. Building runs in
    // the idle part of a period, up to 4 ms at a time. A period without one (the render cycle takes
    // longer than the period: software rendering on a busy host, or more than the GPU can draw)
    // still gives it one 2 ms slice, so a change always finishes (M12: without that slice it waited
    // forever, and a scene that was ready was never even started).
    void advanceScene(int64_t now, int64_t next) {
        if (phase == Phase::idle && !incoming) {
            std::unique_ptr<Incoming> take;
            {
                std::lock_guard<std::mutex> lock(sceneMutex);
                take = std::move(ready);
            }
            if (take) {
                try {
                    renderer->beginScene(take->scene);
                    incoming = std::move(take);
                    phase = Phase::fadingOut;
                    phaseStartNs = now;
                    if (auto p = activePlayback()) p->setAudioTransition(0, fadeNs() / 1e6);
                } catch (const std::exception& e) {
                    std::lock_guard<std::mutex> lock(sceneMutex);
                    lastActivationError = e.what();
                    pendingDescription.clear();
                    take->playback.reset();
                    notify("風景を開けませんでした。今の風景を続けます（理由はコントロールに出ます）");
                }
                if (take) retire(std::move(take));
            }
        }
        if (phase == Phase::fadingOut && incoming) {
            bool built = !renderer->scenePending();
            const int64_t room = next - now - 3'000'000;
            const int64_t budget = room > 500'000 ? std::min<int64_t>(room, 4'000'000) : buildSlot != next ? 2'000'000 : 0;
            if (!built && budget > 0) {
                buildSlot = next;
                try {
                    built = renderer->buildScene(budget);
                } catch (const std::exception& e) {
                    // GPU upload failed: keep the old scene and fade back in.
                    {
                        std::lock_guard<std::mutex> lock(sceneMutex);
                        lastActivationError = e.what();
                        pendingDescription.clear();
                    }
                    notify("風景を開けませんでした。今の風景を続けます（理由はコントロールに出ます）");
                    renderer->abortScene();
                    retire(std::move(incoming));
                    if (auto p = activePlayback()) p->setAudioTransition(1, fadeNs() / 1e6);
                    const double level = fadeAt(now); // fade back in from the level reached
                    phase = Phase::fadingIn;
                    phaseStartNs = now - int64_t(level * fadeNs());
                    return;
                }
            }
            if (built && double(now - phaseStartNs) >= fadeNs()) commit(now);
        } else if (phase == Phase::fadingIn && double(now - phaseStartNs) >= fadeNs()) phase = Phase::idle;
    }

    // Startup: prepare, build and commit at once (no fade).
    void activateNow(const SceneRequest& r) {
        incoming = prepareIncoming(r);
        renderer->beginScene(incoming->scene);
        while (!renderer->buildScene(1'000'000'000)) {
        }
        const auto saveFade = runtime.sceneTransition;
        runtime.sceneTransition = "none";
        commit(nowNs());
        runtime.sceneTransition = saveFade;
    }

    void saveLastScene(const SceneRequest& r) {
        try {
            const std::filesystem::path path = stateFilePath();
            std::filesystem::create_directories(path.parent_path());
            portal::writeFileAtomically(path.string(), "{\"schema_version\":1,\"last_scene\":{\"pack_id\":" + jsonQuote(r.packId) +
                                                           ",\"version\":" + std::to_string(r.version) + "}}\n");
        } catch (const std::exception&) {
            // Remembering the last scene is a convenience; failing to write it changes nothing shown.
        }
    }

    std::optional<SceneRequest> startupRequest(std::string& note) {
        SceneRequest r;
        if (!options.videoPath.empty() || !options.audioPath.empty()) {
            r.kind = SceneRequest::video;
            r.videoPath = options.videoPath;
            r.audioPath = options.audioPath;
            r.packId = options.videoPath.empty() ? "foundation_lab" : "video_plane";
            return r;
        }
        if (!options.packDir.empty()) {
            r.kind = SceneRequest::path;
            r.directory = options.packDir;
            r.packId = std::filesystem::path(options.packDir).filename().string();
            return r;
        }
        std::string id = options.scene;
        uint64_t version = 0;
        bool explicitScene = !id.empty();
        if (!explicitScene) {
            if (runtime.startupScene == "none") return std::nullopt;
            if (runtime.startupScene == "last_used") {
                try {
                    const Json state = Json::parse(readFile(stateFilePath()));
                    const Json* last = state.find("last_scene");
                    if (last && last->isObject()) {
                        id = last->find("pack_id")->string();
                        version = uint64_t(last->find("version")->number());
                    }
                } catch (const std::exception&) {
                    return std::nullopt; // nothing remembered yet
                }
            } else id = runtime.startupScene;
        }
        if (id.empty()) return std::nullopt;
        if (const auto at = id.find('@'); at != std::string::npos) {
            version = std::stoull(id.substr(at + 1));
            id = id.substr(0, at);
        }
        if (id == "foundation_lab") return std::nullopt;
        const auto entry = findLibraryPack(libraryDir, id, version);
        if (!entry || !entry->problem.empty()) {
            const std::string why = !entry ? "not in the library " + libraryDir : entry->problem;
            if (explicitScene) throw std::runtime_error("scene " + id + ": " + why);
            note = "startup scene " + id + " skipped: " + why;
            return std::nullopt;
        }
        r.kind = SceneRequest::library;
        r.packId = entry->packId;
        r.version = entry->version;
        r.directory = entry->directory;
        return r;
    }

    // ---- media --------------------------------------------------------------------------------
    void releaseStall() {
        {
            std::lock_guard<std::mutex> lock(stallMutex);
            stallDecode = false;
        }
        stallCv.notify_all();
    }

    // Volume and mute are normal operations kept in runtime.json (SPEC 11.3).
    void saveAudioSettings(const PlaybackSession& p) {
        if (options.runtimePath.empty()) return;
        std::lock_guard<std::mutex> lock(runtimeSaveMutex);
        try {
            RuntimeConfig saved = loadRuntimeConfig(options.runtimePath);
            saved.audioVolumeDb = p.volumeDb();
            saved.audioMuted = p.muted();
            saveRuntimeConfig(saved, options.runtimePath);
            runtime.audioVolumeDb = saved.audioVolumeDb; // the next scene starts at the same level
            runtime.audioMuted = saved.audioMuted;
            ++runtimeSaves;
            runtimeSaveError.clear();
        } catch (const std::exception& e) {
            runtimeSaveError = e.what();
        }
    }

    // Half a period before a cycle the render thread is idle: sample the media for that cycle's
    // slot and upload new pictures then, keeping uploads out of the cycle-to-publish path.
    void prepareMedia(int64_t slot) {
        if (!playback || !mediaReplay.empty() || (prepared && prepared->first == slot)) return;
        MediaSample m = mediaFor(slot);
        renderer->uploadVideos(m.frames);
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
            m.frames.clear();
            m.assets.clear();
        }
        playback->noteReplayed(m);
        return m;
    }

    // ---- eye --------------------------------------------------------------------------------
    RenderEye eyeFor(int64_t now) {
        std::optional<ViewpointChange> change;
        {
            std::lock_guard<std::mutex> lock(shared);
            change.swap(pendingViewpoint);
        }
        if (change && provider) {
            if (change->zMode) {
                runtime.eyeZMode = *change->zMode;
                provider->setZMode(effectiveZMode(), now, false); // the user's change: z moves over 0.5 s
            }
            if (change->gain) {
                runtime.viewpointGain = *change->gain;
                provider->setGain(runtime.viewpointGain);
            }
            if (change->edgeDim) {
                runtime.edgeDim = *change->edgeDim;
                provider->setEdgeDim(runtime.edgeDim);
            }
        }
        if (options.mode == "replay") {
            const int64_t elapsed = now - startedNs;
            while (replayIndex + 1 < replay.size() && replay[replayIndex + 1].renderNs - replay.front().renderNs <= elapsed) ++replayIndex;
            return replay[replayIndex]; // exactly the logged render eye (SPEC 17.3)
        }
        if (!trackingEnabled.load()) {
            // Tracking off: everyone sees the common reference eye; inputs are dropped (SPEC 14.1).
            if (options.mode == "camera") {
                std::lock_guard<std::mutex> lock(cameraMutex);
                cameraQueue.clear();
            }
            provider->setManualEye(screens.layout.referenceEye, EyeSource::reference, now, true);
            return provider->frame(now);
        }
        // --eye is the exact diagnostic eye (geometry checks): no depth-axis rule.
        if (options.mode == "fixed") provider->setManualEye(*options.fixedEye, EyeSource::mouse, now, true);
        else if (options.mode == "trajectory") provider->setManualEye(trajectoryEye(manualVolume, double(now - startedNs) * 1e-9), EyeSource::trajectory, now);
        else if (options.mode == "mouse") {
            std::optional<std::pair<double, double>> m;
            {
                std::lock_guard<std::mutex> lock(shared);
                m = mouse;
            }
            if (m) provider->setManualEye(mouseEye(manualVolume, m->first, m->second), EyeSource::mouse, now);
        } else if (options.mode == "camera") {
            provider->clearManualEye();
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
            if (const auto f = media.firstFrame()) {
                r.frameIndex = int64_t(f->index);
                r.pts = f->pts;
                r.frameLoopIndex = f->loopIndex;
                r.frameStartNs = f->startNs;
                r.frameEndNs = f->endNs;
            }
            mediaLog->write(r);
        };
        lastMedia = media;
        lastMedia.frames.clear();
        if (!renderer->canSubmit()) {
            ++skippedBusy; // GPU back-pressure: skip this cycle rather than queue more work
            logMedia();
            return;
        }
        ViewFamily family;
        family.frameSetNumber = ++setNumber;
        family.startedNs = now;
        family.eye = eye;
        family.packId = activePack ? activePack->id : "foundation_lab";
        family.packVersion = activePack ? activePack->version : 1;
        family.contentEpoch = contentEpochBase + (media.active ? media.contentEpoch : 1);
        lastContentEpoch = family.contentEpoch;
        family.fade = fadeAt(now);
        family.notice = currentNotice(now);
        if (media.active) {
            family.mediaActive = true;
            family.contentTimeNs = media.contentTimeNs;
            family.loopIndex = media.loopIndex;
            // Motion time runs on across loops (SPEC 6.7: procedural motion has no loop seam).
            if (playback) family.motionTimeNs = int64_t(media.loopIndex) * playback->durationNs() + media.contentTimeNs;
            family.playing = media.playing;
            family.buffering = media.buffering;
            family.assets = media.assets;
            family.videoFrames = media.frames;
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
            if (options.outputPng) lastRaw = set.surfaces; // a copy: the publisher takes the buffers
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
            surfaceSetGeneration = generation;
            ++layoutGeneration;
            if (screens.hasObservationVolume) manualVolume = screens.observationVolume;
            if (sceneZ.source == "geometry") sceneZ = chooseZMode(activePack.get(), activeScene.get(), screens);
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
        for (const auto& surface : lastRaw) {
            const cv::Mat bottomUp(surface.height, surface.width, CV_8UC4, const_cast<uint8_t*>(surface.rgba.data()));
            cv::Mat flipped, bgra;
            cv::flip(bottomUp, flipped, 0);
            cv::cvtColor(flipped, bgra, cv::COLOR_RGBA2BGRA);
            cv::imwrite((std::filesystem::path(options.outputDir) / (surface.id + ".png")).string(), bgra);
        }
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
    std::string sceneJson() {
        std::ostringstream out;
        std::lock_guard<std::mutex> lock(sceneMutex);
        const auto* p = activePack.get();
        const char* source = activeRequest.kind == SceneRequest::library ? "library"
                             : activeRequest.kind == SceneRequest::path  ? "path"
                             : activeRequest.kind == SceneRequest::video ? "video"
                                                                         : "builtin";
        out << "{\"pack_id\":" << jsonQuote(p ? p->id : "foundation_lab") << ",\"version\":" << big(p ? p->version : 1)
            << ",\"title\":" << jsonQuote(p ? (p->title.empty() ? p->id : p->title) : "foundation_lab") << ",\"source\":" << jsonQuote(source)
            << ",\"representation\":" << jsonQuote(p ? p->representation : "foundation") << ",\"depth_level\":" << jsonQuote(p ? p->depthLevel : "")
            // F14: a planar video or a panorama is shown, but never counted as a depth window.
            << ",\"depth_window\":" << (p && p->depthWindow() ? "true" : "false") << ",\"origin\":" << jsonQuote(p ? p->origin : "authored");
        if (p) {
            // The user's On/Off from library.json, applied over the pack (SPEC 5.9).
            out << ",\"switches\":{";
            bool firstSwitch = true;
            for (const auto& [id, on] : p->switches) {
                out << (firstSwitch ? "" : ",") << jsonQuote(id) << ':' << (on ? "true" : "false");
                firstSwitch = false;
            }
            out << '}';
            out << ",\"supported_eye_volume\":{\"min_m\":" << vec(p->supportedEyeVolume.min) << ",\"max_m\":" << vec(p->supportedEyeVolume.max)
                << "},\"quality\":{";
            bool first = true;
            for (const auto& [k, v] : p->qualityNumbers) {
                out << (first ? "" : ",") << jsonQuote(k) << ':' << v;
                first = false;
            }
            out << (first ? "" : ",") << "\"scale_source\":" << jsonQuote(p->scaleSource) << ",\"approximations\":[";
            for (size_t i = 0; i < p->approximations.size(); ++i) out << (i ? "," : "") << jsonQuote(p->approximations[i]);
            out << "]}";
        }
        out << ",\"warnings\":[";
        for (size_t i = 0; i < activeWarnings.size(); ++i)
            out << (i ? "," : "") << jsonQuote(activeWarnings[i].where + ": " + activeWarnings[i].message);
        const char* phaseName = phase == Phase::fadingOut ? "fading_out" : phase == Phase::fadingIn ? "fading_in" : (preparing || requested || ready) ? "preparing" : "idle";
        out << "],\"transition\":{\"phase\":" << jsonQuote(phaseName) << ",\"pending\":" << jsonQuote(pendingDescription)
            << ",\"last_error\":" << jsonQuote(lastActivationError) << ",\"commits\":" << sceneCommits << ",\"mode\":" << jsonQuote(runtime.sceneTransition)
            << "}}";
        return out.str();
    }

    // SPEC 6.3, 10.5: the material's range, the installation's range and the camera's measured
    // tracking range together (null: nothing declares one, or they do not overlap).
    std::string effectiveEyeboxJson() const {
        std::optional<EyeBox> box;
        auto narrow = [&](const EyeBox& b) { box = box ? intersect(*box, b) : b; };
        if (screens.hasObservationVolume) narrow(screens.observationVolume);
        if (activePack) narrow(activePack->supportedEyeVolume);
        if (trackingRange) narrow(trackingRange->box);
        if (!box || isEmpty(*box)) return "null";
        return "{\"min_m\":" + vec(box->min) + ",\"max_m\":" + vec(box->max) + "}";
    }

    std::string statusSnapshot() {
        std::ostringstream out;
        const auto latest = publisher->latest();
        const ViewPlan plan = planViews(screens, lastEye.renderEyeWorldM);
        std::map<std::string, std::string> excluded(plan.excluded.begin(), plan.excluded.end());
        std::set<std::string> required(screens.requiredSurfaceIds.begin(), screens.requiredSurfaceIds.end());
        const int64_t now = nowNs();
        const std::string scene = sceneJson();
        const auto session = activePlayback();
        out << "{\"app\":\"madoverse-window\",\"version\":\"0.8.0-m8\",\"phase\":1,\"mode\":" << jsonQuote(options.mode)
            << ",\"server_epoch\":" << jsonQuote(publisher->epoch()) << ",\"latest_frame_set_id\":" << big(latest ? latest->header.number : 0)
            << ",\"eye\":{\"state\":" << jsonQuote(lastEye.state) << ",\"source\":" << jsonQuote(toString(lastEye.source))
            << ",\"selection\":" << jsonQuote(lastEye.selection) << ",\"render_eye_world_m\":" << vec(lastEye.renderEyeWorldM)
            << ",\"rejection_reason\":" << jsonQuote(lastEye.rejectionReason) << ",\"measured_world_m\":" << vec(lastEye.measuredWorldM)
            << ",\"z_mode\":" << jsonQuote(toString(lastEye.zMode)) << ",\"z_blend\":" << lastEye.zBlend
            << ",\"velocity_mps\":" << vec(lastEye.velocityWorldMps) << ",\"extrapolation_ms\":" << double(lastEye.extrapolationNs) / 1e6
            << ",\"extrapolation_weight\":" << lastEye.extrapolationWeight
            << ",\"observation_age_ms\":" << (lastEye.observedNs > 0 ? double(lastEye.renderNs - lastEye.observedNs) / 1e6 : -1.0)
            << ",\"real_world_m\":" << vec(lastEye.realWorldM) << ",\"edge_dim\":{\"direction\":" << vec(lastEye.edgeDimDirection)
            << ",\"strength\":" << lastEye.edgeDimStrength << "}}"
            << ",\"viewpoint\":{\"eye_z_mode_setting\":" << jsonQuote(runtime.eyeZMode) << ",\"scene_z_mode\":" << jsonQuote(toString(sceneZ.mode))
            << ",\"scene_z_mode_source\":" << jsonQuote(sceneZ.source) << ",\"scene_window_distance_m\":"
            << (std::isfinite(sceneZ.distanceM) ? std::to_string(sceneZ.distanceM) : std::string("null"))
            << ",\"eye_z_ref_m\":" << (provider ? provider->eyeZRefM() : screens.layout.referenceEye.z)
            << ",\"render_time_extrapolation_ms\":" << runtime.renderTimeExtrapolationMs << ",\"gain\":[" << runtime.viewpointGain[0] << ','
            << runtime.viewpointGain[1] << ',' << runtime.viewpointGain[2] << "],\"edge_dim\":" << runtime.edgeDim << ",\"tracking_range\":"
            << (trackingRange ? "{\"cameras\":" + jsonQuote(trackingRange->cameras) + ",\"min_m\":" + vec(trackingRange->box.min) +
                                    ",\"max_m\":" + vec(trackingRange->box.max) + ",\"observations\":" + std::to_string(trackingRange->observations) + "}"
                              : std::string("null"))
            << ",\"effective_eyebox\":" << effectiveEyeboxJson() << "}"
            << ",\"tracking\":{\"enabled\":" << (trackingEnabled.load() ? "true" : "false") << '}'
            << ",\"screens\":{\"path\":" << jsonQuote(options.screensPath) << ",\"calibration_status\":" << jsonQuote(screens.layout.calibrationStatus)
            << ",\"layout_generation\":" << big(layoutGeneration) << ",\"surface_set_generation\":" << big(surfaceSetGeneration)
            << ",\"migrated_from_legacy\":" << (screens.migratedFromLegacy ? "true" : "false") << "}"
            << ",\"required_surface_missing\":" << (plan.requiredMissing ? "true" : "false") << ",\"surfaces\":[";
        bool first = true;
        {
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
        }
        out << "],\"scene\":" << scene << ",\"library\":{\"dir\":" << jsonQuote(libraryDir) << '}';
        if (studio) {
            const RelayStats rs = studio->stats();
            out << ",\"studio\":{\"available\":" << (studio->available() ? "true" : "false") << ",\"port\":" << studio->port()
                << ",\"relay_requests\":" << rs.requests << ",\"relay_unavailable\":" << rs.unavailable << ",\"relay_failures\":" << rs.failures << '}';
        } else out << ",\"studio\":null";
        if (session) {
            out << ",\"playback\":" << session->statusJson(now);
            std::lock_guard<std::mutex> saveLock(runtimeSaveMutex);
            out << ",\"audio_settings\":{\"saved_to\":" << jsonQuote(options.runtimePath) << ",\"saves\":" << runtimeSaves
                << ",\"last_error\":" << jsonQuote(runtimeSaveError) << '}';
        }
        out << ",\"renderer\":{\"vendor\":" << jsonQuote(rendererVendor) << ",\"renderer\":" << jsonQuote(rendererName)
            << ",\"version\":" << jsonQuote(rendererVersion) << ",\"software_renderer\":" << (rendererSoftware ? "true" : "false") << "}"
            << ",\"reload\":{\"ok\":" << reloadsOk << ",\"failed\":" << reloadsFailed << ",\"last_error\":" << jsonQuote(lastReloadError) << "}"
            << ",\"control_url\":\"/control\"";
        {
            std::lock_guard<std::mutex> lock(noticeMutex);
            out << ",\"notice\":{\"text\":" << jsonQuote(nowNs() < noticeUntilNs ? noticeText : std::string()) << ",\"count\":" << noticeCount << '}';
        }
        std::lock_guard<std::mutex> cameraLock(cameraPtrMutex);
        if (options.mode == "camera" && !camera)
            out << ",\"camera\":{\"state\":" << jsonQuote(cameraState) << ",\"last_error\":" << jsonQuote(cameraLastError) << ",\"losses\":" << cameraLosses
                << ",\"reconnects\":" << cameraReconnects << ",\"attempts\":" << cameraAttempts << '}';
        if (camera) {
            const auto m = camera->metrics();
            out << ",\"camera\":{\"state\":" << jsonQuote(cameraState) << ",\"last_error\":" << jsonQuote(cameraLastError) << ",\"losses\":" << cameraLosses
                << ",\"reconnects\":" << cameraReconnects << ",\"attempts\":" << cameraAttempts << ",\"capture_hz\":" << m.captureHz << ",\"inference_hz\":" << m.inferenceHz << ",\"accepted_hz\":" << m.acceptedHz
                << ",\"pixel_format\":" << jsonQuote(m.pixelFormat) << ",\"diagnostic\":" << jsonQuote(m.diagnostic)
                << ",\"capture_controls\":" << jsonQuote(m.captureControls) << ",\"detected_frames\":" << m.detectedFrames
                << ",\"flow_frames\":" << m.flowFrames << ",\"flow_lost\":" << m.flowLost << ",\"warm_starts\":" << m.warmStarts
                << ",\"detection_misses\":" << m.detectionMisses << ",\"partial_faces\":" << m.partialFaces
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
            << ",\"scene_gpu_bytes\":" << rendererCounters.sceneGpuBytes << "},\"publisher\":" << publisher->metricsJson();
        if (const auto session = activePlayback()) {
            // Decoded, newly shown, rendered and published rates are different things (SPEC 11.2, 17.4).
            const PlaybackCounters c = session->counters();
            out << ",\"media\":{\"video_new_frames_hz_10s\":" << videoUpdateRate.hz(now, 10'000'000'000)
                << ",\"video_new_frames\":" << c.newFrames << ",\"buffering_events\":" << c.bufferingEvents
                << ",\"buffering_ms\":" << c.bufferingNs / 1'000'000 << ",\"late_samples\":" << c.lateSamples
                << ",\"nominal_fps\":" << (session->hasVideo() ? session->firstVideo()->averageFps : 0.0) << '}';
        }
        if (http) {
            const HttpStats h = http->stats();
            out << ",\"http\":{\"accepted\":" << h.accepted << ",\"served\":" << h.served << ",\"active\":" << h.active
                << ",\"over_limit\":" << h.overLimit << ",\"bad_requests\":" << h.badRequests << ",\"host_rejected\":" << h.hostRejected
                << ",\"origin_rejected\":" << h.originRejected << ",\"token_rejected\":" << h.tokenRejected
                << ",\"write_failures\":" << h.writeFailures << "}";
        }
        out << '}';
        return out.str();
    }

    std::string scenesJson() {
        std::ostringstream out;
        const auto entries = scanLibrary(libraryDir);
        std::string activeId;
        uint64_t activeVersion = 0;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            activeId = activePack ? activePack->id : "foundation_lab";
            activeVersion = activePack ? activePack->version : 1;
        }
        out << "{\"library_dir\":" << jsonQuote(libraryDir) << ",\"current\":{\"pack_id\":" << jsonQuote(activeId) << ",\"version\":" << big(activeVersion)
            << "},\"scenes\":[{\"pack_id\":\"foundation_lab\",\"version\":\"1\",\"title\":\"foundation_lab\",\"representation\":\"foundation\","
               "\"depth_level\":\"\",\"depth_window\":false,\"origin\":\"authored\",\"builtin\":true,\"favorite\":false,\"tags\":[],\"problem\":\"\","
               "\"active\":"
            << (activeId == "foundation_lab" ? "true" : "false") << '}';
        for (const auto& e : entries) {
            out << ",{\"pack_id\":" << jsonQuote(e.packId) << ",\"version\":" << big(e.version) << ",\"title\":" << jsonQuote(e.title)
                << ",\"representation\":" << jsonQuote(e.representation) << ",\"depth_level\":" << jsonQuote(e.depthLevel)
                << ",\"depth_window\":" << (e.depthLevel == "D2" || e.depthLevel == "D3" ? "true" : "false") << ",\"origin\":" << jsonQuote(e.origin)
                << ",\"builtin\":false,\"favorite\":" << (e.favourite ? "true" : "false") << ",\"tags\":[";
            for (size_t i = 0; i < e.tags.size(); ++i) out << (i ? "," : "") << jsonQuote(e.tags[i]);
            out << "],\"problem\":" << jsonQuote(e.problem) << ",\"active\":" << (e.packId == activeId && e.version == activeVersion ? "true" : "false")
                << '}';
        }
        out << "]}";
        return out.str();
    }

    // ---- HTTP -------------------------------------------------------------------------------
    HttpResponse page(const std::string& file) {
        std::string html = readFile(options.webRoot + "/madoverse/" + file);
        if (html.empty()) return error(500, file + " missing");
        // The session token goes only into pages this server serves (SPEC 7.2).
        const std::string marker = "{{MADOVERSE_TOKEN}}";
        for (size_t at = html.find(marker); at != std::string::npos; at = html.find(marker, at)) html.replace(at, marker.size(), sessionToken);
        return {200, "text/html; charset=utf-8", html, {{"Cache-Control", "no-store"}}};
    }

    HttpResponse handlePlayback(const HttpRequest& r) {
        const auto session = activePlayback();
        if (!session) return error(409, "the current scene has no video or audio");
        if (!mediaReplay.empty()) return error(409, "playback follows the media log during a replay");
        try {
            bool audioChanged = false;
            if (r.params.count("action")) {
                const std::string& a = r.params.at("action");
                if (a == "play") session->play();
                else if (a == "pause") session->pause();
                else return error(400, "action must be play or pause");
            }
            if (r.params.count("seek_ms")) {
                const double ms = std::stod(r.params.at("seek_ms"));
                if (!std::isfinite(ms)) return error(400, "seek_ms must be finite");
                session->seek(int64_t(std::llround(ms * 1e6)));
            }
            if (r.params.count("loop")) session->setLoop(r.params.at("loop") == "1" || r.params.at("loop") == "true");
            if (r.params.count("volume_db")) {
                session->setVolume(std::stod(r.params.at("volume_db")));
                audioChanged = true;
            }
            if (r.params.count("mute")) {
                session->setMuted(r.params.at("mute") == "1" || r.params.at("mute") == "true");
                audioChanged = true;
            }
            if (audioChanged) saveAudioSettings(*session);
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
        return {204, "application/json", "", {}};
    }

    // SPEC 10.5, 10.6, 16.2: the user's depth-axis mode (auto: follow the scene), viewpoint gain and
    // edge darkening, kept in runtime.json. Any of the three keys; at least one.
    HttpResponse handleViewpoint(const HttpRequest& r) {
        if (options.mode == "replay") return error(409, "the eye follows the recording during a replay");
        ViewpointChange change;
        try {
            const Json body = Json::parse(r.body);
            if (!body.isObject() || body.members().empty()) return error(400, "{\"eye_z_mode\", \"gain\" or \"edge_dim\"} required");
            for (const auto& [key, value] : body.members()) {
                if (key == "eye_z_mode") {
                    if (!value.isString()) return error(400, "eye_z_mode must be a string");
                    const std::string mode = value.string();
                    if (mode != "auto" && mode != "fixed" && mode != "smoothed" && mode != "tracked")
                        return error(400, "eye_z_mode must be auto, fixed, smoothed or tracked");
                    change.zMode = mode;
                } else if (key == "gain") {
                    if (!value.isArray() || value.items().size() != 3) return error(400, "gain must be three numbers (x, y, z)");
                    std::array<double, 3> g{};
                    for (size_t i = 0; i < 3; ++i) {
                        if (!value.items()[i].isNumber()) return error(400, "gain must be three numbers (x, y, z)");
                        g[i] = value.items()[i].number();
                        if (!(g[i] >= 0.5 && g[i] <= 3)) return error(400, "gain must be 0.5..3 per axis");
                    }
                    change.gain = g;
                } else if (key == "edge_dim") {
                    if (!value.isNumber() || !(value.number() >= 0 && value.number() <= 1)) return error(400, "edge_dim must be 0..1");
                    change.edgeDim = value.number();
                } else return error(400, "unknown key " + key);
            }
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
        if (!options.runtimePath.empty()) {
            std::lock_guard<std::mutex> lock(runtimeSaveMutex);
            try {
                RuntimeConfig saved = loadRuntimeConfig(options.runtimePath);
                if (change.zMode) saved.eyeZMode = *change.zMode;
                if (change.gain) saved.viewpointGain = *change.gain;
                if (change.edgeDim) saved.edgeDim = *change.edgeDim;
                saveRuntimeConfig(saved, options.runtimePath);
                ++runtimeSaves;
                runtimeSaveError.clear();
            } catch (const std::exception& e) {
                runtimeSaveError = e.what();
                return error(500, std::string("cannot save the runtime settings: ") + e.what());
            }
        }
        {
            std::lock_guard<std::mutex> lock(shared);
            if (!pendingViewpoint) pendingViewpoint = ViewpointChange{};
            if (change.zMode) pendingViewpoint->zMode = change.zMode;
            if (change.gain) pendingViewpoint->gain = change.gain;
            if (change.edgeDim) pendingViewpoint->edgeDim = change.edgeDim;
        }
        lastSnapshotNs = 0;
        return {204, "application/json", "", {}};
    }

    HttpResponse handleActivate(const HttpRequest& r) {
        if (options.mode == "replay") return error(409, "scenes follow the recording during a replay");
        std::string id;
        uint64_t version = 0;
        try {
            const Json body = Json::parse(r.body);
            if (!body.isObject()) return error(400, "expected a JSON object");
            for (const auto& [k, v] : body.members())
                if (k != "pack_id" && k != "version") return error(400, "unknown key " + k);
            const Json* p = body.find("pack_id");
            if (!p || !p->isString()) return error(400, "pack_id (string) required");
            id = p->string();
            if (const Json* v = body.find("version")) {
                if (!v->isNumber() || v->number() < 1 || std::floor(v->number()) != v->number()) return error(400, "version must be a positive integer");
                version = uint64_t(v->number());
            }
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
        SceneRequest req;
        if (id == "foundation_lab") req.kind = SceneRequest::builtin;
        else {
            const auto entry = findLibraryPack(libraryDir, id, version);
            if (!entry) return error(404, "no pack " + id + (version ? " version " + std::to_string(version) : "") + " in the library");
            if (!entry->problem.empty()) return error(422, entry->problem);
            req.kind = SceneRequest::library;
            req.packId = entry->packId;
            req.version = entry->version;
            req.directory = entry->directory;
        }
        req.packId = req.kind == SceneRequest::builtin ? "foundation_lab" : req.packId;
        const uint64_t requestId = request(req);
        return json(202, "{\"request_id\":" + big(requestId) + ",\"pack_id\":" + jsonQuote(req.packId) + ",\"version\":" + big(req.version) + "}");
    }

    HttpResponse handle(const HttpRequest& r) {
        const std::string& path = r.path;
        if (path == "/" && r.method == "GET") {
            std::ostringstream page;
            page << "<!doctype html><meta charset=utf-8><title>Madoverse</title><h1>Madoverse</h1><p><a href=\"/control\">コントロール</a></p><ul>";
            std::lock_guard<std::mutex> lock(shared);
            for (const auto& id : knownSurfaces) page << "<li><a href=\"/view/" << id << "\">" << id << "</a>";
            page << "</ul>";
            return {200, "text/html; charset=utf-8", page.str(), {}};
        }
        if (path == "/control" && r.method == "GET") return page("control.html");
        if (path.rfind("/view/", 0) == 0 && r.method == "GET") {
            const std::string id = path.substr(6);
            {
                std::lock_guard<std::mutex> lock(shared);
                if (!knownSurfaces.count(id)) return error(404, "unknown surface " + id);
            }
            return page("view.html");
        }
        if ((path == "/madoverse/view.js" || path == "/madoverse/view.css" || path == "/madoverse/control.js" || path == "/madoverse/control.css" ||
             path == "/madoverse/import.js") &&
            r.method == "GET") {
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
        if (path.rfind("/studio/api/v1/", 0) == 0) {
            // SPEC 7.2: same origin for the control page; this worker thread waits, the render loop does not.
            if (!studio) return error(503, "no Studio relay");
            return studio->forward(r);
        }
        if (path == "/api/v1/status" && r.method == "GET") {
            std::lock_guard<std::mutex> lock(shared);
            return json(200, statusJson);
        }
        if (path == "/api/v1/metrics" && r.method == "GET") {
            std::lock_guard<std::mutex> lock(shared);
            return json(200, rendererJson);
        }
        if (path == "/api/v1/scenes" && r.method == "GET") return json(200, scenesJson());
        if (path == "/api/v1/scenes/activate" && r.method == "POST") return handleActivate(r);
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
        if (path == "/api/v1/playback" && r.method == "POST") return handlePlayback(r);
        if (path == "/api/v1/viewpoint" && r.method == "POST") return handleViewpoint(r);
        if (path == "/api/v1/tracking" && r.method == "POST") {
            if (options.mode == "replay") return error(409, "the eye follows the recording during a replay");
            try {
                const Json body = Json::parse(r.body);
                const Json* e = body.isObject() ? body.find("enabled") : nullptr;
                if (!e || !e->isBool() || body.members().size() != 1) return error(400, "{\"enabled\": true|false} required");
                trackingEnabled = e->boolean();
            } catch (const std::exception& ex) {
                return error(400, ex.what());
            }
            lastSnapshotNs = 0;
            return {204, "application/json", "", {}};
        }
        if (path == "/api/v1/debug/decode-stall" && r.method == "POST") {
            if (!options.testHooks || !activePlayback()) return error(404, "no such resource");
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
        sessionToken = randomToken();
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
        makeProvider();
        std::string startupNote;
        if (const auto first = startupRequest(startupNote)) activateNow(*first);
        if (!startupNote.empty()) lastActivationError = startupNote;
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
        startBackground();
        if (options.serve) {
            http = std::make_unique<HttpServer>([this](const HttpRequest& r) { return handle(r); }, runtime.maxHttpConnections,
                                                runtime.httpSendTimeoutMs);
            http->setSessionToken(sessionToken);
            studio = std::make_unique<StudioRelay>(runtime.studioPort);
            startStudioProbe();
        }
        {
            // The API answers with a real status from the first request on.
            const std::string status = statusSnapshot(), metrics = metricsSnapshot(nowNs());
            std::lock_guard<std::mutex> lock(shared);
            statusJson = status;
            rendererJson = metrics;
        }
        if (http) {
            http->start(uint16_t(runtime.port));
            std::cout << "madoverse-window: listening on http://127.0.0.1:" << http->port() << "/ (mode " << options.mode << ", "
                      << rendererName << ")" << std::endl;
        }
        const int64_t period = runtime.renderPeriodNs();
        int64_t next = nowNs();
        while (!gStop.load()) {
            if (gReload.exchange(false)) reload();
            int64_t now = nowNs();
            advanceScene(now, next);
            now = nowNs();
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
        stopCameraSupervisor = true;
        if (cameraSupervisor.joinable()) cameraSupervisor.join();
        {
            std::lock_guard<std::mutex> lock(cameraPtrMutex);
            if (camera) camera->stop();
        }
        stopBackground();
        releaseStall();
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            playback.reset(); // joins the decoders and closes the audio device
        }
        incoming.reset();
        ready.reset();
        for (auto& t : cleanup)
            if (t.joinable()) t.join();
        cleanup.clear();
        return 0;
    }
};

WindowApp::WindowApp(WindowOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}
WindowApp::~WindowApp() = default;
int WindowApp::run() { return impl_->run(); }

} // namespace madoverse
