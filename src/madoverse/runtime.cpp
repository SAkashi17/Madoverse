#include "madoverse/runtime.hpp"

#include <opencv2/core.hpp>

#include <cmath>
#include <fstream>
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
                                          "http_send_timeout_ms"};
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
        integer("http_send_timeout_ms", c.httpSendTimeoutMs);
        if (!root["max_owned_gpu_bytes"].empty()) c.maxOwnedGpuBytes = static_cast<uint64_t>(number(root["max_owned_gpu_bytes"], "max_owned_gpu_bytes"));
        if (!root["max_retained_jpeg_bytes"].empty())
            c.maxRetainedJpegBytes = static_cast<uint64_t>(number(root["max_retained_jpeg_bytes"], "max_retained_jpeg_bytes"));
    } catch (const cv::Exception& e) {
        throw std::runtime_error("invalid runtime settings " + path + ": " + e.what());
    }
    validateRuntimeConfig(c);
    return c;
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
