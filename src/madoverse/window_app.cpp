#include "madoverse/window_app.hpp"

#include "madoverse/display_map.hpp"
#include "madoverse/display_presenter.hpp"
#include "madoverse/frameset.hpp"
#include "madoverse/http.hpp"
#include "madoverse/lid_angle.hpp"
#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/phone_eye.hpp"
#include "madoverse/phone_gateway.hpp"
#include "madoverse/phone_tls.hpp"
#include "madoverse/placement_calibration.hpp"
#include "madoverse/trick_judge.hpp"
#include "madoverse/trick_pack.hpp"
#include "madoverse/playback.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/remote_surface.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/screen_markers.hpp"
#include "madoverse/studio_relay.hpp"
#include "madoverse/thumbnails.hpp"
#include "madoverse/tracking.hpp"
#include "madoverse/viewpoint.hpp"
#include "portal/capture.hpp"
#include "portal/geometry.hpp"
#include "portal/hand_tracker.hpp"
#include "portal/tracking.hpp"

#include <opencv2/core.hpp>

#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <opencv2/calib3d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#if __has_include(<opencv2/freetype.hpp>)
#include <opencv2/freetype.hpp>
#define MADOVERSE_HAVE_FREETYPE 1
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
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

std::atomic<bool> gStop{false}, gReload{false}, gAlignSkip{false}, gAlignRestart{false};
std::atomic<bool> gAlignWordsByApp{false}; // the macOS app shows the alignment's words (ui-design-brief.md 4.3b)
std::atomic<int> gSceneStep{0};
std::atomic<int> gDebugViewToggles{0};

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

// The next stage starts this long after the last figure of a stage is found (its clear's effects play first).
constexpr int64_t kStageAdvanceNs = 6'000'000'000;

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
    // The experience mode it is shown in (SPEC 6.9) and that mode's screens file. A mode other than the
    // current one makes the change a mode switch: the screens and the eye's source change in the black.
    std::string experience, screensPath;
};

// A scene ready to commit: everything loaded, checked and decoded up to its first pictures.
struct Incoming {
    SceneRequest request;
    std::shared_ptr<const PackManifest> pack;          // null: foundation_lab
    std::shared_ptr<const PreparedScene> scene;        // null: foundation_lab
    std::shared_ptr<PlaybackSession> playback;         // may be null
    std::vector<PackIssue> warnings;
    ZModeChoice zChoice{ZAxisMode::tracked, "builtin"}; // SPEC 10.6, decided while preparing
    std::optional<Screens> screens;                    // a mode switch: the new mode's screens (checked while preparing)
    std::shared_ptr<SoundScene> sound;                 // sound.json's mix: the game's cues reach it (SPEC 6.8, 6.10)
    std::shared_ptr<const TrickPack> game;             // the stereo pack's trick-art game in W (SPEC 6.10), or null
    std::string gameError;                             // why a pack with a game has none
};

// The game's log (game.jsonl beside the render-eye log, SPEC 6.10, 17.3): the found figures when a game
// starts, what the judge saw every cycle (the phone camera at the render eye, its intrinsics and screen
// rotation, the tracking state, the cycle's motion time), shots of the light arrow, clears and resets. A
// replay feeds the logged views and shots to a new judge, so it clears the same figures at the same times
// (17 significant digits).
struct GameLogLine {
    enum class Kind { start, view, clear, reset, shoot };
    Kind kind = Kind::view;
    TrickView view;                                    // view; clear, reset and shoot: timeNs and motionTimeNs
    std::string packId, figureId;                      // start; clear and shoot (the figure hit, empty: a miss)
    uint64_t seq = 0;                                  // shoot: the phone's shot number
    uint64_t version = 0;                              // start
    std::set<std::string> found;                       // start
};

std::string gameLogText(const GameLogLine& l) {
    std::ostringstream o;
    o.precision(17);
    const char* kinds[] = {"start", "view", "clear", "reset", "shoot"};
    o << "{\"v\":1,\"type\":\"" << kinds[int(l.kind)] << "\",\"render_ns\":" << l.view.timeNs << ",\"motion_ns\":" << l.view.motionTimeNs;
    if (l.kind == GameLogLine::Kind::start) {
        o << ",\"pack_id\":" << jsonQuote(l.packId) << ",\"version\":" << l.version << ",\"found\":[";
        bool first = true;
        for (const auto& f : l.found) {
            o << (first ? "" : ",") << jsonQuote(f);
            first = false;
        }
        o << ']';
    } else if (l.kind == GameLogLine::Kind::clear) o << ",\"figure\":" << jsonQuote(l.figureId);
    else if (l.kind == GameLogLine::Kind::shoot) o << ",\"seq\":" << l.seq << ",\"figure\":" << jsonQuote(l.figureId);
    else if (l.kind == GameLogLine::Kind::view) {
        const TrickView& v = l.view;
        o << ",\"tracking\":" << (v.tracking ? "true" : "false") << ",\"r\":[";
        for (size_t i = 0; i < 9; ++i) o << (i ? "," : "") << v.worldFromCamera.r[i];
        o << "],\"t\":[" << v.worldFromCamera.t.x << ',' << v.worldFromCamera.t.y << ',' << v.worldFromCamera.t.z << "],\"k\":[" << v.intrinsics.width << ','
          << v.intrinsics.height << ',' << v.intrinsics.fx << ',' << v.intrinsics.fy << ',' << v.intrinsics.cx << ',' << v.intrinsics.cy
          << "],\"rotation_deg\":" << v.displayRotationDeg;
    }
    o << "}\n";
    return o.str();
}

std::vector<GameLogLine> readGameLog(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read the game log " + path);
    std::vector<GameLogLine> out;
    std::string text;
    int number = 0;
    auto num = [](const Json& j) { return j.number(); };
    auto integer = [](const Json* j) { return j ? std::stoll(j->numberText()) : 0LL; };
    while (std::getline(in, text)) {
        ++number;
        if (text.empty()) continue;
        try {
            const Json j = Json::parse(text);
            const std::string type = j.find("type")->string();
            GameLogLine l;
            l.view.timeNs = integer(j.find("render_ns"));
            l.view.motionTimeNs = integer(j.find("motion_ns"));
            if (type == "start") {
                l.kind = GameLogLine::Kind::start;
                l.packId = j.find("pack_id")->string();
                l.version = uint64_t(integer(j.find("version")));
                for (const auto& f : j.find("found")->items()) l.found.insert(f.string());
            } else if (type == "view") {
                const Json& r = *j.find("r");
                const Json& t = *j.find("t");
                const Json& k = *j.find("k");
                l.view.tracking = j.find("tracking")->boolean();
                for (size_t i = 0; i < 9; ++i) l.view.worldFromCamera.r[i] = num(r.items().at(i));
                l.view.worldFromCamera.t = {num(t.items().at(0)), num(t.items().at(1)), num(t.items().at(2))};
                l.view.intrinsics.width = int(num(k.items().at(0)));
                l.view.intrinsics.height = int(num(k.items().at(1)));
                l.view.intrinsics.fx = num(k.items().at(2));
                l.view.intrinsics.fy = num(k.items().at(3));
                l.view.intrinsics.cx = num(k.items().at(4));
                l.view.intrinsics.cy = num(k.items().at(5));
                l.view.displayRotationDeg = int(num(*j.find("rotation_deg")));
            } else if (type == "clear") {
                l.kind = GameLogLine::Kind::clear;
                l.figureId = j.find("figure")->string();
            } else if (type == "reset") l.kind = GameLogLine::Kind::reset;
            else if (type == "shoot") {
                l.kind = GameLogLine::Kind::shoot;
                l.seq = uint64_t(integer(j.find("seq")));
                l.figureId = j.find("figure")->string();
            }
            else continue;
            out.push_back(std::move(l));
        } catch (const std::exception& e) {
            throw std::runtime_error(path + " line " + std::to_string(number) + ": " + e.what());
        }
    }
    return out;
}

} // namespace

void requestWindowStop() { gStop.store(true); }
void requestWindowReload() { gReload.store(true); }
void requestAlignmentSkip() { gAlignSkip.store(true); }
void requestAlignmentRestart() { gAlignRestart.store(true); }
void setAlignmentWordsByApp(bool byApp) { gAlignWordsByApp.store(byApp); }
void requestDebugViewToggle() { gDebugViewToggles.fetch_add(1); }
void requestSceneStep(int step) { gSceneStep.fetch_add(step); }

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
    std::string cameraState = "off", cameraLastError;       // off | running | reconnecting | paused (cameraPtrMutex)
    // The face camera is closed while the stereo mode runs (SPEC 10.7: load and privacy); the supervisor
    // closes it and opens it again when the window mode returns.
    std::atomic<bool> cameraPaused{false};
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
    // Library thumbnails for the app's library window, made on first request (thumbnails.hpp).
    std::mutex thumbnailMutex;
    std::shared_ptr<Thumbnailer> thumbnailer;
    std::string thumbnailScreens; // the screens file it draws through (a mode switch makes another)
    static std::string cpuText(const std::vector<int>& cpus) {
        std::string out;
        for (size_t i = 0; i < cpus.size(); ++i) out += (i ? "," : "") + std::to_string(cpus[i]);
        return out;
    }
    uint64_t setNumber = 0, cycles = 0, skippedBusy = 0, beginRejected = 0, reloadsOk = 0, reloadsFailed = 0;
    // The local displays (--present; render thread): each planned surface's display, the pacing display's
    // refresh (the loop's period), and every how many cycles a FrameSet is published.
    std::vector<OutputStatus> outputs;
    double presentRefreshHz = 0;
    int64_t presentPeriodNs = 0;
    uint64_t publishEvery = 1, presented = 0, displayChanges = 0;
    double presentFlushMs = 0, presentFlushMaxMs = 0;
    struct DisplayLogEntry {
        int64_t atNs = 0;
        DisplayEvent event;
    };
    std::deque<DisplayLogEntry> displayLog;            // the last changes, for the status
    std::string lastDisplayError;
    std::ofstream timecodeLog;                         // --timecode with --record: timecode.csv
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
    // runtime screen_tilt: the hinge sensor (lid_sensor) and the last cycle's tilt and scene turn (render thread)
    std::unique_ptr<LidAngleMonitor> lidMonitor;
    bool lidTried = false;
    std::atomic<double> screenTiltNow{0}, sceneTurnNow{0};
    // ---- hands: a pinch takes hold of the active pack's grabbable node (render thread except the queue) ----
    struct HandFrame {
        int64_t receivedNs = 0, completedNs = 0;
        std::vector<portal::HandPose> hands;
    };
    std::mutex handMutex;
    std::deque<HandFrame> handQueue;
    struct Grab {
        std::string sceneKey, node;   // the scene it was set up for; the node (empty: none)
        Vec3 centre{}, lo{}, hi{};    // the node's centre and the range its centre may move in (W, unturned)
        Vec3 offset{}, velocity{}, target{}, handAnchor{}, offsetAnchor{}, hand{};
        double spin = 0, scale = 1, pinchM = 0;
        bool holding = false, seen = false, pinched = false, haveHand = false;
        int64_t lastNs = 0, handNs = 0;
    } grab;
    mutable std::mutex grabStatusMutex;
    std::string grabStatus = "{}";
    // ---- start-up alignment (runtime startup_alignment, camera mode; render thread except where noted) ----
    enum class AlignPhase { off, aligning, blending };
    AlignPhase alignPhase = AlignPhase::off;
    bool alignStarted = false;
    int64_t alignHeldNs = 0, alignLastNs = 0, alignBlendNs = 0;
    Vec3 alignHome{};
    std::optional<portal::TrackingCalibration> alignCalibration; // the guides' projection
    struct AlignView {
        bool active = false, face = false, aligned = false, haveEyes = false;
        double progress = 0;
        Vec3 home{}, offset{};
        std::array<std::array<double, 2>, 2> eyesPx{}; // the last detected eyes (inference thread)
    };
    std::mutex alignMutex; // alignView, alignInset
    AlignView alignView;
    std::shared_ptr<const ScreenInset> alignInset;
    uint64_t alignInsetSerial = 0;
#ifdef MADOVERSE_HAVE_FREETYPE
    cv::Ptr<cv::freetype::FreeType2> alignFont; // inference thread
    bool alignFontTried = false;
#endif
    // The processing view (composeDebugInset): on or off, the last face observation (inference thread)
    // and render eye (render thread) it draws, and its picture for the top left of the anchor surface.
    std::atomic<bool> debugView{false};
    struct DebugObservation {
        bool have = false, captureTimeKnown = false;
        int64_t receivedNs = 0, completedNs = 0;
        std::vector<portal::EyeCandidate> candidates;
    };
    std::mutex debugMutex; // debugObservation, debugEye, debugInset
    DebugObservation debugObservation;
    std::optional<RenderEye> debugEye;
    std::shared_ptr<const ScreenInset> debugInset;
    uint64_t debugInsetSerial = 0;
    std::optional<portal::TrackingCalibration> debugCalibration; // world <-> the camera's picture
    int64_t debugLastPreviewNs = 0, debugLastComposeNs = 0;     // inference thread
    double debugFrameHz = 0;
    std::thread debugComposer; // 10 Hz: the stereo mode's view, and the window mode's without the camera
    std::atomic<bool> debugComposerStop{false}, debugStereo{false};
    // The stereo mode's processing view (composeStereoDebugInset): copied on the render thread.
    struct DebugStereo {
        bool have = false, haveFrame = false, haveGame = false;
        PhoneEyeStatus status;
        PhoneView view;
        RenderEye eye;
        PhoneMarkersFrame frame;            // the last markers message (ids and image corners)
        std::vector<MarkerPlacement> markers; // where they are (W)
        TrickCycle game;
        std::vector<TrickFigure> figures;
        std::set<std::string> cleared;
    };
    DebugStereo debugStereoState; // debugMutex
    std::shared_ptr<const PreparedScene> activeScene;  // null: foundation_lab
    ZModeChoice sceneZ{ZAxisMode::tracked, "builtin"}; // the active scene's depth-axis mode (render thread)
    // ---- experience modes (SPEC 2.4, 6.9) --------------------------------------------------------
    // The current mode and its screens file; its viewpoint profile is the mode's id. Written by the
    // render thread under sceneMutex (a switch commits with its first scene, in the black).
    std::string experienceMode = "window", screensPathNow;
    std::string activeProfile = "window";
    uint64_t modeSwitches = 0;
    std::string lastModeError;                          // sceneMutex
    struct ModeCheck {
        bool available = false;
        std::string code, reason;                       // why not (code for programs, reason for people)
        int surfaces = 0;
    };
    std::mutex modeCheckMutex;
    std::map<std::string, std::pair<int64_t, ModeCheck>> modeChecks; // by mode: checked at, result (2 s)
    // ---- the stereo mode's phone (SPEC 10.7, 13.6; M14) ------------------------------------------
    // The eye from the phone's marker corners (render thread), the listener (opened by the render thread,
    // used by the HTTP threads under phoneMutex) and the events it delivers (phoneEventsMutex).
    std::unique_ptr<PhoneEye> phoneEye;
    std::string phoneEyeError;                          // why there is no phone eye (the markers' layout)
    std::optional<PhoneTlsIdentity> phoneIdentity;
    std::unique_ptr<PhoneTlsServer> phoneTls;
    mutable std::mutex phoneMutex;
    std::shared_ptr<PhoneGateway> phoneGateway;
    std::string phoneError;                             // why the listener is not open (phoneMutex)
    std::mutex phoneEventsMutex;
    std::vector<PhoneEvent> phoneEvents;
    uint64_t phoneEventsDropped = 0;
    std::unique_ptr<PhoneLog> phoneLog;
    std::string phoneNotice;                            // the notice (code and text) of the last cycle
    std::string phoneNoticeSent = "none\n";             // the one the connected phone was last given
    // ---- the stereo mode's placement calibration (placement_calibration.hpp, SPEC 10.7; 2026-10-26) ------
    // The stereo screens as their file says (baseScreens) and the placement in use: the file's, the one kept
    // from the last calibration of the same screens file (placement.json in the phone directory) or this
    // session's. At every start of the stereo mode the phone's frames feed a new calibration (render thread);
    // it is solved on a worker and applied at a cycle boundary. All on the render thread but the request flag.
    Screens baseScreens;
    std::string placementSource = "file";               // file | saved | calibrated
    std::string placementNote;                          // why a kept placement was not used
    std::vector<SurfaceCorrection> placementCorrections;
    std::vector<int> placementExcluded;                 // markers the eye leaves out
    uint64_t placementRevision = 0, placementJob = 0, remotePlacementRevision = 0;
    std::shared_ptr<PlacementCalibrator> placementCalibrator; // measuring; null otherwise
    std::future<std::pair<uint64_t, PlacementResult>> placementSolving;
    std::string placementState = "off";                 // off | waiting | measuring | solving | done | failed
    std::string placementError, placementResultText;
    std::optional<PlacementResult> placementLast;
    int64_t placementFirstFrameNs = 0, placementShownUntilNs = 0;
    std::atomic<bool> placementRequested{false};        // POST /api/v1/phone/calibrate
    // ---- the stereo mode's surfaces another Mac draws (remote_surface.hpp, 2026-10-26) -------------------
    // The listener (opened by the render thread, used by the HTTP threads under remoteMutex) and the present
    // time of this cycle when a remote surface takes part (render thread).
    mutable std::mutex remoteMutex;
    std::shared_ptr<RemoteSurfaceGateway> remoteGateway;
    std::string remoteError;                            // why the listener is not open (remoteMutex)
    int64_t remotePresentAtNs = 0;

    // ---- the trick-art game (SPEC 6.10, F61; M15) ------------------------------------------------
    // The judge runs on the render thread with the phone camera each cycle was drawn for; the status
    // (experience.game) is kept as text under gameMutex for the HTTP threads.
    std::shared_ptr<const TrickPack> gamePack;
    // The run of stages (2026-10-26): once every figure of a stage is found, the next stage's pack at this time
    // (render thread; 0: none due).
    int64_t stageAdvanceAtNs = 0;
    std::string stageAdvanceTo, stageError;
    std::unique_ptr<TrickJudge> judge;
    std::string gamePackId;
    uint64_t gamePackVersion = 0;
    std::shared_ptr<SoundScene> gameSound;              // the scene's sound.json mix (cue sounds)
    std::vector<EffectCue> gameMotionCues, gameSoundCues; // the clears' effects so far in this scene
    std::map<std::string, int64_t> gameClearTimes;      // figure -> the motion time it was cleared at (the island changes)
    std::unique_ptr<TrickProgressStore> progress;       // found figures (not in a replay)
    std::string gameError;
    std::unique_ptr<std::ofstream> gameLog;             // record: game.jsonl
    std::vector<GameLogLine> gameReplay;                // replay: the recorded game log
    size_t gameReplayNext = 0;
    TrickCycle lastGameCycle;
    int64_t lastGameSentNs = 0;
    uint64_t gameClears = 0;
    std::atomic<bool> gameResetRequested{false};
    // The light arrow (clear: shoot, 2026-10-26): shots since the last cycle (the phone's, or the API's), the
    // arrows still flying or bursting, and the last view judged (a replayed shot is judged on it).
    struct PendingShot {
        uint64_t seq = 0;
        bool phone = false;                            // answered with "shot"
    };
    std::vector<PendingShot> pendingShots;
    std::atomic<int> gameShotsRequested{0};             // POST /api/v1/experience/game {"action": "shoot"}
    std::vector<TrickShot> gameShots;
    TrickView lastGameView;
    uint64_t gameShotCount = 0, gameHits = 0, gameShotsIgnored = 0;
    mutable std::mutex gameMutex;
    std::string gameStatus = "null";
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
    std::atomic<int> surfaceCount{0}; // of screensForChecks, for the status without the shared lock
    std::optional<std::pair<double, double>> mouse;
    // POST /api/v1/viewpoint, applied by the render thread.
    struct ViewpointChange {
        std::optional<std::string> zMode;
        std::optional<std::array<double, 3>> gain;
        std::optional<double> edgeDim;
    };
    std::optional<ViewpointChange> pendingViewpoint;
    std::atomic<bool> trackingReset{false}, trackingEnabled{true};
    // The user's rain (SPEC 2.4; runtime glass_drops; POST /api/v1/glass-drops): every cycle draws with it,
    // and the active scene's sound reads the scale as it mixes.
    std::atomic<bool> glassDropsOn{true};
    std::shared_ptr<std::atomic<double>> rainScale = std::make_shared<std::atomic<double>>(1.0);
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
        stopDebugComposer();
        stopPhone();
        stopRemote();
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
        glassDropsOn = runtime.glassDropsEnabled;
        rainScale->store(runtime.rainScale);
        if (options.port >= 0) runtime.port = options.port;
        // The mode at start (SPEC 2.4): --experience, else runtime experience. One that is not available
        // falls back to the window mode with the reason in the status, unless it was asked for explicitly.
        experienceMode = !options.experience.empty() ? options.experience : runtime.experience;
        if (!isExperienceMode(experienceMode)) throw std::runtime_error("--experience must be window or stereo");
        if (experienceMode != "window") {
            const ModeCheck m = checkMode(experienceMode);
            if (!m.available) {
                if (!options.experience.empty()) throw std::runtime_error("the " + experienceMode + " mode is not available: " + m.code);
                lastModeError = "startup experience " + experienceMode + " not available (" + m.code + "): the window mode";
                experienceMode = "window";
            }
        }
        activeProfile = experienceMode;
        screensPathNow = screensPathFor(experienceMode);
        {
            Placed placed = placedScreens(loadScreens(screensPathNow), screensPathNow, experienceMode);
            screens = placed.screens;
            adoptPlacement(std::move(placed));
        }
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
        if (!options.gameReplayPath.empty()) {
            if (options.mode != "replay") throw std::runtime_error("--game-replay needs --mode replay");
            gameReplay = readGameLog(options.gameReplayPath); // the trick-art game's views (SPEC 6.10, 17.3)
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
        surfaceCount.store(enabledSurfaces(screens));
    }

    static int enabledSurfaces(const Screens& s) {
        return int(std::count_if(s.layout.surfaces.begin(), s.layout.surfaces.end(), [](const portal::Surface& f) { return f.enabled; }));
    }

    // ---- experience modes ------------------------------------------------------------------------
    // A mode's screens file: runtime experience_screens, else (window mode) --screens; empty: none.
    std::string screensPathFor(const std::string& mode) const {
        const auto it = runtime.experienceScreens.find(mode);
        if (it != runtime.experienceScreens.end()) return runtimeRelativePath(options.runtimePath, it->second);
        return mode == "window" ? options.screensPath : std::string();
    }

    // Whether a mode can be chosen (SPEC 14.1: enough surfaces; the stereo mode also needs the phone's
    // connection settings). Reads the mode's screens file.
    ModeCheck checkMode(const std::string& mode) const {
        ModeCheck c;
        const ExperienceMode* def = findExperienceMode(mode);
        if (!def) return {false, "unknown_mode", "そのモードはありません", 0};
        const std::string path = screensPathFor(mode);
        if (path.empty()) return {false, "no_screens", def->title + "の面の設定がありません（実行設定 experience_screens." + mode + "）", 0};
        Screens modeScreens;
        try {
            modeScreens = loadScreens(path);
            c.surfaces = enabledSurfaces(modeScreens);
        } catch (const std::exception& e) {
            return {false, "screens_unreadable", def->title + "の面の設定を読めません：" + std::string(e.what()), 0};
        }
        if (c.surfaces < def->requiredSurfaces) {
            c.code = "too_few_surfaces";
            c.reason = "面が足りません（" + def->title + "は" + std::to_string(def->requiredSurfaces) + "面、設定は" + std::to_string(c.surfaces) + "面）";
            return c;
        }
        // The Window's own screens (--present): every display the mode's screens name must be connected
        // (Sidecar, AirPlay; docs/madoverse/stereo-displays.md).
        if (options.presenter) {
            const std::string missing = missingDisplaysReason(resolveOutputs(presentationPlan(modeScreens), options.presenter->displays()));
            if (!missing.empty()) {
                c.code = "displays_missing";
                c.reason = missing;
                return c;
            }
        }
        if (mode == "stereo" && !runtime.phone.configured()) {
            c.code = "no_phone_settings";
            c.reason = "スマートフォンの接続の設定がありません（実行設定 phone.enabled と phone.interface）";
            return c;
        }
        c.available = true;
        return c;
    }

    // checkMode, at most every 2 s per mode (the status is rebuilt every 100 ms).
    ModeCheck cachedModeCheck(const std::string& mode) {
        const int64_t now = nowNs();
        {
            std::lock_guard<std::mutex> lock(modeCheckMutex);
            const auto it = modeChecks.find(mode);
            if (it != modeChecks.end() && now - it->second.first < 2'000'000'000) return it->second.second;
        }
        ModeCheck c = checkMode(mode);
        std::lock_guard<std::mutex> lock(modeCheckMutex);
        modeChecks[mode] = {now, c};
        return c;
    }

    std::string currentMode() const {
        std::lock_guard<std::mutex> lock(sceneMutex);
        return experienceMode;
    }
    std::string currentScreensPath() const {
        std::lock_guard<std::mutex> lock(sceneMutex);
        return screensPathNow;
    }

    // SPEC 10.6: the runtime setting wins over the scene; auto follows the scene. The stereo mode uses
    // the eye as it is (SPEC 10.7).
    ZAxisMode effectiveZMode() const {
        if (experienceMode == "stereo") return ZAxisMode::tracked;
        return runtime.eyeZMode == "auto" ? sceneZ.mode : zAxisModeFromString(runtime.eyeZMode);
    }

    // The eye_z_mode of a mode's profile, when it names one: the mode's default for a pack (chooseZMode).
    // The built-in lab has none (tracked).
    std::optional<ZAxisMode> modeZDefault(const PackManifest* pack, const std::string& mode) const {
        if (!pack || mode == "stereo") return std::nullopt;
        const std::string z = runtime.viewpointFor(mode).eyeZMode;
        return z == "auto" ? std::nullopt : std::optional<ZAxisMode>(zAxisModeFromString(z));
    }
    // The user's change (POST /api/v1/viewpoint) of one key: "viewpoint", and the profile when it sets the key.
    template <class Set>
    static void setViewpointKey(RuntimeConfig& c, const std::string& profile, const std::string& key, Set set) {
        set(static_cast<ViewpointSettings&>(c));
        const auto keys = c.viewpointProfileKeys.find(profile);
        if (keys != c.viewpointProfileKeys.end() && std::find(keys->second.begin(), keys->second.end(), key) != keys->second.end())
            set(c.viewpointProfiles[profile]);
    }

    void makeProvider() {
        const ViewpointSettings vp = runtime.viewpointFor(activeProfile);
        EyeProviderConfig config;
        config.tracking = trackingConfig;
        config.zMode = effectiveZMode();
        config.eyeZRefM = viewerZRef;
        config.gain = experienceMode == "stereo" ? std::array<double, 3>{1, 1, 1} : vp.viewpointGain; // SPEC 10.7
        config.edgeDim = vp.edgeDim;
        if (trackingRange) config.trackingRange = trackingRange->box;
        config.extrapolationCapNs = int64_t(std::llround(vp.renderTimeExtrapolationMs * 1e6));
        config.predictToDisplay = vp.prediction == "display";
        config.displayLatencyNs = int64_t(std::llround(vp.displayLatencyMs * 1e6));
        config.displaySmoothingNs = int64_t(std::llround(vp.displaySmoothingMs * 1e6));
        config.kalman = vp.estimator == "kalman" || vp.estimator == "imm";
        config.imm = vp.estimator == "imm";
        config.immStillMps = vp.immStillMps;
        config.immSwitchS = vp.immSwitchS;
        for (size_t i = 0; i < 3; ++i) config.kalmanNoiseM[i] = vp.kalmanNoiseMm[i] * 1e-3;
        config.kalmanAccel = vp.kalmanAccel;
        config.zSmoothedGain = vp.zSmoothedGain;
        config.zSmoothing.minCutoffHz = vp.zSmoothingHz;
        config.zSmoothing.beta = vp.zSmoothingBeta;
        config.zSmoothingKalman = vp.zSmoothing == "kalman";
        config.zSmoothingAdaptive = vp.zSmoothing == "adaptive";
        config.zAdaptiveMaxHz = vp.zSmoothingMaxHz;
        config.zAdaptiveSlowMps = vp.zSpeedSlowMps;
        config.zAdaptiveFastMps = vp.zSpeedFastMps;
        config.zKalmanNoiseM = vp.zKalmanNoiseMm * 1e-3;
        config.zKalmanAccel = vp.zKalmanAccel;
        config.kalmanGateSigma = vp.kalmanGateSigma;
        config.zStepLimitM = vp.zStepLimitMm * 1e-3;
        config.edgeExtrapolationNs = int64_t(std::llround(vp.edgeExtrapolationMs * 1e6));
        config.extrapolationRestMps = vp.predictionRestMps;
        config.extrapolationFullMps = vp.predictionFullMps;
        config.viewRule = viewRule();
        provider = std::make_unique<EyeProvider>(screens, config);
        if (activePack) provider->setMaterialVolumes({activePack->supportedEyeVolume});
        makePhoneEye();
    }

    // ---- the stereo mode's phone ---------------------------------------------------------------------
    // The stereo mode's screens admit eyes outside the box and leave out the surfaces seen from behind.
    ViewRule viewRule() const { return experienceMode == "stereo" ? ViewRule::stereo : ViewRule::window; }
    // The phone is the stereo mode's eye for the everyday inputs (camera, mouse); fixed and trajectory
    // stay the exact and synthetic eyes (diagnostics, tests), replay the recording.
    bool phoneInput() const { return experienceMode == "stereo" && (options.mode == "camera" || options.mode == "mouse"); }
    std::string phoneDirectory() const {
        if (!options.phoneDir.empty()) return expandHome(options.phoneDir);
#if defined(__APPLE__)
        return expandHome("~/Library/Application Support/Madoverse/phone");
#else
        return std::string(PORTAL_RESOURCE_ROOT) + "/local/phone";
#endif
    }
    // "": no printed markers (the screen markers alone).
    std::string markersPath() const { return runtime.phone.markers.empty() ? "" : runtimeRelativePath(options.runtimePath, runtime.phone.markers); }
    // The markers drawn on the screens this cycle: the stereo mode's, while its eye's layout holds them.
    bool screenMarkersShown() const { return experienceMode == "stereo" && runtime.phone.screenMarkers.enabled && phoneEye; }

    // The eye's settings: the runtime phone keys, and the stereo profile's prediction keys when it sets them
    // (otherwise the phone's own starting values, phone_eye.hpp).
    PhoneEyeConfig phoneEyeConfig() const {
        PhoneEyeConfig c;
        c.staleNs = int64_t(std::llround(runtime.phone.staleMs * 1e6));
        c.lostNs = int64_t(std::llround(runtime.phone.lostS * 1e9));
        c.pose.inlierThresholdPx = runtime.phone.poseInlierPx;
        c.pose.maxRmsPx = runtime.phone.poseMaxRmsPx;
        const ViewpointSettings vp = runtime.viewpointFor("stereo");
        const auto keys = runtime.viewpointProfileKeys.find("stereo");
        auto sets = [&](const char* key) {
            return keys != runtime.viewpointProfileKeys.end() && std::find(keys->second.begin(), keys->second.end(), key) != keys->second.end();
        };
        c.predictionCapNs = std::min<int64_t>(100'000'000, int64_t(std::llround(vp.renderTimeExtrapolationMs * 1e6)));
        // With another Mac drawing a surface, every display shows the cycle T_N later (remote_surfaces.budget_ms).
        const double budgetMs = runtime.remoteSurfaces.configured() ? runtime.remoteSurfaces.budgetMs : 0;
        c.displayLatencyNs = std::clamp<int64_t>(int64_t(std::llround((vp.displayLatencyMs + budgetMs) * 1e6)), 0, 100'000'000);
        c.restMps = vp.predictionRestMps;
        c.fullMps = vp.predictionFullMps;
        if (sets("kalman_accel")) c.accel = vp.kalmanAccel;
        if (sets("kalman_gate_sigma")) c.gateSigma = vp.kalmanGateSigma;
        if (activePack) c.volumes = {activePack->supportedEyeVolume};
        return c;
    }

    void makePhoneEye() {
        phoneEye.reset();
        phoneEyeError.clear();
        if (experienceMode != "stereo") return;
        try {
            MarkerLayout layout = markerLayoutWithScreens(screens, markersPath(), runtime.phone.screenMarkers);
            // The markers the placement calibration found disagreeing stay out of the eye (SPEC 10.7).
            layout.markers.erase(std::remove_if(layout.markers.begin(), layout.markers.end(),
                                                [&](const MarkerPlacement& m) {
                                                    return std::find(placementExcluded.begin(), placementExcluded.end(), m.id) != placementExcluded.end();
                                                }),
                                 layout.markers.end());
            phoneEye = std::make_unique<PhoneEye>(screens, layout, phoneEyeConfig());
        } catch (const std::exception& e) {
            phoneEyeError = e.what();
            return;
        }
        // A phone already connected stays connected for the new eye (a reload, a new scene's settings).
        std::shared_ptr<PhoneGateway> g;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            g = phoneGateway;
        }
        if (g) {
            const PhoneGatewayStatus st = g->status();
            if (st.connected) phoneEye->apply(PhoneEvent{PhoneEvent::Kind::connected, nowNs(), st.deviceId, {}, 0, ""});
        }
    }

    void pushPhoneEvent(PhoneEvent e) {
        std::lock_guard<std::mutex> lock(phoneEventsMutex);
        phoneEvents.push_back(std::move(e));
        // Bounded: a stalled render thread keeps the newest second of frames (and every connection event).
        if (phoneEvents.size() > 256) {
            const auto old = std::find_if(phoneEvents.begin(), phoneEvents.end(), [](const PhoneEvent& x) { return x.kind == PhoneEvent::Kind::markers; });
            if (old != phoneEvents.end()) {
                phoneEvents.erase(old);
                ++phoneEventsDropped;
            }
        }
    }

    // Opens the listener while the stereo mode's eye is the phone and phone.enabled and phone.interface are
    // set (SPEC 13.6); closes it otherwise. Render thread (start-up, mode switches, reloads).
    void updatePhone() {
        std::shared_ptr<PhoneGateway> running;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            running = phoneGateway;
        }
        const bool wanted = phoneInput() && runtime.phone.configured() && phoneEye;
        if (!wanted) {
            if (running) running->stop();
            {
                // What the closed listener delivered belongs to it: a later listener starts empty.
                std::lock_guard<std::mutex> lock(phoneEventsMutex);
                phoneEvents.clear();
            }
            if (running && phoneEye) phoneEye->apply(PhoneEvent{PhoneEvent::Kind::disconnected, nowNs(), "", {}, 0, ""});
            std::lock_guard<std::mutex> lock(phoneMutex);
            phoneGateway.reset();
            phoneError = !phoneInput() || !runtime.phone.configured() ? "" : phoneEyeError;
            return;
        }
        if (running) return;
        std::string error;
        std::shared_ptr<PhoneGateway> g;
        try {
            if (!phoneTlsAvailable()) throw std::runtime_error("tls_unavailable: " + phoneTlsLibrary());
            if (!phoneTls) {
                phoneIdentity = loadOrCreatePhoneIdentity(phoneDirectory());
                phoneTls = std::make_unique<PhoneTlsServer>(*phoneIdentity);
            }
            PhoneGatewayConfig c;
            c.interface = runtime.phone.interface;
            c.port = runtime.phone.port;
            c.pairingTtlNs = int64_t(std::llround(runtime.phone.pairingCodeTtlS * 1e9));
            c.devicesPath = (std::filesystem::path(phoneDirectory()) / "phone-devices.json").string();
            c.transport = "tls";
            c.fingerprint = phoneIdentity->fingerprint;
            c.dictionary = phoneEye->layout().dictionary;
            // Every marker, the left-out ones too: the next calibration checks them again.
            for (const auto& m : markerLayoutWithScreens(screens, markersPath(), runtime.phone.screenMarkers).markers) c.markerIds.push_back(m.id);
            g = std::make_shared<PhoneGateway>(c, phoneTls->factory(5000), [this](PhoneEvent e) { pushPhoneEvent(std::move(e)); });
            g->start(); // where it listens is in the status (experience.phone)
        } catch (const std::exception& e) {
            error = e.what();
            g.reset();
        }
        std::lock_guard<std::mutex> lock(phoneMutex);
        phoneGateway = g;
        phoneError = error;
    }

    // Opens the listener for the surfaces another Mac draws while the stereo mode runs with remote_surfaces
    // configured (the cable's interface); closes it otherwise; keeps the pack and screens it requires current.
    // Render thread (start-up, mode switches, scene changes, reloads).
    void updateRemote() {
        std::shared_ptr<RemoteSurfaceGateway> running;
        {
            std::lock_guard<std::mutex> lock(remoteMutex);
            running = remoteGateway;
        }
        if (experienceMode != "stereo" || !runtime.remoteSurfaces.configured()) {
            if (running) running->stop();
            std::lock_guard<std::mutex> lock(remoteMutex);
            remoteGateway.reset();
            remoteError.clear();
            return;
        }
        std::string error;
        RemoteExpected expected;
        try {
            expected = remoteExpected();
        } catch (const std::exception& e) {
            error = e.what();
        }
        if (running) {
            running->setExpected(expected);
            if (remotePlacementRevision != placementRevision) running->setPlacement(remotePlacement());
            remotePlacementRevision = placementRevision;
            return;
        }
        std::shared_ptr<RemoteSurfaceGateway> g;
        try {
            if (!phoneTlsAvailable()) throw std::runtime_error("tls_unavailable: " + phoneTlsLibrary());
            if (!phoneTls) {
                phoneIdentity = loadOrCreatePhoneIdentity(phoneDirectory());
                phoneTls = std::make_unique<PhoneTlsServer>(*phoneIdentity);
            }
            RemoteSurfaceConfig c;
            c.interface = runtime.remoteSurfaces.interface;
            c.port = runtime.remoteSurfaces.port;
            c.pairingTtlNs = int64_t(std::llround(runtime.remoteSurfaces.pairingCodeTtlS * 1e9));
            c.devicesPath = (std::filesystem::path(phoneDirectory()) / "remote-devices.json").string();
            c.transport = "tls";
            c.fingerprint = phoneIdentity->fingerprint;
            c.surfaces = runtime.remoteSurfaces.surfaces;
            c.budgetMs = runtime.remoteSurfaces.budgetMs;
            g = std::make_shared<RemoteSurfaceGateway>(c, phoneTls->factory(5000));
            g->setExpected(expected);
            g->setPlacement(remotePlacement()); // after every welcome
            remotePlacementRevision = placementRevision;
            g->start(); // where it listens is in the status (experience.remote_surfaces)
        } catch (const std::exception& e) {
            error = e.what();
            g.reset();
        }
        std::lock_guard<std::mutex> lock(remoteMutex);
        remoteGateway = g;
        remoteError = error;
    }

    // The pack and the screens a remote must have: the active pack's files and the screens file (SHA-256).
    RemoteExpected remoteExpected() const {
        RemoteExpected e;
        if (!activePack) return e;
        e.packId = activePack->id;
        e.packVersion = activePack->version;
        e.packSha256 = remotePackSha256(activePack->directory);
        e.screensSha256 = sha256File(screensPathNow);
        return e;
    }

    void stopRemote() {
        std::shared_ptr<RemoteSurfaceGateway> g;
        {
            std::lock_guard<std::mutex> lock(remoteMutex);
            g.swap(remoteGateway);
        }
        if (g) g->stop();
    }

    // This cycle's view to each remote surface whose Mac is connected and matches; they and the local
    // displays show it at T_N = the cycle's start + budget. Render thread, after the family is complete.
    void sendRemoteViews(const ViewFamily& family) {
        remotePresentAtNs = 0;
        if (experienceMode != "stereo") return;
        std::shared_ptr<RemoteSurfaceGateway> g;
        {
            std::lock_guard<std::mutex> lock(remoteMutex);
            g = remoteGateway;
        }
        if (!g) return;
        const int64_t at = family.startedNs + int64_t(std::llround(runtime.remoteSurfaces.budgetMs * 1e6));
        for (const auto& id : runtime.remoteSurfaces.surfaces)
            if (g->ready(id)) {
                g->sendView(remoteViewSample(family, id, at));
                remotePresentAtNs = at;
            }
    }

    // SPEC 6.9 and remote-surface.md: the listener, the remote Mac, what it showed and how late. Never a
    // token or a code. Render thread.
    std::string remoteJson() {
        if (!runtime.remoteSurfaces.configured()) return "null";
        std::shared_ptr<RemoteSurfaceGateway> g;
        std::string error;
        {
            std::lock_guard<std::mutex> lock(remoteMutex);
            g = remoteGateway;
            error = remoteError;
        }
        const RemoteSurfaceStatus s = g ? g->status() : RemoteSurfaceStatus{};
        std::ostringstream o;
        o << "{\"listening\":" << (s.listening ? "true" : "false") << ",\"interface\":" << jsonQuote(runtime.remoteSurfaces.interface)
          << ",\"address\":" << jsonQuote(s.address) << ",\"port\":" << (s.listening ? s.port : runtime.remoteSurfaces.port)
          << ",\"transport\":" << jsonQuote(s.listening ? s.transport : "") << ",\"error\":" << jsonQuote(error) << ",\"surfaces\":[";
        for (size_t i = 0; i < runtime.remoteSurfaces.surfaces.size(); ++i) o << (i ? "," : "") << jsonQuote(runtime.remoteSurfaces.surfaces[i]);
        o << "],\"budget_ms\":" << runtime.remoteSurfaces.budgetMs << ",\"connected\":" << (s.connected ? "true" : "false") << ",\"device\":"
          << (s.connected ? "{\"id\":" + jsonQuote(s.deviceId) + ",\"name\":" + jsonQuote(s.deviceName) + ",\"surface\":" + jsonQuote(s.surface) + "}"
                          : std::string("null"))
          << ",\"last_close\":" << jsonQuote(s.lastClose) << ",\"devices\":" << s.devices << ",\"pairing\":{\"active\":" << (s.pairingActive ? "true" : "false")
          << ",\"expires_in_s\":" << s.pairingExpiresInS << "},\"counts\":{\"connections\":" << s.connections << ",\"sent\":" << s.sent
          << ",\"superseded\":" << s.superseded << ",\"presented\":" << s.presented << ",\"missed\":" << s.missed << ",\"late\":" << s.late
          << ",\"pings\":" << s.pings << "},\"late_ms\":{\"p50\":" << s.lateP50Ms << ",\"p95\":" << s.lateP95Ms << "},\"render_p95_ms\":" << s.renderP95Ms
          << ",\"rejected\":{";
        bool first = true;
        for (const auto& [reason, count] : s.rejected) {
            o << (first ? "" : ",") << jsonQuote(reason) << ":" << count;
            first = false;
        }
        o << "}}";
        return o.str();
    }

    void stopPhone() {
        std::shared_ptr<PhoneGateway> g;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            g.swap(phoneGateway);
        }
        if (g) g->stop();
    }

    // ---- the stereo mode's placement calibration (placement_calibration.hpp, SPEC 10.7) ----------------
    std::string placementPath() const { return (std::filesystem::path(phoneDirectory()) / "placement.json").string(); }

    // A mode's screens with the placement kept from the stereo mode's last calibration of the same screens file
    // (its SHA-256); any other mode, no kept placement or another file's: as the file says.
    struct Placed {
        Screens screens, base;
        std::string source = "file", note;
        std::vector<SurfaceCorrection> corrections;
        std::vector<int> excluded;
    };
    Placed placedScreens(const Screens& base, const std::string& screensPath, const std::string& mode) const {
        Placed p;
        p.screens = p.base = base;
        if (mode != "stereo" || !runtime.phone.calibration.enabled) return p;
        try {
            const auto saved = loadPlacement(placementPath());
            if (!saved) return p;
            if (saved->screensSha256 != sha256File(screensPath)) {
                p.note = "the kept placement is for another screens file";
                return p;
            }
            for (const auto& c : saved->surfaces) {
                const Surface* s = findSurface(base, c.surfaceId);
                if (!s || !s->enabled) {
                    p.note = "the kept placement names a surface these screens do not enable: " + c.surfaceId;
                    return p;
                }
            }
            Screens placed = applyPlacement(base, saved->surfaces);
            validateScreens(placed);
            p.screens = std::move(placed);
            p.source = "saved";
            p.corrections = saved->surfaces;
            p.excluded = saved->excludedMarkers;
        } catch (const std::exception& e) {
            p.note = std::string("the kept placement is unreadable: ") + e.what();
        }
        return p;
    }
    // After the screens were applied (a start, a mode switch, a reload).
    void adoptPlacement(Placed p) {
        baseScreens = std::move(p.base);
        placementSource = std::move(p.source);
        placementNote = std::move(p.note);
        placementCorrections = std::move(p.corrections);
        placementExcluded = std::move(p.excluded);
        ++placementRevision;
    }

    // A new calibration from the screens file's placement (every start of the stereo mode, a reload, a request):
    // the phone's next frames feed it while the eye keeps the placement in use. It needs the phone as the eye,
    // the screen markers and two surfaces or more.
    void startPlacementCalibration() {
        placementCalibrator.reset();
        placementFirstFrameNs = 0;
        placementError.clear();
        ++placementJob; // a solve still running belongs to an older calibration: its result is dropped
        if (experienceMode != "stereo" || !phoneInput() || !phoneEye || !runtime.phone.calibration.enabled || !runtime.phone.screenMarkers.enabled ||
            enabledSurfaces(baseScreens) < 2) {
            placementState = "off";
            return;
        }
        PlacementCalibrationConfig config;
        config.minSamples = runtime.phone.calibration.minSamples;
        try {
            placementCalibrator = std::make_shared<PlacementCalibrator>(baseScreens, markerLayoutWithScreens(baseScreens, "", runtime.phone.screenMarkers),
                                                                        runtime.phone.screenMarkers, config);
            placementState = "waiting";
        } catch (const std::exception& e) {
            placementState = "failed";
            placementError = e.what();
        }
    }

    // At a cycle boundary: a requested calibration starts; one with enough samples (or max_s after its first
    // frame) is solved on a worker; a solved one is applied.
    void advancePlacement(int64_t now) {
        if (placementRequested.exchange(false)) startPlacementCalibration();
        if (placementSolving.valid() && placementSolving.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            std::pair<uint64_t, PlacementResult> solved{placementJob, {}};
            try {
                solved = placementSolving.get();
            } catch (const std::exception& e) {
                solved.second.reason = std::string("solve: ") + e.what();
            }
            if (solved.first == placementJob) finishPlacement(solved.second, now);
        }
        if (!placementCalibrator || placementState == "solving" || placementSolving.valid()) return;
        const bool timeUp = placementFirstFrameNs && now - placementFirstFrameNs > int64_t(runtime.phone.calibration.maxS * 1e9);
        if (!placementCalibrator->ready() && !timeUp) return;
        placementState = "solving";
        placementSolving = std::async(std::launch::async, [c = placementCalibrator, job = placementJob] { return std::make_pair(job, c->solve()); });
    }

    // The solved placement: the screens corrected, the eye made again without the markers left out, another
    // Mac told, and the result kept for the next start (placement.json). Not solved: the placement stays.
    void finishPlacement(const PlacementResult& r, int64_t now) {
        placementLast = r;
        placementCalibrator.reset();
        placementShownUntilNs = now + 4'000'000'000;
        auto fail = [&](const std::string& why) {
            placementState = "failed";
            placementError = why;
            placementResultText = phoneCodeText("calibration_failed");
            notify(placementResultText);
        };
        if (!r.ok) return fail(r.reason);
        try {
            Screens placed = applyPlacement(baseScreens, r.surfaces);
            validateScreens(placed); // as a screens file would be (the reference eye still sees every required surface)
            applyScreens(std::move(placed));
        } catch (const std::exception& e) {
            return fail(e.what());
        }
        placementSource = "calibrated";
        placementNote.clear();
        placementCorrections = r.surfaces;
        placementExcluded = r.excludedMarkers;
        ++placementRevision;
        makeProvider(); // the eye on the new placement (and the phone, still connected, stays so)
        updateRemote(); // the placement to another Mac
        {
            std::lock_guard<std::mutex> lock(debugMutex);
            debugStereoState.markers.clear();
        }
        try {
            SavedPlacement saved;
            saved.screensSha256 = sha256File(screensPathNow);
            saved.surfaces = r.surfaces;
            saved.excludedMarkers = r.excludedMarkers;
            saved.calibratedUnixS = int64_t(std::time(nullptr));
            savePlacement(placementPath(), saved);
        } catch (const std::exception& e) {
            placementError = std::string("not kept: ") + e.what();
        }
        placementState = "done";
        std::ostringstream text;
        text << phoneCodeText("calibrated") << "（";
        for (size_t i = 0; i < r.surfaces.size(); ++i)
            text << (i ? "、" : "") << r.surfaces[i].surfaceId << " " << std::fixed << std::setprecision(1) << r.surfaces[i].rotationDeg << "°・"
                 << std::setprecision(0) << r.surfaces[i].translationMm << " mm";
        if (!r.excludedMarkers.empty()) {
            text << "。使わない印：";
            for (size_t i = 0; i < r.excludedMarkers.size(); ++i) text << (i ? "、" : "") << r.excludedMarkers[i];
        }
        text << "）";
        placementResultText = text.str();
        notify(placementResultText);
    }

    // While measuring the phone is guided (with the progress, in steps of 10%), then told the result for 4 s.
    void placementNotice(int64_t now, std::string& notice, std::string& text) const {
        if (placementState == "waiting" || placementState == "measuring") {
            const int percent = placementCalibrator ? int(placementCalibrator->progress() * 10) * 10 : 0;
            notice = "calibrating";
            text = phoneCodeText("calibrating") + "（" + std::to_string(percent) + "%）";
        } else if (placementState == "solving") {
            notice = "calibrating";
            text = "画面の置き方を計算しています";
        } else if (now < placementShownUntilNs && (placementState == "done" || placementState == "failed")) {
            notice = placementState == "done" ? "calibrated" : "calibration_failed";
            text = placementResultText;
        }
    }

    RemotePlacement remotePlacement() const {
        RemotePlacement p;
        p.revision = placementRevision;
        p.surfaces = placementCorrections;
        return p;
    }

    // experience.phone.calibration: what is being measured, the placement in use and the last result.
    std::string placementStatusJson() const {
        std::ostringstream o;
        o << std::setprecision(6) << "{\"enabled\":" << (runtime.phone.calibration.enabled ? "true" : "false") << ",\"state\":" << jsonQuote(placementState)
          << ",\"progress\":" << (placementCalibrator ? placementCalibrator->progress() : placementState == "done" ? 1.0 : 0.0) << ",\"samples\":{";
        if (placementCalibrator) {
            bool first = true;
            for (const auto& [id, n] : placementCalibrator->samples()) {
                o << (first ? "" : ",") << jsonQuote(id) << ':' << n;
                first = false;
            }
        }
        o << "},\"source\":" << jsonQuote(placementSource) << ",\"revision\":" << placementRevision << ",\"note\":" << jsonQuote(placementNote)
          << ",\"error\":" << jsonQuote(placementError) << ",\"surfaces\":[";
        for (size_t i = 0; i < placementCorrections.size(); ++i) {
            const SurfaceCorrection& c = placementCorrections[i];
            o << (i ? "," : "") << "{\"id\":" << jsonQuote(c.surfaceId) << ",\"rotation_deg\":" << rotationDifferenceDeg(c.correction, RigidTransform{})
              << ",\"translation_mm\":" << portal::length(c.correction.t) * 1000 << '}';
        }
        o << "],\"excluded_markers\":[";
        for (size_t i = 0; i < placementExcluded.size(); ++i) o << (i ? "," : "") << placementExcluded[i];
        o << "],\"last\":";
        if (!placementLast) o << "null";
        else {
            const PlacementResult& r = *placementLast;
            o << "{\"ok\":" << (r.ok ? "true" : "false") << ",\"reason\":" << jsonQuote(r.reason) << ",\"frames\":" << r.frames << ",\"surfaces\":[";
            for (size_t i = 0; i < r.surfaces.size(); ++i)
                o << (i ? "," : "") << "{\"id\":" << jsonQuote(r.surfaces[i].surfaceId) << ",\"samples\":" << r.surfaces[i].samples << ",\"spread_deg\":"
                  << r.surfaces[i].spreadDeg << ",\"spread_mm\":" << r.surfaces[i].spreadMm << '}';
            o << "],\"markers\":{";
            bool first = true;
            for (const auto& [id, m] : r.markers) {
                o << (first ? "" : ",") << '"' << id << "\":{\"seen\":" << m.seen << ",\"disagreed\":" << m.disagreed << ",\"median_px\":" << m.medianResidualPx
                  << ",\"excluded\":" << (m.excluded ? "true" : "false") << '}';
                first = false;
            }
            o << "}}";
        }
        o << '}';
        return o.str();
    }

    // The phone's eye for this cycle: the events delivered since the last one, in capture order (SPEC
    // 10.7), then the eye; the phone hears how its pose is doing and the notices (lost, out of range).
    RenderEye phoneFrame(int64_t now) {
        std::vector<PhoneEvent> events;
        {
            std::lock_guard<std::mutex> lock(phoneEventsMutex);
            events.swap(phoneEvents);
        }
        orderPhoneEvents(events);
        if (phoneEye && !options.recordDir.empty() && !phoneLog)
            phoneLog = std::make_unique<PhoneLog>((std::filesystem::path(options.recordDir) / "phone.jsonl").string());
        if (phoneEye)
            for (const auto& e : events) {
                if (e.kind == PhoneEvent::Kind::shoot) { // the game's light arrow, judged on this cycle's view
                    pendingShots.push_back({e.seq, true});
                    continue;
                }
                // A calibration that failed starts again when the phone connects (it may have been away or
                // pointed elsewhere); one measuring keeps going.
                if (e.kind == PhoneEvent::Kind::connected && placementState == "failed") startPlacementCalibration();
                if (placementCalibrator && placementState != "solving" && e.kind == PhoneEvent::Kind::markers) {
                    placementCalibrator->add(e.frame.markers, e.frame.intrinsics);
                    // max_s counts from the first frame with markers to use, not from the first frame (the phone
                    // sends empty ones while it points elsewhere: on 2026-10-26 the first 32 s were empty).
                    if (!placementFirstFrameNs && placementCalibrator->frames() > 0) {
                        placementFirstFrameNs = now;
                        placementState = "measuring";
                    }
                }
                phoneEye->apply(e);
                if (phoneLog) phoneLog->event(e, phoneEye->status());
                if (e.kind == PhoneEvent::Kind::markers && debugView.load()) { // the processing view: the last markers seen
                    std::lock_guard<std::mutex> lock(debugMutex);
                    debugStereoState.frame = e.frame;
                    debugStereoState.haveFrame = true;
                }
            }
        if (!phoneEye || !trackingEnabled.load()) {
            // No layout of the markers, or tracking off (SPEC 14.1): the common reference eye.
            provider->setManualEye(screens.layout.referenceEye, EyeSource::reference, now, true);
            return provider->frame(now);
        }
        const RenderEye r = phoneEye->frame(now);
        if (phoneLog) phoneLog->frame(now, r);
        if (debugView.load()) {
            std::lock_guard<std::mutex> lock(debugMutex);
            DebugStereo& d = debugStereoState;
            d.have = true;
            d.status = phoneEye->status();
            d.view = phoneEye->view();
            d.eye = r;
            if (d.markers.empty()) d.markers = phoneEye->layout().markers;
        }
        std::shared_ptr<PhoneGateway> g;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            g = phoneGateway;
        }
        const PhoneEyeStatus& st = phoneEye->status();
        std::string notice = st.state == "phone_lost" ? "phone_lost" : st.state == "outside_eyebox" ? "out_of_range" : "none";
        std::string text = notice == "none" ? "" : phoneCodeText(notice);
        if (notice != "phone_lost") placementNotice(now, notice, text); // the calibration's guide, then its result
        const std::string key = notice + "\n" + text;
        if (notice == "phone_lost" && phoneNotice.rfind("phone_lost\n", 0) != 0) notify(text); // on the three screens too (SPEC 10.7)
        phoneNotice = key;
        // The phone hears each change; one that connects starts without a notice and hears the current one.
        if (g && st.connected) {
            if (key != phoneNoticeSent) g->sendNotice(notice, text);
            phoneNoticeSent = key;
        } else phoneNoticeSent = "none\n";
        if (g && st.connected) g->sendPoseStatus(phonePoseStatus(st));
        return r;
    }

    // ---- the trick-art game (SPEC 6.10, F61; M15) ------------------------------------------------
    // A committed scene's game: the judge starts from the figures already found (the progress file; a
    // replay from the recording's start of the same pack) and the clears' effects start over.
    void startGame(const Incoming& in) {
        stageAdvanceAtNs = 0; // a scene that comes in (the next stage, or one chosen) ends the wait for the next stage
        stageAdvanceTo.clear();
        judge.reset();
        gameMotionCues.clear();
        gameSoundCues.clear();
        gameClearTimes.clear();
        gameShots.clear();
        pendingShots.clear();
        gameShotCount = gameHits = gameShotsIgnored = 0;
        lastGameCycle = {};
        gameSound = in.sound;
        gamePack = in.game;
        gameError = in.gameError;
        gamePackId = in.pack ? in.pack->id : "";
        gamePackVersion = in.pack ? in.pack->version : 0;
        if (gamePack && experienceMode == "stereo") {
            std::set<std::string> found;
            if (options.mode == "replay") {
                gameReplayNext = gameReplay.size();
                for (size_t i = 0; i < gameReplay.size(); ++i)
                    if (gameReplay[i].kind == GameLogLine::Kind::start && gameReplay[i].packId == gamePackId && gameReplay[i].version == gamePackVersion) {
                        found = gameReplay[i].found;
                        gameReplayNext = i + 1;
                        break;
                    }
            } else {
                try {
                    if (!progress) progress = std::make_unique<TrickProgressStore>(defaultTrickProgressPath());
                    found = progress->found(gamePackId, gamePackVersion);
                } catch (const std::exception& e) {
                    gameError = std::string("progress: ") + e.what(); // play on without remembering
                    progress.reset();
                }
            }
            judge = std::make_unique<TrickJudge>(gamePack->game, gamePack->boundingRadii, found);
            gameClearTimes.clear();
            for (const auto& id : found) gameClearTimes[id] = kTrickFoundBefore; // found before: its changes are complete
            GameLogLine start;
            start.kind = GameLogLine::Kind::start;
            start.view.timeNs = nowNs();
            start.packId = gamePackId;
            start.version = gamePackVersion;
            start.found = judge->cleared();
            writeGameLog(start);
        }
        publishGame();
    }

    void writeGameLog(const GameLogLine& line) {
        if (options.recordDir.empty()) return;
        if (!gameLog) {
            std::filesystem::create_directories(options.recordDir);
            gameLog = std::make_unique<std::ofstream>((std::filesystem::path(options.recordDir) / "game.jsonl").string(), std::ios::app);
        }
        *gameLog << gameLogText(line);
        if (line.kind != GameLogLine::Kind::view) gameLog->flush();
    }

    // Once per render cycle, after the eye and the motion time are fixed: the judge sees the phone camera
    // the cycle is drawn for (a replay: every recorded view up to this cycle's recorded time, so clears
    // land on the same cycles), the clears start their effects, and every surface gets the same cues and
    // hint light (SPEC 6.10, 7.3).
    void updateGame(const RenderEye& eye, ViewFamily& family) {
        if (gameResetRequested.exchange(false)) resetGame(eye.renderNs, family.motionTimeNs);
        for (int n = gameShotsRequested.exchange(0); n > 0; --n) pendingShots.push_back({0, false});
        if (!judge) {
            pendingShots.clear();
            return;
        }
        if (options.mode == "replay") {
            pendingShots.clear(); // a replay shoots what the recording shot
            while (gameReplayNext < gameReplay.size() && gameReplay[gameReplayNext].kind != GameLogLine::Kind::start &&
                   gameReplay[gameReplayNext].view.timeNs <= eye.renderNs) {
                const GameLogLine& l = gameReplay[gameReplayNext++];
                if (l.kind == GameLogLine::Kind::view) judgeView(l.view);
                else if (l.kind == GameLogLine::Kind::shoot) shootOn(lastGameView, l.seq, false);
                else if (l.kind == GameLogLine::Kind::reset) resetGame(l.view.timeNs, l.view.motionTimeNs);
            }
        } else {
            TrickView v;
            v.timeNs = eye.renderNs;
            v.motionTimeNs = family.motionTimeNs;
            v.worldFromCamera.t = eye.renderEyeWorldM;
            if (phoneInput() && phoneEye && eye.source == EyeSource::phone) {
                const PhoneView pv = phoneEye->view();
                v.tracking = pv.valid && phoneEye->status().state == "tracking";
                v.worldFromCamera = pv.worldFromCamera;
                v.intrinsics = pv.intrinsics;
                v.displayRotationDeg = pv.orientationDeg;
            }
            judgeView(v);
            for (const auto& s : pendingShots) shootOn(v, s.seq, s.phone);
            pendingShots.clear();
        }
        if (debugView.load()) {
            std::lock_guard<std::mutex> lock(debugMutex);
            debugStereoState.haveGame = true;
            debugStereoState.game = lastGameCycle;
            debugStereoState.figures = judge->game().figures;
            debugStereoState.cleared = judge->cleared();
        }
        family.cues = gameMotionCues;
        // The island changes (the user, 2026-10-26): nodes revealed, concealed and hidden figures' pieces,
        // scaled about their centres on every surface alike.
        if (gamePack)
            for (const auto& [node, scale] : trickNodeScales(judge->game(), gameClearTimes, family.motionTimeNs)) {
                const auto c = gamePack->nodeCentres.find(node);
                if (scale == 1.0 || c == gamePack->nodeCentres.end()) continue;
                portal::Mat4 m = portal::Mat4::identity();
                m.m[0] = m.m[5] = m.m[10] = scale;
                m.m[12] = c->second.x * (1 - scale), m.m[13] = c->second.y * (1 - scale), m.m[14] = c->second.z * (1 - scale);
                family.nodeTransforms.emplace_back(node, m);
            }
        if (const TrickFigure* f = judge->figure(lastGameCycle.hintFigure)) family.glows = trickHintGlows(*f, lastGameCycle.hint);
        // The light arrows: drawn while they fly and burst (a function of the motion time, every surface alike).
        gameShots.erase(std::remove_if(gameShots.begin(), gameShots.end(), [&](const TrickShot& s) { return trickShotOver(s, family.motionTimeNs); }),
                        gameShots.end());
        if (gameShots.size() > 16) gameShots.erase(gameShots.begin(), gameShots.end() - 16);
        for (const auto& s : gameShots) {
            const std::vector<Particle> lights = trickArrowParticles(s, family.motionTimeNs);
            family.particles.insert(family.particles.end(), lights.begin(), lights.end());
        }
        publishGame();
        sendGame(eye.renderNs, false);
    }

    // A shot of the light arrow (clear: shoot; the user's "射抜く", 2026-10-26), judged on a cycle's view:
    // its arrow is drawn from that cycle on, a hit clears the figure when the arrow arrives, the record
    // keeps the shot (a replay shoots it again on the same view) and the phone hears whether it hit. With
    // clear hold a shot is only counted.
    void shootOn(const TrickView& v, uint64_t seq, bool phone) {
        const TrickShotResult r = judge->shoot(v);
        if (!r.judged) {
            ++gameShotsIgnored;
            return;
        }
        ++gameShotCount;
        if (gamePack) {
            Vec3 aim, up;
            trickViewAim(v, aim, up);
            TrickShot s = planTrickShot(*gamePack, screens, v.worldFromCamera.t, aim, up, r.figureId,
                                        trickNodeScales(judge->game(), gameClearTimes, v.motionTimeNs));
            s.seq = seq;
            s.timeNs = v.timeNs;
            s.motionTimeNs = v.motionTimeNs;
            gameShots.push_back(s);
        }
        GameLogLine line;
        line.kind = GameLogLine::Kind::shoot;
        line.view.timeNs = v.timeNs;
        line.view.motionTimeNs = v.motionTimeNs;
        line.seq = seq;
        line.figureId = r.figureId;
        writeGameLog(line);
        if (!r.figureId.empty()) {
            ++gameHits;
            clearFigure(r.clear);
        }
        if (phone)
            if (std::shared_ptr<PhoneGateway> g = connectedGateway()) g->sendJson(phoneShotJson(seq, r.figureId));
    }

    void judgeView(const TrickView& v) {
        lastGameView = v;
        lastGameCycle = judge->update(v);
        GameLogLine line;
        line.view = v;
        writeGameLog(line);
        for (const TrickClear& k : lastGameCycle.cleared) clearFigure(k);
    }

    // A figure found (SPEC 6.10): its effects start at the clear's motion time, the progress file
    // remembers it (not in a replay), the screens and the phone say so.
    void clearFigure(const TrickClear& k) {
        const TrickFigure* f = judge->figure(k.figureId);
        if (!f) return;
        ++gameClears;
        gameClearTimes[k.figureId] = k.motionTimeNs;
        const TrickCues cues = trickClearCues(*f, k);
        gameMotionCues.insert(gameMotionCues.end(), cues.motion.begin(), cues.motion.end());
        if (!cues.sound.empty()) {
            gameSoundCues.insert(gameSoundCues.end(), cues.sound.begin(), cues.sound.end());
            if (gameSound) gameSound->setCues(gameSoundCues);
        }
        GameLogLine line;
        line.kind = GameLogLine::Kind::clear;
        line.view.timeNs = k.timeNs;
        line.view.motionTimeNs = k.motionTimeNs;
        line.figureId = k.figureId;
        writeGameLog(line);
        if (progress && options.mode != "replay") {
            try {
                progress->markFound(gamePackId, gamePackVersion, k.figureId);
            } catch (const std::exception& e) {
                gameError = std::string("progress: ") + e.what();
            }
        }
        const std::string label = f->title.empty() ? f->id : f->title;
        const size_t total = judge->game().figures.size(), found = judge->cleared().size();
        const TrickGame& game = judge->game();
        if (!judge->complete()) notify(label + "を見つけました（" + std::to_string(found) + "／" + std::to_string(total) + "）");
        else if (game.stageNumber == 0) notify(label + "を見つけました。全部の図形を見つけました");
        else if (game.stageNext.empty()) notify(label + "を見つけました。全部のステージをクリアしました");
        else {
            // The next stage a few seconds later, after the clear's effects (SPEC 6.10); not in a replay (its scenes
            // follow the recording).
            notify(label + "を見つけました。ステージ" + std::to_string(game.stageNumber) + "をクリア。まもなく次のステージへ");
            if (options.mode != "replay") {
                stageAdvanceTo = game.stageNext;
                stageAdvanceAtNs = nowNs() + kStageAdvanceNs;
            }
        }
        if (std::shared_ptr<PhoneGateway> g = connectedGateway()) {
            std::ostringstream o;
            o << "{\"v\":1,\"type\":\"cleared\",\"figure_id\":" << jsonQuote(f->id) << ",\"label\":" << jsonQuote(label) << ",\"figures_cleared\":" << found
              << ",\"figures_total\":" << total << '}';
            g->sendJson(o.str());
        }
        sendGame(std::min(k.timeNs, lastGameView.timeNs), true); // a shot's clear is timed at the arrow's arrival, ahead of the cycle
    }

    // Play again (POST /api/v1/experience/game {"action": "reset"}): every figure hidden again, the
    // effects stopped, the progress of this pack's version forgotten (a replay repeats a recorded reset).
    void resetGame(int64_t timeNs, int64_t motionTimeNs) {
        if (!judge) return;
        judge->reset();
        lastGameCycle = {};
        gameShots.clear();
        gameMotionCues.clear();
        gameSoundCues.clear();
        gameClearTimes.clear();
        if (gameSound) gameSound->setCues({});
        if (progress && options.mode != "replay") {
            try {
                progress->reset(gamePackId, gamePackVersion);
            } catch (const std::exception& e) {
                gameError = std::string("progress: ") + e.what();
            }
        }
        GameLogLine line;
        line.kind = GameLogLine::Kind::reset;
        line.view.timeNs = timeNs;
        line.view.motionTimeNs = motionTimeNs;
        writeGameLog(line);
        notify("図形をはじめから探します");
        sendGame(timeNs, true);
    }

    std::shared_ptr<PhoneGateway> connectedGateway() {
        std::shared_ptr<PhoneGateway> g;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            g = phoneGateway;
        }
        return g && g->status().connected ? g : nullptr;
    }

    // The phone's "game" (SPEC 13.6, at most 10 Hz): the figures found, the figure being held (or hinted),
    // how much of hold_s has passed and the hint's strength (its sound rises with it).
    // At a cycle boundary: the next stage's pack when its time has come (its latest version in the library).
    void advanceStage(int64_t now) {
        if (!stageAdvanceAtNs || now < stageAdvanceAtNs) return;
        stageAdvanceAtNs = 0;
        const auto entry = findLibraryPack(libraryDir, stageAdvanceTo, 0);
        if (!entry || !entry->problem.empty() || entry->experience != experienceMode) {
            stageError = "the next stage " + stageAdvanceTo + ": " + (!entry ? "not in the library " + libraryDir : !entry->problem.empty() ? entry->problem : "not a stereo pack");
            notify("次のステージ（" + stageAdvanceTo + "）がライブラリにありません");
            return;
        }
        stageError.clear();
        SceneRequest req;
        req.kind = SceneRequest::library;
        req.packId = entry->packId;
        req.version = entry->version;
        req.directory = entry->directory;
        request(req);
    }

    void sendGame(int64_t now, bool force) {
        if (!judge || (!force && now - lastGameSentNs < 100'000'000)) return;
        std::shared_ptr<PhoneGateway> g = connectedGateway();
        if (!g) return;
        lastGameSentNs = now;
        const TrickCycle& c = lastGameCycle;
        const std::string figure = !c.holding.empty() ? c.holding : c.hintFigure;
        double hold = 0;
        const bool shoot = judge->game().clear == "shoot";
        if (const TrickFigure* f = judge->figure(c.holding); f && !shoot) hold = f->holdS > 0 ? std::min(1.0, c.heldS / f->holdS) : 1.0;
        std::ostringstream o;
        o << std::setprecision(4) << "{\"v\":1,\"type\":\"game\",\"figures_total\":" << judge->game().figures.size()
          << ",\"figures_cleared\":" << judge->cleared().size();
        if (!figure.empty()) o << ",\"figure_id\":" << jsonQuote(figure);
        // clear and ready (2026-10-26): with shoot the phone offers the light arrow, ready while the figure forms.
        o << ",\"hold\":" << hold << ",\"hint\":" << c.hint << ",\"clear\":" << jsonQuote(judge->game().clear)
          << ",\"ready\":" << (shoot && !c.holding.empty() ? "true" : "false");
        if (judge->game().stageNumber > 0) o << ",\"stage\":{\"number\":" << judge->game().stageNumber << ",\"count\":" << judge->game().stageCount << '}';
        o << '}';
        g->sendJson(o.str());
    }

    // experience.game (SPEC 6.9, 6.10) for the status: the judge's view plus the pack, the progress file
    // and why there is no game.
    void publishGame() {
        std::string text = "null";
        if (judge) {
            text = trickGameJson(*judge, lastGameCycle);
            text.pop_back();
            // The clears' effects so far, each from its clear's motion time (SPEC 6.7, 6.8).
            auto cues = [](const std::vector<EffectCue>& list) {
                std::string out = "[";
                for (const auto& c : list) out += (out.size() > 1 ? "," : "") + std::string("{\"id\":") + jsonQuote(c.id) + ",\"start_ns\":" + std::to_string(c.startNs) + "}";
                return out + "]";
            };
            text += ",\"cues\":{\"motion\":" + cues(gameMotionCues) + ",\"sound\":" + cues(gameSoundCues) + "}";
            text += ",\"state\":" + jsonQuote(judge->complete() ? "complete" : "playing") + ",\"pack_id\":" + jsonQuote(gamePackId) +
                    ",\"version\":" + std::to_string(gamePackVersion) + ",\"clears\":" + std::to_string(gameClears) +
                    ",\"shots\":{\"count\":" + std::to_string(gameShotCount) + ",\"hits\":" + std::to_string(gameHits) +
                    ",\"ignored\":" + std::to_string(gameShotsIgnored) + ",\"flying\":" + std::to_string(gameShots.size()) + "}" +
                    ",\"replay\":" + (options.mode == "replay" ? "true" : "false") +
                    (judge->game().stageNumber > 0
                         ? ",\"stage\":{\"number\":" + std::to_string(judge->game().stageNumber) + ",\"count\":" + std::to_string(judge->game().stageCount) +
                               ",\"next\":" + jsonQuote(judge->game().stageNext) + ",\"advance_in_s\":" +
                               (stageAdvanceAtNs ? std::to_string(std::max<int64_t>(0, stageAdvanceAtNs - nowNs()) / 1'000'000 / 1000.0) : std::string("null")) +
                               ",\"error\":" + jsonQuote(stageError) + "}"
                         : std::string()) +
                    ",\"progress_file\":" +
                    jsonQuote(progress ? progress->path() : "") + ",\"error\":" + jsonQuote(gameError) + "}";
        } else if (experienceMode == "stereo")
            text = "{\"state\":" + jsonQuote(gameError.empty() ? "none" : "error") + ",\"pack_id\":" + jsonQuote(gamePackId) + ",\"error\":" + jsonQuote(gameError) + "}";
        std::lock_guard<std::mutex> lock(gameMutex);
        gameStatus = std::move(text);
    }

    std::string gameJson() const {
        std::lock_guard<std::mutex> lock(gameMutex);
        return gameStatus;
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
        o.landmarkFusion = primary->landmarkFusion;
        o.warmStartPose = primary->warmStartPose;
        o.modelPath = options.modelPath;
        o.modelManifestPath = options.modelManifestPath;
        o.faceMeshPath = options.faceMeshPath;
        o.faceMeshManifestPath = options.faceMeshManifestPath;
        if (!options.handModelsDir.empty()) {
            const std::filesystem::path dir = options.handModelsDir;
            o.handDetectorPath = (dir / portal::kHandDetectorFilename).string();
            o.handLandmarksPath = (dir / portal::kHandLandmarksFilename).string();
            o.handManifestPath = (dir / "hand-models.manifest").string();
            o.onHands = [this](uint64_t, int64_t received, int64_t completed, const std::vector<portal::HandPose>& hands) {
                std::lock_guard<std::mutex> lock(handMutex);
                handQueue.push_back({received, completed, hands});
                while (handQueue.size() > 4) handQueue.pop_front();
            };
        }
        o.calibrationPath = primary->trackingCalibration;
        o.referenceEye = screens.layout.referenceEye;
        o.tracking = trackingConfig;
        const std::string cameraId = primary->id;
        o.onObservation = [this, cameraId, generation = calibration.generation](uint64_t sequence, int64_t received, int64_t completed,
                                                                                 const std::vector<portal::EyeCandidate>& candidates,
                                                                                 bool captureTimeKnown) {
            Observation observation{sequence, received, completed, EyeSource::monoPrimary, candidates, generation};
            if (debugView.load()) {
                std::lock_guard<std::mutex> lock(debugMutex);
                debugObservation = {true, captureTimeKnown, received, completed, candidates};
            }
            if (runtime.startupAlignment) {
                std::lock_guard<std::mutex> lock(alignMutex);
                alignView.haveEyes = false;
                for (const auto& c : candidates)
                    if (c.rejectionReason.empty() && c.landmarkVisible[0] && c.landmarkVisible[1]) {
                        alignView.eyesPx = {c.landmarksPx[0], c.landmarksPx[1]};
                        alignView.haveEyes = true;
                        break;
                    }
            }
            if (landmarkLog) {
                if (candidates.empty()) {
                    LandmarkObservation none;
                    none.cameraId = cameraId;
                    none.frameSequence = sequence;
                    none.receivedNs = received;
                    none.exposureKnown = captureTimeKnown;
                    none.completedNs = completed;
                    none.candidateIndex = -1;
                    landmarkLog->write(none);
                }
                for (size_t i = 0; i < candidates.size(); ++i) {
                    LandmarkObservation l;
                    l.cameraId = cameraId;
                    l.frameSequence = sequence;
                    l.receivedNs = received;
                    l.exposureKnown = captureTimeKnown;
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
        if (runtime.startupAlignment) alignCalibration = calibration;
        debugCalibration = calibration;
        o.onPreview = [this](const cv::Mat& bgr) {
            if (runtime.startupAlignment) composeAlignmentInset(bgr);
            composeDebugInset(bgr);
        };
        cameraOptions = o;
        if (cameraPaused.load()) { // started in the stereo mode: the supervisor opens it in the window mode
            {
                std::lock_guard<std::mutex> lock(cameraPtrMutex);
                cameraState = "paused";
            }
            startCameraSupervisor();
            return;
        }
        try {
            auto tracker = std::make_unique<portal::CameraTracker>(o);
            tracker->start();
            std::lock_guard<std::mutex> lock(cameraPtrMutex);
            camera = std::move(tracker);
            cameraState = "running";
        } catch (const std::exception& e) {
            // An unplugged camera is waited for (SPEC 14.5); anything else is a setup error.
            if (portal::cameraDevicePresent(o.device)) throw;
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
                if (cameraPaused.load()) {
                    std::unique_ptr<portal::CameraTracker> closing;
                    {
                        std::lock_guard<std::mutex> lock(cameraPtrMutex);
                        closing = std::move(camera);
                        cameraState = "paused";
                    }
                    if (closing) closing->stop();
                    lastAttempt = 0; // open at once when the window mode returns
                    continue;
                }
                bool down = false;
                {
                    std::lock_guard<std::mutex> lock(cameraPtrMutex);
                    if (cameraState == "paused") cameraState = "reconnecting"; // the window mode again: open it
                    down = !camera || camera->failed();
                    if (down && cameraState == "running") { // a loss (not a pause)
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
                portal::CameraTrackerOptions openWith;
                {
                    std::lock_guard<std::mutex> lock(cameraPtrMutex);
                    old = std::move(camera);
                    ++cameraAttempts;
                    openWith = cameraOptions; // the reference eye follows the mode's screens
                }
                if (old) old->stop();
                old.reset();
                try {
                    auto tracker = std::make_unique<portal::CameraTracker>(openWith);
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
        Screens checkScreens;
        {
            std::lock_guard<std::mutex> lock(shared);
            checkScreens = screensForChecks;
        }
        // A mode switch (SPEC 6.9): the new mode's screens, read and checked here, applied in the black.
        if (!request.experience.empty() && request.experience != currentMode()) {
            const ModeCheck m = checkMode(request.experience);
            if (!m.available) throw std::runtime_error("the " + request.experience + " mode is not available: " + m.code);
            in->screens = loadScreens(request.screensPath);
            checkScreens = *in->screens;
        }
        if (request.kind == SceneRequest::builtin) return in;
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
        if (!request.experience.empty() && pack->experience.mode != request.experience)
            throw std::runtime_error("pack " + pack->id + " is for the " + pack->experience.mode + " mode, not the " + request.experience + " mode");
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
            in->sound = std::make_shared<SoundScene>(spec, clips, motion, pack->toWorld({0, 0, 0}), soundViewOf(checkScreens));
            in->sound->followRainScale(rainScale); // the user's rain (SPEC 2.4)
            o.sound = in->sound;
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
        // The trick-art game (SPEC 6.10): trick.json and the meshes in W for the judge. A game that cannot be
        // read leaves the island to look at (a warning; --validate-pack says what is wrong).
        if (!pack->experience.gameFile.empty()) {
            try {
                in->game = std::make_shared<const TrickPack>(loadTrickPack(*pack));
            } catch (const std::exception& e) {
                in->gameError = e.what();
                in->warnings.push_back({"warning", "game", e.what()});
            }
        }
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
                    if (result->screens) checkScreens = *result->screens;
                    else {
                        std::lock_guard<std::mutex> lock(shared);
                        checkScreens = screensForChecks;
                    }
                    const std::string mode = request.experience.empty() ? currentMode() : request.experience;
                    result->zChoice = chooseZMode(result->pack.get(), result->scene.get(), checkScreens, modeZDefault(result->pack.get(), mode));
                } catch (const std::exception& e) {
                    failure = e.what();
                }
                std::unique_ptr<Incoming> dropped;
                {
                    std::lock_guard<std::mutex> lock(sceneMutex);
                    preparing = false;
                    if (!failure.empty()) {
                        lastActivationError = failure; // the current scene stays (SPEC 11.4, 14.5)
                        const bool modeSwitch = !request.experience.empty() && request.experience != experienceMode;
                        if (modeSwitch) lastModeError = failure;
                        notify(modeSwitch ? "モードを切り替えられませんでした。今のモードを続けます（理由はコントロールに出ます）"
                                          : "風景を開けませんでした。今の風景を続けます（理由はコントロールに出ます）");
                        pendingDescription.clear();
                    } else if (requested) {
                        dropped = std::move(result); // a newer request arrived meanwhile: prepare that one
                    } else {
                        dropped = std::move(ready);
                        ready = std::move(result);
                    }
                }
                retire(std::move(dropped));
#if defined(__GLIBC__)
                malloc_trim(0); // the previous scene's images and meshes, released while preparing this one
#endif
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
#if defined(__GLIBC__)
            malloc_trim(0); // give the freed decoder and audio buffers back (M11: RSS stays near the scenes in use)
#endif
        });
        if (cleanup.size() > 8) {
            for (auto& t : cleanup)
                if (t.joinable()) t.join();
            cleanup.clear();
        }
    }

    uint64_t request(SceneRequest r) {
        std::lock_guard<std::mutex> lock(sceneMutex);
        if (r.experience.empty()) r.experience = experienceMode; // shown in the current mode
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
        bool modeChanged = false;
        if (incoming->screens) {
            // A mode switch (SPEC 6.9): the new mode's surfaces, in the black, before its first scene.
            try {
                Placed placed = placedScreens(*incoming->screens, incoming->request.screensPath, incoming->request.experience);
                applyScreens(placed.screens);
                adoptPlacement(std::move(placed));
            } catch (const std::exception& e) {
                // The surfaces stay as they were: so do the mode and the scene.
                {
                    std::lock_guard<std::mutex> lock(sceneMutex);
                    lastModeError = lastActivationError = e.what();
                    pendingDescription.clear();
                }
                notify("モードを切り替えられませんでした。今のモードを続けます（理由はコントロールに出ます）");
                renderer->abortScene();
                retire(std::move(incoming));
                if (auto p = activePlayback()) p->setAudioTransition(1, fadeNs() / 1e6);
                phase = fadeNs() > 0 ? Phase::fadingIn : Phase::idle;
                phaseStartNs = now;
                return;
            }
            modeChanged = true;
        }
        renderer->commitScene();
        std::shared_ptr<PlaybackSession> old;
        bool profileChanged = false;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            old = std::move(playback);
            playback = incoming->playback;
            activePack = incoming->pack;
            activeScene = incoming->scene;
            activeRequest = incoming->request;
            activeWarnings = incoming->warnings;
            if (modeChanged) {
                experienceMode = incoming->request.experience;
                screensPathNow = incoming->request.screensPath;
                ++modeSwitches;
                lastModeError.clear();
            }
            profileChanged = activeProfile != experienceMode;
            activeProfile = experienceMode;
            ++sceneCommits;
            pendingDescription.clear();
            lastActivationError.clear();
        }
        if (modeChanged) {
            // The eye's source (SPEC 6.9, 10.7): the face camera closes in the stereo mode and opens again
            // in the window mode, with the reference eye of the mode's screens.
            {
                std::lock_guard<std::mutex> lock(cameraPtrMutex);
                cameraOptions.referenceEye = screens.layout.referenceEye;
            }
            cameraPaused = experienceMode == "stereo";
            notify(findExperienceMode(experienceMode)->title + "にしました");
        }
        retire(std::move(old));
        contentEpochBase = lastContentEpoch; // the next scene's epochs continue after the last one used
        prepared.reset();
        provider->setMaterialVolumes(activePack ? std::vector<EyeBox>{activePack->supportedEyeVolume} : std::vector<EyeBox>{});
        if (phoneEye) phoneEye->setMaterialVolumes(activePack ? std::vector<EyeBox>{activePack->supportedEyeVolume} : std::vector<EyeBox>{});
        // The new scene's depth-axis mode: at once while the picture is black, else over 0.5 s.
        sceneZ = incoming->zChoice;
        if (profileChanged || modeChanged) makeProvider(); // another mode's viewpoint settings and surfaces (filters start again)
        if (modeChanged) updatePhone(); // the phone's listener is open only in the stereo mode (SPEC 13.6)
        if (modeChanged) startPlacementCalibration(); // every start of the stereo mode measures the placement again
        updateRemote();                 // another Mac's surfaces: open in the stereo mode, with this pack
        startGame(*incoming);           // the trick-art game of a stereo pack (SPEC 6.10)
        provider->setZMode(effectiveZMode(), now, fadeNs() > 0);
        if (playback) playback->setAudioTransition(0, 0);
        if (playback) playback->setAudioTransition(1, fadeNs() / 1e6);
        if (incoming->request.kind == SceneRequest::library) saveLastScene(incoming->request, experienceMode);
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

    // The last library scene of each mode (SPEC 6.9: switching back shows it again). "last_scene" stays the
    // window mode's, as before the modes.
    static std::map<std::string, std::pair<std::string, uint64_t>> readLastScenes() {
        std::map<std::string, std::pair<std::string, uint64_t>> out;
        try {
            const Json state = Json::parse(readFile(stateFilePath()));
            auto entry = [](const Json* e) -> std::optional<std::pair<std::string, uint64_t>> {
                if (!e || !e->isObject()) return std::nullopt;
                const Json* id = e->find("pack_id");
                const Json* v = e->find("version");
                if (!id || !id->isString() || !v || !v->isNumber()) return std::nullopt;
                return std::make_pair(id->string(), uint64_t(v->number()));
            };
            if (const auto last = entry(state.find("last_scene"))) out["window"] = *last;
            if (const Json* by = state.find("last_scenes"); by && by->isObject())
                for (const auto& [mode, e] : by->members())
                    if (const auto last = entry(&e); last && isExperienceMode(mode)) out[mode] = *last;
        } catch (const std::exception&) {
            // nothing remembered yet
        }
        return out;
    }

    void saveLastScene(const SceneRequest& r, const std::string& mode) {
        try {
            auto scenes = readLastScenes();
            scenes[mode] = {r.packId, r.version};
            auto entry = [](const std::pair<std::string, uint64_t>& e) {
                return "{\"pack_id\":" + jsonQuote(e.first) + ",\"version\":" + std::to_string(e.second) + "}";
            };
            std::string text = "{\"schema_version\":1";
            if (scenes.count("window")) text += ",\"last_scene\":" + entry(scenes["window"]);
            text += ",\"last_scenes\":{";
            bool first = true;
            for (const auto& [m, e] : scenes) {
                text += (first ? "" : ",") + jsonQuote(m) + ":" + entry(e);
                first = false;
            }
            text += "}}\n";
            const std::filesystem::path path = stateFilePath();
            std::filesystem::create_directories(path.parent_path());
            portal::writeFileAtomically(path.string(), text);
        } catch (const std::exception&) {
            // Remembering the last scene is a convenience; failing to write it changes nothing shown.
        }
    }

    // The library's usable packs of a mode, in the library's order (SPEC 6.9).
    std::vector<LibraryEntry> usableScenes(const std::string& mode) const {
        std::vector<LibraryEntry> usable;
        for (auto& e : scanLibrary(libraryDir))
            if (e.problem.empty() && e.experience == mode) usable.push_back(std::move(e));
        return usable;
    }

    // What a mode shows when switched to: its last scene, else its first usable pack, else the lab.
    SceneRequest firstSceneOf(const std::string& mode) {
        SceneRequest r;
        r.experience = mode;
        r.screensPath = screensPathFor(mode);
        r.packId = "foundation_lab";
        const auto last = readLastScenes();
        std::optional<LibraryEntry> entry;
        if (const auto it = last.find(mode); it != last.end())
            if (auto e = findLibraryPack(libraryDir, it->second.first, it->second.second); e && e->problem.empty() && e->experience == mode) entry = e;
        if (!entry) {
            auto usable = usableScenes(mode);
            if (!usable.empty()) entry = usable.front();
        }
        if (entry) {
            r.kind = SceneRequest::library;
            r.packId = entry->packId;
            r.version = entry->version;
            r.directory = entry->directory;
        }
        return r;
    }

    std::optional<SceneRequest> startupRequest(std::string& note) {
        SceneRequest r;
        if (!options.videoPath.empty() || !options.audioPath.empty()) {
            if (experienceMode != "window") throw std::runtime_error("--video and --audio are shown in the window mode");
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
            const std::string mode = loadPackManifest(options.packDir).experience.mode;
            if (mode != experienceMode) throw std::runtime_error("pack " + options.packDir + " is for the " + mode + " mode (--experience " + mode + ")");
            return r;
        }
        std::string id = options.scene;
        uint64_t version = 0;
        bool explicitScene = !id.empty();
        if (!explicitScene) {
            if (runtime.startupScene == "none") return std::nullopt;
            if (runtime.startupScene == "last_used") {
                const auto last = readLastScenes();
                const auto it = last.find(experienceMode); // the mode's own last scene
                if (it == last.end()) return std::nullopt;  // nothing remembered yet
                id = it->second.first;
                version = it->second.second;
            } else id = runtime.startupScene;
        }
        if (id.empty()) return std::nullopt;
        if (const auto at = id.find('@'); at != std::string::npos) {
            version = std::stoull(id.substr(at + 1));
            id = id.substr(0, at);
        }
        if (id == "foundation_lab") return std::nullopt;
        const auto entry = findLibraryPack(libraryDir, id, version);
        if (!entry || !entry->problem.empty() || entry->experience != experienceMode) {
            const std::string why = !entry                  ? "not in the library " + libraryDir
                                    : !entry->problem.empty() ? entry->problem
                                                              : "a pack of the " + entry->experience + " mode (--experience " + entry->experience + ")";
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
                std::lock_guard<std::mutex> lock(sceneMutex); // the HTTP thread reads the profiles
                setViewpointKey(runtime, activeProfile, "gain", [&](ViewpointSettings& v) { v.viewpointGain = *change->gain; });
                if (experienceMode != "stereo") provider->setGain(*change->gain); // SPEC 10.7: no gain in the stereo mode
            }
            if (change->edgeDim) {
                std::lock_guard<std::mutex> lock(sceneMutex);
                setViewpointKey(runtime, activeProfile, "edge_dim", [&](ViewpointSettings& v) { v.edgeDim = *change->edgeDim; });
                provider->setEdgeDim(*change->edgeDim);
            }
        }
        if (options.mode == "replay") {
            const int64_t elapsed = now - startedNs;
            while (replayIndex + 1 < replay.size() && replay[replayIndex + 1].renderNs - replay.front().renderNs <= elapsed) ++replayIndex;
            return replay[replayIndex]; // exactly the logged render eye (SPEC 17.3)
        }
        if (experienceMode == "stereo") {
            // The stereo mode's eye is the phone camera's optical centre (SPEC 10.7); the face camera is closed.
            if (options.mode == "camera") {
                std::lock_guard<std::mutex> lock(cameraMutex);
                cameraQueue.clear();
            }
            if (phoneInput()) return phoneFrame(now);
            // --eye (exact) and the trajectory, with the stereo mode's range rule.
            if (options.mode == "fixed") provider->setManualEye(*options.fixedEye, EyeSource::mouse, now, true);
            else provider->setManualEye(trajectoryEye(manualVolume, double(now - startedNs) * 1e-9), EyeSource::trajectory, now);
            return provider->frame(now);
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
            if (runtime.startupAlignment) return alignedEye(provider->frame(now), now);
        }
        return provider->frame(now);
    }

    // ---- hands ------------------------------------------------------------------------------------
    // A pinch (thumb and index tips within 3.5 cm, open again past 5.5 cm) takes hold of the pack's
    // grabbable node: it follows the hand's movement (relative, 1:1, in the scene's own frame) within
    // the box behind the screen; let go, it drifts on and slows (1.5 s), bouncing off the box. It
    // turns slowly all the time and grows a little while a hand is seen (4 %) and held (12 %).
    void updateGrab(int64_t now, ViewFamily& family) {
        Grab& g = grab;
        const std::string key = activePack ? activePack->id + "@" + std::to_string(activePack->version) : "";
        if (key != g.sceneKey) {
            g = Grab{};
            g.sceneKey = key;
            if (activeScene)
                for (const auto& n : activeScene->nodes)
                    if (n.grabbable) {
                        g.node = n.id;
                        g.centre = (n.boundsMin + n.boundsMax) * 0.5;
                        const Vec3 half = (n.boundsMax - n.boundsMin) * 0.5;
                        const double r = std::max({half.x, half.y, half.z});
                        const portal::Surface* a = findSurface(screens, screens.anchorSurfaceId);
                        const double w = a ? portal::length(a->b - a->a) / 2 : 0.15, h = a ? portal::length(a->c - a->a) / 2 : 0.1;
                        g.lo = {-w + r, -h + r, -0.30 + r};
                        g.hi = {w - r, h - r, -r - 0.015};
                        // Its own place is always allowed (a pack may put it nearer the glass).
                        g.lo = {std::min(g.lo.x, g.centre.x), std::min(g.lo.y, g.centre.y), std::min(g.lo.z, g.centre.z)};
                        g.hi = {std::max(g.hi.x, g.centre.x), std::max(g.hi.y, g.centre.y), std::max(g.hi.z, g.centre.z)};
                        break;
                    }
            g.lastNs = now;
        }
        const double dt = std::clamp(double(now - g.lastNs) * 1e-9, 0.0, 0.1);
        g.lastNs = now;
        std::deque<HandFrame> frames;
        {
            std::lock_guard<std::mutex> lock(handMutex);
            frames.swap(handQueue);
        }
        for (const auto& f : frames) {
            const portal::HandPose* best = nullptr;
            for (const auto& h : f.hands)
                if (h.posed && (!best || h.presence > best->presence)) best = &h;
            if (!best) continue;
            const double k = g.haveHand ? 1 - std::exp(-double(f.receivedNs - g.handNs) * 1e-9 / 0.05) : 1.0;
            g.hand = g.hand + (best->pinchWorldM - g.hand) * std::clamp(k, 0.0, 1.0);
            g.pinchM = best->pinchM;
            g.haveHand = true;
            g.handNs = f.receivedNs;
            g.pinched = g.pinched ? best->pinchM < 0.055 : best->pinchM < 0.035;
        }
        g.seen = g.haveHand && now - g.handNs < 300'000'000;
        if (!g.seen) g.pinched = false;
        if (g.node.empty()) return;
        // The hand's movement in the scene's own frame (the scene may be turned for the lid).
        const double c = std::cos(-family.sceneTurnRad), s = std::sin(-family.sceneTurnRad);
        auto unturn = [&](const Vec3& d) { return Vec3{d.x, c * d.y - s * d.z, s * d.y + c * d.z}; };
        const Vec3 before = g.offset;
        if (g.pinched && !g.holding) {
            g.holding = true;
            g.handAnchor = g.hand;
            g.offsetAnchor = g.offset;
            g.velocity = {};
        } else if (!g.pinched) g.holding = false;
        auto clampBox = [&](Vec3& o, Vec3* v) {
            const double lo[3] = {g.lo.x - g.centre.x, g.lo.y - g.centre.y, g.lo.z - g.centre.z};
            const double hi[3] = {g.hi.x - g.centre.x, g.hi.y - g.centre.y, g.hi.z - g.centre.z};
            double* p[3] = {&o.x, &o.y, &o.z};
            double* q[3] = {v ? &v->x : nullptr, v ? &v->y : nullptr, v ? &v->z : nullptr};
            for (int i = 0; i < 3; ++i) {
                if (lo[i] > hi[i]) *p[i] = 0;
                else if (*p[i] < lo[i] || *p[i] > hi[i]) {
                    *p[i] = std::clamp(*p[i], lo[i], hi[i]);
                    if (q[i]) *q[i] *= -0.4;
                }
            }
        };
        if (g.holding) {
            g.target = g.offsetAnchor + unturn(g.hand - g.handAnchor);
            clampBox(g.target, nullptr);
            g.offset = g.offset + (g.target - g.offset) * (1 - std::exp(-dt / 0.06));
            if (dt > 0) g.velocity = g.velocity + ((g.offset - before) / dt - g.velocity) * (1 - std::exp(-dt / 0.08));
        } else {
            g.offset = g.offset + g.velocity * dt;
            g.velocity = g.velocity * std::exp(-dt / 1.5);
            clampBox(g.offset, &g.velocity);
        }
        g.spin += 0.35 * dt;
        const double wanted = g.holding ? 1.12 : g.seen ? 1.04 : 1.0;
        g.scale += (wanted - g.scale) * (1 - std::exp(-dt / 0.12));
        // T(centre + offset) R_y(spin) S(scale) T(-centre), column-major.
        portal::Mat4 m = portal::Mat4::identity();
        const double cs = std::cos(g.spin) * g.scale, sn = std::sin(g.spin) * g.scale;
        m.m[0] = cs, m.m[2] = -sn, m.m[5] = g.scale, m.m[8] = sn, m.m[10] = cs;
        const Vec3 p = g.centre + g.offset;
        m.m[12] = p.x - (cs * g.centre.x + sn * g.centre.z);
        m.m[13] = p.y - g.scale * g.centre.y;
        m.m[14] = p.z - (-sn * g.centre.x + cs * g.centre.z);
        family.nodeTransforms.emplace_back(g.node, m);
        std::ostringstream st;
        st << "{\"node\":" << jsonQuote(g.node) << ",\"seen\":" << (g.seen ? "true" : "false") << ",\"holding\":" << (g.holding ? "true" : "false")
           << ",\"pinch_mm\":" << g.pinchM * 1e3 << ",\"hand_m\":[" << g.hand.x << ',' << g.hand.y << ',' << g.hand.z << "],\"offset_m\":["
           << g.offset.x << ',' << g.offset.y << ',' << g.offset.z << "]}";
        std::lock_guard<std::mutex> lock(grabStatusMutex);
        grabStatus = st.str();
    }

    // ---- start-up alignment ---------------------------------------------------------------------
    // While aligning, the render eye is the home eye (the reference eye at eye_z_ref): the scene is
    // seen as from the place the guides mark. The tracker runs on; when its eye (before the filters)
    // stays within 2 cm sideways and up/down and 4 cm in distance of home for 1 s (or Space), the
    // render eye moves to the tracked eye over 0.8 s. R starts it again.
    RenderEye alignedEye(RenderEye r, int64_t now) {
        constexpr int64_t kHoldNs = 1'000'000'000, kBlendNs = 800'000'000;
        if (alignmentStartsNow(runtime.startupAlignmentOnRequest, alignStarted, gAlignRestart.exchange(false))) {
            alignStarted = true;
            alignPhase = AlignPhase::aligning;
            alignHeldNs = 0;
            alignLastNs = now;
            alignHome = {screens.layout.referenceEye.x, screens.layout.referenceEye.y, provider->eyeZRefM()};
        }
        if (gAlignSkip.exchange(false) && alignPhase == AlignPhase::aligning) {
            alignPhase = AlignPhase::blending;
            alignBlendNs = now;
        }
        const bool face = r.state == "tracking";
        const Vec3 offset = r.measuredWorldM - alignHome;
        const bool within = face && std::abs(offset.x) < 0.02 && std::abs(offset.y) < 0.02 && std::abs(offset.z) < 0.04;
        if (alignPhase == AlignPhase::aligning) {
            alignHeldNs = within ? alignHeldNs + (now - alignLastNs) : 0;
            if (alignHeldNs >= kHoldNs) {
                alignPhase = AlignPhase::blending;
                alignBlendNs = now;
            }
        }
        alignLastNs = now;
        double blend = 0;
        if (alignPhase == AlignPhase::blending) {
            blend = double(now - alignBlendNs) / double(kBlendNs);
            if (blend >= 1) alignPhase = AlignPhase::off;
        }
        {
            std::lock_guard<std::mutex> lock(alignMutex);
            alignView.active = alignPhase != AlignPhase::off;
            alignView.face = face;
            alignView.aligned = within || alignPhase == AlignPhase::blending;
            alignView.progress = alignPhase == AlignPhase::aligning ? std::min(1.0, double(alignHeldNs) / double(kHoldNs)) : 1.0;
            alignView.home = alignHome;
            alignView.offset = offset;
        }
        if (alignPhase == AlignPhase::off) return r;
        const double s = alignPhase == AlignPhase::aligning ? 0.0 : blend * blend * (3 - 2 * blend);
        r.renderEyeWorldM = alignHome + (r.renderEyeWorldM - alignHome) * s;
        r.edgeDimStrength *= s;
        r.selection = alignPhase == AlignPhase::aligning ? "aligning_home" : "aligning_blend";
        return r;
    }

    // The camera's view (mirrored, as in a mirror) with the guides, the detected eyes and the
    // instructions, composed on the inference thread for the display. Shown, never saved.
    void composeAlignmentInset(const cv::Mat& bgr) {
        AlignView v;
        {
            std::lock_guard<std::mutex> lock(alignMutex);
            v = alignView;
        }
        if (!v.active || bgr.empty() || !alignCalibration) return;
        const int width = 720, height = int(std::lround(double(width) * bgr.rows / bgr.cols));
        const double scale = double(width) / bgr.cols;
        cv::Mat view;
        cv::resize(bgr, view, cv::Size(width, height), 0, 0, cv::INTER_AREA);
        cv::flip(view, view, 1);
        auto mirrored = [&](double x, double y) { return cv::Point2d(width - 1 - x * scale, y * scale); };
        // The guides: the home eyes (63 mm apart, level, facing the screen) as the camera sees them.
        const portal::TrackingCalibration& c = *alignCalibration;
        const auto& m = c.worldFromCamera.m; // column-major T_W_C; camera = R^T (world - t)
        std::vector<cv::Point3d> eyes;
        for (double side : {-0.0315, 0.0315}) {
            const Vec3 w = v.home + Vec3{side, 0, 0};
            const double d[3] = {w.x - m[12], w.y - m[13], w.z - m[14]};
            eyes.emplace_back(m[0] * d[0] + m[1] * d[1] + m[2] * d[2], m[4] * d[0] + m[5] * d[1] + m[6] * d[2], m[8] * d[0] + m[9] * d[1] + m[10] * d[2]);
        }
        std::vector<cv::Point2d> guides;
        cv::projectPoints(eyes, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Matx33d(c.cameraMatrix.data()), cv::Mat(c.distortion, true), guides);
        const cv::Point2d g0 = mirrored(guides[0].x, guides[0].y), g1 = mirrored(guides[1].x, guides[1].y);
        const int radius = std::max(8, int(std::lround(0.28 * cv::norm(g0 - g1))));
        const cv::Scalar ring = v.aligned ? cv::Scalar(90, 220, 90) : cv::Scalar(255, 255, 255);
        for (const auto& g : {g0, g1}) cv::circle(view, g, radius, ring, 3, cv::LINE_AA);
        if (v.haveEyes)
            for (const auto& e : v.eyesPx) cv::circle(view, mirrored(e[0], e[1]), 5, cv::Scalar(0, 210, 255), cv::FILLED, cv::LINE_AA);
        // The instructions on a dark band at the top, the hold progress at the bottom. While the macOS
        // app shows the words beside the picture (ui-design-brief.md 4.3b), the picture keeps only the
        // circles, the eyes and the bar, so the words are not shown twice.
        const int band = std::max(60, height / 6);
        if (!gAlignWordsByApp.load()) drawAlignmentWords(view, v, width, band);
        if (v.progress > 0) cv::rectangle(view, cv::Rect(0, height - 10, int(width * v.progress), 10), cv::Scalar(90, 220, 90), cv::FILLED);
        cv::rectangle(view, cv::Rect(0, 0, width, height), cv::Scalar(255, 255, 255), 2);
        auto inset = std::make_shared<ScreenInset>();
        cv::Mat rgba;
        cv::cvtColor(view, rgba, cv::COLOR_BGR2RGBA);
        inset->width = rgba.cols;
        inset->height = rgba.rows;
        inset->rgba.assign(rgba.data, rgba.data + rgba.total() * 4);
        std::lock_guard<std::mutex> lock(alignMutex);
        inset->serial = ++alignInsetSerial;
        alignInset = std::move(inset);
    }

    // The alignment's words on a dark band at the top of the camera's picture (inference thread).
    void drawAlignmentWords(cv::Mat& view, const AlignView& v, int width, int band) {
        cv::Mat top = view(cv::Rect(0, 0, width, band));
        top *= 0.35;
        std::string line1 = "両目を白い丸に合わせてください", line2;
        const double tol = 0.02, tolZ = 0.04;
        if (!v.face) line2 = "顔が見つかりません。画面の正面に座ってください";
        else if (v.aligned) line2 = "そのまま動かないでください";
        else if (v.offset.z > tolZ) line2 = "もう少し画面に近づいてください";
        else if (v.offset.z < -tolZ) line2 = "もう少し画面から離れてください";
        else if (v.offset.x > tol) line2 = "もう少し左へ";
        else if (v.offset.x < -tol) line2 = "もう少し右へ";
        else if (v.offset.y > tol) line2 = "もう少し下へ";
        else line2 = "もう少し上へ";
        const std::string line3 = "スペース：省略　R：やり直し　Esc：終了";
#ifdef MADOVERSE_HAVE_FREETYPE
        if (!alignFontTried) {
            alignFontTried = true;
            try {
                alignFont = cv::freetype::createFreeType2();
                alignFont->loadFontData("/System/Library/Fonts/ヒラギノ角ゴシック W6.ttc", 0);
            } catch (const cv::Exception&) {
                alignFont.release();
            }
        }
        if (alignFont) {
            const int h = band / 4;
            alignFont->putText(view, line1, cv::Point(16, 8), h, cv::Scalar(255, 255, 255), -1, cv::LINE_AA, false);
            alignFont->putText(view, line2, cv::Point(16, 10 + h + h / 3), h, v.aligned ? cv::Scalar(120, 240, 120) : cv::Scalar(80, 220, 255), -1,
                               cv::LINE_AA, false);
            alignFont->putText(view, line3, cv::Point(16, 12 + 2 * (h + h / 3)), h * 3 / 4, cv::Scalar(200, 200, 200), -1, cv::LINE_AA, false);
        } else
#endif
            cv::putText(view, "Align your eyes with the circles (Space: skip, R: again)", cv::Point(12, band / 2), cv::FONT_HERSHEY_SIMPLEX,
                        0.6, cv::Scalar(255, 255, 255), 1, cv::LINE_AA);
    }

    // ---- the processing view (the user, 2026-10-26) ---------------------------------------------
    // "画面の左上とかに、実際に途中にどのような処理をしているのかが分かる画像も同時に表示できるように":
    // what each step of the window mode does, at the top left of the anchor surface while the camera
    // runs: (1) the camera's picture, mirrored, with the face the detector found (or the optical flow
    // followed), the five landmarks the pose uses and the eye it solved, projected back into the
    // picture; (2) the eyes from above and from the side: measured (PnP), filtered, and the render eye
    // with what it sees through the screen; (3) the numbers of each step and the delays. Composed on
    // the inference thread at up to 15 Hz. Shown, never saved: with --output (frames written to disk)
    // the camera's picture is left out.
#ifdef MADOVERSE_HAVE_FREETYPE
    // Each thread that draws a processing view (the camera's inference, the debug composer) has its own font.
    static cv::freetype::FreeType2* debugFontHere() {
        thread_local cv::Ptr<cv::freetype::FreeType2> font;
        thread_local bool tried = false;
        if (!tried) {
            tried = true;
            try {
                font = cv::freetype::createFreeType2();
                font->loadFontData("/System/Library/Fonts/ヒラギノ角ゴシック W4.ttc", 0);
            } catch (const cv::Exception&) {
                font.release();
            }
        }
        return font.get();
    }
#endif
    // Japanese where the font is there, else the English words.
    static void debugSay(cv::Mat& canvas, const std::string& ja, const std::string& en, cv::Point at, int height, const cv::Scalar& colour) {
#ifdef MADOVERSE_HAVE_FREETYPE
        if (cv::freetype::FreeType2* font = debugFontHere()) {
            font->putText(canvas, ja, at, height, colour, -1, cv::LINE_AA, false);
            return;
        }
#endif
        cv::putText(canvas, en, at + cv::Point(0, height), cv::FONT_HERSHEY_SIMPLEX, height / 30.0, colour, 1, cv::LINE_AA);
    }
    static std::string debugFmt(const char* f, double a, double b = 0, double c = 0) {
        char text[128];
        std::snprintf(text, sizeof text, f, a, b, c);
        return std::string(text);
    }

    void stopDebugComposer() {
        debugComposerStop.store(true);
        if (debugComposer.joinable()) debugComposer.join();
    }

    void setDebugView(bool on) {
        debugView.store(on);
        std::lock_guard<std::mutex> lock(debugMutex);
        if (!on) { // nothing old shows when it is turned on again
            debugInset.reset();
            debugObservation = {};
            debugEye.reset();
            debugStereoState = {};
        }
    }

    // bgr: the camera's frame (inference thread); empty without the camera (mouse, trajectory, replay:
    // the debug thread, the maps and the numbers only).
    void composeDebugInset(const cv::Mat& bgr) {
        if (!debugView.load() || (!bgr.empty() && !debugCalibration)) return;
        const int64_t now = nowNs();
        if (bgr.empty()) debugFrameHz = 0;
        else if (debugLastPreviewNs > 0) {
            const double hz = 1e9 / double(std::max<int64_t>(1, now - debugLastPreviewNs));
            debugFrameHz = debugFrameHz > 0 ? debugFrameHz * 0.9 + hz * 0.1 : hz;
        }
        debugLastPreviewNs = now;
        if (now - debugLastComposeNs < 66'000'000) return;
        debugLastComposeNs = now;
        DebugObservation obs;
        std::optional<RenderEye> eye;
        {
            std::lock_guard<std::mutex> lock(debugMutex);
            obs = debugObservation;
            eye = debugEye;
        }
        const bool haveCamera = !bgr.empty();
        const portal::TrackingCalibration cal = haveCamera ? *debugCalibration : portal::TrackingCalibration{};
        constexpr int kW = 960, kH = 600, kTop = 360;
        cv::Mat canvas(kH, kW, CV_8UC3, cv::Scalar(34, 30, 28));
        const cv::Scalar white(240, 240, 240), grey(150, 150, 150), dim(80, 80, 80);
        const cv::Scalar red(70, 70, 255), orange(40, 160, 255), green(110, 230, 110), yellow(60, 220, 240), cyan(230, 200, 80);
        auto say = [&](const std::string& ja, const std::string& en, cv::Point at, int height, const cv::Scalar& colour) {
            debugSay(canvas, ja, en, at, height, colour);
        };
        auto fmt = [](const char* f, double a, double b = 0, double c = 0) { return debugFmt(f, a, b, c); };
        auto cmText = [&](const Vec3& v) { return fmt("x %+.1f  y %+.1f  z %.1f cm", v.x * 100, v.y * 100, v.z * 100); };

        // (1) The camera, mirrored as in a mirror.
        const cv::Rect camera(0, 0, 480, kTop);
        const int frameW = haveCamera ? bgr.cols : 640, frameH = haveCamera ? bgr.rows : 480;
        const double s = std::min(double(camera.width) / frameW, double(camera.height - 28) / frameH);
        const int cw = int(frameW * s), ch = int(frameH * s), ox = (camera.width - cw) / 2, oy = 28 + (camera.height - 28 - ch) / 2;
        if (haveCamera && options.outputDir.empty()) {
            cv::Mat small;
            cv::resize(bgr, small, cv::Size(cw, ch), 0, 0, cv::INTER_AREA);
            cv::flip(small, small, 1);
            small.copyTo(canvas(cv::Rect(ox, oy, cw, ch)));
        } else
            cv::rectangle(canvas, cv::Rect(ox, oy, cw, ch), dim, cv::FILLED);
        auto picture = [&](double x, double y) { return cv::Point(int(std::lround(ox + cw - 1 - x * s)), int(std::lround(oy + y * s))); };
        const auto& m = cal.worldFromCamera.m; // column-major T_W_C; camera = R^T (world - t)
        auto project = [&](const Vec3& w, cv::Point& out) {
            const double d[3] = {w.x - m[12], w.y - m[13], w.z - m[14]};
            const cv::Point3d p(m[0] * d[0] + m[1] * d[1] + m[2] * d[2], m[4] * d[0] + m[5] * d[1] + m[6] * d[2], m[8] * d[0] + m[9] * d[1] + m[10] * d[2]);
            if (p.z < 0.02) return false;
            std::vector<cv::Point2d> px;
            cv::projectPoints(std::vector<cv::Point3d>{p}, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Matx33d(cal.cameraMatrix.data()),
                              cv::Mat(cal.distortion, true), px);
            out = picture(px[0].x, px[0].y);
            return true;
        };
        const portal::EyeCandidate* face = nullptr;
        int faces = 0;
        for (const auto& c : obs.candidates) {
            if (!c.hasImageGeometry) continue;
            ++faces;
            const bool used = c.rejectionReason.empty();
            if (used && (!face || c.confidence > face->confidence)) face = &c;
            const auto& r = c.rectanglePx;
            const cv::Scalar box = !used ? grey : c.landmarksFromFlow ? cyan : yellow;
            cv::rectangle(canvas, cv::Rect(picture(r[0] + r[2], r[1]), picture(r[0], r[1] + r[3])), box, 2, cv::LINE_AA);
            for (size_t k = 0; k < 5; ++k)
                cv::circle(canvas, picture(c.landmarksPx[k][0], c.landmarksPx[k][1]), 4, c.landmarkVisible[k] ? green : grey, cv::FILLED, cv::LINE_AA);
        }
        cv::Point at;
        if (face && project(face->eyeWorldM, at)) { // the solved eye (between the eyes), back in the picture
            cv::drawMarker(canvas, at, red, cv::MARKER_CROSS, 22, 2, cv::LINE_AA);
        }
        if (!haveCamera)
            say("カメラを使っていません（入力：" + options.mode + "）", "no camera (input: " + options.mode + ")", cv::Point(ox + 16, oy + ch / 2 - 10), 17, grey);
        say(!haveCamera ? "① カメラ：なし" : face ? (face->landmarksFromFlow ? "① カメラ：顔を追従中（光学フロー）" : "① カメラ：顔を検出（YuNet・特徴点）")
                 : (faces ? "① カメラ：顔はあるが使えない" : "① カメラ：顔が見つかりません"),
            face ? (face->landmarksFromFlow ? "1 camera: face followed (optical flow)" : "1 camera: face detected") : "1 camera: no usable face",
            cv::Point(10, 4), 18, white);

        // (2) From above (x right, z towards the viewer) and from the side (z right, y up), one scale.
        const double zNear = -0.25, zFar = 1.15, half = 0.45;
        const double px = std::min(240.0 / (2 * half), (kTop - 40) / (zFar - zNear));
        const cv::Rect top(480, 0, 240, kTop), side(720, 0, 240, kTop);
        auto above = [&](double x, double z) { return cv::Point(int(std::lround(top.x + 120 + x * px)), int(std::lround(32 + (z - zNear) * px))); };
        auto beside = [&](double z, double y) { return cv::Point(int(std::lround(side.x + 8 + (z - zNear) * px)), int(std::lround(32 + (kTop - 40) / 2.0 - y * px))); };
        for (const cv::Rect& r : {top, side}) cv::rectangle(canvas, r, cv::Scalar(46, 42, 40), cv::FILLED);
        for (double g = -0.4; g <= 0.41; g += 0.1) cv::line(canvas, above(g, zNear), above(g, zFar), cv::Scalar(58, 54, 52), 1);
        for (double g = -0.2; g <= 1.11; g += 0.1) {
            cv::line(canvas, above(-half, g), above(half, g), cv::Scalar(58, 54, 52), 1);
            cv::line(canvas, beside(g, -half), beside(g, half), cv::Scalar(58, 54, 52), 1);
        }
        for (double g = -0.4; g <= 0.41; g += 0.1) cv::line(canvas, beside(zNear, g), beside(zFar, g), cv::Scalar(58, 54, 52), 1);
        const EyeBox& box = screens.observationVolume;
        if (!isEmpty(box)) {
            cv::rectangle(canvas, above(box.min.x, box.min.z), above(box.max.x, box.max.z), dim, 1, cv::LINE_AA);
            cv::rectangle(canvas, beside(box.min.z, box.min.y), beside(box.max.z, box.max.y), dim, 1, cv::LINE_AA);
        }
        for (const auto& surface : screens.layout.surfaces) {
            if (!surface.enabled) continue;
            cv::line(canvas, above(surface.a.x, surface.a.z), above(surface.b.x, surface.b.z), white, 3, cv::LINE_AA);
            cv::line(canvas, beside(surface.a.z, surface.a.y), beside(surface.c.z, surface.c.y), white, 3, cv::LINE_AA);
        }
        if (haveCamera) {
            const Vec3 cameraAt{m[12], m[13], m[14]};
            cv::rectangle(canvas, above(cameraAt.x, cameraAt.z) - cv::Point(4, 4), above(cameraAt.x, cameraAt.z) + cv::Point(4, 4), cyan, cv::FILLED);
            cv::rectangle(canvas, beside(cameraAt.z, cameraAt.y) - cv::Point(4, 4), beside(cameraAt.z, cameraAt.y) + cv::Point(4, 4), cyan, cv::FILLED);
        }
        if (eye) {
            // What the render eye sees: through the anchor surface's edges, on into the scene.
            if (const portal::Surface* a = findSurface(screens, screens.anchorSurfaceId)) {
                const Vec3 e = eye->renderEyeWorldM;
                auto ray = [&](const Vec3& through) {
                    const Vec3 d = through - e;
                    const double t = std::abs(d.z) > 1e-6 ? (zNear - e.z) / d.z : 1;
                    return e + d * std::max(1.0, t);
                };
                for (const Vec3& corner : {a->a, a->b}) {
                    const Vec3 far = ray(corner);
                    cv::line(canvas, above(e.x, e.z), above(far.x, far.z), cv::Scalar(70, 150, 70), 1, cv::LINE_AA);
                }
                for (const Vec3& corner : {a->a, a->c}) {
                    const Vec3 far = ray(corner);
                    cv::line(canvas, beside(e.z, e.y), beside(far.z, far.y), cv::Scalar(70, 150, 70), 1, cv::LINE_AA);
                }
            }
            const Vec3 points[3] = {eye->measuredWorldM, eye->filteredWorldM, eye->renderEyeWorldM};
            const cv::Scalar colours[3] = {red, orange, green};
            for (int i = 0; i < 3; ++i) { // measured, filtered, and the render eye (larger) on top
                cv::circle(canvas, above(points[i].x, points[i].z), i == 2 ? 7 : 5, colours[i], cv::FILLED, cv::LINE_AA);
                cv::circle(canvas, beside(points[i].z, points[i].y), i == 2 ? 7 : 5, colours[i], cv::FILLED, cv::LINE_AA);
            }
        }
        say("② 上から", "2 from above", cv::Point(top.x + 8, 4), 18, white);
        say("横から", "side", cv::Point(side.x + 8, 4), 18, white);
        say("画面", "screen", above(-half, 0) + cv::Point(4, -22), 14, grey);
        say("10 cmの格子", "10 cm grid", cv::Point(side.x + 8, kTop - 22), 13, grey);

        // (3) The steps and their numbers.
        cv::rectangle(canvas, cv::Rect(0, kTop, kW, kH - kTop), cv::Scalar(26, 23, 22), cv::FILLED);
        int y = kTop + 10;
        const int line = 36, size = 19;
        auto row = [&](const std::string& ja, const std::string& en, const cv::Scalar& colour) {
            say(ja, en, cv::Point(14, y), size, colour);
            y += line;
        };
        const std::string state = eye ? eye->state : std::string("unacquired");
        const std::map<std::string, std::string> states{{"tracking", "追跡中"}, {"holding", "直前の視点を保持"}, {"outside_eyebox", "観察範囲の外"},
                                                        {"unacquired", "顔を探しています"}, {"waiting", "追跡を待っています"}, {"recovering", "復帰中"}};
        const auto named = states.find(state);
        row("状態：" + (named != states.end() ? named->second : state) + (haveCamera ? fmt("　　カメラ %.0f 枚/秒", debugFrameHz) : std::string()) +
                (obs.have ? fmt("　　推定 %.0f ms（撮影から）", (obs.completedNs - obs.receivedNs) / 1e6) : std::string()),
            "state: " + state + fmt("   camera %.0f fps", debugFrameHz), white);
        if (face) {
            int seen = 0;
            for (bool v : face->landmarkVisible) seen += v ? 1 : 0;
            row(std::string("● 顔：") + (face->landmarksFromFlow ? "光学フローで追従" : "検出器で検出") + fmt("　信頼度 %.2f", face->confidence) +
                    fmt("　見えた特徴点 %.0f/5", seen) + fmt("　再投影の誤差 %.1f mm", face->reprojectionRmsM * 1000),
                fmt("face: confidence %.2f   reprojection %.1f mm", face->confidence, face->reprojectionRmsM * 1000), yellow);
        }
        else
            row(faces ? "● 顔：見つかったが使えない（" + obs.candidates.front().rejectionReason + "）" : "● 顔：なし", "face: none", grey);
        if (eye) {
            row((haveCamera ? "● 測った目（5点からPnP）：" : "● 入力の目（カメラなし）：") + cmText(eye->measuredWorldM),
                "measured eye: " + cmText(eye->measuredWorldM), red);
            const double speed = std::sqrt(eye->velocityWorldMps.x * eye->velocityWorldMps.x + eye->velocityWorldMps.y * eye->velocityWorldMps.y +
                                           eye->velocityWorldMps.z * eye->velocityWorldMps.z) * 100;
            row("● ならした目（フィルター）：" + cmText(eye->filteredWorldM) + fmt("　速さ %.0f cm/s", speed),
                "filtered eye: " + cmText(eye->filteredWorldM), orange);
            row("● 描画の眼：" + cmText(eye->renderEyeWorldM) + "　奥行き軸 " + toString(eye->zMode) +
                    fmt("　先読み %.0f ms×%.2f", eye->extrapolationNs / 1e6, eye->extrapolationWeight),
                "render eye: " + cmText(eye->renderEyeWorldM) + "  z " + toString(eye->zMode), green);
            const std::string why = "（" + (eye->selection.empty() ? std::string("-") : eye->selection) + "）";
            if (eye->observedNs > 0)
                row(fmt("● 遅れ：撮影→推定 %.0f ms　撮影→描画の眼 %.0f ms", (eye->completedNs - eye->observedNs) / 1e6, (eye->renderNs - eye->observedNs) / 1e6) + why,
                    fmt("delay: capture->estimate %.0f ms, capture->render eye %.0f ms", (eye->completedNs - eye->observedNs) / 1e6,
                        (eye->renderNs - eye->observedNs) / 1e6),
                    grey);
            else
                row("● 遅れ：撮影がない入力" + why, "delay: no capture", grey);
        }
        cv::rectangle(canvas, cv::Rect(0, 0, kW, kH), cv::Scalar(200, 200, 200), 2);
        auto inset = std::make_shared<ScreenInset>();
        cv::Mat rgba;
        cv::cvtColor(canvas, rgba, cv::COLOR_BGR2RGBA);
        inset->width = rgba.cols;
        inset->height = rgba.rows;
        inset->rgba.assign(rgba.data, rgba.data + rgba.total() * 4);
        std::lock_guard<std::mutex> lock(debugMutex);
        if (!debugView.load()) return; // turned off meanwhile
        inset->serial = ++debugInsetSerial;
        debugInset = std::move(inset);
    }

    // The stereo mode's processing view (the user, 2026-10-26: "立体視モードでも同じようなものを"), at the top
    // centre of the anchor surface (its corners keep their markers): (1) the phone's image as the Window
    // knows it — the phone sends no picture, only the markers' ids and image corners (SPEC 13.6) — the
    // detected quadrilaterals, and every known marker drawn back from the pose the Window solved, so the
    // two agree when the pose is right; the aim point and the figure the hint points at; (2) from above
    // and from the side: the screens, the markers, the phone (measured, filtered, the render eye), where
    // it looks and how wide, and each figure's viewpoint; (3) the numbers: the phone's state, markers seen
    // and used, the residual and the pose's uncertainty, the eyes, the delays, the game. 10 Hz on the
    // debug composer thread.
    void composeStereoDebugInset() {
        DebugStereo d;
        {
            std::lock_guard<std::mutex> lock(debugMutex);
            d = debugStereoState;
        }
        constexpr int kW = 960, kH = 600, kTop = 360;
        cv::Mat canvas(kH, kW, CV_8UC3, cv::Scalar(34, 30, 28));
        const cv::Scalar white(240, 240, 240), grey(150, 150, 150), dim(80, 80, 80);
        const cv::Scalar red(70, 70, 255), orange(40, 160, 255), green(110, 230, 110), yellow(60, 220, 240), cyan(230, 200, 80), pink(200, 120, 255);
        auto say = [&](const std::string& ja, const std::string& en, cv::Point at, int height, const cv::Scalar& colour) {
            debugSay(canvas, ja, en, at, height, colour);
        };
        auto fmt = [](const char* f, double a, double b = 0, double c = 0) { return debugFmt(f, a, b, c); };
        auto cmText = [&](const Vec3& v) { return fmt("x %+.1f  y %+.1f  z %+.1f cm", v.x * 100, v.y * 100, v.z * 100); };

        // (1) The phone's image: the sensor's frame, the markers it found, the markers drawn back from the pose.
        const CameraIntrinsics k = d.view.valid ? d.view.intrinsics : d.frame.intrinsics;
        const cv::Rect panel(0, 28, 480, kTop - 28);
        const int iw = k.width > 0 ? k.width : 1920, ih = k.height > 0 ? k.height : 1440;
        const double s = std::min(double(panel.width - 16) / iw, double(panel.height - 8) / ih);
        const int pw = int(iw * s), ph = int(ih * s), ox = panel.x + (panel.width - pw) / 2, oy = panel.y + (panel.height - ph) / 2;
        cv::rectangle(canvas, cv::Rect(ox, oy, pw, ph), cv::Scalar(48, 44, 42), cv::FILLED);
        cv::rectangle(canvas, cv::Rect(ox, oy, pw, ph), dim, 1);
        auto image = [&](double x, double y) { return cv::Point(int(std::lround(ox + x * s)), int(std::lround(oy + y * s))); };
        // World to the phone's image (no distortion: a drawing, not the measurement).
        bool posed = d.view.valid && k.fx > 0;
        const RigidTransform cameraFromWorld = posed ? d.view.worldFromCamera.inverse() : RigidTransform{};
        auto project = [&](const Vec3& w, cv::Point& out) {
            const Vec3 c = cameraFromWorld.apply(w);
            if (c.z < 0.01) return false;
            out = image(k.fx * c.x / c.z + k.cx, k.fy * c.y / c.z + k.cy);
            return true;
        };
        std::set<int> seen;
        if (d.haveFrame)
            for (const MarkerDetection& m : d.frame.markers) seen.insert(m.id);
        if (posed) // every known marker facing the phone, drawn back: thick green where it was seen, thin where not
            for (const MarkerPlacement& m : d.markers) {
                if (dot(m.normal(), d.view.worldFromCamera.t - m.centre()) <= 0) continue;
                std::vector<cv::Point> q(4);
                bool all = true;
                for (size_t i = 0; i < 4; ++i) all = project(m.corners[i], q[i]) && all;
                if (all) cv::polylines(canvas, q, true, seen.count(m.id) ? green : cv::Scalar(70, 120, 70), seen.count(m.id) ? 4 : 1, cv::LINE_AA);
            }
        if (d.haveFrame) // what the phone sent, on top
            for (const MarkerDetection& m : d.frame.markers) {
                std::vector<cv::Point> q;
                for (const auto& c : m.corners) q.push_back(image(c.x, c.y));
                cv::polylines(canvas, q, true, yellow, 1, cv::LINE_AA);
                cv::putText(canvas, std::to_string(m.id), q[0] + cv::Point(3, -5), cv::FONT_HERSHEY_SIMPLEX, 0.4, yellow, 1, cv::LINE_AA);
            }
        if (posed) {
            cv::drawMarker(canvas, image(iw / 2.0, ih / 2.0), white, cv::MARKER_CROSS, 16, 1, cv::LINE_AA); // the aim point (the image's centre)
            if (d.haveGame)
                for (const TrickFigure& f : d.figures)
                    if (f.id == d.game.hintFigure) {
                        cv::Point c;
                        if (project(f.centre, c)) cv::drawMarker(canvas, c, pink, cv::MARKER_DIAMOND, 16, 2, cv::LINE_AA);
                    }
        } else
            say("姿勢がまだありません", "no pose yet", cv::Point(ox + 16, oy + ph / 2 - 10), 17, grey);
        say(d.haveFrame ? debugFmt("① スマホの画：印 %.0f 個", double(d.frame.markers.size())) : std::string("① スマホの画：印の知らせなし"),
            "1 phone image", cv::Point(10, 4), 18, white);
        say("黄：届いた角　緑：解いた姿勢から描き戻した印", "yellow: sent corners, green: drawn back", cv::Point(10, kTop - 20), 13, grey);

        // (2) From above and from the side: the scale fits the screens' observation volume.
        const EyeBox& box = screens.observationVolume;
        Vec3 lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
        auto include = [&](const Vec3& p) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        };
        for (const auto& surface : screens.layout.surfaces)
            if (surface.enabled)
                for (const Vec3& p : {surface.a, surface.b, surface.c}) include(p);
        for (const MarkerPlacement& m : d.markers) include(m.centre());
        if (d.have) include(d.eye.renderEyeWorldM);
        for (const TrickFigure& f : d.figures) include(f.eye());
        if (lo.x > hi.x) { // nothing yet
            lo = {-0.3, -0.3, -0.3};
            hi = {0.3, 0.3, 0.3};
        }
        lo = lo - Vec3{0.08, 0.08, 0.08};
        hi = hi + Vec3{0.08, 0.08, 0.08};
        const cv::Rect top(480, 0, 240, kTop), side(720, 0, 240, kTop);
        const double sa = std::min((top.width - 16) / (hi.x - lo.x), (kTop - 48) / (hi.z - lo.z));
        const double sb = std::min((side.width - 16) / (hi.z - lo.z), (kTop - 48) / (hi.y - lo.y));
        auto above = [&](double x, double z) { return cv::Point(int(std::lround(top.x + 8 + (x - lo.x) * sa)), int(std::lround(32 + (z - lo.z) * sa))); };
        auto beside = [&](double z, double y) { return cv::Point(int(std::lround(side.x + 8 + (z - lo.z) * sb)), int(std::lround(kTop - 16 - (y - lo.y) * sb))); };
        for (const cv::Rect& r : {top, side}) cv::rectangle(canvas, r, cv::Scalar(46, 42, 40), cv::FILLED);
        if (!isEmpty(box)) {
            cv::rectangle(canvas, above(box.min.x, box.min.z), above(box.max.x, box.max.z), dim, 1, cv::LINE_AA);
            cv::rectangle(canvas, beside(box.min.z, box.min.y), beside(box.max.z, box.max.y), dim, 1, cv::LINE_AA);
        }
        for (const auto& surface : screens.layout.surfaces) {
            if (!surface.enabled) continue;
            // The surface's edges from its bottom left: along its bottom (to b) and up its left side (to c).
            cv::line(canvas, above(surface.a.x, surface.a.z), above(surface.b.x, surface.b.z), white, 3, cv::LINE_AA);
            cv::line(canvas, above(surface.a.x, surface.a.z), above(surface.c.x, surface.c.z), white, 3, cv::LINE_AA);
            cv::line(canvas, beside(surface.a.z, surface.a.y), beside(surface.c.z, surface.c.y), white, 3, cv::LINE_AA);
            cv::line(canvas, beside(surface.a.z, surface.a.y), beside(surface.b.z, surface.b.y), white, 3, cv::LINE_AA);
        }
        for (const MarkerPlacement& m : d.markers) {
            const Vec3 c = m.centre();
            cv::circle(canvas, above(c.x, c.z), 2, cyan, cv::FILLED);
            cv::circle(canvas, beside(c.z, c.y), 2, cyan, cv::FILLED);
        }
        if (d.haveGame)
            for (const TrickFigure& f : d.figures) { // each figure's viewpoint: where the phone should be
                const bool found = d.cleared.count(f.id) > 0, hinted = f.id == d.game.hintFigure;
                const cv::Scalar colour = found ? dim : hinted ? pink : cv::Scalar(150, 110, 200);
                const Vec3 e = f.eye();
                cv::line(canvas, above(f.centre.x, f.centre.z), above(e.x, e.z), colour, 1, cv::LINE_AA);
                cv::line(canvas, beside(f.centre.z, f.centre.y), beside(e.z, e.y), colour, 1, cv::LINE_AA);
                cv::circle(canvas, above(e.x, e.z), hinted ? 6 : 4, colour, 2, cv::LINE_AA);
                cv::circle(canvas, beside(e.z, e.y), hinted ? 6 : 4, colour, 2, cv::LINE_AA);
            }
        if (d.have) {
            if (d.view.valid) { // where the phone looks, and the image's width (the horizontal field of view)
                const Vec3 e = d.eye.renderEyeWorldM;
                const RigidTransform& w = d.view.worldFromCamera;
                const Vec3 f = w.apply(Vec3{0, 0, 1}) - w.t;
                const double half = k.fx > 0 ? std::atan2(iw / 2.0, k.fx) : 0.5;
                const Vec3 rgt = w.apply(Vec3{1, 0, 0}) - w.t;
                for (double sgn : {-1.0, 1.0}) {
                    const Vec3 edge = e + (f * std::cos(half) + rgt * (sgn * std::sin(half))) * 0.25;
                    cv::line(canvas, above(e.x, e.z), above(edge.x, edge.z), cv::Scalar(70, 150, 70), 1, cv::LINE_AA);
                }
                const Vec3 ahead = e + f * 0.25;
                cv::arrowedLine(canvas, above(e.x, e.z), above(ahead.x, ahead.z), green, 1, cv::LINE_AA, 0, 0.2);
                cv::arrowedLine(canvas, beside(e.z, e.y), beside(ahead.z, ahead.y), green, 1, cv::LINE_AA, 0, 0.2);
            }
            const Vec3 points[3] = {d.eye.measuredWorldM, d.eye.filteredWorldM, d.eye.renderEyeWorldM};
            const cv::Scalar colours[3] = {red, orange, green};
            for (int i = 0; i < 3; ++i) {
                cv::circle(canvas, above(points[i].x, points[i].z), i == 2 ? 7 : 5, colours[i], cv::FILLED, cv::LINE_AA);
                cv::circle(canvas, beside(points[i].z, points[i].y), i == 2 ? 7 : 5, colours[i], cv::FILLED, cv::LINE_AA);
            }
        }
        say("② 上から", "2 from above", cv::Point(top.x + 8, 4), 18, white);
        say("横から", "side", cv::Point(side.x + 8, 4), 18, white);

        // (3) The steps and their numbers.
        cv::rectangle(canvas, cv::Rect(0, kTop, kW, kH - kTop), cv::Scalar(26, 23, 22), cv::FILLED);
        int y = kTop + 8;
        auto row = [&](const std::string& ja, const std::string& en, const cv::Scalar& colour) {
            say(ja, en, cv::Point(14, y), 18, colour);
            y += 33;
        };
        const PhoneEyeStatus& st = d.status;
        const std::map<std::string, std::string> states{{"tracking", "追跡中"}, {"phone_stale", "知らせが遅れている"}, {"phone_lost", "見失い"},
                                                        {"phone_disconnected", "スマホがつながっていません"}, {"outside_eyebox", "観察範囲の外"}};
        const auto named = states.find(st.state);
        row("状態：" + (named != states.end() ? named->second : st.state) + (st.reason.empty() ? std::string() : "（" + st.reason + "）") +
                (st.connected ? "　端末 " + st.device : std::string()) + debugFmt("　知らせ %.0f 件", double(st.messages)) +
                (st.timeSource.empty() ? std::string() : "　時刻 " + st.timeSource),
            "state: " + st.state, white);
        row(debugFmt("● 印：見えた %.0f 個・使った %.0f 個", st.markersSeen, st.markersUsed) + debugFmt("　残差 %.2f px（最大 %.2f）", st.rmsPx, st.maxPx) +
                debugFmt("　ばらつき %.1f mm・%.2f°", st.positionSigmaMm, st.rotationSigmaDeg) + (st.planar ? "　平面だけ" : "") +
                (st.lastOk || st.lastReason.empty() ? std::string() : "　解けない：" + st.lastReason),
            debugFmt("markers seen %.0f used %.0f, rms %.2f px", st.markersSeen, st.markersUsed, st.rmsPx), yellow);
        if (d.have) {
            row("● 解いた眼（スマホの光学中心）：" + cmText(d.eye.measuredWorldM), "solved eye: " + cmText(d.eye.measuredWorldM), red);
            row("● 描画の眼：" + cmText(d.eye.renderEyeWorldM) + debugFmt("　先読み %.0f ms×%.2f", d.eye.extrapolationNs / 1e6, d.eye.extrapolationWeight) +
                    (d.eye.observedNs > 0 ? debugFmt("　撮影→描画 %.0f ms", (d.eye.renderNs - d.eye.observedNs) / 1e6) : std::string()) +
                    (st.poseAgeMs >= 0 ? debugFmt("　姿勢の古さ %.0f ms", st.poseAgeMs) : std::string()),
                "render eye: " + cmText(d.eye.renderEyeWorldM), green);
        }
        if (d.haveGame && !d.figures.empty()) {
            const TrickFigure* hinted = nullptr;
            for (const TrickFigure& f : d.figures)
                if (f.id == d.game.hintFigure) hinted = &f;
            std::string line = debugFmt("● ゲーム：%.0f／%.0f 個見つけた", double(d.cleared.size()), double(d.figures.size()));
            if (hinted) {
                line += "　近い図形 " + (hinted->title.empty() ? hinted->id : hinted->title) + debugFmt("（ヒント %.2f）", d.game.hint);
                if (const auto c = d.game.conditions.find(hinted->id); c != d.game.conditions.end()) {
                    const TrickConditions& t = c->second;
                    line += debugFmt("　向き %.1f°/%.1f°", t.angleDeg, hinted->toleranceDeg) +
                            debugFmt("　距離 %.2f m", t.distanceM) + debugFmt("　傾き %.0f°", t.rollDeg) +
                            debugFmt("　狙い %.2f　大きさ %.2f", t.aimRatio, t.sizeRatio);
                }
            }
            if (!d.game.holding.empty()) line += debugFmt("　そろっている %.1f 秒", d.game.heldS);
            row(line, debugFmt("game: %.0f / %.0f found", double(d.cleared.size()), double(d.figures.size())), pink);
        } else
            row("● ゲーム：この風景にはありません", "game: none", grey);
        cv::rectangle(canvas, cv::Rect(0, 0, kW, kH), cv::Scalar(200, 200, 200), 2);
        auto inset = std::make_shared<ScreenInset>();
        cv::Mat rgba;
        cv::cvtColor(canvas, rgba, cv::COLOR_BGR2RGBA);
        inset->width = rgba.cols;
        inset->height = rgba.rows;
        inset->rgba.assign(rgba.data, rgba.data + rgba.total() * 4);
        std::lock_guard<std::mutex> lock(debugMutex);
        if (!debugView.load()) return;
        inset->serial = ++debugInsetSerial;
        debugInset = std::move(inset);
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
        // With a local display, only every publishEvery-th cycle is read back and published; the
        // others are drawn for the display alone. A busy readback never skips the display.
        const bool presenting = options.presenter != nullptr;
        bool publish = !presenting || cycles % publishEvery == 0;
        if (publish && !renderer->canSubmit()) {
            ++skippedBusy; // GPU back-pressure: skip this cycle rather than queue more work
            if (!presenting) {
                logMedia();
                return;
            }
            publish = false;
        }
        ViewFamily family;
        family.frameSetNumber = ++setNumber;
        family.startedNs = now;
        family.eye = eye;
        if (debugView.load()) {
            std::lock_guard<std::mutex> lock(debugMutex);
            debugEye = eye;
        }
        family.packId = activePack ? activePack->id : "foundation_lab";
        family.packVersion = activePack ? activePack->version : 1;
        family.contentEpoch = contentEpochBase + (media.active ? media.contentEpoch : 1);
        lastContentEpoch = family.contentEpoch;
        family.fade = fadeAt(now);
        family.notice = currentNotice(now);
        {
            // runtime screen_tilt: the scene turns by the lid's tilt minus the tilt it was made for.
            const double made = activePack ? activePack->screenTiltDeg : 0;
            double tilt = made;
            const bool turns = !activePack || activePack->turnWithLid;
            if (runtime.screenTilt == "fixed") tilt = runtime.screenTiltFixedDeg;
            else if (runtime.screenTilt == "lid_sensor") {
                if (!lidTried) {
                    lidTried = true;
                    lidMonitor = std::make_unique<LidAngleMonitor>();
                    if (!lidMonitor->available()) std::cerr << "madoverse-window: screen_tilt lid_sensor: " << lidMonitor->error() << "\n";
                }
                if (lidMonitor && lidMonitor->available() && std::isfinite(lidMonitor->angleDeg()))
                    tilt = std::clamp(lidMonitor->angleDeg() - 90, -30.0, 60.0);
            }
            screenTiltNow.store(tilt);
            sceneTurnNow.store(turns ? tilt - made : 0.0);
            family.sceneTurnRad = turns ? (tilt - made) * M_PI / 180 : 0.0;
            if (const portal::Surface* a = findSurface(screens, screens.anchorSurfaceId)) family.sceneTurnPivot = (a->b + a->c) * 0.5;
        }
        updateGrab(now, family);
        if (alignPhase != AlignPhase::off) { // the camera's view with the guides, bottom centre of the anchor surface
            std::shared_ptr<const ScreenInset> inset;
            {
                std::lock_guard<std::mutex> lock(alignMutex);
                inset = alignInset;
            }
            const portal::Surface* a = findSurface(screens, screens.anchorSurfaceId);
            if (inset && a && inset->width > 0) {
                const double aspect = portal::length(a->b - a->a) / portal::length(a->c - a->a);
                const double w = 0.36, h = w * aspect * inset->height / inset->width;
                family.inset = inset;
                family.insetSurface = a->id;
                family.insetRect = {(1 - w) / 2, 0.04, w, h};
                family.insetAlpha = alignPhase == AlignPhase::aligning ? 1.0 : std::max(0.0, 1.0 - double(now - alignBlendNs) / 800e6);
            }
        }
        family.glassDropsOn = glassDropsOn.load(); // the user's rain (SPEC 2.4)
        family.rainScale = rainScale->load();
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
        const ViewPlan plan = planViews(screens, eye.renderEyeWorldM, viewRule());
        family.targets = plan.targets;
        family.excluded = plan.excluded;
        family.requiredMissing = plan.requiredMissing;
        debugStereo.store(experienceMode == "stereo");
        if (alignPhase == AlignPhase::off && debugView.load() && (experienceMode == "window" || experienceMode == "stereo")) { // the processing view
            std::shared_ptr<const ScreenInset> inset;
            {
                std::lock_guard<std::mutex> lock(debugMutex);
                inset = debugInset;
            }
            // On the anchor surface; in the stereo mode, when the phone sees it from behind (not drawn), on
            // the first surface drawn this cycle.
            const portal::Surface* a = nullptr;
            for (const auto& v : family.targets)
                if (v.id == screens.anchorSurfaceId || (!a && experienceMode == "stereo")) a = findSurface(screens, v.id);
            if (experienceMode == "window") a = findSurface(screens, screens.anchorSurfaceId);
            if (inset && a && inset->width > 0) {
                const double aspect = portal::length(a->b - a->a) / portal::length(a->c - a->a);
                const double w = 0.40, h = std::min(0.85, w * aspect * inset->height / inset->width);
                family.inset = inset;
                family.insetSurface = a->id;
                // The window mode: top left, below the logo and the scene's name. The stereo mode: top centre, so the
                // screens' corners keep their markers for the phone (screen markers, SPEC 10.7).
                family.insetRect = experienceMode == "stereo" ? std::array<double, 4>{(1 - w) / 2, std::max(0.0, 1 - h - 0.03), w, h}
                                                              : std::array<double, 4>{0.012, std::max(0.0, 1 - h - 0.11), w, h};
                family.insetAlpha = 0.94; // the scene shows a little through it (the user, 2026-10-26: "透けて見えて大丈夫", keep it so)
            }
        }
        updateGame(eye, family); // the trick-art game: judged on this cycle's eye, its cues and hint light for every surface
        if (presenting) family.drawSetCode = false; // it would flicker on the display every publishEvery cycles
        if (options.timecode) family.timecode = int64_t(cycles & 0xffffu);
        if (screenMarkersShown()) family.screenMarkers = runtime.phone.screenMarkers;
        sendRemoteViews(family);
        if (publish && !publisher->begin(headerOf(family))) {
            ++beginRejected;
            if (!presenting) {
                logMedia();
                return;
            }
            publish = false;
        }
        family.readback = publish;
        if (!publish) --setNumber; // a display-only cycle is not a FrameSet
        renderer->submit(family);
        if (publish) submittedSet = family.frameSetNumber;
        logMedia();
        if (presenting) presentOutputs(family);
    }

    // The cycle's surfaces on the local displays; the pacing display's flush waits for its refresh,
    // which paces the render loop (SPEC 7.3: every display shows this cycle, the same eye and media
    // sample as the FrameSet surfaces). A surface not drawn (the eye behind it or too close) keeps
    // its last picture.
    void presentOutputs(const ViewFamily& family) {
        PresentCycle c;
        c.cycle = cycles;
        c.eyeSequence = family.eye.cycle;
        c.surfaceSetGeneration = family.surfaceSetGeneration;
        c.timecode = family.timecode;
        for (const auto& v : family.targets) c.drawn.push_back(v.id);
        // With another Mac drawing a surface of this cycle, every display shows it at T_N (remote_surface.hpp).
        if (remotePresentAtNs > 0)
            if (const int64_t wait = remotePresentAtNs - nowNs(); wait > 0) std::this_thread::sleep_for(std::chrono::nanoseconds(wait));
        const PresentTiming t = options.presenter->present(*renderer, c);
        if (t.primaryDoneNs) {
            presentFlushMs = t.primaryFlushMs;
            presentFlushMaxMs = std::max(presentFlushMaxMs, t.primaryFlushMs);
        }
        if (t.shown > 0) ++presented;
        if (timecodeLog.is_open() && family.timecode >= 0)
            timecodeLog << family.timecode << ',' << cycles << ',' << family.startedNs << ',' << t.othersDoneNs << ',' << t.primaryDoneNs << '\n';
    }

    // The plan's surfaces on their displays (start, new screens, displays connected or gone): the
    // pacing display's refresh sets the loop's period. A failure leaves the surfaces unshown and the
    // Window running.
    void configurePresenter(const std::string& why) {
        std::vector<OutputStatus> next;
        try {
            next = options.presenter->configure(*renderer, presentationPlan(screens));
            lastDisplayError.clear();
        } catch (const std::exception& e) {
            lastDisplayError = e.what();
            std::cerr << "madoverse-window: displays (" << why << "): " << e.what() << std::endl;
            for (const auto& s : presentationPlan(screens)) {
                OutputStatus o;
                o.selector = s;
                o.state = "missing";
                o.reason = e.what();
                next.push_back(o);
            }
        }
        const auto events = displayEvents(outputs, next);
        outputs = next;
        const int primary = primaryOutput(outputs);
        presentRefreshHz = primary >= 0 ? outputs[size_t(primary)].display->refreshHz : 0;
        presentPeriodNs = primary >= 0 ? int64_t(1e9 / presentRefreshHz) : runtime.renderPeriodNs();
        publishEvery = primary >= 0 ? std::max<uint64_t>(1, uint64_t(std::llround(presentRefreshHz / runtime.renderTargetHz))) : 1;
        const int64_t now = nowNs();
        for (const auto& e : events) {
            displayLog.push_back({now, e});
            if (displayLog.size() > 12) displayLog.pop_front();
            std::cerr << "madoverse-window: display: surface " << e.surfaceId << " " << e.from << " -> " << e.to << " (" << e.display << ")" << std::endl;
            // A display that goes or comes back while the Window runs: a notice (the status; the app shows it).
            if (why == "displays") notify(e.text);
        }
        if (!events.empty()) ++displayChanges;
        for (const auto& o : outputs)
            if (o.shown())
                std::cerr << "madoverse-window: showing surface " << o.selector.surfaceId << " on " << o.display->name << ", " << o.drawableWidth << "x"
                          << o.drawableHeight << " px at " << o.display->refreshHz << " Hz" << (o.primary ? " (paces the loop)" : "") << std::endl;
        std::cerr << "madoverse-window: FrameSets every " << publishEvery << " cycles" << std::endl;
        std::lock_guard<std::mutex> lock(modeCheckMutex);
        modeChecks.clear(); // a mode's displays may have come or gone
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

    // New surfaces at a cycle boundary (SPEC 9: the reload; 6.9: a mode switch): the renderer's targets,
    // the generation, the manual eye's range. Throws (nothing changed) when the renderer refuses them.
    void applyScreens(Screens next) {
        const uint64_t generation = surfaceSetGeneration + 1;
        renderer->configure(next, generation);
        publisher->setCurrentGeneration(generation);
        screens = std::move(next);
        surfaceSetGeneration = generation;
        ++layoutGeneration;
        manualVolume = screens.hasObservationVolume
                           ? screens.observationVolume
                           : EyeBox{screens.layout.referenceEye - Vec3{0.2, 0.15, 0.3}, screens.layout.referenceEye + Vec3{0.2, 0.15, 0.3}};
        rememberSurfaces();
        if (options.presenter) configurePresenter("screens");
        lastSnapshotNs = 0;
    }

    void reload() {
        try {
            Placed placed = placedScreens(loadScreens(screensPathNow), screensPathNow, experienceMode);
            applyScreens(placed.screens);
            adoptPlacement(std::move(placed));
            if (sceneZ.source == "geometry")
                sceneZ = chooseZMode(activePack.get(), activeScene.get(), screens, modeZDefault(activePack.get(), experienceMode));
            makeProvider();
            updatePhone();
            startPlacementCalibration(); // the screens may have moved: measured again (SPEC 10.7)
            updateRemote();
            {
                std::lock_guard<std::mutex> lock(modeCheckMutex);
                modeChecks.clear(); // the screens files may have changed
            }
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
        // The mode the pack is for (SPEC 6.9; the Window's own mode is the status's "experience").
        if (p)
            out << ",\"experience\":{\"mode\":" << jsonQuote(p->experience.mode) << ",\"source\":" << jsonQuote(p->experience.source)
                << ",\"game_file\":" << jsonQuote(p->experience.gameFile) << '}';
        else out << ",\"experience\":null";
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

    // The local displays (--present; docs/madoverse/stereo-displays.md): the pacing display's surface and
    // timing as before, every planned surface's display and state, the connected displays, the last
    // changes, and the test presenter's checks.
    std::string displayJson() {
        const int primary = primaryOutput(outputs);
        const OutputStatus* p = primary >= 0 ? &outputs[size_t(primary)] : nullptr;
        std::ostringstream out;
        out << "{\"surface\":" << jsonQuote(p ? p->selector.surfaceId : std::string()) << ",\"drawable_px\":[" << (p ? p->drawableWidth : 0) << ','
            << (p ? p->drawableHeight : 0) << "],\"refresh_hz\":" << presentRefreshHz << ",\"presented\":" << presented << ",\"publish_every\":" << publishEvery
            << ",\"last_flush_ms\":" << presentFlushMs << ",\"max_flush_ms\":" << presentFlushMaxMs << ",\"timecode\":" << (options.timecode ? "true" : "false")
            << ",\"outputs\":[";
        for (size_t i = 0; i < outputs.size(); ++i) out << (i ? "," : "") << outputStatusJson(outputs[i]);
        const auto connected = options.presenter->displays();
        out << "],\"connected\":[";
        for (size_t i = 0; i < connected.size(); ++i) out << (i ? "," : "") << displayInfoJson(connected[i]);
        out << "],\"changes\":" << displayChanges << ",\"events\":[";
        for (size_t i = 0; i < displayLog.size(); ++i) {
            const auto& e = displayLog[i];
            out << (i ? "," : "") << "{\"age_ms\":" << (nowNs() - e.atNs) / 1'000'000 << ",\"surface\":" << jsonQuote(e.event.surfaceId) << ",\"from\":"
                << jsonQuote(e.event.from) << ",\"to\":" << jsonQuote(e.event.to) << ",\"display\":" << jsonQuote(e.event.display) << ",\"text\":"
                << jsonQuote(e.event.text) << '}';
        }
        const std::string checks = options.presenter->checksJson();
        out << "],\"last_error\":" << jsonQuote(lastDisplayError) << ",\"checks\":" << (checks.empty() ? "null" : checks) << '}';
        return out.str();
    }

    // SPEC 2.4, 6.9, 14.1: the current mode, whether its surfaces are there, where its eye comes from,
    // and every mode with whether it can be chosen (the app's menu shows the reason when it cannot).
    std::string experienceJson() {
        std::string mode, pending, error;
        uint64_t switches = 0;
        bool switching = false;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            mode = experienceMode;
            switches = modeSwitches;
            error = lastModeError;
            const std::string target = incoming ? incoming->request.experience : ready ? ready->request.experience : requested ? requested->experience : "";
            if (!target.empty() && target != mode) {
                pending = target;
                switching = true;
            }
        }
        const ExperienceMode& def = *findExperienceMode(mode);
        const int surfaces = surfaceCount.load();
        const std::string input = options.mode == "replay"         ? "replay"
                                  : !trackingEnabled.load()        ? "reference"
                                  : mode == "stereo" && phoneInput() ? "phone"
                                                                   : options.mode;
        std::ostringstream out;
        out << "{\"mode\":" << jsonQuote(mode) << ",\"title\":" << jsonQuote(def.title) << ",\"surfaces_required\":" << def.requiredSurfaces
            << ",\"surfaces\":" << surfaces << ",\"surfaces_ok\":" << (surfaces >= def.requiredSurfaces ? "true" : "false")
            << ",\"screens\":" << jsonQuote(screensPathNow) << ",\"eye_source\":" << jsonQuote(def.eyeSource) << ",\"eye_input\":" << jsonQuote(input)
            << ",\"switching\":" << (switching ? "true" : "false") << ",\"pending\":" << jsonQuote(pending) << ",\"switches\":" << switches
            << ",\"last_error\":" << jsonQuote(error);
        // The phone (SPEC 6.9, 13.6) and the game (6.10, M15).
        if (mode == "stereo") out << ",\"phone\":" << phoneJson() << ",\"game\":" << gameJson() << ",\"remote_surfaces\":" << remoteJson();
        else out << ",\"phone\":null,\"game\":null,\"remote_surfaces\":null";
        out << ",\"modes\":[";
        bool first = true;
        for (const auto& m : builtinExperienceModes()) {
            const ModeCheck c = cachedModeCheck(m.id);
            std::string json = experienceModeJson(m);
            json.pop_back();
            out << (first ? "" : ",") << json << ",\"current\":" << (m.id == mode ? "true" : "false") << ",\"available\":" << (c.available ? "true" : "false")
                << ",\"reason_code\":" << jsonQuote(c.code) << ",\"reason\":" << jsonQuote(c.reason) << ",\"surfaces\":" << c.surfaces << '}';
            first = false;
        }
        out << "]}";
        return out.str();
    }

    // SPEC 6.9, 13.6: the connection, the pose (markers used, residuals), the state and its reason,
    // the clock and the pairing. Never a token or a code. Render thread.
    std::string phoneJson() {
        std::shared_ptr<PhoneGateway> g;
        std::string error;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            g = phoneGateway;
            error = phoneError;
        }
        const PhoneGatewayStatus gs = g ? g->status() : PhoneGatewayStatus{};
        const PhoneEyeStatus es = phoneEye ? phoneEye->status() : PhoneEyeStatus{};
        uint64_t dropped = 0;
        {
            std::lock_guard<std::mutex> lock(phoneEventsMutex);
            dropped = phoneEventsDropped;
        }
        std::ostringstream o;
        o << "{\"state\":" << jsonQuote(es.state) << ",\"reason\":" << jsonQuote(es.reason) << ",\"input\":" << (phoneInput() ? "true" : "false")
          << ",\"configured\":" << (runtime.phone.configured() ? "true" : "false") << ",\"listening\":" << (gs.listening ? "true" : "false")
          << ",\"interface\":" << jsonQuote(runtime.phone.interface) << ",\"address\":" << jsonQuote(gs.address)
          << ",\"port\":" << (gs.listening ? gs.port : runtime.phone.port) << ",\"transport\":" << jsonQuote(gs.listening ? gs.transport : "")
          << ",\"tls\":" << jsonQuote(phoneTlsLibrary()) << ",\"error\":" << jsonQuote(error) << ",\"markers_file\":" << jsonQuote(markersPath())
          << ",\"markers_error\":" << jsonQuote(phoneEyeError) << ",\"connected\":" << (gs.connected ? "true" : "false") << ",\"device\":"
          << (gs.connected ? "{\"id\":" + jsonQuote(gs.deviceId) + ",\"name\":" + jsonQuote(gs.deviceName) + "}" : std::string("null"))
          << ",\"devices\":" << gs.devices << ",\"pairing\":{\"active\":" << (gs.pairingActive ? "true" : "false")
          << ",\"expires_in_s\":" << gs.pairingExpiresInS << "},\"clock\":{\"synced\":" << (gs.clockSynced ? "true" : "false")
          << ",\"method\":" << jsonQuote(gs.clockMethod) << ",\"offset_ms\":" << gs.clockOffsetMs << ",\"rtt_ms\":" << gs.clockRttMs
          << ",\"exchanges\":" << gs.clockExchanges << "},\"pose\":{\"ok\":" << (es.lastOk ? "true" : "false") << ",\"reason\":" << jsonQuote(es.lastReason)
          << ",\"markers_seen\":" << es.markersSeen << ",\"markers_used\":" << es.markersUsed << ",\"rms_px\":" << es.rmsPx << ",\"max_px\":" << es.maxPx
          << ",\"sigma_mm\":" << es.positionSigmaMm << ",\"sigma_deg\":" << es.rotationSigmaDeg << ",\"planar\":" << (es.planar ? "true" : "false")
          << ",\"age_ms\":" << es.poseAgeMs << ",\"time_source\":" << jsonQuote(es.timeSource) << "},\"counts\":{\"messages\":" << es.messages
          << ",\"poses\":" << es.poses << ",\"failures\":" << es.failures << ",\"gated\":" << es.gated << ",\"out_of_order\":" << es.outOfOrder
          << ",\"too_old\":" << es.tooOld << ",\"dropped\":" << dropped << ",\"connections\":" << gs.connections << ",\"pings\":" << gs.pings
          << ",\"shots\":" << gs.shots << ",\"shots_ignored\":" << gs.shotsIgnored << "},\"calibration\":" << placementStatusJson() << ",\"rejected\":{";
        bool first = true;
        for (const auto& [reason, count] : gs.rejected) {
            o << (first ? "" : ",") << jsonQuote(reason) << ':' << count;
            first = false;
        }
        o << "}}";
        return o.str();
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
        const ViewPlan plan = planViews(screens, lastEye.renderEyeWorldM, viewRule());
        std::map<std::string, std::string> excluded(plan.excluded.begin(), plan.excluded.end());
        std::set<std::string> required(screens.requiredSurfaceIds.begin(), screens.requiredSurfaceIds.end());
        const int64_t now = nowNs();
        const std::string scene = sceneJson();
        std::string profile;
        ViewpointSettings vp;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            profile = activeProfile;
            vp = runtime.viewpointFor(profile);
        }
        const auto session = activePlayback();
        out << "{\"app\":\"madoverse-window\",\"version\":\"0.13.0-m13\",\"phase\":1,\"mode\":" << jsonQuote(options.mode)
            << ",\"experience\":" << experienceJson()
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
            << ",\"viewpoint\":{\"eye_z_mode_setting\":" << jsonQuote(runtime.eyeZMode) << ",\"profile\":" << jsonQuote(profile) << ",\"profile_eye_z_mode\":" << jsonQuote(vp.eyeZMode) << ",\"scene_z_mode\":" << jsonQuote(toString(sceneZ.mode))
            << ",\"scene_z_mode_source\":" << jsonQuote(sceneZ.source) << ",\"scene_window_distance_m\":"
            << (std::isfinite(sceneZ.distanceM) ? std::to_string(sceneZ.distanceM) : std::string("null"))
            << ",\"eye_z_ref_m\":" << (provider ? provider->eyeZRefM() : screens.layout.referenceEye.z)
            << ",\"render_time_extrapolation_ms\":" << vp.renderTimeExtrapolationMs << ",\"prediction\":" << jsonQuote(vp.prediction)
            << ",\"display_latency_ms\":" << vp.displayLatencyMs << ",\"display_smoothing_ms\":" << vp.displaySmoothingMs << ",\"estimator\":" << jsonQuote(vp.estimator)
            << ",\"z_smoothed_gain\":" << vp.zSmoothedGain << ",\"z_smoothing_hz\":" << vp.zSmoothingHz << ",\"z_smoothing_beta\":" << vp.zSmoothingBeta << ",\"z_smoothing\":" << jsonQuote(vp.zSmoothing)
            << ",\"z_kalman_noise_mm\":" << vp.zKalmanNoiseMm
            << ",\"kalman_gate_sigma\":" << vp.kalmanGateSigma << ",\"z_step_limit_mm\":" << vp.zStepLimitMm
            << ",\"edge_extrapolation_ms\":" << vp.edgeExtrapolationMs << ",\"prediction_rest_mps\":" << vp.predictionRestMps
            << ",\"prediction_full_mps\":" << vp.predictionFullMps << ",\"gain\":[" << vp.viewpointGain[0] << ','
            << vp.viewpointGain[1] << ',' << vp.viewpointGain[2] << "],\"edge_dim\":" << vp.edgeDim << ",\"tracking_range\":"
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
        {
            // Raindrops on the glass (SPEC 12.8): the last cycle's drops over all surfaces, those left out
            // over max_drops, and the rain's strength now (shared with the linked rain and its sound).
            std::shared_ptr<const PreparedScene> sc;
            {
                std::lock_guard<std::mutex> lock(sceneMutex);
                sc = activeScene;
            }
            const MotionEffect* g = sc && sc->motion ? sc->motion->glassDrops() : nullptr;
            const double scale = rainScale->load();
            // The user's setting (SPEC 2.4) is shown with or without drops in the scene: the app's controls.
            out << ",\"glass_drops_setting\":{\"enabled\":" << (glassDropsOn.load() ? "true" : "false") << ",\"scale\":" << scale << ",\"max_scale\":" << kMaxRainScale
                << ",\"saved_to\":" << jsonQuote(options.runtimePath) << '}';
            if (g)
                out << ",\"glass_drops\":{\"id\":" << jsonQuote(g->id) << ",\"enabled\":" << (g->enabled ? "true" : "false") << ",\"intensity\":" << g->intensity
                    << ",\"shown\":" << (g->enabled && glassDropsOn.load() ? "true" : "false") << ",\"user_intensity\":" << userIntensity(*g, scale)
                    << ",\"strength\":" << rainStrength(*g, sc->motion->wind, double(lastMedia.loopIndex * (playback ? playback->durationNs() : 0) + lastMedia.contentTimeNs) * 1e-9, scale)
                    << ",\"max_drops\":" << g->maxDrops << ",\"drawn\":" << rendererCounters.glassDrops << ",\"dropped\":" << rendererCounters.glassDropsDropped
                    << ",\"reduced\":" << (rendererCounters.glassDropsDropped > 0 ? "true" : "false") << '}';
            else out << ",\"glass_drops\":null";
        }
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
            std::lock_guard<std::mutex> lock(alignMutex);
            out << ",\"alignment\":{\"enabled\":" << (runtime.startupAlignment ? "true" : "false")
                << ",\"start\":" << (!runtime.startupAlignment ? "\"off\"" : runtime.startupAlignmentOnRequest ? "\"on_request\"" : "\"startup\"")
                << ",\"active\":" << (alignView.active ? "true" : "false")
                << ",\"face\":" << (alignView.face ? "true" : "false") << ",\"aligned\":" << (alignView.aligned ? "true" : "false")
                << ",\"progress\":" << alignView.progress << ",\"offset_mm\":[" << alignView.offset.x * 1e3 << ',' << alignView.offset.y * 1e3 << ','
                << alignView.offset.z * 1e3 << "]}";
        }
        // The processing view (top left): asked for, whether it can show (the window mode), with the camera's picture or not.
        out << ",\"debug_view\":{\"enabled\":" << (debugView.load() ? "true" : "false")
            << ",\"available\":" << (experienceMode == "window" || experienceMode == "stereo" ? "true" : "false")
            << ",\"camera\":" << (options.mode == "camera" && experienceMode == "window" ? "true" : "false") << ",\"mode\":" << jsonQuote(experienceMode) << '}';
        {
            std::lock_guard<std::mutex> lock(grabStatusMutex);
            out << ",\"hand\":{\"enabled\":" << (options.handModelsDir.empty() ? "false" : "true") << ",\"grab\":" << grabStatus << '}';
        }
        out << ",\"screen\":{\"tilt_source\":" << jsonQuote(runtime.screenTilt) << ",\"lid_sensor\":"
            << (lidMonitor ? (lidMonitor->available() ? "\"available\"" : "\"unavailable\"") : "null") << ",\"lid_raw_deg\":"
            << (lidMonitor && lidMonitor->available() ? lidMonitor->rawDeg() : -1) << ",\"tilt_deg\":" << screenTiltNow.load()
            << ",\"scene_turn_deg\":" << sceneTurnNow.load() << '}';
        if (options.presenter) out << ",\"display\":" << displayJson();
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
                << ",\"capture_controls\":" << jsonQuote(m.captureControls) << ",\"capture_timing\":" << jsonQuote(m.captureTiming) << ",\"detected_frames\":" << m.detectedFrames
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
            << ",\"scene_gpu_bytes\":" << rendererCounters.sceneGpuBytes << ",\"glass_drops\":" << rendererCounters.glassDrops
            << ",\"glass_drops_dropped\":" << rendererCounters.glassDropsDropped << ",\"glass_evaluate_ms\":" << rendererCounters.glassEvaluateMs
            << "},\"publisher\":" << publisher->metricsJson();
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

    // The library of the current mode (SPEC 6.9): its packs, the built-in lab, and packs that cannot be
    // read (listed with the reason in every mode). ?all=1: every mode's packs (the Studio's library view).
    std::string scenesJson(bool all) {
        std::ostringstream out;
        const auto entries = scanLibrary(libraryDir);
        std::string activeId, mode;
        uint64_t activeVersion = 0;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            activeId = activePack ? activePack->id : "foundation_lab";
            activeVersion = activePack ? activePack->version : 1;
            mode = experienceMode;
        }
        out << "{\"library_dir\":" << jsonQuote(libraryDir) << ",\"experience\":" << jsonQuote(mode) << ",\"current\":{\"pack_id\":" << jsonQuote(activeId)
            << ",\"version\":" << big(activeVersion)
            << "},\"scenes\":[{\"pack_id\":\"foundation_lab\",\"version\":\"1\",\"title\":\"foundation_lab\",\"representation\":\"foundation\","
               "\"depth_level\":\"\",\"depth_window\":false,\"origin\":\"authored\",\"experience\":\"\",\"builtin\":true,\"favorite\":false,\"tags\":[],"
               "\"place\":null,\"problem\":\"\",\"active\":"
            << (activeId == "foundation_lab" ? "true" : "false") << '}';
        for (const auto& e : entries) {
            if (!all && e.problem.empty() && e.experience != mode) continue;
            out << ",{\"pack_id\":" << jsonQuote(e.packId) << ",\"version\":" << big(e.version) << ",\"title\":" << jsonQuote(e.title)
                << ",\"experience\":" << jsonQuote(e.experience)
                << ",\"representation\":" << jsonQuote(e.representation) << ",\"depth_level\":" << jsonQuote(e.depthLevel)
                << ",\"depth_window\":" << (e.depthLevel == "D2" || e.depthLevel == "D3" ? "true" : "false") << ",\"origin\":" << jsonQuote(e.origin)
                << ",\"builtin\":false,\"favorite\":" << (e.favourite ? "true" : "false") << ",\"tags\":[";
            for (size_t i = 0; i < e.tags.size(); ++i) out << (i ? "," : "") << jsonQuote(e.tags[i]);
            out << "],\"place\":"; // the library's globe (ui-design-brief.md 6 C); never logged
            if (e.place) out << "{\"lat\":" << e.place->lat << ",\"lon\":" << e.place->lon << ",\"source\":" << jsonQuote(e.place->source) << '}';
            else out << "null";
            out << ",\"problem\":" << jsonQuote(e.problem) << ",\"active\":" << (e.packId == activeId && e.version == activeVersion ? "true" : "false")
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

    // POST /api/v1/glass-drops {"enabled": true|false, "scale": 0..2} (either or both; SPEC 2.4): the user's
    // rain over every scene's own. Kept in runtime.json like the volume (SPEC 11.3), applied from the next
    // cycle (the drops and the linked rain particles) and at once to the rain's sound.
    HttpResponse handleGlassDrops(const HttpRequest& r) {
        std::optional<bool> enabled;
        std::optional<double> scale;
        try {
            const Json body = Json::parse(r.body);
            if (!body.isObject() || body.members().empty()) return error(400, "{\"enabled\": true|false, \"scale\": 0..2} required (either or both)");
            for (const auto& [key, value] : body.members()) {
                if (key == "enabled") {
                    if (!value.isBool()) return error(400, "enabled must be true or false");
                    enabled = value.boolean();
                } else if (key == "scale") {
                    if (!value.isNumber() || !(value.number() >= 0 && value.number() <= kMaxRainScale)) return error(400, "scale must be 0..2");
                    scale = value.number();
                } else return error(400, "unknown key " + key);
            }
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
        if (!options.runtimePath.empty()) {
            std::lock_guard<std::mutex> lock(runtimeSaveMutex);
            try {
                RuntimeConfig saved = loadRuntimeConfig(options.runtimePath);
                if (enabled) saved.glassDropsEnabled = *enabled;
                if (scale) saved.rainScale = *scale;
                saveRuntimeConfig(saved, options.runtimePath);
                ++runtimeSaves;
                runtimeSaveError.clear();
            } catch (const std::exception& e) {
                runtimeSaveError = e.what();
                return error(500, std::string("cannot save the runtime settings: ") + e.what());
            }
        }
        if (enabled) glassDropsOn = *enabled;
        if (scale) rainScale->store(*scale);
        lastSnapshotNs = 0;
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
                std::string profile;
                {
                    std::lock_guard<std::mutex> lock(sceneMutex);
                    profile = activeProfile;
                }
                if (change.gain) setViewpointKey(saved, profile, "gain", [&](ViewpointSettings& v) { v.viewpointGain = *change.gain; });
                if (change.edgeDim) setViewpointKey(saved, profile, "edge_dim", [&](ViewpointSettings& v) { v.edgeDim = *change.edgeDim; });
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

    // The current mode's usable scenes in order; the one step away from the active scene (wrapping).
    void stepScene(int step) {
        const std::vector<LibraryEntry> usable = usableScenes(currentMode());
        if (usable.empty()) return;
        std::string activeId;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            activeId = activePack ? activePack->id : "";
        }
        int at = -1;
        for (size_t i = 0; i < usable.size(); ++i)
            if (usable[i].packId == activeId) at = int(i);
        const int n = int(usable.size());
        const int next = at < 0 ? (step > 0 ? 0 : n - 1) : ((at + step) % n + n) % n;
        SceneRequest req;
        req.kind = SceneRequest::library;
        req.packId = usable[size_t(next)].packId;
        req.version = usable[size_t(next)].version;
        req.directory = usable[size_t(next)].directory;
        request(req);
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
            // SPEC 6.9: a pack of the other mode is refused; switch the mode first (POST /api/v1/experience).
            if (const std::string mode = currentMode(); entry->experience != mode)
                return error(409, "pack " + id + " is for the " + entry->experience + " mode; the current mode is " + mode);
            req.kind = SceneRequest::library;
            req.packId = entry->packId;
            req.version = entry->version;
            req.directory = entry->directory;
        }
        req.packId = req.kind == SceneRequest::builtin ? "foundation_lab" : req.packId;
        const uint64_t requestId = request(req);
        return json(202, "{\"request_id\":" + big(requestId) + ",\"pack_id\":" + jsonQuote(req.packId) + ",\"version\":" + big(req.version) + "}");
    }

    // The phone's pairing and devices (SPEC 13.6), on the loopback API only (the phone's listener has none):
    //   POST /api/v1/phone/pairing           a new one-time code: the QR code's text (expires in pairing_code_ttl_s)
    //   GET  /api/v1/phone/devices           the registered phones (no tokens: only their hashes are kept)
    //   POST /api/v1/phone/devices/revoke    {"id": "..."}: the phone is disconnected and refused from now on
    //   POST /api/v1/phone/calibrate         measures the screens' placement again (SPEC 10.7; it also runs at every start)
    // State-changing requests pass the Host, Origin and session-token checks (SPEC 7.2) like every POST.
    HttpResponse handlePhone(const HttpRequest& r) {
        std::shared_ptr<PhoneGateway> g;
        std::string why;
        {
            std::lock_guard<std::mutex> lock(phoneMutex);
            g = phoneGateway;
            why = phoneError;
        }
        if (!g) return error(409, "the phone listener is not open (the stereo mode with phone.enabled and phone.interface)" + (why.empty() ? "" : ": " + why));
        if (r.path == "/api/v1/phone/pairing" && r.method == "POST") {
            try {
                const PhonePairingInfo info = g->issuePairing();
                const PhoneGatewayStatus st = g->status();
                return json(200, "{\"qr_text\":" + jsonQuote(info.qrText) + ",\"expires_in_s\":" + std::to_string(double(info.expiresNs - nowNs()) * 1e-9) +
                                     ",\"host\":" + jsonQuote(st.address) + ",\"port\":" + std::to_string(st.port) + ",\"cert_sha256\":" +
                                     jsonQuote(st.fingerprint) + "}");
            } catch (const std::exception& e) {
                return error(409, e.what());
            }
        }
        if (r.path == "/api/v1/phone/devices" && r.method == "GET") {
            std::ostringstream o;
            o << "{\"devices\":[";
            bool first = true;
            for (const PhoneDevice& d : g->devices()) {
                o << (first ? "" : ",") << "{\"id\":" << jsonQuote(d.id) << ",\"name\":" << jsonQuote(d.name) << ",\"registered_unix_s\":" << d.registeredUnixS
                  << ",\"last_connected_unix_s\":" << d.lastConnectedUnixS << ",\"revoked\":" << (d.revoked ? "true" : "false") << '}';
                first = false;
            }
            o << "]}";
            return json(200, o.str());
        }
        if (r.path == "/api/v1/phone/devices/revoke" && r.method == "POST") {
            std::string id;
            try {
                const Json body = Json::parse(r.body);
                const Json* v = body.isObject() ? body.find("id") : nullptr;
                if (!v || !v->isString() || body.members().size() != 1) return error(400, "{\"id\": \"...\"} required");
                id = v->string();
            } catch (const std::exception&) {
                return error(400, "{\"id\": \"...\"} required");
            }
            try {
                if (!g->revoke(id)) return error(404, "no such phone (or revoked already)");
            } catch (const std::exception& e) {
                return error(500, e.what());
            }
            return {204, "application/json", "", {}};
        }
        if (r.path == "/api/v1/phone/calibrate" && r.method == "POST") {
            placementRequested = true; // the render thread starts it at its next cycle boundary
            return json(202, "{\"state\":\"requested\"}");
        }
        return error(404, "unknown phone request");
    }

    // Another Mac's pairing and devices (remote_surface.hpp), on the loopback API only (its listener has none):
    //   POST /api/v1/remote/pairing           a new one-time code: the pairing text the other Mac reads (expires in pairing_code_ttl_s)
    //   GET  /api/v1/remote/devices           the registered Macs (no tokens: only their hashes are kept)
    //   POST /api/v1/remote/devices/revoke    {"id": "..."}: the Mac is disconnected and refused from now on
    HttpResponse handleRemote(const HttpRequest& r) {
        std::shared_ptr<RemoteSurfaceGateway> g;
        std::string why;
        {
            std::lock_guard<std::mutex> lock(remoteMutex);
            g = remoteGateway;
            why = remoteError;
        }
        if (!g)
            return error(409, "the listener for another Mac is not open (the stereo mode with remote_surfaces.enabled, .interface and .surfaces)" +
                                  (why.empty() ? "" : ": " + why));
        if (r.path == "/api/v1/remote/pairing" && r.method == "POST") {
            try {
                const RemotePairingInfo info = g->issuePairing();
                return json(200, "{\"pairing_text\":" + jsonQuote(info.text) + ",\"expires_in_s\":" + std::to_string(double(info.expiresNs - nowNs()) * 1e-9) + "}");
            } catch (const std::exception& e) {
                return error(409, e.what());
            }
        }
        if (r.path == "/api/v1/remote/devices" && r.method == "GET") {
            std::ostringstream o;
            o << "{\"devices\":[";
            bool first = true;
            for (const PhoneDevice& d : g->devices()) {
                o << (first ? "" : ",") << "{\"id\":" << jsonQuote(d.id) << ",\"name\":" << jsonQuote(d.name) << ",\"registered_unix_s\":" << d.registeredUnixS
                  << ",\"last_connected_unix_s\":" << d.lastConnectedUnixS << ",\"revoked\":" << (d.revoked ? "true" : "false") << '}';
                first = false;
            }
            o << "]}";
            return json(200, o.str());
        }
        if (r.path == "/api/v1/remote/devices/revoke" && r.method == "POST") {
            std::string id;
            try {
                const Json body = Json::parse(r.body);
                const Json* v = body.isObject() ? body.find("id") : nullptr;
                if (!v || !v->isString() || body.members().size() != 1) return error(400, "{\"id\": \"...\"} required");
                id = v->string();
            } catch (const std::exception&) {
                return error(400, "{\"id\": \"...\"} required");
            }
            try {
                if (!g->revoke(id)) return error(404, "no such Mac (or revoked already)");
            } catch (const std::exception& e) {
                return error(500, e.what());
            }
            return {204, "application/json", "", {}};
        }
        return error(404, "unknown remote request");
    }

    // POST /api/v1/experience {"mode": "window"|"stereo"} (SPEC 2.4, 6.9, 14.1): switches the mode in the
    // black, showing that mode's last scene (else its first pack, else the lab). 409 with the reason when
    // the mode cannot be chosen; 200 when it is the current mode already.
    HttpResponse handleExperience(const HttpRequest& r) {
        if (options.mode == "replay") return error(409, "the mode follows the recording during a replay");
        std::string mode;
        try {
            const Json body = Json::parse(r.body);
            const Json* m = body.isObject() ? body.find("mode") : nullptr;
            if (!m || !m->isString() || body.members().size() != 1) return error(400, "{\"mode\": \"window\"|\"stereo\"} required");
            mode = m->string();
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
        if (!isExperienceMode(mode)) return error(400, "mode must be window or stereo");
        if (mode == currentMode()) return json(200, "{\"mode\":" + jsonQuote(mode) + ",\"changed\":false}");
        const ModeCheck c = checkMode(mode);
        {
            std::lock_guard<std::mutex> lock(modeCheckMutex);
            modeChecks[mode] = {nowNs(), c};
        }
        if (!c.available)
            return json(409, "{\"error\":" + jsonQuote("the " + mode + " mode is not available") + ",\"reason_code\":" + jsonQuote(c.code) +
                                 ",\"reason\":" + jsonQuote(c.reason) + "}");
        const SceneRequest req = firstSceneOf(mode);
        const uint64_t requestId = request(req);
        lastSnapshotNs = 0;
        return json(202, "{\"request_id\":" + big(requestId) + ",\"mode\":" + jsonQuote(mode) + ",\"pack_id\":" + jsonQuote(req.packId) +
                             ",\"version\":" + big(req.version) + "}");
    }

    // POST /api/v1/experience/game {"action": "reset"} (SPEC 6.10): play the stereo pack's game again from
    // the start (the found figures of this pack's version are forgotten). {"action": "shoot"} (2026-10-26):
    // shoot the light arrow as the phone would, judged on the next cycle's view (without the phone tracked
    // it misses). 409 without a game or in a replay.
    HttpResponse handleGame(const HttpRequest& r) {
        if (options.mode == "replay") return error(409, "the game follows the recording during a replay");
        std::string action;
        try {
            const Json body = Json::parse(r.body);
            const Json* a = body.isObject() ? body.find("action") : nullptr;
            if (!a || !a->isString() || body.members().size() != 1 || (a->string() != "reset" && a->string() != "shoot"))
                return error(400, "{\"action\": \"reset\"} or {\"action\": \"shoot\"} required");
            action = a->string();
        } catch (const std::exception& e) {
            return error(400, e.what());
        }
        if (gameJson().find("\"figures\"") == std::string::npos) return error(409, "the current scene has no trick-art game");
        if (action == "shoot") gameShotsRequested.fetch_add(1);
        else gameResetRequested.store(true);
        return json(202, "{\"action\":" + jsonQuote(action) + "}");
    }

    // GET /api/v1/scenes/thumbnail?pack_id=ID&version=N: a small JPEG of a library pack (the app's
    // library window); 202 while it is being rendered, 422 when it cannot be.
    HttpResponse handleThumbnail(const HttpRequest& r) {
        const auto id = r.params.find("pack_id");
        if (id == r.params.end() || id->second.empty()) return error(400, "pack_id required");
        uint64_t version = 0;
        if (const auto v = r.params.find("version"); v != r.params.end()) {
            try {
                version = std::stoull(v->second);
            } catch (...) {
                return error(400, "version must be a positive integer");
            }
        }
        const auto entry = findLibraryPack(libraryDir, id->second, version);
        if (!entry) return error(404, "no pack " + id->second + " in the library");
        if (!entry->problem.empty()) return error(422, entry->problem);
        std::shared_ptr<Thumbnailer> t;
        {
            // Drawn through the current mode's screens (a copy: the render thread replaces them on a switch).
            const std::string path = currentScreensPath();
            Screens current;
            {
                std::lock_guard<std::mutex> lock(shared);
                current = screensForChecks;
            }
            std::lock_guard<std::mutex> lock(thumbnailMutex);
            if (!thumbnailer || thumbnailScreens != path) {
                thumbnailer = std::make_shared<Thumbnailer>(currentExecutable(), path, options.runtimePath, current.layout.referenceEye,
                                                            current.anchorSurfaceId, thumbnailCacheDir());
                thumbnailScreens = path;
            }
            t = thumbnailer;
        }
        const Thumbnailer::Result got = t->get(entry->packId, entry->version, entry->directory);
        if (got.state == Thumbnailer::Result::ready) return {200, "image/jpeg", got.jpeg, {{"Cache-Control", "no-store"}}};
        if (got.state == Thumbnailer::Result::failed) return error(422, got.error);
        return json(202, "{\"state\":\"pending\"}");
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
        if (path == "/api/v1/scenes" && r.method == "GET") return json(200, scenesJson(r.params.count("all") && r.params.at("all") == "1"));
        if (path == "/api/v1/scenes/thumbnail" && r.method == "GET") return handleThumbnail(r);
        if (path == "/api/v1/scenes/step" && r.method == "POST") {
            // The next (+1) or previous (-1) usable scene of the library, as N / P on the display.
            if (options.mode == "replay") return error(409, "scenes follow the recording during a replay");
            try {
                const Json body = Json::parse(r.body);
                const Json* st = body.isObject() ? body.find("step") : nullptr;
                if (!st || !st->isNumber() || body.members().size() != 1 || (st->number() != 1 && st->number() != -1))
                    return error(400, "{\"step\": 1|-1} required");
                gSceneStep.fetch_add(int(st->number()));
            } catch (const std::exception& ex) {
                return error(400, ex.what());
            }
            return json(202, "{}");
        }
        if (path == "/api/v1/alignment" && r.method == "POST") {
            // The start-up alignment (the app's menu; the keys R and Space on the display).
            if (options.mode != "camera") return error(409, "the alignment is only available in camera mode");
            try {
                const Json body = Json::parse(r.body);
                const Json* a = body.isObject() ? body.find("action") : nullptr;
                if (!a || !a->isString() || body.members().size() != 1 || (a->string() != "restart" && a->string() != "skip"))
                    return error(400, "{\"action\": \"restart\"|\"skip\"} required");
                if (a->string() == "restart") gAlignRestart.store(true);
                else gAlignSkip.store(true);
            } catch (const std::exception& ex) {
                return error(400, ex.what());
            }
            return {204, "application/json", "", {}};
        }
        if (path == "/api/v1/debug-view" && r.method == "POST") {
            // The processing view at the top left (the app's menu; D on the display).
            try {
                const Json body = Json::parse(r.body);
                const Json* e = body.isObject() ? body.find("enabled") : nullptr;
                if (!e || !e->isBool() || body.members().size() != 1) return error(400, "{\"enabled\": true|false} required");
                setDebugView(e->boolean());
            } catch (const std::exception& ex) {
                return error(400, ex.what());
            }
            lastSnapshotNs = 0;
            return {204, "application/json", "", {}};
        }
        if (path == "/api/v1/scenes/activate" && r.method == "POST") return handleActivate(r);
        if (path == "/api/v1/experience" && r.method == "POST") return handleExperience(r);
        if (path == "/api/v1/experience/game" && r.method == "POST") return handleGame(r);
        if (path.rfind("/api/v1/phone/", 0) == 0) return handlePhone(r);
        if (path.rfind("/api/v1/remote/", 0) == 0) return handleRemote(r);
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
        if (path == "/api/v1/glass-drops" && r.method == "POST") return handleGlassDrops(r);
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
        if (path == "/api/v1/debug/displays" && r.method == "POST") {
            // Tests: the test presenter's displays (--present-fake), as Sidecar or AirPlay come and go.
            if (!options.testHooks || !options.presenter) return error(404, "no such resource");
            try {
                if (!options.presenter->replaceDisplays(parseDisplayList(Json::parse(r.body)))) return error(404, "no such resource");
            } catch (const std::exception& e) {
                return error(400, e.what());
            }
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
        setDebugView(options.debugView);
        debugComposer = std::thread([this] {
            while (!debugComposerStop.load()) {
                if (debugView.load()) {
                    if (debugStereo.load()) composeStereoDebugInset();
                    else if (options.mode != "camera") composeDebugInset(cv::Mat()); // with the camera: its inference thread
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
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
        renderer = std::make_unique<RasterSceneRenderer>(runtime, options.presenter && options.presenter->presentable());
        renderer->setBufferPool(pool);
        renderer->configure(screens, surfaceSetGeneration);
        presentPeriodNs = runtime.renderPeriodNs();
        if (options.presenter) {
            configurePresenter("start");
            // The window mode's screen is the MacBook's own: without it there is nothing to show.
            if (defaultPresentationPlan(screens) && primaryOutput(outputs) < 0)
                throw std::runtime_error("no built-in display (the Window's screen is the MacBook's own)");
        }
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
        if (options.timecode && !options.recordDir.empty()) {
            // Each code's render and display times, for madoverse-display-timing (this host's monotonic clock).
            timecodeLog.open(std::filesystem::path(options.recordDir) / "timecode.csv");
            timecodeLog << "# surfaces";
            for (size_t i = 0; i < screens.layout.surfaces.size(); ++i) timecodeLog << (i ? "," : " ") << screens.layout.surfaces[i].id;
            // The display that paces the loop (the reference of the lags), when the Window shows any.
            const int primary = primaryOutput(outputs);
            if (primary >= 0) timecodeLog << "\n# primary " << outputs[size_t(primary)].selector.surfaceId;
            timecodeLog << "\ncode,cycle,render_ns,others_done_ns,primary_done_ns\n";
        }
        cameraPaused = experienceMode == "stereo"; // the face camera is not used in the stereo mode (SPEC 10.7)
        if (options.mode == "camera") startCamera();
        lastEye = provider->last();
        updatePhone(); // the stereo mode's listener, when its eye is the phone (SPEC 13.6)
        startPlacementCalibration(); // the stereo mode measures the placement at every start (SPEC 10.7)
        updateRemote(); // and the one for another Mac's surfaces (remote_surface.hpp)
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
            // The app's own controls (menu bar, library window, control strip) use the same API with
            // the session token, handed over inside this process (SPEC 7.2).
            if (options.presenter) options.presenter->setControl(http->port(), sessionToken);
        }
        // With local displays the loop runs at the pacing display's refresh (its flush waits for it).
        int64_t next = nowNs();
        while (!gStop.load()) {
            const int64_t period = presentPeriodNs;
            if (gReload.exchange(false)) reload();
            advancePlacement(nowNs());
            advanceStage(nowNs());
            if (options.presenter && options.presenter->displaysChanged()) configurePresenter("displays");
            if (const int step = gSceneStep.exchange(0); step != 0 && options.mode != "replay") stepScene(step);
            if (const int toggles = gDebugViewToggles.exchange(0); toggles % 2) setDebugView(!debugView.load());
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
        stopPhone();
        stopRemote();
        if (http) http->stop();
        stopDebugComposer();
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
