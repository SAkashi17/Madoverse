// The stereo mode's screens on this Mac's displays (docs/madoverse/stereo-displays.md): a surface's
// "display" in the screens file (read, checked, written), which display shows which surface (shown,
// missing, ambiguous, taken; the pacing display; what changes when a display goes and comes back),
// the display list's JSON, and the display timecode (its code, the panel drawn and read straight and
// through a camera's perspective). No display, window or camera is opened.
#include "madoverse/aruco.hpp"
#include "madoverse/display_map.hpp"
#include "madoverse/timecode.hpp"

#include <opencv2/calib3d.hpp> // getPerspectiveTransform (imgproc in OpenCV 4, geometry in 5)
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template <class F>
void expectThrows(F f, const std::string& fragment, const std::string& message) {
    ++checks;
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(fragment) == std::string::npos)
            throw std::runtime_error(message + ": wrong error: " + e.what());
        return;
    }
    throw std::runtime_error(message + ": no error");
}

std::string readText(const std::string& path) {
    std::ifstream in(path);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

// The stereo sample with a "display" after each surface's "enabled" (empty: none).
std::string withDisplays(const std::vector<std::string>& displays, const std::string& base = "") {
    std::string text = base.empty() ? readText(root + "/config/sample/madoverse/screens-stereo.json") : base;
    size_t at = 0;
    for (const auto& d : displays) {
        at = text.find("\"enabled\": true", at);
        if (at == std::string::npos) throw std::runtime_error("sample has fewer surfaces than displays");
        at += 15;
        if (!d.empty()) text.insert(at, ", \"display\": " + d);
    }
    return text;
}

const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("madoverse-display-test-" + std::to_string(::getpid()));

Screens load(const std::string& text) {
    std::filesystem::create_directories(dir);
    const auto path = dir / "screens.json";
    std::ofstream(path) << text;
    return loadScreens(path.string());
}

DisplayInfo display(uint32_t id, const std::string& name, const std::string& uuid, bool builtin, double hz = 60) {
    DisplayInfo d;
    d.id = id;
    d.name = name;
    d.uuid = uuid;
    d.builtin = builtin;
    d.pointWidth = 1512;
    d.pointHeight = 982;
    d.pixelWidth = 3024;
    d.pixelHeight = 1964;
    d.refreshHz = hz;
    return d;
}

const std::string kUuidMac = "1E6A6C2E-1111-4A4A-8B8B-0123456789AB";
const std::string kUuidAir = "5E0A1C11-AAAA-4B4B-8C8C-0123456789AB";
const std::string kUuidPad = "9F1E2D3C-BBBB-4C4C-9D9D-FEDCBA987654";

void screensFile() {
    // Without displays: the anchor surface on the built-in display, as the window mode always did.
    const Screens plain = load(withDisplays({}));
    expect(plain.displays.empty() && defaultPresentationPlan(plain), "no display: the default plan");
    const auto plan = presentationPlan(plain);
    expect(plan.size() == 1 && plan[0].surfaceId == "A" && plan[0].kind == "builtin", "default: anchor on the built-in display");

    const Screens s = load(withDisplays({"{\"builtin\": true}", "{\"name\": \"MacBook Pro (AirPlay)\"}", "{\"uuid\": \"" + kUuidPad + "\"}"}));
    expect(s.displays.size() == 3 && !defaultPresentationPlan(s), "three displays read");
    expect(s.displays[0].surfaceId == "A" && s.displays[0].kind == "builtin" && s.displays[0].value.empty(), "A: builtin");
    expect(s.displays[1].surfaceId == "B" && s.displays[1].kind == "name" && s.displays[1].value == "MacBook Pro (AirPlay)", "B: name");
    expect(s.displays[2].surfaceId == "C" && s.displays[2].kind == "uuid" && s.displays[2].value == kUuidPad, "C: uuid");
    // Only some surfaces may name a display (the others go to the pages).
    const Screens some = load(withDisplays({"{\"builtin\": true}", "", "{\"name\": \"iPad\"}"}));
    expect(some.displays.size() == 2 && some.displays[1].surfaceId == "C", "a surface without a display");
    // Written and read back the same.
    const auto saved = dir / "saved.json";
    saveScreens(s, saved.string());
    const Screens back = loadScreens(saved.string());
    expect(back.displays.size() == 3, "saved displays");
    for (size_t i = 0; i < 3; ++i)
        expect(back.displays[i].surfaceId == s.displays[i].surfaceId && back.displays[i].kind == s.displays[i].kind && back.displays[i].value == s.displays[i].value,
               "display " + std::to_string(i) + " round trip");

    expectThrows([] { load(withDisplays({"{\"screen\": 1}"})); }, "unknown key", "unknown key");
    expectThrows([] { load(withDisplays({"{\"builtin\": true, \"name\": \"x\"}"})); }, "one of", "two keys");
    expectThrows([] { load(withDisplays({"{}"})); }, "empty", "empty object");
    expectThrows([] { load(withDisplays({"\"builtin\""})); }, "object", "not an object");
    expectThrows([] { load(withDisplays({"{\"builtin\": false}"})); }, "must be true", "builtin false");
    expectThrows([] { load(withDisplays({"{\"name\": \"\"}"})); }, "1..200", "empty name");
    expectThrows([] { load(withDisplays({"{\"uuid\": \"not-a-uuid\"}"})); }, "uuid must look like", "malformed uuid");
    expectThrows([] { load(withDisplays({"{\"name\": \"iPad\"}", "{\"name\": \"iPad\"}"})); }, "share one display", "one name twice");
    std::string lower = kUuidPad;
    for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
    expectThrows([&] { load(withDisplays({"{\"uuid\": \"" + kUuidPad + "\"}", "{\"uuid\": \"" + lower + "\"}"})); }, "share one display",
                 "one uuid twice (case does not matter)");
    expectThrows([] { load(withDisplays({"{\"builtin\": true}", "{\"builtin\": true}"})); }, "share one display", "builtin twice");
    // A disabled surface shows nothing.
    std::string disabled = withDisplays({"", "{\"name\": \"iPad\"}"});
    const size_t b = disabled.find("\"id\": \"B\"");
    const size_t e = disabled.find("\"enabled\": true", b);
    disabled.replace(e, 15, "\"enabled\": false");
    std::string required = disabled;
    const size_t r = required.find("\"B\",");
    required.erase(r, 4);
    expectThrows([&] { load(required); }, "disabled", "a disabled surface with a display");
}

void resolution() {
    const Screens s = load(withDisplays({"{\"builtin\": true}", "{\"name\": \"MacBook Air\"}", "{\"uuid\": \"" + kUuidPad + "\"}"}));
    const auto plan = presentationPlan(s);
    std::vector<DisplayInfo> all{display(1, "Built-in Retina Display", kUuidMac, true, 120), display(7, "MacBook Air", kUuidAir, false),
                                 display(9, "iPad", kUuidPad, false)};
    auto outputs = resolveOutputs(plan, all);
    expect(outputs.size() == 3, "one status per planned surface");
    for (const auto& o : outputs) expect(o.shown(), "all shown: " + o.selector.surfaceId + " " + o.state);
    expect(outputs[0].display->id == 1 && outputs[1].display->id == 7 && outputs[2].display->id == 9, "each on its display");
    expect(outputs[0].primary && !outputs[1].primary && !outputs[2].primary, "the built-in display paces the loop");
    expect(primaryOutput(outputs) == 0 && missingDisplaysReason(outputs).empty(), "primary, nothing missing");
    // The uuid matches whatever its case.
    std::string lower = kUuidPad;
    for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
    expect(displayMatches({"C", "uuid", lower}, all[2]), "uuid case");
    expect(!displayMatches({"C", "name", "ipad"}, all[2]), "names are exact");

    // The iPad goes (Sidecar disconnected): C missing, never moved; A and B go on.
    std::vector<DisplayInfo> noPad{all[0], all[1]};
    const auto without = resolveOutputs(plan, noPad);
    expect(without[0].shown() && without[1].shown() && without[2].state == "missing" && !without[2].display, "C missing");
    expect(missingDisplaysReason(without).find("面C") != std::string::npos, "the reason names the surface");
    auto events = displayEvents(outputs, without);
    expect(events.size() == 1 && events[0].surfaceId == "C" && events[0].from == "shown" && events[0].to == "missing" && events[0].display == "iPad",
           "one event: C's display went");
    expect(events[0].text.find("残りの面で続けます") != std::string::npos, "the event says the others go on");
    // It comes back with a new display number: shown again, on it.
    std::vector<DisplayInfo> back{all[0], all[1], display(12, "iPad", kUuidPad, false)};
    const auto again = resolveOutputs(plan, back);
    expect(again[2].shown() && again[2].display->id == 12, "C shown again on the reconnected display");
    events = displayEvents(without, again);
    expect(events.size() == 1 && events[0].to == "shown", "one event: C back");
    expect(displayEvents(again, again).empty(), "no change, no event");

    // No built-in display in the plan: the first shown paces.
    const Screens ext = load(withDisplays({"{\"name\": \"MacBook Air\"}", "{\"uuid\": \"" + kUuidPad + "\"}"}));
    const auto extOut = resolveOutputs(presentationPlan(ext), all);
    expect(extOut[0].primary && !extOut[1].primary, "first shown paces without the built-in display");
    expect(primaryOutput(resolveOutputs(presentationPlan(ext), {all[0]})) == -1, "nothing shown: no primary");

    // Two displays with one name: ambiguous (name it by its uuid); a display named twice: taken.
    std::vector<DisplayInfo> twins{all[0], display(7, "MacBook Air", kUuidAir, false), display(8, "MacBook Air", "", false), all[2]};
    expect(resolveOutputs(plan, twins)[1].state == "ambiguous", "ambiguous name");
    const auto taken = resolveOutputs({{"A", "builtin", ""}, {"B", "uuid", kUuidMac}}, all);
    expect(taken[0].shown() && taken[1].state == "taken", "the built-in display named again by its uuid");

    // The default plan without a built-in display (a closed MacBook): missing.
    const auto closed = resolveOutputs({{"A", "builtin", ""}}, {all[1]});
    expect(closed[0].state == "missing" && primaryOutput(closed) == -1, "default plan, no built-in display");
}

void displayList() {
    std::vector<DisplayInfo> all{display(1, "Built-in Retina Display", kUuidMac, true, 120), display(9, "iPad \"Pro\"", kUuidPad, false)};
    all[0].safeAreaTopPt = 32;
    all[0].physicalWidthMm = 301.2;
    const auto parsed = parseDisplayList(Json::parse(displayListJson(all)));
    expect(parsed.size() == 2, "list round trip");
    expect(parsed[0].id == 1 && parsed[0].builtin && parsed[0].refreshHz == 120 && parsed[0].safeAreaTopPt == 32 && parsed[0].pixelWidth == 3024,
           "built-in display round trip");
    expect(parsed[1].name == "iPad \"Pro\"" && parsed[1].uuid == kUuidPad && !parsed[1].builtin, "names with quotes");
    const auto minimal = parseDisplayList(Json::parse("{\"displays\":[{\"id\":3,\"name\":\"X\",\"size_pt\":[800,600]}]}"));
    expect(minimal[0].pixelWidth == 800 && minimal[0].refreshHz == 60, "defaults: pixels as points, 60 Hz");
    expectThrows([] { parseDisplayList(Json::parse("[]")); }, "displays", "not an object");
    expectThrows([] { parseDisplayList(Json::parse("{\"displays\":[{\"id\":3}]}")); }, "size_pt", "no size");
    expectThrows([] { parseDisplayList(Json::parse("{\"displays\":[{\"id\":3,\"size_pt\":[1,1]},{\"id\":3,\"size_pt\":[1,1]}]}")); }, "two displays",
                 "one id twice");
    expectThrows([] { parseDisplayList(Json::parse("{\"displays\":[{\"id\":-1,\"size_pt\":[1,1]}]}")); }, "id", "negative id");
    const std::string status = outputStatusJson(resolveOutputs({{"A", "builtin", ""}}, all)[0]);
    const Json j = Json::parse(status);
    expect(j.find("state")->string() == "shown" && j.find("primary")->boolean() && j.find("display")->find("builtin")->boolean(), "status JSON");
}

void timecodeCodes() {
    for (uint32_t code = 0; code < 65536; ++code) {
        const uint32_t bits = timecodeBits(code);
        const auto back = timecodeFromBits(bits);
        if (!back || *back != code) expect(false, "code round trip " + std::to_string(code));
        // Neighbouring codes differ in one Gray bit (a picture between two shows one or the other).
        const uint32_t next = timecodeBits((code + 1) & 0xffffu);
        if (__builtin_popcount((bits ^ next) & 0xffffu) != 1) expect(false, "Gray code step at " + std::to_string(code));
    }
    ++checks;
    for (uint32_t code : {0u, 1u, 1234u, 65535u})
        for (int bit = 0; bit < kTimecodeBits; ++bit) expect(!timecodeFromBits(timecodeBits(code) ^ (1u << bit)), "a flipped bit is caught");
    expect(!timecodeFromBits(0) && !timecodeFromBits((1u << kTimecodeBits) - 1), "a blank or covered panel is no code");
    expect(timecodeBits(70000) == timecodeBits(70000 - 65536), "codes are the low 16 bits");
    expect(timecodeDifference(5, 3) == 2 && timecodeDifference(3, 5) == -2 && timecodeDifference(1, 65535) == 2 && timecodeDifference(65535, 1) == -2,
           "differences wrap");
    expectThrows([] { timecodeRects(4, 0); }, "0..3", "four surfaces at most");
}

void timecodePanels() {
    // The built-in marker patterns are OpenCV's.
    if (arucoAvailable()) {
        for (int id = 0; id < 2 * kTimecodeMaxSurfaces; ++id) {
            const cv::Mat cells = arucoCells(kTimecodeDictionary, id);
            // Draw the panel at 10 px per cell and compare the marker's cells.
            cv::Mat panel(15 * 10, 32 * 10, CV_8UC1, cv::Scalar(128));
            const auto rects = timecodeRects(id / 2, 0);
            for (const auto& r : rects)
                panel(cv::Rect(int(r.x0 * 10), int(r.y0 * 10), int((r.x1 - r.x0) * 10), int((r.y1 - r.y0) * 10))).setTo(r.dark ? 0 : 255);
            const auto corner = timecodeMarkerCorners(id % 2)[0];
            bool same = true;
            for (int y = 0; y < 7; ++y)
                for (int x = 0; x < 7; ++x) same = same && panel.at<uint8_t>(int(corner.y * 10) + y * 10 + 5, int(corner.x * 10) + x * 10 + 5) == cells.at<uint8_t>(y, x);
            expect(same, "marker " + std::to_string(id) + " drawn as OpenCV's");
        }
    } else
        std::cout << "  (no ArUco in this OpenCV: the marker patterns and the camera reading are not checked)\n";
    // Drawn and read straight at the surfaces' sizes.
    for (const auto& size : {cv::Size(960, 960), cv::Size(480, 480), cv::Size(1512, 982), cv::Size(3024, 1964), cv::Size(320, 200)})
        for (int surface = 0; surface < kTimecodeMaxSurfaces; ++surface)
            for (uint32_t code : {0u, 7u, 40000u, 65535u}) {
                cv::Mat image(size, CV_8UC1, cv::Scalar(90));
                drawTimecode(image, surface, code);
                const auto read = readTimecodeStraight(image);
                expect(read && *read == code, "straight read " + std::to_string(size.width) + "x" + std::to_string(size.height) + " code " + std::to_string(code));
            }
    cv::Mat blank(480, 480, CV_8UC1, cv::Scalar(90));
    expect(!readTimecodeStraight(blank), "no panel, no code");
    // Half of one picture and half of the next (the camera between two pictures): never a wrong code.
    cv::Mat a(480, 480, CV_8UC1, cv::Scalar(90)), b = a.clone(), mixed;
    drawTimecode(a, 0, 1000);
    drawTimecode(b, 0, 1001);
    cv::addWeighted(a, 0.5, b, 0.5, 0, mixed);
    const auto m = readTimecodeStraight(mixed);
    expect(!m || *m == 1000 || *m == 1001, "a blended picture reads as one of the two or nothing");
}

void timecodeCamera() {
    if (!arucoAvailable()) return;
    // Three surfaces' panels seen at angles, as a camera at the box's corner sees the front, the side and the top.
    std::mt19937 random(7);
    for (int trial = 0; trial < 6; ++trial) {
        cv::Mat picture(1080, 1920, CV_8UC1, cv::Scalar(30));
        const uint32_t base = 30000 + uint32_t(trial) * 977;
        const std::vector<uint32_t> codes{base, (base - 1) & 0xffffu, (base - 3 - uint32_t(trial % 2)) & 0xffffu};
        const std::vector<std::vector<cv::Point2f>> quads{
            {{120, 300}, {640, 340}, {620, 820}, {140, 860}},      // front: slightly turned
            {{760, 320}, {1150, 250}, {1170, 900}, {780, 800}},    // side: strongly turned
            {{1260, 380}, {1800, 420}, {1700, 700}, {1340, 690}},  // top: seen from above at a slant
        };
        for (int s = 0; s < 3; ++s) {
            cv::Mat surface(900, 900, CV_8UC1, cv::Scalar(70));
            drawTimecode(surface, s, codes[size_t(s)]);
            const std::vector<cv::Point2f> from{{0, 0}, {900, 0}, {900, 900}, {0, 900}};
            const cv::Mat h = cv::getPerspectiveTransform(from, quads[size_t(s)]);
            cv::Mat warped, mask;
            cv::warpPerspective(surface, warped, h, picture.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(0));
            cv::warpPerspective(cv::Mat(surface.size(), CV_8UC1, cv::Scalar(255)), mask, h, picture.size(), cv::INTER_NEAREST);
            warped.copyTo(picture, mask);
        }
        // A screen's softness and the camera's noise.
        cv::GaussianBlur(picture, picture, cv::Size(3, 3), 0.8);
        cv::Mat noise(picture.size(), CV_8SC1);
        cv::randn(noise, 0, 4);
        cv::add(picture, noise, picture, cv::noArray(), CV_8U);
        const auto readings = readTimecodes(picture);
        expect(readings.size() == 3, "three panels found (trial " + std::to_string(trial) + ")");
        for (const auto& r : readings) {
            expect(r.surface >= 0 && r.surface < 3 && r.markers == 2, "surface and both markers");
            expect(r.code && *r.code == codes[size_t(r.surface)], "camera read of surface " + std::to_string(r.surface) + " (trial " + std::to_string(trial) + ")");
        }
    }
    // One marker covered: the other still places the panel.
    cv::Mat picture(720, 960, CV_8UC1, cv::Scalar(30));
    cv::Mat surface(600, 900, CV_8UC1, cv::Scalar(70));
    drawTimecode(surface, 1, 4242);
    surface.copyTo(picture(cv::Rect(30, 60, 900, 600)));
    const TimecodePlacement p = timecodePlacement(900, 600);
    const auto right = timecodeMarkerCorners(1);
    picture(cv::Rect(30 + int(p.left + right[0].x * p.cell) - 4, 60 + int(p.top + right[0].y * p.cell) - 4, int(7 * p.cell) + 8, int(7 * p.cell) + 8)).setTo(200);
    const auto one = readTimecodes(picture);
    expect(one.size() == 1 && one[0].surface == 1 && one[0].markers == 1, "one marker found");
    expect(!one[0].code || *one[0].code == 4242, "with one marker: the code or nothing");
}

// madoverse-display-timing on pictures with known lags: B shows the picture 2 cycles before A's, C 5.
void timingTool() {
    const std::filesystem::path tool = std::filesystem::path(root) / "build" / "madoverse-display-timing";
    if (!arucoAvailable() || !std::filesystem::exists(tool)) {
        std::cout << "  (madoverse-display-timing not built or no ArUco: its analysis is not checked)\n";
        return;
    }
    const auto frames = dir / "frames", out = dir / "timing";
    std::filesystem::create_directories(frames);
    const double periodNs = 1e9 / 120;
    {
        std::ofstream log(dir / "timecode.csv");
        log << "# surfaces A,B,C\n# primary A\ncode,cycle,render_ns,others_done_ns,primary_done_ns\n";
        for (int64_t cycle = 65500; cycle < 65800; ++cycle) { // across the codes' wrap
            const int64_t t = int64_t(double(cycle) * periodNs);
            log << (cycle & 0xffff) << ',' << cycle << ',' << t << ',' << t + 2'000'000 << ',' << t + 4'000'000 << '\n';
        }
    }
    // A 240 fps camera: each 120 Hz picture in two frames.
    for (int f = 0; f < 60; ++f) {
        cv::Mat picture(480, 1300, CV_8UC1, cv::Scalar(25));
        const uint32_t a = uint32_t(65520 + f / 2);
        const uint32_t codes[3] = {a & 0xffffu, (a - 2) & 0xffffu, (a - 5) & 0xffffu};
        for (int s = 0; s < 3; ++s) {
            cv::Mat surface(400, 400, CV_8UC1, cv::Scalar(70));
            drawTimecode(surface, s, codes[s]);
            surface.copyTo(picture(cv::Rect(20 + 430 * s, 40, 400, 400)));
        }
        char name[32];
        std::snprintf(name, sizeof name, "f%03d.png", f);
        cv::imwrite((frames / name).string(), picture);
    }
    const std::string command = "'" + tool.string() + "' --images '" + frames.string() + "' --fps 240 --timecode-log '" + (dir / "timecode.csv").string() +
                                "' --output '" + out.string() + "' > /dev/null";
    expect(std::system(command.c_str()) == 0, "madoverse-display-timing runs");
    const Json summary = Json::parse(readText((out / "summary.json").string()));
    const Json& surfaces = *summary.find("surfaces");
    expect(summary.find("reference")->string() == "A" && summary.find("timing_source")->string() == "timecode_log", "reference and timing from the log");
    auto stat = [&](const char* surface, const char* key, const char* field) { return surfaces.find(surface)->find(key)->find(field)->number(); };
    expect(stat("B", "lag_cycles", "p50") == 2 && stat("B", "lag_cycles", "max") == 2, "B: 2 cycles behind");
    expect(stat("C", "lag_cycles", "p50") == 5 && stat("C", "lag_cycles", "p95") == 5, "C: 5 cycles behind");
    expect(std::abs(stat("B", "lag_ms", "p50") - 2 * periodNs * 1e-6) < 0.01 && std::abs(stat("C", "lag_ms", "p95") - 5 * periodNs * 1e-6) < 0.01,
           "lags in milliseconds from the log's render times, across the wrap");
    const Json& skew = *summary.find("skew_ms");
    expect(std::abs(skew.find("p95")->number() - 5 * periodNs * 1e-6) < 0.01 && summary.find("skew_cycles")->find("max")->number() == 5,
           "skew: the latest screen 5 cycles behind the earliest");
    expect(surfaces.find("A")->find("decoded")->number() == 60, "every frame read");
    expect(std::abs(surfaces.find("A")->find("new_pictures_per_s")->number() - 120) < 6, "120 new pictures a second");
    const std::string csv = readText((out / "frames.csv").string());
    expect(csv.rfind("frame,time_ms,A,B,C\n", 0) == 0, "frames.csv header");
}

} // namespace

int main() {
    try {
        std::cout << "madoverse displays and timecode (no display, window or camera opened)\n";
        screensFile();
        resolution();
        displayList();
        timecodeCodes();
        timecodePanels();
        timecodeCamera();
        timingTool();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        std::filesystem::remove_all(dir);
        return 1;
    }
    std::filesystem::remove_all(dir);
    std::cout << "madoverse displays and timecode: " << checks << " checks passed\n";
    return 0;
}
