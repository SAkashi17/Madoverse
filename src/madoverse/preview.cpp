#include "madoverse/preview.hpp"

#include "madoverse/frame.hpp"
#include "madoverse/http.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/playback.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/trick_judge.hpp"
#include "madoverse/trick_pack.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <optional>
#include <tuple>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;
namespace {

std::string vec(const Vec3& v) {
    std::ostringstream out;
    out << std::setprecision(10) << '[' << v.x << ',' << v.y << ',' << v.z << ']';
    return out.str();
}

std::string packDirectory(const OfflineOptions& o) {
    if (!o.packDir.empty()) return o.packDir;
    if (o.scene.empty()) throw std::runtime_error("give --pack DIR or --scene ID[@VERSION] with a library");
    std::string id = o.scene;
    uint64_t version = 0;
    if (const auto at = id.find('@'); at != std::string::npos) {
        version = std::stoull(id.substr(at + 1));
        id = id.substr(0, at);
    }
    const auto entry = findLibraryPack(expandHome(o.libraryDir.empty() ? RuntimeConfig{}.libraryDir : o.libraryDir), id, version);
    if (!entry) throw std::runtime_error("pack " + o.scene + " is not in the library");
    if (!entry->problem.empty()) throw std::runtime_error(entry->problem);
    return entry->directory;
}

// One pack loaded for offline rendering: the same session, scene preparation and renderer as
// the Window, with the media held at one content time.
struct Offline {
    RuntimeConfig runtime;
    Screens screens;
    PackManifest pack;
    std::unique_ptr<PlaybackSession> playback;
    std::unique_ptr<RasterSceneRenderer> renderer;
    MediaSample media;
    int64_t timeNs = 0;
    std::vector<EffectCue> cues;

    std::map<std::string, int64_t> cleared;
    std::vector<std::pair<Vec3, int64_t>> shots;
    std::shared_ptr<const TrickPack> game; // the island changes of the cleared figures (with a game)

    explicit Offline(const OfflineOptions& o) : timeNs(o.timeNs), cues(o.cues), cleared(o.cleared), shots(o.shots) {
        runtime = loadRuntimeConfig(o.runtimePath);
        screens = loadScreens(o.screensPath);
        pack = loadPackManifest(packDirectory(o));
        // A stereo pack's game: its hidden figures' pieces and the nodes clears reveal stay hidden unless
        // --cleared opens them, as in the Window.
        if (!pack.experience.gameFile.empty()) game = std::make_shared<TrickPack>(loadTrickPack(pack));
        for (const auto& entry : cleared) {
            const std::string& id = entry.first;
            if (!game || !std::any_of(game->game.figures.begin(), game->game.figures.end(), [&](const TrickFigure& f) { return f.id == id; }))
                throw std::runtime_error("--cleared " + id + ": no such figure in the pack's game");
        }
        if (!shots.empty() && !game) throw std::runtime_error("--shot: the pack has no game");
        PlaybackOptions po;
        po.audioBackend = "none";
        po.startPlaying = false;
        po.transferPolicy = runtime.videoTransferPolicy;
        po.maxCandidates = runtime.maxDecodedCandidateFramesPerAsset;
        po.maxMediaBytes = runtime.maxMediaCpuBytes;
        po.durationNs = pack.durationNs;
        po.loop = pack.loop;
        po.loopTrimLastFrame = pack.loopTrimLastFrame;
        for (const auto& a : pack.assets)
            if (a.kind == "video") po.videos.push_back({a.id, (fs::path(pack.directory) / a.path).string()});
        if (!po.videos.empty()) {
            if (o.timeNs < 0 || o.timeNs >= pack.durationNs) throw std::runtime_error("--time-ms outside the timeline");
            playback = std::make_unique<PlaybackSession>(po);
            media = playback->replay(0, o.timeNs, 5000);
            if (media.buffering) throw std::runtime_error("pictures at the requested time were not decoded");
        }
        renderer = std::make_unique<RasterSceneRenderer>(runtime);
        renderer->configure(screens, 1);
        renderer->beginScene(std::make_shared<PreparedScene>(prepareScene(pack, playback ? playback->videoInfos() : std::map<std::string, VideoInfo>{})));
        while (!renderer->buildScene(1'000'000'000)) {
        }
        renderer->commitScene();
    }

    // forced: validation only, every displacing motion at its amplitude in that direction (SPEC 6.5).
    RenderedSet render(const Vec3& eye, RenderMode mode, uint64_t number, const std::array<float, 2>* forced = nullptr, bool motionOff = false) {
        ViewFamily f;
        f.frameSetNumber = number;
        f.motionTimeNs = timeNs;
        f.cues = cues;
        if (game && mode == RenderMode::colour)
            for (const auto& [node, scale] : trickNodeScales(game->game, cleared, timeNs)) {
                const auto c = game->nodeCentres.find(node);
                if (scale == 1.0 || c == game->nodeCentres.end()) continue;
                portal::Mat4 m = portal::Mat4::identity();
                m.m[0] = m.m[5] = m.m[10] = scale;
                m.m[12] = c->second.x * (1 - scale), m.m[13] = c->second.y * (1 - scale), m.m[14] = c->second.z * (1 - scale);
                f.nodeTransforms.emplace_back(node, m);
            }
        if (game && mode == RenderMode::colour)
            for (const auto& [point, at] : shots) {
                std::string hit;
                for (const auto& fig : game->game.figures)
                    if (portal::length(fig.centre - point) < 0.01) hit = fig.id;
                TrickShot s = planTrickShot(*game, screens, eye, point - eye, {0, 1, 0}, hit, trickNodeScales(game->game, cleared, at));
                s.motionTimeNs = at;
                const std::vector<Particle> lights = trickArrowParticles(s, timeNs);
                f.particles.insert(f.particles.end(), lights.begin(), lights.end());
            }
        f.glassDropsOn = runtime.glassDropsEnabled; // the user's rain, as the Window shows it (SPEC 2.4)
        f.rainScale = runtime.rainScale;
        f.motionOff = motionOff;
        if (forced) {
            f.forceDisplacement = true;
            f.forcedDirection = *forced;
        }
        f.eye.renderEyeWorldM = eye;
        f.packId = pack.id;
        f.packVersion = pack.version;
        f.mode = mode;
        f.drawSetCode = false; // previews compare with published images outside the set code
        f.surfaceSetGeneration = 1;
        if (media.active) {
            f.mediaActive = true;
            f.contentTimeNs = media.contentTimeNs;
            f.assets = media.assets;
            f.videoFrames = media.frames;
        }
        const ViewPlan plan = planViews(screens, eye);
        f.targets = plan.targets;
        f.excluded = plan.excluded;
        renderer->submit(f);
        auto sets = renderer->poll(true);
        if (sets.size() != 1) throw std::runtime_error("offline render did not complete");
        return std::move(sets.front());
    }

    std::vector<std::pair<std::string, Vec3>> points(const OfflineOptions& o) const {
        if (!o.eyes.empty()) return o.eyes;
        EyeBox box = pack.supportedEyeVolume;
        if (screens.hasObservationVolume) box = intersect(box, screens.observationVolume);
        if (isEmpty(box)) throw std::runtime_error("the pack's supported eye volume does not overlap the screens' observation range");
        if (o.points == "sweep") {
            // The short preview movie (SPEC 2.1 step 4): nine eyes left to right through the
            // volume's centre, so the parallax of the layers shows.
            std::vector<std::pair<std::string, Vec3>> sweep;
            const Vec3 c = center(box);
            for (int i = 0; i < 9; ++i) sweep.push_back({"sweep" + std::to_string(i), {box.min.x + (box.max.x - box.min.x) * i / 8.0, c.y, c.z}});
            return sweep;
        }
        return o.points == "p15" ? eyePointsP15(box) : eyePointsP7(box);
    }
};

cv::Mat topRowFirst(const RenderedSurface& s) {
    const cv::Mat bottomUp(s.height, s.width, CV_8UC4, const_cast<uint8_t*>(s.rgba.data()));
    cv::Mat flipped, bgra;
    cv::flip(bottomUp, flipped, 0);
    cv::cvtColor(flipped, bgra, cv::COLOR_RGBA2BGRA);
    return bgra;
}

} // namespace

int renderPreview(const OfflineOptions& o) {
    std::unique_ptr<Offline> scene;
    try {
        scene = std::make_unique<Offline>(o);
    } catch (const std::exception& e) {
        std::cerr << "madoverse-window: preview: " << e.what() << "\n";
        return 2;
    }
    try {
        fs::create_directories(o.outputDir);
        std::ostringstream report;
        report << std::setprecision(10) << "{\"pack_id\":" << jsonQuote(scene->pack.id) << ",\"version\":\"" << scene->pack.version
               << "\",\"depth_level\":" << jsonQuote(scene->pack.depthLevel) << ",\"content_time_ns\":\"" << o.timeNs << "\",\"asset_pts\":{";
        for (size_t i = 0; i < scene->media.assets.size(); ++i) {
            const auto& a = scene->media.assets[i];
            report << (i ? "," : "") << jsonQuote(a.id) << ":{\"pts\":\"" << a.pts << "\",\"frame_index\":\"" << a.frameIndex << "\"}";
        }
        report << "},\"points\":[";
        uint64_t number = 1;
        bool first = true;
        for (const auto& [name, eye] : scene->points(o)) {
            const RenderedSet set = scene->render(eye, RenderMode::colour, number++);
            fs::create_directories(fs::path(o.outputDir) / name);
            report << (first ? "" : ",") << "{\"name\":" << jsonQuote(name) << ",\"eye_world_m\":" << vec(eye) << ",\"surfaces\":[";
            for (size_t i = 0; i < set.surfaces.size(); ++i) {
                const auto& s = set.surfaces[i];
                const std::string file = (fs::path(o.outputDir) / name / (s.id + ".png")).string();
                if (!cv::imwrite(file, topRowFirst(s))) throw std::runtime_error("cannot write " + file);
                report << (i ? "," : "") << "{\"id\":" << jsonQuote(s.id) << ",\"file\":" << jsonQuote(name + "/" + s.id + ".png") << '}';
            }
            report << "]}";
            first = false;
        }
        report << "]}";
        std::ofstream(fs::path(o.outputDir) / "preview.json") << report.str() << '\n';
        std::cout << report.str() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-window: preview: " << e.what() << "\n";
        return 4;
    }
}

int validatePack(const OfflineOptions& o) {
    std::ostringstream out;
    bool pass = true;
    try {
        const std::string dir = packDirectory(o);
        const PackManifest pack = loadPackManifest(dir);
        std::unique_ptr<Screens> screens;
        if (!o.screensPath.empty()) screens = std::make_unique<Screens>(loadScreens(o.screensPath));
        const PackCheck check = checkPackContent(pack, screens.get());
        pass = check.ok();
        out << std::setprecision(6) << "{\"pack_id\":" << jsonQuote(pack.id) << ",\"version\":\"" << pack.version
            << "\",\"representation\":" << jsonQuote(pack.representation) << ",\"depth_level\":" << jsonQuote(pack.depthLevel)
            << ",\"depth_window\":" << (pack.depthWindow() ? "true" : "false") << ",\"experience\":{\"mode\":" << jsonQuote(pack.experience.mode)
            << ",\"source\":" << jsonQuote(pack.experience.source) << ",\"game_file\":" << jsonQuote(pack.experience.gameFile)
            << "},\"turn_with_lid\":" << (pack.turnWithLid ? "true" : "false") << ",\"issues\":[";
        for (size_t i = 0; i < check.issues.size(); ++i) {
            const auto& is = check.issues[i];
            out << (i ? "," : "") << "{\"severity\":" << jsonQuote(is.severity) << ",\"where\":" << jsonQuote(is.where) << ",\"message\":" << jsonQuote(is.message)
                << '}';
        }
        out << "],\"measured\":{";
        bool first = true;
        for (const auto& [k, v] : check.measured) {
            out << (first ? "" : ",") << jsonQuote(k) << ':' << v;
            first = false;
        }
        out << '}';
        // The stereo mode's game (SPEC 6.5, 6.10): trick.json, its pieces and effects, and with the
        // screens the geometry (a)-(e) on the meshes in W.
        const TrickPackCheck game = checkTrickPack(pack, screens.get());
        out << ",\"game\":" << trickPackCheckJson(game);
        if (screens && pass) {
            // Coverage from P15 (SPEC 6.3, 6.5, T20): flags rendered by the same renderer; a
            // black pixel of the material is covered, only undefined pixels count as holes.
            OfflineOptions p15 = o;
            p15.packDir = dir;
            p15.points = "p15";
            p15.eyes.clear();
            Offline scene(p15);
            out << ",\"coverage\":[";
            uint64_t holes = 0, edges = 0, backs = 0, number = 1;
            first = true;
            // With procedural motion, also every displacing effect at its largest displacement in
            // eight directions (SPEC 6.5: no unfilled pixel may show at any phase).
            std::vector<std::pair<std::string, std::optional<std::array<float, 2>>>> phases{{"", std::nullopt}};
            bool displaces = false;
            if (!scene.pack.motionFile.empty())
                for (const auto& e : loadMotion((fs::path(scene.pack.directory) / scene.pack.motionFile).string()).effects)
                    displaces = displaces || (e.enabled && maxDisplacementPx(e) > 0);
            if (displaces)
                for (int k = 0; k < 8; ++k) {
                    const double a = k * M_PI / 4;
                    phases.push_back({"_motion" + std::to_string(k * 45), std::array<float, 2>{float(std::cos(a)), float(std::sin(a))}});
                }
            std::vector<std::tuple<std::string, Vec3, std::optional<std::array<float, 2>>>> runs;
            for (const auto& [pointName, point] : scene.points(p15))
                for (const auto& [phase, direction] : phases) runs.emplace_back(pointName + phase, point, direction);
            for (const auto& [name, eye, direction] : runs) {
                const RenderedSet set = scene.render(eye, RenderMode::coverage, number++, direction ? &*direction : nullptr);
                for (const auto& s : set.surfaces) {
                    uint64_t h = 0, e = 0, b = 0;
                    for (size_t k = 0; k + 3 < s.rgba.size(); k += 4) {
                        if (s.rgba[k] < 128) ++h;
                        if (s.rgba[k + 1] >= 128) ++e;
                        if (s.rgba[k + 2] >= 128) ++b;
                    }
                    holes += h;
                    edges += e;
                    backs += b;
                    if ((h || e || b) && !o.outputDir.empty()) {
                        // Where the problems are: red = covered, green = hard layer edge, blue = back face.
                        fs::create_directories(fs::path(o.outputDir) / "coverage");
                        cv::imwrite((fs::path(o.outputDir) / "coverage" / (name + "_" + s.id + ".png")).string(), topRowFirst(s));
                    }
                    out << (first ? "" : ",") << "{\"point\":" << jsonQuote(name) << ",\"eye_world_m\":" << vec(eye) << ",\"surface\":" << jsonQuote(s.id)
                        << ",\"holes_px\":" << h << ",\"layer_edge_px\":" << e << ",\"back_face_px\":" << b << '}';
                    first = false;
                }
            }
            out << "],\"coverage_totals\":{\"holes_px\":" << holes << ",\"layer_edge_px\":" << edges << ",\"back_face_px\":" << backs << '}';
            pass = pass && holes == 0 && edges == 0 && backs == 0;
            if (!scene.pack.motionFile.empty()) {
                // Motion cost (SPEC 12.7): a cycle's drawing (all surfaces, with readback) from the centre
                // eye with and without the motion; the median difference against motion.max_cost_ms.
                // Judged on a hardware renderer only: software GL timings say nothing about the display host.
                const Vec3 centre = center(intersect(scene.pack.supportedEyeVolume,
                                                     screens->hasObservationVolume ? screens->observationVolume : scene.pack.supportedEyeVolume));
                auto median = [&](bool off) {
                    std::vector<double> ms;
                    for (int k = 0; k < 11; ++k) {
                        const auto t0 = std::chrono::steady_clock::now();
                        scene.render(centre, RenderMode::colour, number++, nullptr, off);
                        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                    }
                    std::sort(ms.begin(), ms.end());
                    return ms[ms.size() / 2];
                };
                // Raindrops on the glass (SPEC 12.8) count too, measured once the rain has settled (the
                // glass is nearly dry at time 0): the motion time 10 minutes on.
                if (const MotionSpec m = loadMotion((fs::path(scene.pack.directory) / scene.pack.motionFile).string()); m.glassDrops())
                    scene.timeNs = std::max<int64_t>(scene.timeNs, 600'000'000'000);
                median(false); // warm up shader variants
                const double without = median(true), with = median(false), cost = std::max(0.0, with - without);
                const bool judged = !scene.renderer->softwareRenderer();
                out << ",\"motion_cost\":{\"cost_ms\":" << cost << ",\"cycle_with_ms\":" << with << ",\"cycle_without_ms\":" << without
                    << ",\"max_cost_ms\":" << scene.runtime.motionMaxCostMs << ",\"judged\":" << (judged ? "true" : "false")
                    << ",\"note\":" << jsonQuote(judged ? "" : "software renderer: not judged") << '}';
                if (judged && cost > scene.runtime.motionMaxCostMs) pass = false;
            }
        } else if (!screens)
            out << ",\"coverage\":\"not_run (needs --screens)\"";
        pass = pass && game.ok();
        out << ",\"pass\":" << (pass ? "true" : "false") << '}';
    } catch (const std::exception& e) {
        out.str("");
        out << "{\"pass\":false,\"error\":" << jsonQuote(e.what()) << '}';
        pass = false;
    }
    std::cout << out.str() << "\n";
    if (!o.outputDir.empty()) {
        fs::create_directories(o.outputDir);
        std::ofstream(fs::path(o.outputDir) / "validation.json") << out.str() << '\n';
    }
    return pass ? 0 : 2;
}

} // namespace madoverse
