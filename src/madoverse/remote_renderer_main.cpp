// madoverse-remote-renderer: the stereo mode's side surface drawn by another Mac (the 2018 MacBook Air;
// remote_surface.hpp, docs/madoverse/remote-surface.md). It reads its own copy of the pack and the screens,
// connects to the host Window over TLS pinned to the host's certificate (the pairing text of POST
// /api/v1/remote/pairing, or the link file kept after pairing), and draws each view it receives with the
// Window's renderer, showing it at the view's present time on this Mac's clock. One JSON line at the end:
// what it drew, missed and how late it showed. No camera, sound or listener; the link file is 0600.
//
//   madoverse-remote-renderer --surface B --screens SCREENS.json --pack DIR [--library DIR]
//       (--pairing FILE | --link FILE) [--name NAME] [--headless] [--display N] [--seconds S] [--report FILE]
//
// --pairing FILE: the pairing text; after the welcome the host, port, certificate and device token are
// written to the link file (default ~/Library/Application Support/Madoverse/remote/link.json, or --link).
// --library DIR (2026-10-26, the stages): when the host turns to another pack (the next stage) it closes with
// pack_mismatch naming it; the renderer loads DIR/<id>/<version> when its SHA-256 matches and comes again.
#include "madoverse/pack.hpp"
#include "madoverse/phone_tls.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/remote_present.hpp"
#include "madoverse/remote_surface.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/gl.hpp"
#include "madoverse/json.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <thread>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

volatile std::sig_atomic_t gStop = 0;
void onSignal(int) { gStop = 1; }

int usage() {
    std::cerr << "usage: madoverse-remote-renderer --surface B --screens SCREENS.json --pack DIR [--library DIR] (--pairing FILE | --link FILE)\n"
                 "                                 [--name NAME] [--headless] [--display N] [--seconds S] [--report FILE]\n";
    return 2;
}

std::string readFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::stringstream b;
    b << in.rdbuf();
    return b.str();
}

std::string defaultLinkPath() {
    const char* home = std::getenv("HOME");
    if (!home || !*home) throw std::runtime_error("HOME is not set; give --link");
    return std::string(home) + "/Library/Application Support/Madoverse/remote/link.json";
}

struct Link {
    std::string host, fingerprint, token;
    int port = 0;
};

Link readLink(const std::string& path) {
    const Json j = Json::parse(readFile(path), 4);
    auto get = [&](const char* key) -> const Json& {
        const Json* v = j.find(key);
        if (!v) throw std::runtime_error(path + ": " + key + " is missing");
        return *v;
    };
    Link l;
    l.host = get("host").string();
    l.port = int(get("port").number());
    l.fingerprint = get("cert_sha256").string();
    l.token = get("device_token").string();
    return l;
}

// 0600 in a 0700 directory: the device token stays on this Mac only.
void writeLink(const std::string& path, const Link& l) {
    const fs::path dir = fs::path(path).parent_path();
    if (!dir.empty()) {
        fs::create_directories(dir);
        ::chmod(dir.c_str(), 0700);
    }
    const std::string tmp = path + ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) throw std::runtime_error("cannot write " + path);
    const std::string text = "{\"host\":\"" + l.host + "\",\"port\":" + std::to_string(l.port) + ",\"cert_sha256\":\"" + l.fingerprint +
                             "\",\"device_token\":\"" + l.token + "\"}\n";
    const bool ok = ::write(fd, text.data(), text.size()) == ssize_t(text.size());
    ::close(fd);
    if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) throw std::runtime_error("cannot write " + path);
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[size_t(std::lround(q * double(v.size() - 1)))];
}

int64_t nowNs() { return phoneNowNs(); }

void sleepUntil(int64_t ns) {
    const int64_t left = ns - nowNs();
    if (left > 0) std::this_thread::sleep_for(std::chrono::nanoseconds(left));
}

struct Options {
    std::map<std::string, std::string> values;
    bool headless = false;
    std::string get(const std::string& key, const std::string& fallback = "") const {
        const auto it = values.find(key);
        return it == values.end() ? fallback : it->second;
    }
    bool has(const std::string& key) const { return values.count(key) > 0; }
};

int runRenderer(const Options& o, RemotePresenter* presenter) {
    const std::string surfaceId = o.get("--surface");
    // Every surface as on the host (the screen markers' ids and the seams follow the enabled surfaces); only
    // this one is drawn. The host's placement calibration corrects the file's placement (RemotePlacement).
    const Screens fileScreens = loadScreens(o.get("--screens"));
    Screens screens = fileScreens;
    uint64_t generation = 1, placements = 0;
    const Surface* surface = findSurface(screens, surfaceId);
    if (!surface || !surface->enabled) throw std::runtime_error("the screens have no enabled surface " + surfaceId);
    // Its output size, kept by value: a placement replaces `screens` (and the surface it pointed into).
    const int outputWidth = surface->outputWidth, outputHeight = surface->outputHeight;
    surface = nullptr;
    auto loadPack = [](const std::string& dir) {
        PackManifest p = loadPackManifest(dir);
        for (const auto& a : p.assets)
            if (a.kind == "video") throw std::runtime_error("packs with video cannot be drawn by another Mac");
        return p;
    };
    std::string packDir = o.get("--pack");
    PackManifest pack = loadPack(packDir);
    const std::string library = o.get("--library", "");

    // Who the host is: the pairing text (first time) or the link kept after pairing.
    const std::string linkPath = o.get("--link", defaultLinkPath());
    Link link;
    std::string pairingCode;
    if (o.has("--pairing")) {
        const RemotePairingText t = parseRemotePairingText(readFile(o.get("--pairing")));
        link.host = t.host;
        link.port = t.port;
        link.fingerprint = t.fingerprint;
        pairingCode = t.code;
    } else link = readLink(linkPath);

    RuntimeConfig runtime;
    RasterSceneRenderer renderer(runtime, presenter != nullptr);
    renderer.configure(screens, 1);
    auto showPack = [&] {
        renderer.beginScene(std::make_shared<PreparedScene>(prepareScene(pack, {})));
        while (!renderer.buildScene(1'000'000'000)) {
        }
        renderer.commitScene();
    };
    showPack();
    if (presenter) presenter->show(renderer, std::stoi(o.get("--display", "0")));
    // The host's next pack from the library, when it is there and the same (its SHA-256).
    uint64_t packsLoaded = 1;
    auto switchPack = [&](const RemoteExpected& want) {
        const std::string dir = (fs::path(library) / want.packId / std::to_string(want.packVersion)).string();
        try {
            if (!fs::is_directory(dir)) throw std::runtime_error("not in the library " + library);
            if (remotePackSha256(dir) != want.packSha256) throw std::runtime_error("its copy here differs from the host's");
            PackManifest next = loadPack(dir);
            if (next.id != want.packId || next.version != want.packVersion) throw std::runtime_error("its manifest names another pack");
            pack = std::move(next);
            packDir = dir;
            showPack();
            ++packsLoaded;
            std::cerr << "madoverse-remote-renderer: the host turned to " << want.packId << " version " << want.packVersion << "\n";
            return true;
        } catch (const std::exception& e) {
            std::cerr << "madoverse-remote-renderer: cannot follow the host to " << want.packId << " version " << want.packVersion << ": " << e.what() << "\n";
            return false;
        }
    };

    std::ostringstream report;
    report << std::fixed << std::setprecision(3);
    const int64_t until = o.has("--seconds") ? nowNs() + int64_t(std::stod(o.get("--seconds")) * 1e9) : INT64_MAX;
    uint64_t views = 0, drawn = 0, missed = 0, wrongPack = 0, unsynced = 0, superseded = 0;
    std::vector<double> late, renderMs;
    std::optional<RemoteWelcome> firstWelcome;
    RemoteClock clock;
    bool closedByHost = false;
    int closeCode = 0;
    std::string notice;
    for (;;) {
        std::string error;
        std::unique_ptr<PhoneStream> stream = connectPinnedTls(link.host, link.port, link.fingerprint, 5000, error);
        if (!stream) {
            if (!firstWelcome) {
                report << "{\"connected\":false,\"error\":\"" << error << "\"}";
                std::cout << report.str() << std::endl;
                return 1;
            }
            notice = "reconnect: " + error;
            break;
        }
        RemoteClient client(std::move(stream), link.host);
        RemoteHello hello;
        hello.surface = surfaceId;
        hello.deviceToken = pairingCode.empty() ? link.token : "";
        hello.pairingCode = pairingCode;
        hello.deviceName = o.get("--name", "MacBook Air");
        hello.appVersion = "1";
        hello.packId = pack.id;
        hello.packVersion = pack.version;
        hello.packSha256 = remotePackSha256(packDir);
        hello.screensSha256 = sha256File(o.get("--screens"));
        hello.width = outputWidth;
        hello.height = outputHeight;
        const auto welcome = client.hello(hello);
        if (!welcome) {
            const auto want = client.noticePack();
            if (client.notice() == "pack_mismatch" && want && !library.empty() && switchPack(*want)) continue;
            if (!firstWelcome) {
                report << "{\"connected\":true,\"welcome\":false,\"close_code\":" << client.closeCode() << ",\"notice\":\"" << client.notice() << "\"}";
                std::cout << report.str() << std::endl;
                if (!client.notice().empty()) std::cerr << "madoverse-remote-renderer: " << remoteCodeText(client.notice()) << "\n";
                return 1;
            }
            closedByHost = true;
            closeCode = client.closeCode();
            notice = client.notice();
            break;
        }
        if (!welcome->deviceToken.empty()) {
            link.token = welcome->deviceToken;
            writeLink(linkPath, link);
        }
        pairingCode.clear(); // the code is spent: the token from now on
        if (!firstWelcome) firstWelcome = welcome;
        client.start();
        while (!gStop && nowNs() < until && !client.closed() && !(presenter && presenter->stopRequested())) {
            if (const auto placement = client.takePlacement()) {
                screens = applyPlacement(fileScreens, placement->surfaces);
                renderer.configure(screens, ++generation);
                ++placements;
            }
            const auto view = client.takeView(100);
            if (!view) continue;
            ++views;
            const int64_t arrived = nowNs();
            if (view->packId != pack.id || view->packVersion != pack.version || view->surface != surfaceId) {
                ++wrongPack;
                continue;
            }
            RemotePresented presented;
            presented.seq = view->seq;
            if (!client.clock().synced()) ++unsynced;
            const int64_t presentAt = client.clock().synced() ? client.localNs(view->presentNs) : arrived;
            if (arrived >= presentAt) { // too late to be shown with the others: the next view comes soon
                presented.missed = true;
                ++missed;
                client.sendPresented(presented);
                continue;
            }
            const int64_t start = nowNs();
            renderer.submit(remoteViewFamily(*view, screens, generation));
            glFinish();
            presented.renderMs = double(nowNs() - start) * 1e-6;
            renderer.poll(false);
            sleepUntil(presentAt);
            if (presenter) presenter->present(renderer, surfaceId); // returns after the refresh took it
            presented.lateMs = double(nowNs() - presentAt) * 1e-6;
            ++drawn;
            late.push_back(presented.lateMs);
            renderMs.push_back(presented.renderMs);
            client.sendPresented(presented);
        }
        clock = client.clock();
        closedByHost = client.closed();
        closeCode = client.closeCode();
        notice = client.notice();
        superseded += client.superseded();
        const auto want = client.noticePack();
        client.close();
        const bool going = !gStop && nowNs() < until && !(presenter && presenter->stopRequested());
        if (going && closedByHost && notice == "pack_mismatch" && want && !library.empty() && switchPack(*want)) continue;
        break;
    }
    report << "{\"connected\":true,\"welcome\":true,\"device_id\":\"" << firstWelcome->deviceId << "\",\"paired\":" << (firstWelcome->deviceToken.empty() ? "false" : "true")
           << ",\"budget_ms\":" << firstWelcome->budgetMs << ",\"renderer\":\"" << renderer.glRenderer() << "\",\"views\":" << views << ",\"drawn\":" << drawn
           << ",\"missed\":" << missed << ",\"superseded\":" << superseded << ",\"placements\":" << placements << ",\"wrong_pack\":" << wrongPack << ",\"unsynced\":" << unsynced
           << ",\"packs_loaded\":" << packsLoaded << ",\"pack\":\"" << pack.id << "\""
           << ",\"late_ms\":{\"p50\":" << percentile(late, 0.5) << ",\"p95\":" << percentile(late, 0.95) << ",\"max\":" << percentile(late, 1.0)
           << "},\"render_ms\":{\"p50\":" << percentile(renderMs, 0.5) << ",\"p95\":" << percentile(renderMs, 0.95) << "},\"clock\":{\"offset_ms\":"
           << double(clock.offsetNs()) * 1e-6 << ",\"rtt_ms\":" << double(clock.rttNs()) * 1e-6 << ",\"exchanges\":" << clock.exchanges()
           << "},\"closed_by_host\":" << (closedByHost ? "true" : "false") << ",\"close_code\":" << closeCode << ",\"notice\":\"" << notice << "\"}";
    std::cout << report.str() << std::endl;
    if (o.has("--report")) std::ofstream(o.get("--report")) << report.str() << "\n";
    if (!notice.empty() && notice.rfind("reconnect", 0) != 0) std::cerr << "madoverse-remote-renderer: " << remoteCodeText(notice) << "\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--headless") o.headless = true;
        else if (key.rfind("--", 0) == 0 && i + 1 < argc) o.values[key] = argv[++i];
        else return usage();
    }
    if (!o.has("--surface") || !o.has("--screens") || !o.has("--pack")) return usage();
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGPIPE, SIG_IGN);
    try {
        if (o.headless) return runRenderer(o, nullptr);
#if defined(__APPLE__)
        return RemotePresenter::run([&](RemotePresenter& p) { return runRenderer(o, &p); });
#else
        std::cerr << "madoverse-remote-renderer: the window needs macOS; use --headless\n";
        return 2;
#endif
    } catch (const std::exception& e) {
        std::cerr << "madoverse-remote-renderer: " << e.what() << "\n";
        return 1;
    }
}
