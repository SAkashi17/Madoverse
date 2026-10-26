// Scene pack checks without a GPU (SPEC chapter 6, 7.2, 12.3; T19 data part, T30 format part):
// strict JSON, manifest v2 rules, meshes and GLB, image linearisation and alpha, content checks
// (files, hashes, timing, RGB/matte alignment, geometry in front of a screen, quality numbers,
// provenance), the read-only library, eye point sets P7/P15, the planar video pack, half floats.
#include "madoverse/json.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"
#include "media_fixture.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <algorithm>
#include <stdexcept>
#include <string>

#include <unistd.h>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
fs::path work;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template <class F>
std::string failure(F f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

void expectFailure(const std::function<void()>& f, const std::string& fragment, const std::string& what) {
    const std::string message = failure(f);
    expect(!message.empty() && message.find(fragment) != std::string::npos, what + " (got: " + (message.empty() ? "no error" : message) + ")");
}

void json() {
    const Json j = Json::parse(R"({"a":[1,2.5e3,-0,true,false,null],"s":"\u00e9\ud83d\ude00\n","big":12345678901234567890,"o":{}})");
    expect(j.find("a")->items().size() == 6 && j.find("a")->items()[1].number() == 2500, "arrays and numbers");
    expect(j.find("a")->items()[5].isNull() && j.find("a")->items()[3].boolean(), "null and booleans are their own types");
    expect(j.find("s")->string() == "\xc3\xa9\xf0\x9f\x98\x80\n", "escapes and surrogate pairs decode to UTF-8");
    expect(j.find("big")->numberText() == "12345678901234567890", "a 64-bit integer keeps its exact text");
    for (const char* bad : {R"({"a":1,"a":2})", "[1,]", "{'a':1}", "[NaN]", "[01]", "\"abc", "\"a\x01\"", "[1] x", "[\"\\ud800\"]", "{\"a\" 1}", ""})
        expect(!failure([&] { Json::parse(bad); }).empty(), std::string("rejected: ") + bad);
    std::string deep(70, '[');
    deep += std::string(70, ']');
    expect(failure([&] { Json::parse(deep); }).find("nesting") != std::string::npos, "nesting depth is bounded");
    expect(failure([&] { Json::parse("[1,\n 2,\n x]"); }).find("line 3") != std::string::npos, "errors name the line");
}

// A small valid D2 manifest; the edits break one rule each.
std::string manifest(const std::map<std::string, std::string>& edits = {}) {
    std::map<std::string, std::string> f{
        {"schema", "2"},
        {"repr", "\"layered_scene_video\""},
        {"depth", "\"D2\""},
        {"origin", "\"authored\""},
        {"tws", "[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]"},
        {"volume", R"({"min_m":[-0.2,-0.15,0.6],"max_m":[0.2,0.15,1.2]})"},
        {"timeline", R"("timeline":{"duration_ns":"1000000000","loop":true},)"},
        {"assets",
         R"([{"id":"v","kind":"video","path":"media/v.mkv"},{"id":"far_img","kind":"image","path":"far.png"},)"
         R"({"id":"sky","kind":"image","path":"sky.png","projection":"equirectangular_360x180"}])"},
        {"nodes",
         R"([{"id":"sky","geometry":"infinite_direction_background","asset_id":"sky"},)"
         R"({"id":"far","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[-2,-1,-3],"bottom_right":[2,-1,-3],"top_left":[-2,1,-3]}},)"
         R"({"id":"mid","geometry":"plane","asset_id":"v","corners_m":{"bottom_left":[-1,-0.5,-1],"bottom_right":[1,-0.5,-1],"top_left":[-1,0.5,-1]}}])"},
        {"extra", ""}};
    for (const auto& [k, v] : edits) f[k] = v;
    return "{\"schema_version\":" + f["schema"] + ",\"id\":\"lab\",\"version\":1,\"representation\":" + f["repr"] + ",\"depth_level\":" + f["depth"] +
           ",\"origin\":" + f["origin"] + ",\"world_units\":\"meters\",\"T_W_S\":" + f["tws"] + ",\"supported_eye_volume\":" + f["volume"] + "," +
           f["timeline"] + "\"assets\":" + f["assets"] + ",\"nodes\":" + f["nodes"] + f["extra"] + "}";
}

void manifests() {
    const PackManifest ok = parsePackManifest(manifest(), "/tmp/x");
    expect(ok.id == "lab" && ok.nodes.size() == 3 && ok.durationNs == 1'000'000'000 && ok.depthWindow(), "a valid D2 manifest parses");
    const PackManifest big = parsePackManifest(manifest({{"timeline", R"("timeline":{"duration_ns":"9007199254740993","loop":false},)"}}), "");
    expect(big.durationNs == 9007199254740993LL && !big.loop, "ns strings beyond 2^53 stay exact");
    auto bad = [](const std::map<std::string, std::string>& edits, const std::string& fragment, const std::string& what) {
        expectFailure([&] { parsePackManifest(manifest(edits), ""); }, fragment, "T30 " + what);
    };
    bad({{"schema", "1"}}, "must be 2", "schema version");
    bad({{"depth", "\"D0\""}}, "does not match representation", "depth level and representation agree");
    bad({{"extra", ",\"colour\":1"}}, "unknown key", "unknown keys are rejected");
    bad({{"tws", "[[2,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]"}}, "uniform", "non-uniform scale");
    bad({{"tws", "[[-1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]"}}, "reflection", "reflection");
    bad({{"tws", "[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,1,1]]"}}, "last row", "projective last row");
    bad({{"volume", R"({"min_m":[0.3,0,1],"max_m":[0.2,0.15,1.2]})"}}, "below max", "empty eye volume");
    bad({{"timeline", ""}}, "timeline", "video needs a timeline");
    bad({{"timeline", R"("timeline":{"duration_ns":"100","loop":true,"loop_crossfade_ns":"5"},)"}}, "loop_crossfade_ns", "loop crossfade is baked in");
    bad({{"assets", R"([{"id":"v","kind":"video","path":"/etc/v.mkv"}])"}}, "relative", "absolute asset paths");
    bad({{"assets", R"([{"id":"v","kind":"video","path":"../v.mkv"}])"}}, "inside the pack", "paths leaving the pack");
    bad({{"assets", R"([{"id":"v","kind":"video","path":"v.mkv","timeline_offset_ns":"5"}])"}}, "must be", "non-zero offsets");
    bad({{"assets", R"([{"id":"a","kind":"audio","path":"a.wav"},{"id":"b","kind":"audio","path":"b.wav"}])"}}, "at most one audio",
        "one ambient sound");
    bad({{"assets", R"([{"id":"v","kind":"video","path":"v.mkv"},{"id":"v","kind":"image","path":"x.png"}])"}}, "duplicate asset", "duplicate asset id");
    bad({{"assets", R"([{"id":"v","kind":"video","path":"v.mkv","alpha":"straight"}])"}}, "matte", "video alpha is not assumed");
    bad({{"nodes", R"([{"id":"sky","geometry":"infinite_direction_background","asset_id":"far_img"}])"}}, "equirectangular",
        "a 2:1 image is not taken as 360 degrees unless declared");
    bad({{"nodes", R"([{"id":"a","geometry":"plane","asset_id":"nope","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}}])"}},
        "unknown asset", "unknown asset reference");
    bad({{"nodes", R"([{"id":"far","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0.5,1,-1]}},)"
                   R"({"id":"far","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}}])"}},
        "rectangle", "a plane must be a rectangle");
    bad({{"nodes", R"([{"id":"far","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}}])"}},
        "at least two finite layers", "D2 needs depth layers");
    bad({{"repr", "\"world_scene\""}, {"depth", "\"D3\""}}, "GLB", "D3 needs a world mesh");
    bad({{"nodes", R"([{"id":"a","geometry":"plane","asset_id":"far_img","dynamic_mask":"m.png","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}},)"
                   R"({"id":"b","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[0,0,-2],"bottom_right":[1,0,-2],"top_left":[0,1,-2]}}])"}},
        "go together", "dynamic mask without its video");
    bad({{"nodes", R"([{"id":"a","geometry":"plane","asset_id":"far_img","matte_asset_id":"v","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}},)"
                   R"({"id":"b","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[0,0,-2],"bottom_right":[1,0,-2],"top_left":[0,1,-2]}}])"}},
        "matte belongs to a video", "T19 a matte on an image is refused");
    // T_W_S is applied once: rotation about Y by 90 degrees and a translation.
    const PackManifest turned = parsePackManifest(manifest({{"tws", "[[0,0,1,0.5],[0,1,0,0],[-1,0,0,0],[0,0,0,1]]"}}), "");
    const Vec3 w = turned.toWorld({1, 2, 3});
    expect(std::abs(w.x - 3.5) < 1e-12 && std::abs(w.y - 2) < 1e-12 && std::abs(w.z + 1) < 1e-12, "T_W_S maps S points to W");
    const Vec3 back = turned.directionToSource(turned.directionToWorld(portal::normalized({1, 2, 3})));
    expect(portal::length(back - portal::normalized({1, 2, 3})) < 1e-12, "directions round-trip through the rotation");
}

void meshesAndImages() {
    MeshData m;
    m.positions = {0, 0, -1, 1, 0, -1, 0, 1, -1};
    m.uvs = {0, 1, 1, 1, 0, 0};
    m.indices = {0, 1, 2};
    writeMeshFile((work / "tri.mesh").string(), m);
    const MeshData r = loadMeshFile((work / "tri.mesh").string());
    expect(r.positions == m.positions && r.uvs == m.uvs && r.indices == m.indices, "mesh file round trip");
    m.indices = {0, 1, 5};
    writeMeshFile((work / "badindex.mesh").string(), m);
    expectFailure([&] { loadMeshFile((work / "badindex.mesh").string()); }, "out of range", "mesh indices are checked");
    m.indices = {0, 1, 2};
    m.positions[4] = std::nanf("");
    writeMeshFile((work / "nan.mesh").string(), m);
    expectFailure([&] { loadMeshFile((work / "nan.mesh").string()); }, "non-finite", "non-finite vertices are refused");
    std::ofstream((work / "short.mesh").string(), std::ios::binary) << "MDVMESH1";
    expectFailure([&] { loadMeshFile((work / "short.mesh").string()); }, "MDVMESH1", "a truncated mesh is refused");

    MeshData g;
    g.positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    g.colours = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0.5f};
    g.indices = {0, 1, 2};
    writeGlb((work / "tri.glb").string(), g, {0.5, 0, -2});
    const MeshData gl = loadGlb((work / "tri.glb").string());
    expect(gl.positions.size() == 9 && std::abs(gl.positions[3] - 1.5f) < 1e-6 && std::abs(gl.positions[2] + 2) < 1e-6,
           "GLB node translation applied to the vertices");
    expect(gl.colours.size() == 12 && gl.colours[11] == 0.5f && gl.indices == g.indices, "GLB vertex colours and indices");

    // Straight and premultiplied alpha become linear premultiplied light (SPEC 12.3).
    cv::Mat px(1, 3, CV_8UC4);
    px.at<cv::Vec4b>(0, 0) = {0, 0, 255, 128};   // BGRA: red, alpha 0.5 (straight)
    px.at<cv::Vec4b>(0, 1) = {128, 128, 128, 255}; // grey 50 % coded
    px.at<cv::Vec4b>(0, 2) = {0, 0, 128, 128};   // premultiplied red at alpha 0.5
    cv::imwrite((work / "alpha.png").string(), px);
    const LinearImage straight = loadColourImage((work / "alpha.png").string(), "srgb", "straight");
    expect(std::abs(straight.pixels[0] - 128.0 / 255) < 1e-6 && std::abs(straight.pixels[3] - 128.0 / 255) < 1e-6,
           "T19 straight alpha: colour premultiplied in linear light");
    expect(std::abs(straight.pixels[4] - 0.21586) < 1e-4, "sRGB 128 is 0.2159 linear");
    const LinearImage linear = loadColourImage((work / "alpha.png").string(), "linear", "none");
    expect(std::abs(linear.pixels[4] - 128.0 / 255) < 1e-6 && linear.pixels[3] == 1, "linear transfer and no alpha");
    const LinearImage pre = loadColourImage((work / "alpha.png").string(), "srgb", "premultiplied");
    expect(std::abs(pre.pixels[8] - (128.0 / 255) * 1.0) < 1e-3, "T19 premultiplied: unpremultiply, linearise, premultiply");
    cv::Mat mask(1, 1, CV_8U, cv::Scalar(128));
    cv::imwrite((work / "mask.png").string(), mask);
    expect(std::abs(loadMaskImage((work / "mask.png").string()).pixels[0] - 128.0 / 255) < 1e-6, "T19 a mask is coverage, no transfer");
    expectFailure([&] { loadMaskImage((work / "alpha.png").string()); }, "one channel", "colour images are not masks");

    expect(toHalf(0) == 0 && toHalf(1) == 0x3C00 && toHalf(0.5f) == 0x3800 && toHalf(-2) == 0xC000 && toHalf(65504) == 0x7BFF, "half floats");
    expect(toHalf(1e6f) == 0x7C00 && toHalf(5.96e-8f) == 0x0001 && toHalf(1e-9f) == 0, "half overflow and subnormals");
}

// A content-checkable pack on disk: sky, two image planes, a video and its matte.
fs::path writePack(const std::string& name, const std::string& manifestText, bool matteAligned = true) {
    const fs::path dir = work / name;
    fs::create_directories(dir / "media");
    cv::Mat sky(64, 128, CV_8UC3, cv::Scalar(200, 150, 100));
    cv::imwrite((dir / "sky.png").string(), sky);
    cv::Mat far(32, 64, CV_8UC3, cv::Scalar(40, 80, 120));
    cv::imwrite((dir / "far.png").string(), far);
    fixture::VideoSpec v;
    v.path = (dir / "media/v.mkv").string();
    v.frames = 24;
    v.maxBFrames = 0;
    fixture::writeVideo(v);
    fixture::VideoSpec m = v;
    m.path = (dir / "media/m.mkv").string();
    if (!matteAligned) m.fpsNum = 25;
    m.frames = matteAligned ? 24 : 25;
    fixture::writeVideo(m);
    std::ofstream(dir / "manifest.json") << manifestText;
    return dir;
}

bool hasIssue(const PackCheck& c, const std::string& fragment) {
    for (const auto& i : c.issues)
        if (i.message.find(fragment) != std::string::npos) return true;
    return false;
}

void contentChecks() {
    const Screens l2 = loadScreens(root + "/config/sample/madoverse/screens-l2.json");
    const std::string timeline = R"("timeline":{"duration_ns":"1000000000","loop":true},)"; // 24 frames at 24 fps
    const std::string assets = R"([{"id":"v","kind":"video","path":"media/v.mkv"},{"id":"m","kind":"video","path":"media/m.mkv"},)"
                               R"({"id":"far_img","kind":"image","path":"far.png"},)"
                               R"({"id":"sky","kind":"image","path":"sky.png","projection":"equirectangular_360x180"}])";
    const std::string nodes =
        R"([{"id":"sky","geometry":"infinite_direction_background","asset_id":"sky"},)"
        R"({"id":"far","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[-2,-1,-3],"bottom_right":[2,-1,-3],"top_left":[-2,1,-3]}},)"
        R"({"id":"mid","geometry":"plane","asset_id":"v","matte_asset_id":"m","opaque":false,"corners_m":{"bottom_left":[-1,-0.5,-1],"bottom_right":[1,-0.5,-1],"top_left":[-1,0.5,-1]}}])";
    const std::string good = manifest({{"timeline", timeline}, {"assets", assets}, {"nodes", nodes}});
    {
        const PackCheck c = checkPackContent(loadPackManifest(writePack("good", good).string()), &l2);
        std::string issues;
        for (const auto& i : c.issues) issues += i.severity + " " + i.where + ": " + i.message + "; ";
        expect(c.ok(), "T30 a consistent pack passes the content checks: " + issues);
    }
    {
        const PackCheck c = checkPackContent(loadPackManifest(writePack("misaligned", good, false).string()), &l2);
        expect(!c.ok() && hasIssue(c, "not frame-aligned"), "T19 a matte with other frame times is refused");
    }
    {
        const fs::path dir = writePack("missing", good);
        fs::remove(dir / "far.png");
        expect(hasIssue(checkPackContent(loadPackManifest(dir.string()), &l2), "missing file far.png"), "missing files are reported");
    }
    {
        const std::string hashed = manifest({{"timeline", timeline},
                                             {"assets", R"([{"id":"v","kind":"video","path":"media/v.mkv","sha256":")" + std::string(64, '0') +
                                                            R"("},{"id":"m","kind":"video","path":"media/m.mkv"},{"id":"far_img","kind":"image","path":"far.png"},)"
                                                            R"({"id":"sky","kind":"image","path":"sky.png","projection":"equirectangular_360x180"}])"},
                                             {"nodes", nodes}});
        expect(hasIssue(checkPackContent(loadPackManifest(writePack("hash", hashed).string()), &l2), "sha256"), "a wrong hash is reported");
        const fs::path dir = work / "hash";
        expect(sha256File((dir / "far.png").string()).size() == 64, "sha256 of a file");
    }
    {
        const std::string longer = manifest({{"timeline", R"("timeline":{"duration_ns":"2000000000","loop":true},)"}, {"assets", assets}, {"nodes", nodes}});
        expect(hasIssue(checkPackContent(loadPackManifest(writePack("length", longer).string()), &l2), "does not match timeline.duration_ns"),
               "T17 the loop length must match duration_ns");
    }
    {
        // A plane in front of surface A (z = +0.1) would be cut by the screen plane.
        const std::string inFront =
            manifest({{"timeline", timeline},
                      {"assets", assets},
                      {"nodes", R"([{"id":"sky","geometry":"infinite_direction_background","asset_id":"sky"},)"
                                R"({"id":"far","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[-2,-1,-3],"bottom_right":[2,-1,-3],"top_left":[-2,1,-3]}},)"
                                R"({"id":"pop","geometry":"plane","asset_id":"far_img","corners_m":{"bottom_left":[-0.1,-0.1,0.1],"bottom_right":[0.1,-0.1,0.1],"top_left":[-0.1,0.1,0.1]}}])"}});
        expect(hasIssue(checkPackContent(loadPackManifest(writePack("front", inFront).string()), &l2), "in front of surface A"),
               "T05b geometry in front of a screen is reported");
    }
    {
        // Premultiplied data with colour above alpha would show fringes.
        const fs::path dir = writePack("premul", manifest({{"timeline", timeline},
                                                           {"assets", R"([{"id":"v","kind":"video","path":"media/v.mkv"},{"id":"far_img","kind":"image","path":"far.png","alpha":"premultiplied"},)"
                                                                      R"({"id":"sky","kind":"image","path":"sky.png","projection":"equirectangular_360x180"}])"},
                                                           {"nodes", R"([{"id":"sky","geometry":"infinite_direction_background","asset_id":"sky"},)"
                                                                     R"({"id":"far","geometry":"plane","asset_id":"far_img","opaque":false,"corners_m":{"bottom_left":[-2,-1,-3],"bottom_right":[2,-1,-3],"top_left":[-2,1,-3]}},)"
                                                                     R"({"id":"mid","geometry":"plane","asset_id":"v","corners_m":{"bottom_left":[-1,-0.5,-1],"bottom_right":[1,-0.5,-1],"top_left":[-1,0.5,-1]}}])"}}));
        cv::Mat bad(8, 8, CV_8UC4, cv::Scalar(200, 200, 200, 100));
        cv::imwrite((dir / "far.png").string(), bad);
        expect(hasIssue(checkPackContent(loadPackManifest(dir.string()), &l2), "not premultiplied"), "T19 bad premultiplied data is detected");
    }
    {
        // Quality numbers must match the masks; imported packs need provenance.
        const fs::path dir = writePack("quality", manifest({{"timeline", timeline},
                                                            {"origin", "\"imported\""},
                                                            {"assets", assets},
                                                            {"nodes", R"([{"id":"sky","geometry":"infinite_direction_background","asset_id":"sky"},)"
                                                                      R"({"id":"far","geometry":"plane","asset_id":"far_img","inpaint_mask":"inpaint.png","corners_m":{"bottom_left":[-2,-1,-3],"bottom_right":[2,-1,-3],"top_left":[-2,1,-3]}},)"
                                                                      R"({"id":"mid","geometry":"plane","asset_id":"v","matte_asset_id":"m","opaque":false,"corners_m":{"bottom_left":[-1,-0.5,-1],"bottom_right":[1,-0.5,-1],"top_left":[-1,0.5,-1]}}])"},
                                                            {"extra", R"(,"quality":{"inpainted_ratio":0.5},"provenance_file":"provenance.json")"}}));
        cv::Mat inpaint(32, 64, CV_8U, cv::Scalar(0));
        cv::rectangle(inpaint, {0, 0}, {15, 31}, cv::Scalar(255), cv::FILLED); // a quarter
        cv::imwrite((dir / "inpaint.png").string(), inpaint);
        PackCheck c = checkPackContent(loadPackManifest(dir.string()), &l2);
        expect(hasIssue(c, "the masks give") && std::abs(c.measured["inpainted_ratio"] - 0.25) < 1e-9, "quality numbers are compared with the masks");
        expect(hasIssue(c, "missing file provenance.json"), "F47 imported packs need their provenance");
        std::ofstream(dir / "provenance.json") << R"({"sources":[{"origin":"imported","author":"me","rights_confirmed":true,"rights_confirmed_on":"2026-10-20","license":"own","sha256":"x"}]})";
        c = checkPackContent(loadPackManifest(dir.string()), &l2);
        expect(!hasIssue(c, "provenance"), "F47 a complete imported provenance passes");
        std::ofstream(dir / "provenance.json") << R"({"sources":[{"origin":"imported","rights_confirmed":false}]})";
        c = checkPackContent(loadPackManifest(dir.string()), &l2);
        expect(hasIssue(c, "rights_confirmed must be true") && hasIssue(c, "missing \"license\""), "F47 incomplete provenance is reported");
    }
}

void library() {
    const fs::path lib = work / "library";
    auto put = [&](const std::string& id, int version, const std::string& title, const std::string& order = "", const std::string& provenance = "") {
        const fs::path dir = lib / id / std::to_string(version);
        fs::create_directories(dir);
        std::string text = manifest({{"timeline", ""}, {"assets", R"([{"id":"img","kind":"image","path":"a.png"}])"},
                                     {"nodes", R"([{"id":"a","geometry":"plane","asset_id":"img","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}},)"
                                               R"({"id":"b","geometry":"plane","asset_id":"img","corners_m":{"bottom_left":[0,0,-2],"bottom_right":[1,0,-2],"top_left":[0,1,-2]}}])"}});
        text.replace(text.find("\"id\":\"lab\""), 10, "\"id\":\"" + id + "\"");
        text.replace(text.find("\"version\":1"), 11,
                     "\"version\":" + std::to_string(version) + ",\"title\":\"" + title + "\"" + (provenance.empty() ? "" : ",\"provenance_file\":\"provenance.json\""));
        std::ofstream(dir / "manifest.json") << text;
        if (!provenance.empty()) std::ofstream(dir / "provenance.json") << provenance;
        if (!order.empty()) std::ofstream(lib / id / "library.json") << order;
    };
    const std::string fujiProvenance = R"({"schema_version":1,"origin":"authored","sources":[],"place":{"lat":35.51,"lon":138.76,"source":"authored"}})";
    put("sea", 1, "Sea");
    put("sea", 2, "Sea v2", R"({"favorite":true,"tags":["water"],"order":2,"place":{"lat":36.39,"lon":25.46,"source":"manual"}})");
    put("snow", 1, "Snow", R"({"trashed_at":"2026-10-01T00:00:00Z"})");
    put("dawn", 1, "Dawn", R"({"order":1,"place":null})", fujiProvenance);
    put("fuji", 1, "Fuji", R"({"order":3})", fujiProvenance);
    put("odd", 1, "Odd place", R"({"order":4,"place":{"lat":95,"lon":0,"source":"manual"}})", fujiProvenance);
    put("isle", 1, "Isle", R"({"order":5,"place":{"lat":10,"lon":20,"source":"authored"}})");
    fs::create_directories(lib / ".staging" / "job1");
    std::ofstream(lib / ".staging" / "job1" / "manifest.json") << "{}";
    fs::create_directories(lib / "broken" / "1");
    std::ofstream(lib / "broken" / "1" / "manifest.json") << "{\"schema_version\":2}";
    const auto entries = scanLibrary(lib.string());
    expect(entries.size() == 6, "T48 trashed and staging packs are not listed (" + std::to_string(entries.size()) + ")");
    expect(entries[0].packId == "broken" && !entries[0].problem.empty(), "a broken manifest is listed with its reason");
    expect(entries[1].packId == "dawn" && entries[2].packId == "sea" && entries[2].version == 2 && entries[2].favourite && entries[2].tags[0] == "water",
           "newest version per pack, ordered, with Studio's metadata");
    // The place on the library's globe (ui-design-brief.md 6 C).
    expect(entries[2].place && entries[2].place->lat == 36.39 && entries[2].place->lon == 25.46 && entries[2].place->source == "manual",
           "library.json's place, set by the user");
    expect(entries[3].packId == "fuji" && entries[3].place && entries[3].place->lat == 35.51 && entries[3].place->source == "authored",
           "without a place in library.json, the provenance's place is the default");
    expect(!entries[1].place, "library.json's null removes the default place");
    expect(entries[4].packId == "odd" && entries[4].place && entries[4].place->source == "authored", "a bad place in library.json is as if not there");
    expect(entries[5].packId == "isle" && !entries[5].place, "library.json's places are the user's (source manual), never authored");
    expect(!entries[0].place, "a broken pack has no place");
    {
        std::string why;
        expect(parseScenePlace(Json::parse(R"({"lat":-33.87,"lon":151.21,"source":"manual"})"), "manual", &why).has_value(), "a place");
        for (const char* bad : {R"({"lat":91,"lon":0,"source":"manual"})", R"({"lat":0,"lon":-180.5,"source":"manual"})", R"({"lat":"1","lon":0,"source":"manual"})",
                                R"({"lat":0,"source":"manual"})", R"({"lat":0,"lon":0})", R"({"lat":0,"lon":0,"source":"exif"})",
                                R"({"lat":0,"lon":0,"source":"manual","name":"home"})", R"([0,0])"}) {
            why.clear();
            expect(!parseScenePlace(Json::parse(bad), "manual", &why) && !why.empty(), std::string("a bad place is refused with a reason: ") + bad);
        }
    }
    const auto old = findLibraryPack(lib.string(), "sea", 1);
    expect(old && old->version == 1 && old->directory.find("/sea/1") != std::string::npos, "an older version is activatable");
    expect(!findLibraryPack(lib.string(), "snow") && !findLibraryPack(lib.string(), "nothing"), "trashed or unknown packs are not found");
}

void pointsAndPlanes() {
    const EyeBox box{{-0.2, -0.15, 0.6}, {0.2, 0.15, 1.2}};
    const auto p7 = eyePointsP7(box), p15 = eyePointsP15(box);
    expect(p7.size() == 7 && p15.size() == 15, "P7 and P15 sizes");
    for (const auto& [name, p] : p15) expect(contains(box, p), "P15 point " + name + " inside the volume");
    expect(std::abs(p7[5].second.z - 0.6) < 1e-12 && std::abs(p7[6].second.z - 1.2) < 1e-12 && std::abs(p7[1].second.x + 0.2) < 1e-12,
           "P7: near and far centres along z, corners at the centre depth");
    const Screens one = loadScreens(root + "/config/sample/madoverse/screens-one.json");
    const PackManifest d0 = planarVideoPack(one, "/v.mkv", 16.0 / 9, "", 1'000'000'000, true, 0.6, 1.0);
    const auto& c = d0.nodes.front().corners;
    // Reference eye at z 0.8 sees A (0.6 m wide) at 0.8 m; the plane 0.6 m behind is 1.75x as wide.
    expect(std::abs(c[0].z + 0.6) < 1e-12 && std::abs(portal::length(c[1] - c[0]) - 1.05) < 1e-9 &&
               std::abs(portal::length(c[2] - c[0]) - 1.05 * 9 / 16) < 1e-9,
           "the planar video pack places its plane behind the anchor surface");
    expect(d0.depthLevel == "D0" && !d0.depthWindow(), "F14 a planar video is not a depth window");
}

// ---- M9: manifest v3, motion.json (SPEC 6.4, 6.7; T56 data part) ----------------------------------

std::string v3(const std::string& extraTop, const std::string& assets, const std::string& nodes, const std::string& representation = "layered_scene_image") {
    return "{\"schema_version\":3,\"id\":\"img\",\"version\":1,\"representation\":\"" + representation +
           "\",\"depth_level\":\"D2\",\"origin\":\"authored\",\"world_units\":\"meters\","
           "\"supported_eye_volume\":{\"min_m\":[-0.2,-0.15,0.6],\"max_m\":[0.2,0.15,1.2]}," +
           extraTop + "\"assets\":[" + assets + "],\"nodes\":[" + nodes + "]}";
}
const std::string kPlate = R"({"id":"plate","kind":"image","path":"plate.png"})";
const std::string kPano = R"({"id":"plate","kind":"image","path":"plate.png","projection":"cylindrical","hfov_deg":120,"vfov_deg":40})";
std::string flat(const std::string& id, double z, const std::string& extra = "") {
    std::ostringstream o;
    o << R"({"id":")" << id << R"(","geometry":"plane","asset_id":"plate","corners_m":{"bottom_left":[-1,-1,)" << z << R"(],"bottom_right":[1,-1,)" << z
      << R"(],"top_left":[-1,1,)" << z << "]}" << extra << "}";
    return o.str();
}

void manifestV3() {
    const PackManifest p = parsePackManifest(
        v3(R"("motion_file":"motion.json","sound_file":"sound.json","eye_z_mode":"fixed",)", kPano,
           flat("far", -10) + "," + R"({"id":"mid","geometry":"mesh","mesh":"mid.glb","asset_id":"plate","opaque":false},)" +
               flat("near", -2, R"(,"alpha_mask":"near_alpha.png","opaque":false)")),
        "");
    expect(p.schemaVersion == 3 && p.representation == "layered_scene_image" && p.motionFile == "motion.json" && p.soundFile == "sound.json" &&
               p.assets[0].projection == "cylindrical" && *p.assets[0].hfovDeg == 120 && p.nodes[2].alphaMask == "near_alpha.png",
           "T56 a v3 image-based D2 manifest parses (cylindrical plate, textured GLB layer, alpha mask, motion and sound files)");
    auto bad = [](const std::string& text, const std::string& fragment, const std::string& what) {
        expectFailure([&] { parsePackManifest(text, ""); }, fragment, "T56 " + what);
    };
    const std::string two = flat("a", -5) + "," + flat("b", -9);
    auto asV2 = [](std::string t) { return t.replace(t.find("\"schema_version\":3"), 18, "\"schema_version\":2"); };
    bad(asV2(v3("", kPlate, two)), "schema_version 3", "layered_scene_image needs v3");
    bad(asV2(v3(R"("motion_file":"m.json",)", kPlate, two, "layered_scene_video")), "schema_version 3", "motion_file needs v3");
    bad(asV2(v3("", kPano, two, "layered_scene_video")), "schema_version 3", "cylindrical needs v3");
    bad(asV2(v3("", kPlate, flat("a", -5, R"(,"alpha_mask":"m.png","opaque":false)") + "," + flat("b", -9), "layered_scene_video")), "schema_version 3",
        "alpha_mask needs v3");
    bad(v3("", R"({"id":"plate","kind":"image","path":"p.png","projection":"cylindrical","hfov_deg":120})", two), "hfov_deg and vfov_deg",
        "cylindrical needs both angles");
    bad(v3("", R"({"id":"plate","kind":"image","path":"p.png","hfov_deg":120})", two), "cylindrical", "angles belong to cylindrical images");
    bad(v3("", kPlate, flat("a", -5, R"(,"alpha_mask":"m.png")") + "," + flat("b", -9)), "not opaque", "an alpha-masked layer is transparent");
    bad(v3(R"("timeline":{"duration_ns":"4000000000","loop":true},)", kPlate + R"(,{"id":"v","kind":"video","path":"v.mkv"})",
           R"({"id":"a","geometry":"plane","asset_id":"v","corners_m":{"bottom_left":[-1,-1,-5],"bottom_right":[1,-1,-5],"top_left":[-1,1,-5]}},)" + flat("b", -9)),
        "video_patch", "image-based layers are images (videos only as partial videos)");
    bad(v3("", kPlate, flat("a", -5)), "two finite layers", "an image-based D2 still needs depth layers");
    expectFailure([&] { parsePackManifest(asV2(v3("", kPlate, R"({"id":"m","geometry":"mesh","mesh":"m.glb","asset_id":"plate"},)" + flat("b", -9), "layered_scene_video")), ""); },
                  "schema_version 3", "T56 a GLB with an image needs v3");

    // motion.json: every type, then the refusals.
    const std::string all = R"({"schema_version":1,"wind":{"direction_deg":250,"speed":0.4,"gust_strength":0.3,"seed":1729},"effects":[
      {"id":"clouds","type":"sky_drift","node":"sky","mask":"m/c.png","speed_deg_per_min":1.5},
      {"id":"shade","type":"cloud_shadow","node":"far","strength":0.15},
      {"id":"sea","type":"water_ripple","node":"far","mask":"m/w.png","amplitude_px":1.5,"wavelength_px":24,"glint":0.6,"flow_deg":10},
      {"id":"palms","type":"foliage_sway","node":"mid","mask":"m/f.png","amplitude_px":3,"frequency_hz":0.4},
      {"id":"haze","type":"mist","between":["far","mid"],"density":0.12},
      {"id":"gulls","type":"particles","kind":"birds","count":6,"depth_m":[20,80],"path":"soaring"},
      {"id":"falls","type":"video_patch","node":"far","mask":"m/v.png","asset_id":"falls","rect_px":[10,10,90,60],"enabled":false},
      {"id":"dusk","type":"light_drift","period_min":30,"amplitude":0.05}]})";
    const MotionSpec m = parseMotion(all);
    expect(m.effects.size() == 8 && m.wind.seed == 1729 && m.find("falls") && !m.find("falls")->enabled && m.find("sea")->flowDeg &&
               m.find("gulls")->count == 6,
           "T56 motion.json with every type parses");
    auto badMotion = [&](const std::string& from, const std::string& to, const std::string& fragment, const std::string& what) {
        std::string t = all;
        const size_t at = t.find(from);
        if (at == std::string::npos) throw std::runtime_error("test text not found: " + from);
        t.replace(at, from.size(), to);
        expectFailure([&] { parseMotion(t); }, fragment, "T56 " + what);
    };
    badMotion("\"type\":\"mist\"", "\"type\":\"rainbow\"", "unknown type", "an unknown type is an error, never ignored");
    badMotion("\"amplitude_px\":1.5", "\"amplitude_px\":9", "must be in", "water amplitude limit");
    badMotion("\"amplitude_px\":3", "\"amplitude_px\":13", "must be in", "sway amplitude limit");
    badMotion("\"count\":6", "\"count\":501", "must be in", "particle count limit");
    badMotion("\"depth_m\":[20,80]", "\"depth_m\":[80,20]", "near must be below far", "particle depth order");
    badMotion("\"path\":\"soaring\"", "\"path\":\"falling\"", "does not suit", "particle path suits the kind");
    badMotion("\"between\":[\"far\",\"mid\"]", "\"between\":[\"far\",\"far\"]", "two different", "mist between two layers");
    badMotion("\"node\":\"mid\",\"mask\":\"m/f.png\",", "\"node\":\"mid\",", "missing \"mask\"", "a sway needs its weight map");
    badMotion("\"glint\":0.6", "\"glint\":0.6,\"colour\":1", "unknown key", "unknown keys");
    badMotion("\"seed\":1729", "\"seed\":1.5", "integer", "integer seed");
    badMotion("\"rect_px\":[10,10,90,60]", "\"rect_px\":[90,10,10,60]", "empty rectangle", "patch rectangle");
    expectFailure([&] { parseMotion(R"({"schema_version":2,"effects":[]})"); }, "must be 1", "T56 motion schema version");
    // glass_drops (SPEC 6.7, 12.8; T59): no node, its defaults, its limits, one a scene.
    const MotionSpec rain = parseMotion(R"({"schema_version":1,"effects":[{"id":"drops","type":"glass_drops"}]})");
    const MotionEffect& gd = *rain.glassDrops();
    expect(gd.intensity == 0.5 && gd.sizeMm == std::array<double, 2>{0.5, 4} && gd.maxDrops == 400 && gd.flow && gd.rainLink.empty() && gd.node.empty() &&
               maxDisplacementPx(gd) == 0,
           "T59 glass_drops: the defaults (SPEC 6.7)");
    auto badGlass = [&](const std::string& keys, const std::string& fragment, const std::string& what) {
        expectFailure([&] { parseMotion(R"({"schema_version":1,"effects":[{"id":"drops","type":"glass_drops")" + keys + "}]}"); }, fragment, "T59 " + what);
    };
    badGlass(R"(,"intensity":1.5)", "must be in", "intensity 0..1");
    badGlass(R"(,"size_mm":[4,1])", "must not exceed", "size order");
    badGlass(R"(,"size_mm":[0.5,20])", "must be in", "size limit");
    badGlass(R"(,"max_drops":0)", "must be in", "at least one drop");
    badGlass(R"(,"max_drops":10.5)", "integer", "an integer max_drops");
    badGlass(R"(,"node":"far")", "unknown key", "no node: the drops are on the glass");
    badGlass(R"(,"rain_link":"rain")", "expected an array", "rain_link is a list");
    badGlass(R"(,"rain_link":["rain","rain"])", "twice", "an id once");
    expectFailure([&] { parseMotion(R"({"schema_version":1,"effects":[{"id":"a","type":"glass_drops"},{"id":"b","type":"glass_drops"}]})"); },
                  "one glass_drops per scene", "T59 one glass_drops a scene");

    // References against a pack.
    PackManifest pack;
    pack = parsePackManifest(v3(R"("motion_file":"motion.json","timeline":{"duration_ns":"4000000000","loop":true},)",
                                kPlate + R"(,{"id":"pano","kind":"image","path":"s.png","projection":"equirectangular_360x180"},{"id":"falls","kind":"video","path":"f.mkv"})",
                                R"({"id":"sky","geometry":"infinite_direction_background","asset_id":"pano"},)" + flat("far", -10) + "," +
                                    flat("mid", -5, R"(,"opaque":false)")),
                             "");
    checkMotionReferences(m, pack);
    auto badRef = [&](const std::string& extra, const std::string& fragment, const std::string& what) {
        std::string t = all;
        t.replace(t.rfind("]}"), 2, "," + extra + "]}");
        expectFailure([&] { checkMotionReferences(parseMotion(t), pack); }, fragment, "T56 " + what);
    };
    badRef(R"({"id":"x","type":"water_ripple","node":"nowhere","mask":"m.png"})", "unknown node", "unknown node");
    badRef(R"({"id":"x","type":"cloud_shadow","node":"sky"})", "finite layer", "only the sky drifts on the background");
    badRef(R"({"id":"x","type":"light_drift"})", "one light_drift", "one light drift");
    badRef(R"({"id":"x","type":"particles","kind":"snow","count":495,"depth_m":[2,8]})", "particles in all", "the particle total is bounded");
    badRef(R"({"id":"x","type":"video_patch","node":"mid","mask":"m.png","asset_id":"plate","rect_px":[0,0,4,4]})", "must be a video",
           "a partial video is a video");
    badRef(R"({"id":"x1","type":"cloud_shadow","node":"far"},{"id":"x2","type":"cloud_shadow","node":"far"},{"id":"x3","type":"cloud_shadow","node":"far"})",
           "more than 4 effects", "at most four effects on a node");
    badRef(R"({"id":"x","type":"glass_drops","rain_link":["gulls"]})", "not a rain particles effect", "rain_link links rain");
    badRef(R"({"id":"x","type":"glass_drops","rain_link":["thunder"]})", "neither in motion.json nor in sound.json", "rain_link names something");
    {
        std::string t = all;
        t.replace(t.rfind("]}"), 2, R"(,{"id":"rain","type":"particles","kind":"rain","count":50,"depth_m":[2,8]},{"id":"x","type":"glass_drops","rain_link":["rain"]}]})");
        checkMotionReferences(parseMotion(t), pack);
        ++checks;
    }

    // Evaluation: a function of time, wind and seed only, small numbers at any time, bounded displacement.
    const Vec3 origin{0, 0, 0.8};
    const MotionFrame a = evaluateMotion(m, 7'500'000'000, origin, "sky"), b = evaluateMotion(m, 7'500'000'000, origin, "sky"),
                      c = evaluateMotion(m, 7'600'000'000, origin, "sky");
    bool same = a.nodeEffects.size() == b.nodeEffects.size() && a.particles.size() == b.particles.size() && a.background.lonOffset == b.background.lonOffset;
    for (size_t i = 0; same && i < a.nodeEffects.size(); ++i) same = a.nodeEffects[i].uniform.a == b.nodeEffects[i].uniform.a && a.nodeEffects[i].uniform.b == b.nodeEffects[i].uniform.b;
    for (size_t i = 0; same && i < a.particles.size(); ++i) same = portal::length(a.particles[i].positionW - b.particles[i].positionW) == 0;
    expect(same, "T56 the same time gives the same motion");
    expect(a.nodeEffects.size() == 4 && a.background.active && a.particles.size() == 6, "T56 enabled effects only; the sky drift goes to the background");
    bool moved = false;
    for (size_t i = 0; i < a.particles.size(); ++i) moved = moved || portal::length(a.particles[i].positionW - c.particles[i].positionW) > 0;
    expect(moved && a.background.lonOffset != c.background.lonOffset, "T56 another time moves");
    for (const auto& p : a.particles) {
        const double d = portal::length(p.positionW - origin);
        expect(d > 20 * 0.9 && d < 80 * 1.1, "T56 birds stay in their depth range");
    }
    const MotionFrame late = evaluateMotion(m, int64_t(99) * 86400 * 1'000'000'000, origin, "sky");
    for (const auto& e : late.nodeEffects)
        for (float v : e.uniform.b) expect(std::isfinite(v) && std::abs(v) <= 256, "T56 values stay small after 99 days (wrapped phases)");
    expect(late.background.lonOffset >= 0 && late.background.lonOffset < 1, "T56 the sky drift offset wraps");
    expect(maxDisplacementPx(*m.find("sea")) == 1.5 && maxDisplacementPx(*m.find("palms")) == 3 && maxDisplacementPx(*m.find("shade")) == 0,
           "T56 largest displacement per effect");
    // Gusts: within [0, gust_strength] and not constant.
    double lo = 1, hi = 0;
    for (int s = 0; s < 600; ++s) {
        const double g = evaluateMotion(m, int64_t(s) * 1'000'000'000, origin, "sky").gust;
        lo = std::min(lo, g);
        hi = std::max(hi, g);
    }
    expect(lo >= 0 && hi <= 0.3 + 1e-12 && hi > 0.05 && lo < 0.01, "T56 gusts come and go within gust_strength");

    // A GLB with UVs (an image-based layer) round-trips.
    MeshData quad;
    quad.positions = {-1, -1, -5, 1, -1, -5, -1, 1, -5, 1, 1, -5};
    quad.uvs = {0, 1, 1, 1, 0, 0, 1, 0};
    quad.indices = {0, 1, 3, 0, 3, 2};
    writeGlb((work / "quad.glb").string(), quad, {0, 0, 0});
    const MeshData back = loadGlb((work / "quad.glb").string());
    expect(back.uvs == quad.uvs && back.positions == quad.positions && back.indices == quad.indices, "T56 GLB TEXCOORD_0 round trip");
}

} // namespace

// Experience modes (SPEC 6.9, 16.2; docs/madoverse/modes.md): the two built-in modes, manifest v4
// "experience" (v2/v3 are window-mode packs), and the runtime's experience, experience_screens, phone
// and viewpoint_profiles.
void experienceModes() {
    const auto& modes = builtinExperienceModes();
    expect(modes.size() == 2 && modes[0].id == "window" && modes[1].id == "stereo", "modes: window and stereo are built in, nothing else");
    expect(findExperienceMode("window")->requiredSurfaces == 1 && findExperienceMode("window")->eyeSource == "face" && !findExperienceMode("window")->game,
           "modes: the window mode has one surface, the face, no game");
    expect(findExperienceMode("stereo")->requiredSurfaces == 2 && findExperienceMode("stereo")->eyeSource == "phone" && findExperienceMode("stereo")->game,
           "modes: the stereo mode has at least two surfaces, the phone, the game");
    for (const auto& m : modes) expect(m.viewpointProfile == m.id && Json::parse(experienceModeJson(m)).find("id")->string() == m.id, "modes: " + m.id + " is complete");
    expect(!findExperienceMode("door") && !isExperienceMode("peek"), "modes: the prototype's presets are gone");

    const PackManifest v2 = parsePackManifest(manifest(), "");
    expect(v2.experience.mode == "window" && v2.experience.source == "schema" && v2.turnWithLid, "modes: a v2 pack is a window-mode pack (turned as before)");
    const PackManifest v3 = parsePackManifest(manifest({{"schema", "3"}}), "");
    expect(v3.experience.mode == "window" && v3.experience.source == "schema", "modes: a v3 pack is a window-mode pack");

    auto v4 = [](const std::string& experience, const std::string& more = "") {
        return manifest({{"schema", "4"}, {"extra", (experience.empty() ? "" : ",\"experience\":" + experience) + more}});
    };
    const PackManifest window = parsePackManifest(v4(R"({"mode":"window"})"), "");
    expect(window.schemaVersion == 4 && window.experience.mode == "window" && window.experience.source == "pack" && !window.turnWithLid &&
               window.experience.gameFile.empty(),
           "modes: a v4 window pack is not turned with the lid by default");
    const PackManifest kept = parsePackManifest(v4(R"({"mode":"window"})", R"(,"turn_with_lid":true)"), "");
    expect(kept.turnWithLid, "modes: a window pack may say it turns with the lid (a miniature)");
    const PackManifest stereo = parsePackManifest(v4(R"({"mode":"stereo","game_file":"trick.json"})"), "");
    expect(stereo.experience.mode == "stereo" && stereo.experience.gameFile == "trick.json" && !stereo.turnWithLid, "modes: a v4 stereo pack with its game");
    expect(parsePackManifest(v4(R"({"mode":"stereo"})"), "").experience.gameFile.empty(), "modes: a stereo exhibit without the game");

    // A photo as it is (the user, 2026-10-26): planar_image (D0), schema 4 only, exactly one still image on one plane.
    auto photo = [](int schema, const std::string& nodes) {
        return R"({"schema_version":)" + std::to_string(schema) +
               R"(,"id":"p","version":1,"representation":"planar_image","depth_level":"D0","origin":"imported","world_units":"meters",)" +
               (schema == 4 ? R"("experience":{"mode":"window"},)" : "") +
               R"("supported_eye_volume":{"min_m":[-0.2,-0.15,0.5],"max_m":[0.2,0.15,1.0]},"assets":[{"id":"photo","kind":"image","path":"photo.jpg"},)"
               R"({"id":"bg","kind":"image","path":"bg.png","projection":"equirectangular_360x180"}],)"
               R"("nodes":[{"id":"bg","geometry":"infinite_direction_background","asset_id":"bg"})" + nodes + "]}";
    };
    auto plane = [](const std::string& id) {
        return R"(,{"id":")" + id + R"(","geometry":"plane","asset_id":"photo","corners_m":{"bottom_left":[-900,-500,-1500],"bottom_right":[900,-500,-1500],"top_left":[-900,500,-1500]}})";
    };
    const PackManifest flatPhoto = parsePackManifest(photo(4, plane("photo")), "");
    expect(flatPhoto.representation == "planar_image" && flatPhoto.depthLevel == "D0" && flatPhoto.experience.mode == "window" && !flatPhoto.turnWithLid,
           "photo as it is: a v4 window pack, one plane");
    expectFailure([&] { parsePackManifest(photo(3, plane("photo")), ""); }, "planar_image needs schema_version 4", "photo as it is: schema 4 only");
    expectFailure([&] { parsePackManifest(photo(4, plane("a") + plane("b")), ""); }, "one still image on one plane", "photo as it is: one plane");
    expectFailure([&] { parsePackManifest(photo(4, ""), ""); }, "one still image on one plane", "photo as it is: a plane is needed");
    auto bad = [](const std::string& text, const std::string& fragment, const std::string& what) {
        expectFailure([&] { parsePackManifest(text, ""); }, fragment, "modes: " + what);
    };
    bad(v4(""), "missing \"experience\"", "v4 needs an experience");
    bad(manifest({{"schema", "3"}, {"extra", R"(,"experience":{"mode":"window"})"}}), "needs schema_version 4", "experience needs v4");
    bad(manifest({{"schema", "5"}}), "must be 2, 3 or 4", "schema_version 5 is unknown");
    for (const char* prototype : {"door", "peek", "surround", "trick"})
        bad(v4(std::string(R"({"mode":")") + prototype + "\"}"), "2026-10-23 prototype", std::string("the prototype's ") + prototype + " is refused");
    bad(v4(R"({"mode":"window","overrides":{"orientation":"gravity"}})"), "\"overrides\" belonged to the 2026-10-23 prototype", "overrides are refused");
    bad(v4(R"({"mode":"aquarium"})"), "must be window or stereo", "an unknown mode");
    bad(v4(R"({"mode":1})"), "experience.mode", "the mode is a string");
    bad(v4(R"({})"), "missing \"mode\"", "the mode is required");
    bad(v4(R"({"mode":"window","extra":1})"), "unknown key \"extra\"", "unknown keys");
    bad(v4(R"({"mode":"window","game_file":"trick.json"})"), "only the stereo mode has the game", "a window pack has no game");
    bad(v4(R"({"mode":"stereo","game_file":"../trick.json"})"), "inside the pack", "the game file stays in the pack");
    bad(v4(R"({"mode":"stereo","game_file":"/tmp/trick.json"})"), "relative to the pack", "the game file is relative");
    bad(v4(R"({"mode":"stereo"})", R"(,"turn_with_lid":true)"), "do not turn with a lid", "the stereo screens never turn with the lid");
    bad(v4(R"({"mode":"stereo"})", R"(,"eye_z_mode":"fixed")"), "phone's position as it is", "no depth-axis mode in the stereo mode");

    // runtime: experience, experience_screens, phone and viewpoint_profiles (written back as set).
    const fs::path path = work / "runtime-profiles.json";
    std::ofstream(path) << R"({"schema_version":1,"viewpoint":{"estimator":"kalman","z_smoothing_hz":0.4,"gain":[1.2,1,1]},
        "experience":"stereo","experience_screens":{"window":"screens-window.json","stereo":"/abs/screens-stereo.json"},
        "phone":{"enabled":true,"interface":"en0","port":8770,"pairing_code_ttl_s":120,"stale_ms":100,"lost_s":3,"markers":"box/markers.json","pose_inlier_px":3,"pose_max_rms_px":1.5},
        "viewpoint_profiles":{"window":{"eye_z_mode":"smoothed","z_smoothed_gain":1},"stereo":{"display_smoothing_ms":0}}})";
    const RuntimeConfig rc = loadRuntimeConfig(path.string());
    expect(rc.eyeZMode == "auto" && rc.zSmoothedGain == 0.5, "profiles: viewpoint itself is unchanged");
    const ViewpointSettings win = rc.viewpointFor("window"), st = rc.viewpointFor("stereo");
    expect(win.eyeZMode == "smoothed" && win.zSmoothedGain == 1 && win.estimator == "kalman" && win.zSmoothingHz == 0.4, "profiles: window over viewpoint");
    expect(st.eyeZMode == "auto" && st.zSmoothedGain == 0.5 && st.displaySmoothingMs == 0 && rc.viewpointFor("").estimator == "kalman",
           "profiles: stereo over viewpoint; no profile is viewpoint itself");
    expect(rc.experience == "stereo" && rc.experienceScreens.at("window") == "screens-window.json" && rc.phone.configured() && rc.phone.port == 8770 &&
               rc.phone.pairingCodeTtlS == 120 && rc.phone.staleMs == 100 && rc.phone.lostS == 3 && rc.phone.markers == "box/markers.json" &&
               rc.phone.poseInlierPx == 3 && rc.phone.poseMaxRmsPx == 1.5 &&
               runtimeRelativePath(path.string(), rc.phone.markers) == (work / "box/markers.json").string(),
           "runtime: experience, experience_screens and phone are read");
    expect(runtimeRelativePath(path.string(), "screens-window.json") == (work / "screens-window.json").string() &&
               runtimeRelativePath(path.string(), "/abs/screens-stereo.json") == "/abs/screens-stereo.json",
           "runtime: a relative screens path is beside the runtime file");
    const Json written = Json::parse(runtimeConfigJson(rc));
    const Json* winOut = written.find("viewpoint_profiles")->find("window");
    expect(winOut->members().size() == 2 && winOut->find("z_smoothed_gain")->number() == 1, "profiles: only the profile's keys are written");
    expect(written.find("experience")->string() == "stereo" && written.find("experience_screens")->find("stereo")->string() == "/abs/screens-stereo.json" &&
               written.find("phone")->find("interface")->string() == "en0",
           "runtime: the modes' settings are written back");
    std::ofstream(work / "runtime-roundtrip.json") << runtimeConfigJson(rc);
    const RuntimeConfig back = loadRuntimeConfig((work / "runtime-roundtrip.json").string());
    expect(back.viewpointFor("window").zSmoothedGain == 1 && back.experience == "stereo" && back.phone.port == 8770 && back.experienceScreens.size() == 2 &&
               back.phone.markers == "box/markers.json" && back.phone.poseMaxRmsPx == 1.5,
           "runtime: they read back");
    const RuntimeConfig defaults = loadRuntimeConfig("");
    expect(defaults.experience == "window" && defaults.experienceScreens.empty() && !defaults.phone.enabled && !defaults.phone.configured() &&
               defaults.phone.port == 8767 && defaults.phone.pairingCodeTtlS == 300 && defaults.phone.staleMs == 150 && defaults.phone.lostS == 2 &&
               defaults.phone.markers == "markers-stereo.json" && defaults.phone.poseInlierPx == 4 && defaults.phone.poseMaxRmsPx == 2,
           "runtime: the defaults (window, the phone off; SPEC 16.2)");
    auto badRuntime = [&](const std::string& text, const std::string& fragment, const std::string& what) {
        std::ofstream(work / "runtime-bad.json") << text;
        expectFailure([&] { loadRuntimeConfig((work / "runtime-bad.json").string()); }, fragment, "runtime: " + what);
    };
    badRuntime(R"({"schema_version":1,"viewpoint_profiles":{"near":{}}})", "viewpoint_profiles.near", "the prototype's profile names are refused");
    badRuntime(R"({"schema_version":1,"viewpoint_profiles":{"window":{"z_smoothed_gain":3}}})", "viewpoint_profiles.window: viewpoint.z_smoothed_gain",
               "a profile's values are checked");
    badRuntime(R"({"schema_version":1,"viewpoint_profiles":{"window":{"colour":1}}})", "viewpoint.colour", "a profile's keys are checked");
    badRuntime(R"({"schema_version":1,"viewpoint_profiles":{"stereo":{"gain":[1.5,1,1]}}})", "gain is [1, 1, 1] in the stereo mode", "no gain in the stereo mode");
    badRuntime(R"({"schema_version":1,"viewpoint_profiles":{"stereo":{"eye_z_mode":"fixed"}}})", "eye_z_mode is not used in the stereo mode",
               "no depth-axis mode in the stereo mode");
    badRuntime(R"({"schema_version":1,"experience":"door"})", "experience must be window or stereo", "an unknown start mode");
    badRuntime(R"({"schema_version":1,"experience_screens":{"peek":"a.json"}})", "experience_screens.peek", "screens of an unknown mode");
    badRuntime(R"({"schema_version":1,"experience_screens":{"stereo":3}})", "experience_screens.stereo must be a path", "a screens path is text");
    badRuntime(R"({"schema_version":1,"phone":{"colour":1}})", "phone.colour", "unknown phone keys");
    badRuntime(R"({"schema_version":1,"phone":{"port":8765}})", "phone.port", "the phone's port is not the Window's");
    badRuntime(R"({"schema_version":1,"phone":{"interface":"en0; rm"}})", "phone.interface", "an interface is a name");
    badRuntime(R"({"schema_version":1,"phone":{"pairing_code_ttl_s":5}})", "phone.pairing_code_ttl_s", "the pairing code lives 30 s at least");
    badRuntime(R"({"schema_version":1,"phone":{"stale_ms":500,"lost_s":0.3}})", "phone.lost_s", "lost after stale");
    badRuntime(R"({"schema_version":1,"phone":{"enabled":"yes"}})", "phone.enabled must be true or false", "enabled is a flag");
    // The user's rain (SPEC 2.4): glass_drops.enabled and .scale (0..2), saved and read back.
    expect(defaults.glassDropsEnabled && defaults.rainScale == 1, "rain: the defaults (the drops on, the scene's own rain)");
    std::ofstream(work / "runtime-rain.json") << R"({"schema_version":1,"glass_drops":{"enabled":false,"scale":1.5}})";
    const RuntimeConfig rain = loadRuntimeConfig((work / "runtime-rain.json").string());
    expect(!rain.glassDropsEnabled && rain.rainScale == 1.5, "rain: read");
    const Json rainOut = Json::parse(runtimeConfigJson(rain));
    expect(!rainOut.find("glass_drops")->find("enabled")->boolean() && rainOut.find("glass_drops")->find("scale")->number() == 1.5, "rain: written back");
    badRuntime(R"({"schema_version":1,"glass_drops":{"scale":2.5}})", "glass_drops.scale must be 0..2", "at most twice the scene's rain");
    badRuntime(R"({"schema_version":1,"glass_drops":{"scale":-0.1}})", "glass_drops.scale must be 0..2", "no negative rain");
    badRuntime(R"({"schema_version":1,"glass_drops":{"intensity":1}})", "glass_drops.intensity", "unknown keys");
    badRuntime(R"({"schema_version":1,"glass_drops":{"enabled":"no"}})", "glass_drops.enabled must be true or false", "enabled is a flag");
    badRuntime(R"({"schema_version":1,"phone":{"registration_frames":10}})", "phone.registration_frames", "registration_frames is gone (SPEC 16.2)");
    badRuntime(R"({"schema_version":1,"phone":{"pose_inlier_px":0.1}})", "phone.pose_inlier_px", "the inlier threshold is checked");
    badRuntime(R"({"schema_version":1,"phone":{"pose_inlier_px":3,"pose_max_rms_px":4}})", "phone.pose_max_rms_px", "the RMS limit is within the inlier threshold");
    badRuntime(R"({"schema_version":1,"phone":{"markers":3}})", "phone.markers must be a path", "the markers' layout is a path");
    // Markers on the screens (screen_markers.hpp, the user's decision of 2026-10-26): off by default; with them on,
    // the printed layout may be left out ("").
    expect(!defaults.phone.screenMarkers.enabled && defaults.phone.screenMarkers.sizeM == 0.02 && defaults.phone.screenMarkers.insetM == 0.004 &&
               defaults.phone.screenMarkers.seamGapM == 0 && defaults.phone.screenMarkers.firstId == 30,
           "screen markers: the defaults (off, 20 mm, 4 mm in, in the corners at the seams too, ids from 30)");
    std::ofstream(work / "runtime-screen-markers.json")
        << R"({"schema_version":1,"phone":{"markers":"","screen_markers":{"enabled":true,"size_m":0.024,"inset_m":0.005,"seam_gap_m":0.03,"first_id":10}}})";
    const RuntimeConfig sm = loadRuntimeConfig((work / "runtime-screen-markers.json").string());
    expect(sm.phone.markers.empty() && sm.phone.screenMarkers.enabled && sm.phone.screenMarkers.sizeM == 0.024 && sm.phone.screenMarkers.insetM == 0.005 &&
               sm.phone.screenMarkers.seamGapM == 0.03 && sm.phone.screenMarkers.firstId == 10,
           "screen markers: read, without printed markers");
    std::ofstream(work / "runtime-screen-markers-back.json") << runtimeConfigJson(sm);
    const RuntimeConfig smBack = loadRuntimeConfig((work / "runtime-screen-markers-back.json").string());
    expect(smBack.phone.markers.empty() && smBack.phone.screenMarkers.enabled && smBack.phone.screenMarkers.sizeM == 0.024 &&
               smBack.phone.screenMarkers.seamGapM == 0.03 && smBack.phone.screenMarkers.firstId == 10,
           "screen markers: written back and read again");
    badRuntime(R"({"schema_version":1,"phone":{"markers":""}})", "or phone.screen_markers be enabled", "no markers at all");
    badRuntime(R"({"schema_version":1,"phone":{"screen_markers":{"enabled":true,"size_m":0.005}}})", "phone.screen_markers.size_m", "the size is checked");
    badRuntime(R"({"schema_version":1,"phone":{"screen_markers":{"enabled":true,"inset_m":0.001}}})", "phone.screen_markers.inset_m",
               "the inset holds the white border");
    badRuntime(R"({"schema_version":1,"phone":{"screen_markers":{"seam_gap_m":0.002}}})", "phone.screen_markers.seam_gap_m",
               "0, or at least as far from a seam as from a lit edge");
    badRuntime(R"({"schema_version":1,"phone":{"screen_markers":{"first_id":47}}})", "phone.screen_markers.first_id", "the ids stay in aruco_4x4_50");
    badRuntime(R"({"schema_version":1,"phone":{"screen_markers":{"enabled":"yes"}}})", "phone.screen_markers.enabled must be true or false",
               "enabled is a flag");
    badRuntime(R"({"schema_version":1,"phone":{"screen_markers":{"colour":1}}})", "phone.screen_markers.colour", "unknown keys");
    // Surfaces another Mac draws (remote_surface.hpp, the user's decision of 2026-10-26): off by default.
    expect(!defaults.remoteSurfaces.enabled && !defaults.remoteSurfaces.configured() && defaults.remoteSurfaces.port == 8768 &&
               defaults.remoteSurfaces.budgetMs == 10 && defaults.remoteSurfaces.pairingCodeTtlS == 300 && defaults.remoteSurfaces.surfaces.empty(),
           "remote surfaces: the defaults (off, port 8768, 10 ms)");
    std::ofstream(work / "runtime-remote.json")
        << R"({"schema_version":1,"remote_surfaces":{"enabled":true,"interface":"bridge0","port":8770,"budget_ms":12.5,"pairing_code_ttl_s":120,"surfaces":["B","C"]}})";
    const RuntimeConfig remote = loadRuntimeConfig((work / "runtime-remote.json").string());
    expect(remote.remoteSurfaces.configured() && remote.remoteSurfaces.interface == "bridge0" && remote.remoteSurfaces.port == 8770 &&
               remote.remoteSurfaces.budgetMs == 12.5 && remote.remoteSurfaces.pairingCodeTtlS == 120 &&
               remote.remoteSurfaces.surfaces == std::vector<std::string>{"B", "C"},
           "remote surfaces: read");
    std::ofstream(work / "runtime-remote-back.json") << runtimeConfigJson(remote);
    const RuntimeConfig remoteBack = loadRuntimeConfig((work / "runtime-remote-back.json").string());
    expect(remoteBack.remoteSurfaces.configured() && remoteBack.remoteSurfaces.budgetMs == 12.5 && remoteBack.remoteSurfaces.surfaces.size() == 2,
           "remote surfaces: written back and read again");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"interface":"bridge0; rm"}})", "remote_surfaces.interface", "an interface is a name");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"port":8767}})", "remote_surfaces.port", "not the phone's port");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"budget_ms":150}})", "remote_surfaces.budget_ms", "the budget is 0..100 ms");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"surfaces":["B","B"]}})", "B twice", "a surface once");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"surfaces":"B"}})", "list of surface ids", "surfaces is a list");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"enabled":"yes"}})", "remote_surfaces.enabled must be true or false", "enabled is a flag");
    badRuntime(R"({"schema_version":1,"remote_surfaces":{"colour":1}})", "remote_surfaces.colour", "unknown keys");

    // startup_alignment (ui-design-brief.md 4.4, S8): true, false or "on_request", kept as written.
    std::ofstream(work / "runtime-align.json") << R"({"schema_version":1,"startup_alignment":"on_request"})";
    const RuntimeConfig onRequest = loadRuntimeConfig((work / "runtime-align.json").string());
    expect(onRequest.startupAlignment && onRequest.startupAlignmentOnRequest, "on_request: used, started when asked");
    expect(Json::parse(runtimeConfigJson(onRequest)).find("startup_alignment")->string() == "on_request", "on_request is written back as such");
    std::ofstream(work / "runtime-align.json") << R"({"schema_version":1,"startup_alignment":true})";
    const RuntimeConfig atStart = loadRuntimeConfig((work / "runtime-align.json").string());
    expect(atStart.startupAlignment && !atStart.startupAlignmentOnRequest, "true: at start, as before");
    expect(Json::parse(runtimeConfigJson(atStart)).find("startup_alignment")->isBool(), "true is written back as true");
    expect(!loadRuntimeConfig((work / "runtime-profiles.json").string()).startupAlignment, "unset: no alignment");
    badRuntime(R"({"schema_version":1,"startup_alignment":"later"})", "startup_alignment must be true, false or \"on_request\"", "a wrong start");
    badRuntime(R"({"schema_version":1,"startup_alignment":2})", "startup_alignment", "a number other than 0 and 1");
    // When it starts: the first cycle unless it waits; whenever asked.
    expect(alignmentStartsNow(false, false, false) && !alignmentStartsNow(false, true, false), "true: once, at the first cycle");
    expect(!alignmentStartsNow(true, false, false) && !alignmentStartsNow(true, true, false), "on_request: not by itself");
    expect(alignmentStartsNow(true, false, true) && alignmentStartsNow(true, true, true) && alignmentStartsNow(false, true, true), "restart: always");
}

int main() {
    work = fs::temp_directory_path() / ("madoverse-pack-test-" + std::to_string(::getpid()));
    try {
        fs::create_directories(work);
        json();
        manifests();
        meshesAndImages();
        contentChecks();
        library();
        pointsAndPlanes();
        manifestV3();
        experienceModes();
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(work);
        return 1;
    }
    std::cout << "madoverse packs: " << checks << " checks passed (JSON, manifest v2/v3/v4, experience modes, viewpoint profiles, meshes/GLB, alpha, content checks, library, P7/P15, T56 motion.json, T59 glass_drops)\n";
    return 0;
}
