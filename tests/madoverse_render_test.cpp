// RasterSceneRenderer checks with software EGL (SPEC 18.1): depth occlusion and projected positions
// against the independent math (F03, F12), the frame-set code read back from every surface's
// pixels (T07 pixel part), in-flight limits (T26 renderer part), and resource counts across
// 2->3->4->2 reconfiguration and a rejected GPU budget (T08, T27 renderer part).
#include "madoverse/frame.hpp"
#include "madoverse/raster.hpp"

#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

Screens sample(const std::string& name) { return loadScreens(root + "/config/sample/madoverse/" + name); }

ViewFamily family(const Screens& screens, uint64_t number, const Vec3& eye, uint64_t generation) {
    ViewFamily f;
    f.frameSetNumber = number;
    f.eye.renderEyeWorldM = eye;
    f.surfaceSetGeneration = generation;
    const ViewPlan plan = planViews(screens, eye);
    f.targets = plan.targets;
    f.excluded = plan.excluded;
    return f;
}

struct Rgb {
    int r, g, b;
};

Rgb pixel(const RenderedSurface& s, int x, int yFromBottom) {
    const size_t i = (size_t(yFromBottom) * s.width + x) * 4;
    return {s.rgba[i], s.rgba[i + 1], s.rgba[i + 2]};
}

uint64_t setCode(const RenderedSurface& s) {
    const int cell = std::max(8, int(std::lround(s.height / 40.0)));
    const int top = s.height - 4, right = s.width - 4;
    uint64_t code = 0;
    for (int bit = 0; bit < 16; ++bit) {
        const Rgb p = pixel(s, right - bit * cell - cell / 2, top - cell / 2);
        if (p.r > 128 && p.g > 128 && p.b > 128) code |= 1ull << bit;
    }
    const Rgb marker = pixel(s, right - 16 * cell - cell / 2, top - cell / 2);
    if (!(marker.r > 200 && marker.g < 60 && marker.b < 60)) throw std::runtime_error("set code marker missing on " + s.id);
    return code;
}

const RenderedSurface& surfaceOf(const RenderedSet& set, const char* id) {
    for (const auto& s : set.surfaces)
        if (s.id == id) return s;
    throw std::runtime_error(std::string("surface missing from rendered set: ") + id);
}

void occlusionAndPositions(RasterSceneRenderer& renderer) {
    const Screens l2 = sample("screens-l2.json");
    renderer.configure(l2, 1);
    const Surface& a = *findSurface(l2, "A");
    // From x = -0.1 the near post (0.05 m behind A) hides the far post (1.9 m behind A).
    const Vec3 aligned{-0.1, 0, 0.8};
    renderer.submit(family(l2, 1, aligned, 1));
    expect(!renderer.canSubmit(), "one cycle in flight blocks the next submit (max_inflight_render_cycles 1)");
    auto sets = renderer.poll(true);
    expect(sets.size() == 1 && sets[0].surfaces.size() == 2 && renderer.canSubmit(), "one complete cycle with both surfaces");
    const Projection p = makeWindowProjection(a, aligned, 0.05);
    const PixelPoint nearCentre = projectToPixel(p, a, {-0.1, 0, -0.05});
    const RenderedSurface& image = surfaceOf(sets[0], "A");
    for (int dx = -2; dx <= 2; ++dx) {
        const Rgb c = pixel(image, int(nearCentre.x) + dx, int(nearCentre.y));
        expect(c.r > 150 && c.g < 110 && c.b < 110, "near post (red) occludes the far post at the projected centre");
    }
    // From x = +0.1 the far post is visible on its own where the math puts it.
    const Vec3 apart{0.1, 0, 0.8};
    renderer.submit(family(l2, 2, apart, 1));
    sets = renderer.poll(true);
    const PixelPoint farCentre = projectToPixel(makeWindowProjection(a, apart, 0.05), a, {-0.1, 0.2, -1.9});
    const Rgb far = pixel(surfaceOf(sets[0], "A"), int(std::lround(farCentre.x)), int(farCentre.y));
    expect(far.r < 60 && far.g > 120 && far.b > 180, "far post (cyan) drawn at its projected position");
    const PixelPoint nearAgain = projectToPixel(makeWindowProjection(a, apart, 0.05), a, {-0.1, 0, -0.05});
    const Rgb nearPixel = pixel(surfaceOf(sets[0], "A"), int(std::lround(nearAgain.x)), int(nearAgain.y));
    expect(nearPixel.r > 150 && nearPixel.g < 110, "near post drawn at its projected position");
}

void setCodes(RasterSceneRenderer& renderer) {
    const Screens flrf = sample("screens-flrf.json");
    renderer.configure(flrf, 7);
    const std::map<uint64_t, Vec3> eyes{{40961, {0.05, 0.02, 0.9}}, {40962, {-0.1, -0.05, 0.7}}, {40963, {0.15, 0.1, 1.1}}};
    for (const auto& [number, eye] : eyes) {
        renderer.submit(family(flrf, number, eye, 7));
        const auto sets = renderer.poll(true);
        expect(sets.size() == 1 && sets[0].frameSetNumber == number && sets[0].surfaces.size() == 4, "four surfaces per cycle");
        for (const auto& s : sets[0].surfaces)
            expect(setCode(s) == (number & 0xffff), "T07 every surface of set " + std::to_string(number) + " shows its code (" + s.id + ")");
    }
    expect(renderer.counters().inflightCycles == 0, "nothing left in flight");
}

void reconfiguration(RasterSceneRenderer& renderer) {
    const std::map<std::string, size_t> sizes{{"screens-l2.json", 2}, {"screens-flr.json", 3}, {"screens-flrf.json", 4}};
    uint64_t generation = 100;
    for (int round = 0; round < 10; ++round)
        for (const char* name : {"screens-l2.json", "screens-flr.json", "screens-flrf.json", "screens-l2.json"}) {
            const Screens s = sample(name);
            renderer.configure(s, ++generation);
            const RendererCounters c = renderer.counters();
            expect(c.framebuffers == sizes.at(name) && c.pixelBuffers == 3 * sizes.at(name),
                   std::string("T27 resources match the surface count after ") + name);
            renderer.submit(family(s, generation, s.layout.referenceEye, generation));
            if (round % 2 == 0) renderer.poll(true); // odd rounds reconfigure with a cycle in flight
        }
    renderer.poll(true);
    const RendererCounters c = renderer.counters();
    expect(c.framebuffers == 2 && c.pixelBuffers == 6 && c.inflightCycles == 0, "T27 back to two surfaces without leftovers");
    expect(c.discardedCycles >= 15, "T08 cycles in flight at a reconfiguration are discarded, not published");
    // A family of an old generation is refused.
    bool refused = false;
    try {
        renderer.submit(family(sample("screens-l2.json"), 1, {0, 0, 0.8}, 1));
    } catch (const std::exception&) {
        refused = true;
    }
    expect(refused, "T08 a view family of another generation is refused");
}

void gpuBudget() {
    RuntimeConfig small;
    small.maxOwnedGpuBytes = 8ull << 20; // two 960x640 surfaces need about 19 MiB
    RasterSceneRenderer renderer(small);
    const Screens one = sample("screens-one.json");
    bool rejected = false;
    try {
        renderer.configure(sample("screens-l2.json"), 2);
    } catch (const std::exception& e) {
        rejected = std::string(e.what()).find("max_owned_gpu_bytes") != std::string::npos;
    }
    expect(rejected && renderer.counters().framebuffers == 0, "T26 a configuration over the GPU budget is rejected before allocation");
    RuntimeConfig fits;
    RasterSceneRenderer second(fits);
    second.configure(one, 1);
    bool keeps = false;
    try {
        second.configure(sample("screens-flrf.json"), 2);
        keeps = true;
    } catch (const std::exception&) {
    }
    expect(keeps, "four surfaces fit the default 512 MiB budget");
}

} // namespace

int main() {
    try {
        RuntimeConfig runtime;
        RasterSceneRenderer renderer(runtime);
        std::cout << "renderer: " << renderer.glRenderer() << (renderer.softwareRenderer() ? " (software)" : "") << "\n";
        occlusionAndPositions(renderer);
        setCodes(renderer);
        reconfiguration(renderer);
        gpuBudget();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse render: " << checks << " checks passed (depth/position, T07 set codes, T08/T26/T27 renderer)\n";
    return 0;
}
