// madoverse-display-timing: each screen's display lag and the skew between screens (SPEC 13.5, 18.3;
// docs/madoverse/stereo-displays.md, chapter 5) from a camera video of the screens showing the
// Window's timecode (madoverse-window --timecode). Every video frame: the panels found by their
// markers and the code each shows; then each surface's lag behind the reference surface (the display
// that paces the Window, normally the built-in one) and the spread between the earliest and the latest
// screen, in cycles and, with the Window's timecode.csv, in milliseconds. It reads files only: it opens
// no camera, window or socket, and writes nothing but its outputs.
#include "madoverse/aruco.hpp"
#include "madoverse/timecode.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

using madoverse::TimecodeReading;

void usage(std::ostream& out) {
    out << "madoverse-display-timing: display lag and skew from a video of the screens showing the timecode\n"
           "  --video FILE | --images DIR [--fps N]   the camera's video, or its frames as PNG/JPEG files (sorted by name;\n"
           "                                          --fps gives their rate, default 240)\n"
           "  [--timecode-log timecode.csv]           the Window's log (madoverse-window --timecode --record DIR): the surfaces'\n"
           "                                          names, the reference and each code's render time\n"
           "  [--surfaces A,B,C] [--reference A]      names and reference without a log (default: 0,1,2... and the first)\n"
           "  [--start-s S] [--seconds S]             a part of the video\n"
           "  [--output DIR]                          frames.csv and summary.json\n"
           "  --read FILE...                          the panels in single pictures, as JSON (checks)\n"
           "Exit codes: 0 measured, 1 usage, 2 nothing measurable, 3 environment (no ArUco, unreadable video).\n";
}

struct Log {
    std::vector<std::string> surfaces;
    std::string primary;
    std::map<int64_t, int64_t> renderNs;              // cycle -> render time
    std::map<uint32_t, std::vector<int64_t>> cycles;  // code -> cycles, ascending
};

Log readLog(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    Log log;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("# surfaces ", 0) == 0) {
            std::stringstream names(line.substr(11));
            for (std::string n; std::getline(names, n, ',');) log.surfaces.push_back(n);
        } else if (line.rfind("# primary ", 0) == 0)
            log.primary = line.substr(10);
        else if (!line.empty() && std::isdigit(static_cast<unsigned char>(line[0]))) {
            std::stringstream row(line);
            std::string code, cycle, render;
            std::getline(row, code, ',');
            std::getline(row, cycle, ',');
            std::getline(row, render, ',');
            const int64_t c = std::stoll(cycle);
            log.renderNs[c] = std::stoll(render);
            log.cycles[uint32_t(std::stoul(code))].push_back(c);
        }
    }
    return log;
}

struct Frame {
    int64_t index = 0;
    double timeMs = 0;
    std::vector<std::optional<uint32_t>> codes; // by surface index
    std::vector<bool> found;
};

struct Stats {
    size_t count = 0;
    double mean = 0, p50 = 0, p95 = 0, min = 0, max = 0;
};

Stats stats(std::vector<double> v) {
    Stats s;
    s.count = v.size();
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    auto at = [&](double q) { return v[std::min(v.size() - 1, size_t(std::ceil(q * double(v.size())) - 1))]; };
    for (double x : v) s.mean += x / double(v.size());
    s.p50 = at(0.5);
    s.p95 = at(0.95);
    s.min = v.front();
    s.max = v.back();
    return s;
}

std::string statsJson(const Stats& s) {
    std::ostringstream out;
    out << std::setprecision(6) << "{\"count\":" << s.count << ",\"mean\":" << s.mean << ",\"p50\":" << s.p50 << ",\"p95\":" << s.p95 << ",\"min\":" << s.min
        << ",\"max\":" << s.max << '}';
    return out.str();
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

int readPictures(const std::vector<std::string>& files) {
    std::cout << "[";
    for (size_t i = 0; i < files.size(); ++i) {
        const cv::Mat grey = cv::imread(files[i], cv::IMREAD_GRAYSCALE);
        if (grey.empty()) throw std::runtime_error("cannot read " + files[i]);
        std::cout << (i ? ",\n " : "\n ") << "{\"file\":" << quote(files[i]) << ",\"panels\":[";
        const auto readings = madoverse::readTimecodes(grey);
        for (size_t k = 0; k < readings.size(); ++k) {
            const auto& r = readings[k];
            std::cout << (k ? "," : "") << "{\"surface\":" << r.surface << ",\"markers\":" << r.markers << ",\"code\":"
                      << (r.code ? std::to_string(*r.code) : std::string("null")) << ",\"contrast\":" << std::lround(r.contrast) << ",\"centre_px\":["
                      << std::lround(r.centre.x) << ',' << std::lround(r.centre.y) << "]}";
        }
        std::cout << "]}";
    }
    std::cout << "\n]\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string video, images, logPath, surfacesText, reference, outputDir;
    double fps = 240, startS = 0, seconds = 0;
    try {
        if (!args.empty() && args[0] == "--read") {
            if (args.size() < 2) {
                usage(std::cerr);
                return 1;
            }
            if (!madoverse::arucoAvailable()) throw std::runtime_error("this OpenCV has no ArUco");
            return readPictures({args.begin() + 1, args.end()});
        }
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& key = args[i];
            if (key == "--help") {
                usage(std::cout);
                return 0;
            }
            if (i + 1 >= args.size()) {
                usage(std::cerr);
                return 1;
            }
            const std::string value = args[++i];
            if (key == "--video") video = value;
            else if (key == "--images") images = value;
            else if (key == "--fps") fps = std::stod(value);
            else if (key == "--timecode-log") logPath = value;
            else if (key == "--surfaces") surfacesText = value;
            else if (key == "--reference") reference = value;
            else if (key == "--start-s") startS = std::stod(value);
            else if (key == "--seconds") seconds = std::stod(value);
            else if (key == "--output") outputDir = value;
            else {
                usage(std::cerr);
                return 1;
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "madoverse-display-timing: " << e.what() << "\n";
        return 1;
    }
    if (video.empty() == images.empty() || !(fps > 0) || startS < 0 || seconds < 0) {
        usage(std::cerr);
        return 1;
    }
    if (!madoverse::arucoAvailable()) {
        std::cerr << "madoverse-display-timing: this OpenCV has no ArUco (OpenCV 4.7+, or opencv_contrib's aruco with 4.6)\n";
        return 3;
    }
    try {
        Log log;
        if (!logPath.empty()) log = readLog(logPath);
        std::vector<std::string> names = log.surfaces;
        if (!surfacesText.empty()) {
            names.clear();
            std::stringstream list(surfacesText);
            for (std::string n; std::getline(list, n, ',');) names.push_back(n);
        }
        // Frames: the video's, or the pictures'.
        std::vector<Frame> frames;
        size_t panels = 0;
        auto add = [&](int64_t index, double timeMs, const cv::Mat& picture) {
            cv::Mat grey;
            if (picture.channels() == 1) grey = picture;
            else cv::cvtColor(picture, grey, picture.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
            Frame f;
            f.index = index;
            f.timeMs = timeMs;
            for (const TimecodeReading& r : madoverse::readTimecodes(grey)) {
                if (size_t(r.surface) >= f.codes.size()) {
                    f.codes.resize(size_t(r.surface) + 1);
                    f.found.resize(size_t(r.surface) + 1, false);
                }
                f.codes[size_t(r.surface)] = r.code;
                f.found[size_t(r.surface)] = true;
                panels = std::max(panels, size_t(r.surface) + 1);
            }
            frames.push_back(std::move(f));
        };
        if (!video.empty()) {
            cv::VideoCapture capture(video);
            if (!capture.isOpened()) {
                std::cerr << "madoverse-display-timing: cannot open the video " << video << "\n";
                return 3;
            }
            const double rate = capture.get(cv::CAP_PROP_FPS);
            cv::Mat picture;
            for (int64_t index = 0; capture.read(picture); ++index) {
                double t = capture.get(cv::CAP_PROP_POS_MSEC);
                if (!(t > 0) && rate > 0) t = 1000.0 * double(index) / rate;
                if (t < startS * 1000) continue;
                if (seconds > 0 && t > (startS + seconds) * 1000) break;
                add(index, t, picture);
            }
        } else {
            std::vector<std::filesystem::path> files;
            for (const auto& e : std::filesystem::directory_iterator(images)) {
                std::string ext = e.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") files.push_back(e.path());
            }
            std::sort(files.begin(), files.end());
            for (size_t i = 0; i < files.size(); ++i) {
                const double t = 1000.0 * double(i) / fps;
                if (t < startS * 1000 || (seconds > 0 && t > (startS + seconds) * 1000)) continue;
                const cv::Mat picture = cv::imread(files[i].string(), cv::IMREAD_COLOR);
                if (picture.empty()) throw std::runtime_error("cannot read " + files[i].string());
                add(int64_t(i), t, picture);
            }
        }
        for (size_t i = names.size(); i < panels; ++i) names.push_back(std::to_string(i));
        if (frames.empty() || panels == 0) {
            std::cerr << "madoverse-display-timing: no timecode panel in " << frames.size() << " frames\n";
            return 2;
        }
        const std::string refName = !reference.empty() ? reference : !log.primary.empty() ? log.primary : names.front();
        const auto refIt = std::find(names.begin(), names.end(), refName);
        if (refIt == names.end()) throw std::runtime_error("reference " + refName + " is not one of the surfaces");
        const size_t ref = size_t(refIt - names.begin());

        // Cycles to milliseconds: the log's render times, else the reference's codes over the video's time.
        std::optional<double> msPerCycle;
        {
            std::vector<std::pair<double, double>> points; // time, unwrapped code
            double unwrapped = 0;
            std::optional<uint32_t> last;
            for (const auto& f : frames)
                if (ref < f.codes.size() && f.codes[ref]) {
                    if (last) unwrapped += madoverse::timecodeDifference(*f.codes[ref], *last);
                    last = f.codes[ref];
                    points.emplace_back(f.timeMs, unwrapped);
                }
            if (points.size() >= 2 && points.back().second > points.front().second) {
                double mt = 0, mc = 0, stc = 0, stt = 0;
                for (const auto& [t, c] : points) {
                    mt += t / double(points.size());
                    mc += c / double(points.size());
                }
                for (const auto& [t, c] : points) {
                    stc += (t - mt) * (c - mc);
                    stt += (t - mt) * (t - mt);
                }
                if (stc > 0) msPerCycle = stt / stc;
            }
        }
        // The cycle a code stood for near another cycle (codes wrap every 65536 cycles).
        auto cycleOf = [&](uint32_t code, int64_t near) -> std::optional<int64_t> {
            const auto it = log.cycles.find(code);
            if (it == log.cycles.end()) return std::nullopt;
            int64_t best = it->second.front();
            for (int64_t c : it->second)
                if (std::llabs(c - near) < std::llabs(best - near)) best = c;
            return best;
        };
        int64_t near = log.renderNs.empty() ? 0 : log.renderNs.begin()->first; // the cycle last matched
        // Milliseconds from the picture `cycles` cycles before the one with code `newer` to that one
        // (negative cycles: a later picture, negative milliseconds).
        auto msBack = [&](uint32_t newer, int cycles) -> std::optional<double> {
            if (!log.renderNs.empty())
                if (const auto a = cycleOf(newer, near)) {
                    near = *a;
                    const auto b = log.renderNs.find(*a - cycles);
                    if (b != log.renderNs.end()) return double(log.renderNs.at(*a) - b->second) * 1e-6;
                }
            if (msPerCycle) return cycles * *msPerCycle;
            return std::nullopt;
        };

        std::vector<std::vector<double>> lagCycles(panels), lagMsValues(panels);
        std::vector<double> spreadCycles, spreadMs;
        std::vector<size_t> found(panels, 0), decoded(panels, 0), changes(panels, 0);
        std::vector<std::optional<uint32_t>> previous(panels);
        for (const auto& f : frames) {
            for (size_t s = 0; s < panels; ++s) {
                if (s < f.found.size() && f.found[s]) ++found[s];
                if (s < f.codes.size() && f.codes[s]) {
                    ++decoded[s];
                    if (previous[s] && *previous[s] != *f.codes[s]) ++changes[s];
                    previous[s] = f.codes[s];
                }
            }
            if (ref >= f.codes.size() || !f.codes[ref]) continue;
            const uint32_t r = *f.codes[ref];
            int lo = 0, hi = 0;
            bool all = true;
            for (size_t s = 0; s < panels; ++s) {
                if (s >= f.codes.size() || !f.codes[s]) {
                    all = false;
                    continue;
                }
                // Positive: surface s shows an older picture than the reference.
                const int d = madoverse::timecodeDifference(r, *f.codes[s]);
                lo = std::min(lo, d);
                hi = std::max(hi, d);
                if (s == ref) continue;
                lagCycles[s].push_back(d);
                if (const auto ms = msBack(r, d)) lagMsValues[s].push_back(*ms);
            }
            if (all && panels > 1) {
                // The newest picture on any screen (lo <= 0: a screen ahead of the reference) back to the oldest.
                spreadCycles.push_back(hi - lo);
                if (const auto ms = msBack((r - uint32_t(lo)) & 0xffffu, hi - lo)) spreadMs.push_back(*ms);
            }
        }
        const double spanS = (frames.back().timeMs - frames.front().timeMs) / 1000;
        std::ostringstream summary;
        summary << std::setprecision(6) << "{\n  \"source\": " << quote(!video.empty() ? video : images) << ",\n  \"frames\": " << frames.size()
                << ",\n  \"seconds\": " << spanS << ",\n  \"reference\": " << quote(refName) << ",\n  \"ms_per_cycle\": "
                << (msPerCycle ? std::to_string(*msPerCycle) : std::string("null")) << ",\n  \"timing_source\": "
                << quote(!log.renderNs.empty() ? "timecode_log" : msPerCycle ? "reference_codes_over_video_time" : "none") << ",\n  \"surfaces\": {";
        for (size_t s = 0; s < panels; ++s) {
            summary << (s ? "," : "") << "\n    " << quote(names[s]) << ": {\"panel_found\": " << found[s] << ", \"decoded\": " << decoded[s]
                    << ", \"decoded_rate\": " << (frames.empty() ? 0 : double(decoded[s]) / double(frames.size()))
                    << ", \"new_pictures_per_s\": " << (spanS > 0 ? double(changes[s]) / spanS : 0);
            if (s != ref) summary << ", \"lag_cycles\": " << statsJson(stats(lagCycles[s])) << ", \"lag_ms\": " << statsJson(stats(lagMsValues[s]));
            summary << '}';
        }
        summary << "\n  },\n  \"skew_cycles\": " << statsJson(stats(spreadCycles)) << ",\n  \"skew_ms\": " << statsJson(stats(spreadMs))
                << ",\n  \"note\": \"lag: behind the reference display (the camera sees both at once); skew: the latest minus the earliest screen in one camera frame. "
                   "The reference display's own lag (render to light) is not in these numbers.\"\n}\n";
        std::cout << summary.str();
        if (!outputDir.empty()) {
            std::filesystem::create_directories(outputDir);
            std::ofstream csv(std::filesystem::path(outputDir) / "frames.csv");
            csv << "frame,time_ms";
            for (const auto& n : names) csv << ',' << n;
            csv << '\n' << std::setprecision(10);
            for (const auto& f : frames) {
                csv << f.index << ',' << f.timeMs;
                for (size_t s = 0; s < panels; ++s) {
                    csv << ',';
                    if (s < f.codes.size() && f.codes[s]) csv << *f.codes[s];
                }
                csv << '\n';
            }
            std::ofstream(std::filesystem::path(outputDir) / "summary.json") << summary.str();
        }
        bool any = false;
        for (size_t s = 0; s < panels; ++s) any = any || !lagCycles[s].empty();
        return any || panels == 1 ? 0 : 2;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-display-timing: " << e.what() << "\n";
        return 3;
    }
}
