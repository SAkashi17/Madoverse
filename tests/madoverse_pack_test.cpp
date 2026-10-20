// Scene pack checks without a GPU (SPEC chapter 6, 7.2, 12.3; T19 data part, T30 format part):
// strict JSON, manifest v2 rules, meshes and GLB, image linearisation and alpha, content checks
// (files, hashes, timing, RGB/matte alignment, geometry in front of a screen, quality numbers,
// provenance), the read-only library, eye point sets P7/P15, the planar video pack, half floats.
#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"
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
    auto put = [&](const std::string& id, int version, const std::string& title, const std::string& order = "") {
        const fs::path dir = lib / id / std::to_string(version);
        fs::create_directories(dir);
        std::string text = manifest({{"timeline", ""}, {"assets", R"([{"id":"img","kind":"image","path":"a.png"}])"},
                                     {"nodes", R"([{"id":"a","geometry":"plane","asset_id":"img","corners_m":{"bottom_left":[0,0,-1],"bottom_right":[1,0,-1],"top_left":[0,1,-1]}},)"
                                               R"({"id":"b","geometry":"plane","asset_id":"img","corners_m":{"bottom_left":[0,0,-2],"bottom_right":[1,0,-2],"top_left":[0,1,-2]}}])"}});
        text.replace(text.find("\"id\":\"lab\""), 10, "\"id\":\"" + id + "\"");
        text.replace(text.find("\"version\":1"), 11, "\"version\":" + std::to_string(version) + ",\"title\":\"" + title + "\"");
        std::ofstream(dir / "manifest.json") << text;
        if (!order.empty()) std::ofstream(lib / id / "library.json") << order;
    };
    put("sea", 1, "Sea");
    put("sea", 2, "Sea v2", R"({"favorite":true,"tags":["water"],"order":2})");
    put("snow", 1, "Snow", R"({"trashed_at":"2026-10-01T00:00:00Z"})");
    put("dawn", 1, "Dawn", R"({"order":1})");
    fs::create_directories(lib / ".staging" / "job1");
    std::ofstream(lib / ".staging" / "job1" / "manifest.json") << "{}";
    fs::create_directories(lib / "broken" / "1");
    std::ofstream(lib / "broken" / "1" / "manifest.json") << "{\"schema_version\":2}";
    const auto entries = scanLibrary(lib.string());
    expect(entries.size() == 3, "T48 trashed and staging packs are not listed (" + std::to_string(entries.size()) + ")");
    expect(entries[0].packId == "broken" && !entries[0].problem.empty(), "a broken manifest is listed with its reason");
    expect(entries[1].packId == "dawn" && entries[2].packId == "sea" && entries[2].version == 2 && entries[2].favourite && entries[2].tags[0] == "water",
           "newest version per pack, ordered, with Studio's metadata");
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

} // namespace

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
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(work);
        return 1;
    }
    std::cout << "madoverse packs: " << checks << " checks passed (JSON, manifest v2, meshes/GLB, alpha, content checks, library, P7/P15)\n";
    return 0;
}
