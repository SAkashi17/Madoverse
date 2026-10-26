// madoverse-render-bench: how fast this machine's GPU draws one pack on the given surfaces with the
// Window's renderer (docs/madoverse/remote-surface.md 9.4, step 1: can the 2018 MacBook Air draw the
// stereo mode's side surface at 60 Hz). No window, camera, sound or listener: a headless context,
// the eye swaying around the screens' reference eye, motion time advancing one 60 Hz period per cycle.
// Each cycle is drawn and then waited for (glFinish), so the time is the whole draw of the cycle.
//
//   madoverse-render-bench --screens SCREENS.json --pack DIR [--runtime RUNTIME.json] [--surfaces B[,A]]
//                          [--frames 600] [--warmup 60] [--experience window|stereo] [--screen-markers]
//
// One JSON line: the GL renderer, the surfaces and their sizes, and the cycle times (ms: p50, p95, p99,
// max, mean) with the share of cycles over 16.7 and 8.3 ms. Synthetic eyes; nothing is saved.
#include "madoverse/frame.hpp"
#include "madoverse/gl.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace madoverse;

namespace {

int usage() {
    std::cerr << "usage: madoverse-render-bench --screens SCREENS.json --pack DIR [--runtime RUNTIME.json] [--surfaces B[,A]]\n"
                 "                              [--frames 600] [--warmup 60] [--experience window|stereo] [--screen-markers]\n";
    return 2;
}

// A JSON string (the GL names and ids are plain text; control characters are escaped).
std::string quote(const std::string& text) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u00" << "0123456789abcdef"[c >> 4] << "0123456789abcdef"[c & 15];
        else out << c;
    }
    out << '"';
    return out.str();
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[size_t(std::lround(q * double(v.size() - 1)))];
}

} // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> o{{"--frames", "600"}, {"--warmup", "60"}, {"--experience", "window"}};
    bool screenMarkers = false;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--screen-markers") screenMarkers = true;
        else if (i + 1 < argc && key.rfind("--", 0) == 0) o[key] = argv[++i];
        else return usage();
    }
    if (!o.count("--screens") || !o.count("--pack")) return usage();
    try {
        const RuntimeConfig runtime = loadRuntimeConfig(o.count("--runtime") ? o["--runtime"] : "");
        Screens screens = loadScreens(o["--screens"]);
        // Only the chosen surfaces are drawn (the others disabled, so no target is made for them).
        if (o.count("--surfaces")) {
            std::set<std::string> keep;
            std::stringstream list(o["--surfaces"]);
            for (std::string id; std::getline(list, id, ',');) keep.insert(id);
            for (auto& s : screens.layout.surfaces) s.enabled = keep.count(s.id) > 0;
        }
        const PackManifest pack = loadPackManifest(o["--pack"]);
        for (const auto& a : pack.assets)
            if (a.kind == "video") throw std::runtime_error("packs with video are not measured here (the stereo mode's packs have none)");
        const auto loadStart = std::chrono::steady_clock::now();
        RasterSceneRenderer renderer(runtime);
        renderer.configure(screens, 1);
        renderer.beginScene(std::make_shared<PreparedScene>(prepareScene(pack, {})));
        while (!renderer.buildScene(1'000'000'000)) {
        }
        renderer.commitScene();
        const double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loadStart).count();

        const ViewRule rule = o["--experience"] == "stereo" ? ViewRule::stereo : ViewRule::window;
        const int frames = std::stoi(o["--frames"]), warmup = std::stoi(o["--warmup"]);
        const Vec3 base = screens.layout.referenceEye;
        std::vector<double> cycleMs;
        for (int i = 0; i < warmup + frames; ++i) {
            const double t = i / 60.0;
            ViewFamily f;
            f.frameSetNumber = uint64_t(i + 1);
            f.motionTimeNs = int64_t(std::llround(t * 1e9));
            f.glassDropsOn = runtime.glassDropsEnabled;
            f.rainScale = runtime.rainScale;
            // A slow sway of a few centimetres around the reference eye (the phone held and moved).
            f.eye.renderEyeWorldM = base + Vec3{0.04 * std::sin(t * 1.3), 0.02 * std::sin(t * 0.7), 0.03 * std::sin(t * 0.9)};
            f.packId = pack.id;
            f.packVersion = pack.version;
            f.drawSetCode = false;
            f.readback = false; // drawn for a display, not published
            f.surfaceSetGeneration = 1;
            if (screenMarkers) f.screenMarkers.enabled = true;
            const ViewPlan plan = planViews(screens, f.eye.renderEyeWorldM, rule);
            f.targets = plan.targets;
            f.excluded = plan.excluded;
            const auto start = std::chrono::steady_clock::now();
            renderer.submit(f);
            glFinish();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            renderer.poll(false);
            if (i >= warmup) cycleMs.push_back(ms);
        }
        double sum = 0;
        int over16 = 0, over8 = 0;
        for (double ms : cycleMs) {
            sum += ms;
            over16 += ms > 1000.0 / 60;
            over8 += ms > 1000.0 / 120;
        }
        std::ostringstream out;
        out << std::fixed << std::setprecision(2) << "{\"renderer\":" << quote(renderer.glRenderer()) << ",\"version\":" << quote(renderer.glVersion())
            << ",\"software\":" << (renderer.softwareRenderer() ? "true" : "false") << ",\"pack\":" << quote(pack.id) << ",\"surfaces\":[";
        bool first = true;
        for (const auto& s : screens.layout.surfaces) {
            if (!s.enabled) continue;
            out << (first ? "" : ",") << "{\"id\":" << quote(s.id) << ",\"width\":" << s.outputWidth << ",\"height\":" << s.outputHeight << "}";
            first = false;
        }
        out << "],\"screen_markers\":" << (screenMarkers ? "true" : "false") << ",\"load_ms\":" << loadMs << ",\"frames\":" << cycleMs.size()
            << ",\"cycle_ms\":{\"p50\":" << percentile(cycleMs, 0.5) << ",\"p95\":" << percentile(cycleMs, 0.95) << ",\"p99\":" << percentile(cycleMs, 0.99)
            << ",\"max\":" << percentile(cycleMs, 1.0) << ",\"mean\":" << (cycleMs.empty() ? 0 : sum / double(cycleMs.size())) << "},\"over_16_7_ms\":" << over16
            << ",\"over_8_3_ms\":" << over8 << ",\"note\":\"synthetic eyes; each cycle drawn and waited for (glFinish); not a hardware pass of the remote surface\"}";
        std::cout << out.str() << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-render-bench: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
