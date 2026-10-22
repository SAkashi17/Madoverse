#include "madoverse/thumbnails.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

extern char** environ;

namespace fs = std::filesystem;

namespace madoverse {
namespace {
std::string readAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}
} // namespace

std::string thumbnailCacheDir() {
    if (const char* x = std::getenv("XDG_CACHE_HOME"); x && *x) return (fs::path(x) / "madoverse" / "thumbnails").string();
    const char* home = std::getenv("HOME");
    const fs::path h = home ? home : "/tmp";
#if defined(__APPLE__)
    return (h / "Library" / "Caches" / "Madoverse" / "thumbnails").string();
#else
    return (h / ".cache" / "madoverse" / "thumbnails").string();
#endif
}

std::string currentExecutable() {
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return "";
    path.resize(std::char_traits<char>::length(path.c_str()));
    std::error_code e;
    const fs::path canonical = fs::canonical(path, e);
    return e ? path : canonical.string();
#else
    std::error_code e;
    const fs::path p = fs::read_symlink("/proc/self/exe", e);
    return e ? "" : p.string();
#endif
}

Thumbnailer::Thumbnailer(std::string executable, std::string screensPath, std::string runtimePath, Vec3 eye, std::string anchorSurfaceId,
                         std::string cacheDir)
    : executable_(std::move(executable)), screensPath_(std::move(screensPath)), runtimePath_(std::move(runtimePath)), anchor_(std::move(anchorSurfaceId)),
      cacheDir_(std::move(cacheDir)), eye_(eye), worker_([this] { work(); }) {}

Thumbnailer::~Thumbnailer() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

Thumbnailer::Result Thumbnailer::get(const std::string& packId, uint64_t version, const std::string& packDir) {
    std::error_code e;
    const auto modified = fs::last_write_time(fs::path(packDir) / "manifest.json", e);
    const long long stamp = e ? 0 : (long long)std::chrono::duration_cast<std::chrono::seconds>(modified.time_since_epoch()).count();
    const std::string key = packId + "-" + std::to_string(version) + "-" + std::to_string(stamp);
    Result r;
    const fs::path file = fs::path(cacheDir_) / (key + ".jpg");
    if (fs::is_regular_file(file, e)) {
        r.jpeg = readAll(file);
        if (!r.jpeg.empty()) {
            r.state = Result::ready;
            return r;
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto f = failed_.find(key); f != failed_.end()) {
        r.state = Result::failed;
        r.error = f->second;
        return r;
    }
    if (!queued_.count(key)) {
        queued_.insert(key);
        queue_.push_back({key, packDir});
        wake_.notify_one();
    }
    r.state = Result::pending;
    return r;
}

void Thumbnailer::work() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            job = queue_.front();
            queue_.pop_front();
        }
        const std::string failure = render(job);
        std::lock_guard<std::mutex> lock(mutex_);
        queued_.erase(job.key);
        if (!failure.empty()) failed_[job.key] = failure;
    }
}

std::string Thumbnailer::render(const Job& job) {
    if (executable_.empty()) return "the Window's executable is unknown";
    std::error_code e;
    fs::create_directories(cacheDir_, e);
    if (e) return "cannot create " + cacheDir_;
    const fs::path work = fs::path(cacheDir_) / (".render-" + job.key);
    fs::remove_all(work, e);
    std::ostringstream eye;
    eye << std::setprecision(10) << eye_.x << ',' << eye_.y << ',' << eye_.z;
    std::vector<std::string> args{executable_, "--render-preview", "--screens", screensPath_, "--pack", job.packDir, "--output", work.string(), "--eye", eye.str()};
    if (!runtimePath_.empty()) {
        args.push_back("--runtime");
        args.push_back(runtimePath_);
    }
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int spawned = posix_spawn(&pid, executable_.c_str(), &files, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&files);
    if (spawned != 0) return "cannot start the preview renderer";
    setpriority(PRIO_PROCESS, id_t(pid), 10); // the Window's own drawing comes first
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    for (;;) {
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) break;
        bool stopping = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping = stop_;
        }
        if (stopping || std::chrono::steady_clock::now() > deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            fs::remove_all(work, e);
            return stopping ? "stopped" : "the preview took longer than 120 s";
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::string failure;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) failure = "the pack could not be rendered (exit " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1) + ")";
    else {
        const cv::Mat image = cv::imread((work / "eye0" / (anchor_ + ".png")).string(), cv::IMREAD_COLOR);
        if (image.empty()) failure = "the preview has no picture of surface " + anchor_;
        else {
            cv::Mat small;
            const int height = std::max(1, int(std::lround(double(kWidth) * image.rows / image.cols)));
            cv::resize(image, small, cv::Size(kWidth, height), 0, 0, cv::INTER_AREA);
            std::vector<uchar> jpeg;
            cv::imencode(".jpg", small, jpeg, {cv::IMWRITE_JPEG_QUALITY, 85});
            const fs::path file = fs::path(cacheDir_) / (job.key + ".jpg"), tmp = fs::path(cacheDir_) / (job.key + ".jpg.tmp");
            std::ofstream(tmp, std::ios::binary).write(reinterpret_cast<const char*>(jpeg.data()), std::streamsize(jpeg.size()));
            fs::rename(tmp, file, e);
            if (e) failure = "cannot write the thumbnail";
        }
    }
    fs::remove_all(work, e);
    return failure;
}

} // namespace madoverse
