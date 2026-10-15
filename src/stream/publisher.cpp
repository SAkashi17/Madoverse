#include "portal/stream.hpp"
#include "timing.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iomanip>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace portal {
namespace {
std::string quote(const std::string& s) {
    std::ostringstream out; out << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 32) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
        else out << c;
    }
    out << '"'; return out.str();
}
struct CpuJob {
    std::uint64_t frameId, renderStartedNs, eyeSequence;
    int width, height;
    std::vector<unsigned char> rgba;
    bool bottomUp;
};
}
struct FramePublisher::Impl {
    struct Surface {
        StreamSurface config;
        std::string epoch;
        std::optional<CpuJob> pending;
        std::shared_ptr<const EncodedFrame> latest;
        std::uint64_t submitted = 0, published = 0, replaced = 0, rejected = 0;
        std::optional<std::uint64_t> highestSubmitted;
        std::uint64_t encodeNs = 0, publishedAtNs = 0;
        std::size_t processingBytes = 0;
        stream_detail::TimingWindow encodeTiming,sendTiming;
    };
    mutable std::mutex mutex;
    mutable std::condition_variable changed;
    std::map<std::string, std::shared_ptr<Surface>> surfaces;
    std::vector<std::string> order;
    std::size_t cursor = 0;
    std::string boot;
    std::uint64_t generation = 0;
    int quality;
    std::size_t maxFrameBytes, maxJpegBytes,maxSurfaces,processingBytes=0;
    struct Connections { std::uint64_t active=0,total=0; };
    std::map<std::string,Connections> connections;
    bool stopping = false;
    std::thread worker;
    Impl(int q, std::size_t cpu, std::size_t jpeg, std::size_t max) : quality(q), maxFrameBytes(cpu), maxJpegBytes(jpeg),maxSurfaces(max) {
        if (q < 1 || q > 100 || !cpu || !jpeg || !max || max>1024) throw std::invalid_argument("invalid JPEG limits");
        std::random_device random;
        std::ostringstream id;
        id << std::hex << random() << random() << std::chrono::steady_clock::now().time_since_epoch().count();
        boot = id.str();
    }
    void run() {
        for (;;) {
            std::shared_ptr<Surface> selected;
            std::optional<CpuJob> job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                changed.wait(lock, [&] {
                    if (stopping) return true;
                    for (auto& entry : surfaces) if (entry.second->pending) return true;
                    return false;
                });
                if (stopping) return;
                for (std::size_t n = 0; n < order.size(); ++n) {
                    auto index = (cursor + n) % order.size();
                    auto surface = surfaces.at(order[index]);
                    if (surface->pending) {
                        selected = surface; job = std::move(surface->pending); surface->pending.reset();
                        processingBytes=selected->processingBytes = job->rgba.size(); cursor = (index + 1) % order.size(); break;
                    }
                }
            }
            if (!job) continue;
            const auto begin = std::chrono::steady_clock::now();
            auto frame = std::make_shared<EncodedFrame>();
            bool good = false;
            try {
                cv::Mat rgba(job->height, job->width, CV_8UC4, job->rgba.data());
                cv::Mat oriented, bgr;
                if (job->bottomUp) cv::flip(rgba, oriented, 0); else oriented = rgba;
                cv::cvtColor(oriented, bgr, cv::COLOR_RGBA2BGR);
                good = cv::imencode(".jpg", bgr, frame->jpeg, {cv::IMWRITE_JPEG_QUALITY, quality}) && frame->jpeg.size() <= maxJpegBytes;
            } catch (const cv::Exception&) { good = false; }
            const auto encodeNs=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count();
            std::lock_guard<std::mutex> lock(mutex);
            processingBytes=selected->processingBytes = 0;
            auto current = surfaces.find(selected->config.id);
            // A removed/recreated surface must never publish an old encode.
            if (current == surfaces.end() || current->second != selected) continue;
            selected->encodeNs=encodeNs; selected->encodeTiming.add(double(encodeNs)/1e6);
            if (!good) { ++selected->rejected; continue; }
            frame->surfaceId = selected->config.id; frame->epoch = selected->epoch;
            frame->frameId = job->frameId; frame->renderStartedNs = job->renderStartedNs;
            frame->eyeSequence = job->eyeSequence; frame->width = job->width; frame->height = job->height;
            selected->latest = frame; ++selected->published;
            selected->publishedAtNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            changed.notify_all();
        }
    }
};
FramePublisher::FramePublisher(std::vector<StreamSurface> surfaces, int quality, std::size_t cpu, std::size_t jpeg, std::size_t max)
    : impl_(new Impl(quality, cpu, jpeg,max)) {
    configure(std::move(surfaces)); impl_->worker = std::thread([this] { impl_->run(); });
}
FramePublisher::~FramePublisher() {
    { std::lock_guard<std::mutex> lock(impl_->mutex); impl_->stopping = true; }
    impl_->changed.notify_all(); if (impl_->worker.joinable()) impl_->worker.join();
}
void FramePublisher::configure(std::vector<StreamSurface> descriptors) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if(descriptors.size()>impl_->maxSurfaces) throw std::invalid_argument("stream surface limit exceeded");
    std::map<std::string, std::shared_ptr<Impl::Surface>> next;
    std::vector<std::string> order;
    for (auto& config : descriptors) {
        if (config.id.empty() || config.id.size() > 64 || config.id == "." || config.id == ".." || config.id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != std::string::npos ||
            config.width <= 0 || config.height <= 0 || next.count(config.id)) throw std::invalid_argument("invalid/duplicate stream surface");
        auto old = impl_->surfaces.find(config.id);
        std::shared_ptr<Impl::Surface> state;
        if (old != impl_->surfaces.end() && old->second->config.width == config.width && old->second->config.height == config.height &&
            old->second->config.enabled == config.enabled && old->second->config.geometryJson == config.geometryJson) state = old->second;
        else {
            state = std::make_shared<Impl::Surface>(); state->config = config;
            state->epoch = impl_->boot + "-" + std::to_string(++impl_->generation);
        }
        order.push_back(config.id); next.emplace(config.id, state);
    }
    // A retired surface may be owned by the active encoder; release any extra
    // pending job immediately to preserve N pending + one active CPU bound.
    for(auto& old:impl_->surfaces) {
        auto retained=next.find(old.first);
        if(retained==next.end()||retained->second!=old.second) old.second->pending.reset();
    }
    for(auto i=impl_->connections.begin();i!=impl_->connections.end();) {
        if(!next.count(i->first)&&i->second.active==0) i=impl_->connections.erase(i); else ++i;
    }
    for(const auto& entry:next) impl_->connections.try_emplace(entry.first);
    impl_->surfaces.swap(next); impl_->order.swap(order); impl_->cursor = 0; impl_->changed.notify_all();
}
bool FramePublisher::submit(const std::string& id, std::uint64_t frameId, std::uint64_t renderNs, std::uint64_t eye,
                            int width, int height, std::vector<unsigned char> rgba, bool bottomUp) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto found = impl_->surfaces.find(id); if (found == impl_->surfaces.end()) return false;
    auto& surface = *found->second;
    if (!surface.config.enabled || width <= 0 || height <= 0 || width != surface.config.width || height != surface.config.height ||
        std::size_t(width) > impl_->maxFrameBytes / 4 / std::size_t(height) || rgba.size() != std::size_t(width) * std::size_t(height) * 4 ||
        (surface.highestSubmitted && frameId <= *surface.highestSubmitted)) { ++surface.rejected; return false; }
    ++surface.submitted; if (surface.pending) ++surface.replaced;
    surface.highestSubmitted = frameId;
    surface.pending = CpuJob{frameId, renderNs, eye, width, height, std::move(rgba), bottomUp};
    impl_->changed.notify_all(); return true;
}
void FramePublisher::restartEpochs() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (auto& entry : impl_->surfaces) {
        auto& state = *entry.second;
        state.epoch = impl_->boot + "-" + std::to_string(++impl_->generation);
        if (state.latest) {
            auto frame = std::make_shared<EncodedFrame>(*state.latest);
            frame->epoch = state.epoch; state.latest = std::move(frame);
        }
    }
    impl_->changed.notify_all();
}
bool FramePublisher::invalidateSurface(const std::string& id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto found = impl_->surfaces.find(id); if (found == impl_->surfaces.end()) return false;
    auto state = std::make_shared<Impl::Surface>(); state->config = found->second->config;
    state->epoch = impl_->boot + "-" + std::to_string(++impl_->generation);
    found->second->pending.reset();
    found->second = std::move(state); impl_->changed.notify_all(); return true;
}
FrameResult FramePublisher::latest(const std::string& id, std::uint64_t after, const std::string& epoch, unsigned waitMs) const {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    auto ready = [&] {
        auto found = impl_->surfaces.find(id);
        return impl_->stopping || found == impl_->surfaces.end() ||
            (found->second->latest && (epoch != found->second->epoch || found->second->latest->frameId > after));
    };
    if (waitMs) impl_->changed.wait_for(lock, std::chrono::milliseconds(std::min(waitMs, 100u)), ready);
    auto found = impl_->surfaces.find(id); if (found == impl_->surfaces.end()) return {};
    FrameResult result{true, found->second->epoch, {}};
    auto frame = found->second->latest;
    if (frame && (epoch != result.epoch || frame->frameId > after)) result.frame = frame;
    return result;
}
std::string FramePublisher::surfacesJson() const {
    std::lock_guard<std::mutex> lock(impl_->mutex); std::ostringstream out;
    out << "{\"connection_scope\":\"active frame GET/long-poll or MJPEG socket; not a persistent browser session\",\"surfaces\":["; bool comma = false;
    for (auto& id : impl_->order) {
        auto& s = *impl_->surfaces.at(id); if (comma) out << ','; comma = true;
        out << "{\"id\":" << quote(id) << ",\"width\":" << s.config.width << ",\"height\":" << s.config.height
            << ",\"enabled\":" << (s.config.enabled ? "true" : "false") << ",\"epoch\":" << quote(s.epoch)
            << ",\"has_frame\":" << (s.latest ? "true" : "false") << ",\"active_connections\":"<<impl_->connections.at(id).active
            <<",\"total_connections\":"<<impl_->connections.at(id).total
            <<",\"connected\":"<<(impl_->connections.at(id).active?"true":"false")<<",\"geometry\":" << s.config.geometryJson << '}';
    } out << "]}"; return out.str();
}
std::string FramePublisher::metricsJson() const {
    std::lock_guard<std::mutex> lock(impl_->mutex); std::ostringstream out;
    std::size_t pendingBytes=0,pendingCount=0;
    for(const auto& entry:impl_->surfaces) if(entry.second->pending) {pendingBytes+=entry.second->pending->rgba.size();++pendingCount;}
    out << "{\"encoder_workers\":1,\"pending_frames_per_surface_limit\":1,\"max_cpu_frame_bytes\":" << impl_->maxFrameBytes
        << ",\"max_jpeg_bytes\":" << impl_->maxJpegBytes << ",\"max_surfaces\":"<<impl_->maxSurfaces
        <<",\"pending_frames\":"<<pendingCount<<",\"pending_bytes\":"<<pendingBytes<<",\"processing_bytes\":"<<impl_->processingBytes
        <<",\"cpu_queue_bytes\":"<<pendingBytes+impl_->processingBytes
        <<",\"cpu_queue_bytes_limit\":"<<(impl_->maxSurfaces+1)*impl_->maxFrameBytes
        <<",\"cpu_queue_scope\":\"owned RGBA pending plus one encoder input; excludes caller buffers and OpenCV scratch\""
        <<",\"jpeg_timing_scope\":\"RGBA orientation/conversion and JPEG encode; excludes queue wait\""
        << ",\"surfaces\":["; bool comma = false;
    for (auto& entry : impl_->surfaces) {
        auto& s = *entry.second; if (comma) out << ','; comma = true;
        out << "{\"id\":" << quote(entry.first) << ",\"epoch\":" << quote(s.epoch) << ",\"submitted\":" << s.submitted
            << ",\"published\":" << s.published << ",\"replaced\":" << s.replaced << ",\"rejected\":" << s.rejected
            << ",\"pending_frames\":" << (s.pending ? 1 : 0) << ",\"pending_bytes\":" << (s.pending ? s.pending->rgba.size() : 0)
            << ",\"processing_bytes\":" << s.processingBytes << ",\"latest_jpeg_bytes\":" << (s.latest ? s.latest->jpeg.size() : 0)
            << ",\"encode_ns\":\"" << s.encodeNs << "\",\"published_at_ns\":\"" << s.publishedAtNs
            << "\",\"jpeg_encode\":"<<s.encodeTiming.json()<<",\"http_send\":"<<s.sendTiming.json()
            <<",\"active_connections\":"<<impl_->connections.at(entry.first).active
            <<",\"total_connections\":"<<impl_->connections.at(entry.first).total<<'}';
    } out << "]}"; return out.str();
}
bool FramePublisher::openConnection(const std::string& id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if(!impl_->surfaces.count(id)) return false;
    auto& connection=impl_->connections.at(id); ++connection.active; ++connection.total; return true;
}
void FramePublisher::closeConnection(const std::string& id) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto found=impl_->connections.find(id);
    if(found==impl_->connections.end()) return;
    if(found->second.active) --found->second.active;
    if(!found->second.active&&!impl_->surfaces.count(id)) impl_->connections.erase(found);
}
void FramePublisher::recordSend(const std::string& id,double milliseconds) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto found=impl_->surfaces.find(id); if(found!=impl_->surfaces.end()) found->second->sendTiming.add(milliseconds);
}
} // namespace portal
