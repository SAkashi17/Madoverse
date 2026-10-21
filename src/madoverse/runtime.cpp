#include "madoverse/runtime.hpp"

#include "portal/geometry.hpp"

#include <opencv2/core.hpp>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

} // namespace

int64_t RuntimeConfig::renderPeriodNs() const { return static_cast<int64_t>(std::llround(1e9 / renderTargetHz)); }

int64_t RuntimeConfig::frameSetDeadlineNs() const {
    return static_cast<int64_t>(std::llround(frameSetDeadlineRenderPeriods * 1e9 / renderTargetHz));
}

void validateRuntimeConfig(const RuntimeConfig& c) {
    require(c.listenHost == "127.0.0.1", "listen.host must be 127.0.0.1 (loopback only, SPEC 7.2)");
    require(c.port > 0 && c.port <= 65535, "listen.port must be 1..65535");
    require(std::isfinite(c.renderTargetHz) && c.renderTargetHz >= 1 && c.renderTargetHz <= 240, "render_target_hz must be 1..240");
    require(c.jpegQuality >= 1 && c.jpegQuality <= 100, "jpeg_quality must be 1..100");
    require(c.maxInflightRenderCycles >= 1 && c.maxInflightRenderCycles <= 3, "max_inflight_render_cycles must be 1..3");
    require(c.pboSlotsPerSurface >= c.maxInflightRenderCycles && c.pboSlotsPerSurface <= 8,
            "pbo_slots_per_surface must cover max_inflight_render_cycles (<= 8)");
    require(c.maxBuildingFrameSets >= 1 && c.maxBuildingFrameSets <= 8, "max_building_frame_sets must be 1..8");
    require(std::isfinite(c.frameSetDeadlineRenderPeriods) && c.frameSetDeadlineRenderPeriods >= 1 &&
                c.frameSetDeadlineRenderPeriods <= 30,
            "frame_set_deadline_render_periods must be 1..30");
    require(c.maxRetainedFrameSets >= 1 && c.maxRetainedFrameSets <= 32, "max_retained_frame_sets must be 1..32");
    require(c.encoderWorkers >= 1 && c.encoderWorkers <= 8, "encoder_workers must be 1..8");
    if (c.encoderCpus != "auto" && c.encoderCpus != "all") parseCpuList(c.encoderCpus);
    require(c.maxOwnedGpuBytes >= (1ull << 20), "max_owned_gpu_bytes must be at least 1 MiB");
    require(c.maxRetainedJpegBytes >= (1ull << 20), "max_retained_jpeg_bytes must be at least 1 MiB");
    require(c.maxHttpConnections >= 2 && c.maxHttpConnections <= 128, "max_http_connections must be 2..128");
    require(c.httpSendTimeoutMs >= 10 && c.httpSendTimeoutMs <= 10000, "http_send_timeout_ms must be 10..10000");
    require(c.maxDecodedCandidateFramesPerAsset >= 1 && c.maxDecodedCandidateFramesPerAsset <= 16,
            "max_decoded_candidate_frames_per_asset must be 1..16");
    require(c.maxMediaCpuBytes >= (16ull << 20), "max_media_cpu_bytes must be at least 16 MiB");
    require(c.videoTransferPolicy == "bt1886" || c.videoTransferPolicy == "as_srgb", "video_transfer_policy must be bt1886 or as_srgb");
    require(std::isfinite(c.audioVolumeDb) && c.audioVolumeDb >= -60 && c.audioVolumeDb <= 0, "audio.volume_db must be -60..0");
    require(c.audioBackend == "default" || c.audioBackend == "null", "audio.backend must be default or null");
    require(std::isfinite(c.duckDuringVoiceDb) && c.duckDuringVoiceDb <= 0 && c.duckDuringVoiceDb >= -60, "audio.duck_during_voice_db must be -60..0");
    require(std::isfinite(c.duckAutoReleaseS) && c.duckAutoReleaseS > 0 && c.duckAutoReleaseS <= 600, "audio.duck_auto_release_s must be 0..600");
    require(!c.libraryDir.empty(), "library_dir must not be empty");
    require(c.startupScene == "last_used" || c.startupScene == "none" ||
                (!c.startupScene.empty() && c.startupScene.find('/') == std::string::npos && c.startupScene[0] != '.'),
            "startup_scene must be last_used, none or a pack id");
    require(c.sceneTransition == "fade_black_500ms" || c.sceneTransition == "none", "scene_transition must be fade_black_500ms or none");
    require(c.studioPort >= 0 && c.studioPort <= 65535 && (c.studioPort == 0 || c.studioPort != c.port), "studio_port must be 0..65535 and not the Window's port");
    require(c.eyeZMode == "auto" || c.eyeZMode == "fixed" || c.eyeZMode == "smoothed" || c.eyeZMode == "tracked",
            "viewpoint.eye_z_mode must be auto, fixed, smoothed or tracked");
    require(std::isfinite(c.renderTimeExtrapolationMs) && c.renderTimeExtrapolationMs >= 0 && c.renderTimeExtrapolationMs <= 200,
            "viewpoint.render_time_extrapolation_ms must be 0..200");
    for (double g : c.viewpointGain) require(std::isfinite(g) && g >= 0.5 && g <= 3, "viewpoint.gain must be 0.5..3 per axis");
    require(std::isfinite(c.edgeDim) && c.edgeDim >= 0 && c.edgeDim <= 1, "viewpoint.edge_dim must be 0..1");
    require(std::isfinite(c.motionMaxCostMs) && c.motionMaxCostMs > 0 && c.motionMaxCostMs <= 100, "motion.max_cost_ms must be in (0, 100]");
}

RuntimeConfig loadRuntimeConfig(const std::string& path) {
    RuntimeConfig c;
    if (path.empty()) {
        validateRuntimeConfig(c);
        return c;
    }
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ | cv::FileStorage::FORMAT_JSON);
        require(fs.isOpened(), "cannot read runtime settings: " + path);
        const auto root = fs.root();
        const std::set<std::string> known{"schema_version", "app", "listen", "render_target_hz", "jpeg_quality", "encoder_cpus",
                                          "max_inflight_render_cycles", "pbo_slots_per_surface", "max_building_frame_sets",
                                          "frame_set_deadline_render_periods", "max_retained_frame_sets", "encoder_workers",
                                          "max_owned_gpu_bytes", "max_retained_jpeg_bytes", "max_http_connections",
                                          "http_send_timeout_ms", "max_decoded_candidate_frames_per_asset", "max_media_cpu_bytes",
                                          "video_transfer_policy", "audio", "library_dir", "startup_scene", "scene_transition",
                                          "studio_port", "viewpoint", "motion"};
        for (const auto& n : root) require(known.count(n.name()) > 0, "unknown runtime key: " + n.name());
        auto number = [&](const cv::FileNode& n, const std::string& key) {
            require(n.isInt() || n.isReal(), "runtime: expected number " + key);
            const double v = static_cast<double>(n);
            require(std::isfinite(v), "runtime: nonfinite " + key);
            return v;
        };
        auto integer = [&](const char* key, int& out) {
            if (root[key].empty()) return;
            const double v = number(root[key], key);
            require(std::floor(v) == v, std::string("runtime: integer required for ") + key);
            out = static_cast<int>(v);
        };
        require(number(root["schema_version"], "schema_version") == 1, "runtime schema_version must be 1");
        if (!root["app"].empty()) require(static_cast<std::string>(root["app"]) == "madoverse_window", "runtime app must be madoverse_window");
        if (!root["listen"].empty()) {
            const auto listen = root["listen"];
            require(listen.isMap(), "runtime listen must be an object");
            if (!listen["host"].empty()) c.listenHost = static_cast<std::string>(listen["host"]);
            if (!listen["port"].empty()) c.port = static_cast<int>(number(listen["port"], "listen.port"));
        }
        if (!root["render_target_hz"].empty()) c.renderTargetHz = number(root["render_target_hz"], "render_target_hz");
        if (!root["frame_set_deadline_render_periods"].empty())
            c.frameSetDeadlineRenderPeriods = number(root["frame_set_deadline_render_periods"], "frame_set_deadline_render_periods");
        integer("jpeg_quality", c.jpegQuality);
        integer("max_inflight_render_cycles", c.maxInflightRenderCycles);
        integer("pbo_slots_per_surface", c.pboSlotsPerSurface);
        integer("max_building_frame_sets", c.maxBuildingFrameSets);
        integer("max_retained_frame_sets", c.maxRetainedFrameSets);
        integer("encoder_workers", c.encoderWorkers);
        if (!root["encoder_cpus"].empty()) {
            require(root["encoder_cpus"].isString(), "runtime: encoder_cpus must be a string");
            c.encoderCpus = static_cast<std::string>(root["encoder_cpus"]);
        }
        integer("max_http_connections", c.maxHttpConnections);
        integer("studio_port", c.studioPort);
        integer("http_send_timeout_ms", c.httpSendTimeoutMs);
        if (!root["max_owned_gpu_bytes"].empty()) c.maxOwnedGpuBytes = static_cast<uint64_t>(number(root["max_owned_gpu_bytes"], "max_owned_gpu_bytes"));
        if (!root["max_retained_jpeg_bytes"].empty())
            c.maxRetainedJpegBytes = static_cast<uint64_t>(number(root["max_retained_jpeg_bytes"], "max_retained_jpeg_bytes"));
        integer("max_decoded_candidate_frames_per_asset", c.maxDecodedCandidateFramesPerAsset);
        if (!root["max_media_cpu_bytes"].empty()) c.maxMediaCpuBytes = static_cast<uint64_t>(number(root["max_media_cpu_bytes"], "max_media_cpu_bytes"));
        if (!root["video_transfer_policy"].empty()) {
            require(root["video_transfer_policy"].isString(), "runtime: video_transfer_policy must be a string");
            c.videoTransferPolicy = static_cast<std::string>(root["video_transfer_policy"]);
        }
        auto textKey = [&](const char* key, std::string& out) {
            if (root[key].empty()) return;
            require(root[key].isString(), std::string("runtime: ") + key + " must be a string");
            out = static_cast<std::string>(root[key]);
        };
        textKey("library_dir", c.libraryDir);
        textKey("startup_scene", c.startupScene);
        textKey("scene_transition", c.sceneTransition);
        if (!root["viewpoint"].empty()) {
            const auto v = root["viewpoint"];
            require(v.isMap(), "runtime viewpoint must be an object");
            const std::set<std::string> keys{"eye_z_mode", "render_time_extrapolation_ms", "gain", "edge_dim"};
            for (const auto& n : v) require(keys.count(n.name()) > 0, "unknown runtime key: viewpoint." + n.name());
            if (!v["eye_z_mode"].empty()) {
                require(v["eye_z_mode"].isString(), "runtime: viewpoint.eye_z_mode must be a string");
                c.eyeZMode = static_cast<std::string>(v["eye_z_mode"]);
            }
            if (!v["render_time_extrapolation_ms"].empty())
                c.renderTimeExtrapolationMs = number(v["render_time_extrapolation_ms"], "viewpoint.render_time_extrapolation_ms");
            if (!v["gain"].empty()) {
                const auto g = v["gain"];
                require(g.isSeq() && g.size() == 3, "runtime: viewpoint.gain must be three numbers");
                for (int i = 0; i < 3; ++i) c.viewpointGain[size_t(i)] = number(g[i], "viewpoint.gain");
            }
            if (!v["edge_dim"].empty()) c.edgeDim = number(v["edge_dim"], "viewpoint.edge_dim");
        }
        if (!root["motion"].empty()) {
            const auto mo = root["motion"];
            require(mo.isMap(), "runtime motion must be an object");
            for (const auto& n : mo) require(n.name() == "max_cost_ms", "unknown runtime key: motion." + n.name());
            if (!mo["max_cost_ms"].empty()) c.motionMaxCostMs = number(mo["max_cost_ms"], "motion.max_cost_ms");
        }
        if (!root["audio"].empty()) {
            const auto audio = root["audio"];
            require(audio.isMap(), "runtime audio must be an object");
            const std::set<std::string> audioKeys{"enabled", "volume_db", "muted", "backend", "duck_during_voice_db", "duck_auto_release_s"};
            for (const auto& n : audio) require(audioKeys.count(n.name()) > 0, "unknown runtime key: audio." + n.name());
            auto flag = [&](const char* key, bool& out) {
                if (audio[key].empty()) return;
                // OpenCV reads JSON true/false as integers 1/0.
                require(audio[key].isInt() && (int(audio[key]) == 0 || int(audio[key]) == 1), std::string("runtime: audio.") + key + " must be true or false");
                out = int(audio[key]) == 1;
            };
            flag("enabled", c.audioEnabled);
            flag("muted", c.audioMuted);
            if (!audio["volume_db"].empty()) c.audioVolumeDb = number(audio["volume_db"], "audio.volume_db");
            if (!audio["duck_during_voice_db"].empty()) c.duckDuringVoiceDb = number(audio["duck_during_voice_db"], "audio.duck_during_voice_db");
            if (!audio["duck_auto_release_s"].empty()) c.duckAutoReleaseS = number(audio["duck_auto_release_s"], "audio.duck_auto_release_s");
            if (!audio["backend"].empty()) {
                require(audio["backend"].isString(), "runtime: audio.backend must be a string");
                c.audioBackend = static_cast<std::string>(audio["backend"]);
            }
        }
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid runtime settings " + path + ": " + e.what());
    }
    validateRuntimeConfig(c);
    return c;
}

std::string runtimeConfigJson(const RuntimeConfig& c) {
    validateRuntimeConfig(c);
    std::ostringstream out;
    out << std::setprecision(10);
    auto q = [](const std::string& v) { return '"' + v + '"'; }; // values here never need escaping
    out << "{\n  \"schema_version\": 1,\n  \"app\": \"madoverse_window\",\n  \"listen\": {\"host\": " << q(c.listenHost) << ", \"port\": " << c.port
        << "},\n  \"render_target_hz\": " << c.renderTargetHz << ",\n  \"jpeg_quality\": " << c.jpegQuality << ",\n  \"encoder_workers\": "
        << c.encoderWorkers << ",\n  \"encoder_cpus\": " << q(c.encoderCpus) << ",\n  \"max_inflight_render_cycles\": " << c.maxInflightRenderCycles
        << ",\n  \"pbo_slots_per_surface\": " << c.pboSlotsPerSurface << ",\n  \"max_building_frame_sets\": " << c.maxBuildingFrameSets
        << ",\n  \"frame_set_deadline_render_periods\": " << c.frameSetDeadlineRenderPeriods << ",\n  \"max_retained_frame_sets\": "
        << c.maxRetainedFrameSets << ",\n  \"max_decoded_candidate_frames_per_asset\": " << c.maxDecodedCandidateFramesPerAsset
        << ",\n  \"max_owned_gpu_bytes\": " << c.maxOwnedGpuBytes << ",\n  \"max_media_cpu_bytes\": " << c.maxMediaCpuBytes
        << ",\n  \"max_retained_jpeg_bytes\": " << c.maxRetainedJpegBytes << ",\n  \"max_http_connections\": " << c.maxHttpConnections
        << ",\n  \"http_send_timeout_ms\": " << c.httpSendTimeoutMs << ",\n  \"video_transfer_policy\": " << q(c.videoTransferPolicy)
        << ",\n  \"audio\": {\"enabled\": " << (c.audioEnabled ? "true" : "false") << ", \"volume_db\": " << c.audioVolumeDb
        << ", \"muted\": " << (c.audioMuted ? "true" : "false") << ", \"backend\": " << q(c.audioBackend)
        << ", \"duck_during_voice_db\": " << c.duckDuringVoiceDb << ", \"duck_auto_release_s\": " << c.duckAutoReleaseS << "},\n  \"library_dir\": "
        << q(c.libraryDir) << ",\n  \"startup_scene\": " << q(c.startupScene) << ",\n  \"scene_transition\": " << q(c.sceneTransition) << ",\n  \"studio_port\": " << c.studioPort
        << ",\n  \"viewpoint\": {\"eye_z_mode\": " << q(c.eyeZMode) << ", \"render_time_extrapolation_ms\": " << c.renderTimeExtrapolationMs
        << ", \"gain\": [" << c.viewpointGain[0] << ", " << c.viewpointGain[1] << ", " << c.viewpointGain[2] << "], \"edge_dim\": " << c.edgeDim
        << "},\n  \"motion\": {\"max_cost_ms\": " << c.motionMaxCostMs << "}\n}\n";
    return out.str();
}

void saveRuntimeConfig(const RuntimeConfig& c, const std::string& path) { portal::writeFileAtomically(path, runtimeConfigJson(c)); }

std::string expandHome(const std::string& path) {
    if (path.rfind("~/", 0) != 0) return path;
    const char* home = std::getenv("HOME");
    require(home && *home, "HOME is not set; cannot expand " + path);
    return std::string(home) + path.substr(1);
}

std::vector<int> parseCpuList(const std::string& text) {
    std::vector<int> cpus;
    std::stringstream in(text);
    std::string part;
    while (std::getline(in, part, ',')) {
        const auto dash = part.find('-');
        size_t used = 0;
        const int first = std::stoi(part.substr(0, dash), &used);
        require(used == part.substr(0, dash).size(), "invalid CPU list: " + text);
        const int last = dash == std::string::npos ? first : std::stoi(part.substr(dash + 1));
        require(first >= 0 && last >= first && last < 1024, "invalid CPU list: " + text);
        for (int c = first; c <= last; ++c) cpus.push_back(c);
    }
    require(!cpus.empty(), "empty CPU list");
    return cpus;
}

std::pair<std::vector<int>, std::string> resolveEncoderCpus(const std::string& setting) {
    if (setting == "all") return {{}, "all CPUs (no affinity)"};
    if (setting != "auto") return {parseCpuList(setting), "configured"};
    // Hybrid Intel CPUs list their efficiency cores here; elsewhere no affinity is set.
    std::ifstream atom("/sys/devices/cpu_atom/cpus");
    std::string list;
    if (!atom || !std::getline(atom, list) || list.empty()) return {{}, "auto: not a hybrid CPU, no affinity"};
    std::map<long, std::vector<int>> byFrequency;
    try {
        for (int cpu : parseCpuList(list)) {
            std::ifstream f("/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cpufreq/cpuinfo_max_freq");
            long khz = 0;
            f >> khz;
            byFrequency[khz].push_back(cpu);
        }
    } catch (const std::exception&) {
        return {{}, "auto: unreadable CPU topology, no affinity"};
    }
    if (byFrequency.empty()) return {{}, "auto: no efficiency cores, no affinity"};
    return {byFrequency.rbegin()->second, "auto: efficiency cores with the highest maximum frequency"};
}

} // namespace madoverse
