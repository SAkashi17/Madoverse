#include "portal/stream.hpp"
#include "timing.hpp"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace portal {
namespace {
using Clock = std::chrono::steady_clock;
bool sendAll(int fd, const void* buffer, std::size_t size, Clock::time_point deadline) {
    auto bytes = static_cast<const char*>(buffer);
    while (size) {
        if (Clock::now() >= deadline) return false;
        auto sent = ::send(fd, bytes, size, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent > 0) { bytes += sent; size -= static_cast<std::size_t>(sent); continue; }
        if (sent < 0 && errno == EINTR) continue;
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (remaining <= 0) return false;
            pollfd item{fd, POLLOUT, 0};
            if (::poll(&item, 1, static_cast<int>(std::min<std::int64_t>(remaining, 100))) >= 0 && !(item.revents & (POLLERR | POLLHUP | POLLNVAL))) continue;
        }
        return false;
    }
    return true;
}
std::string frameHeaders(const FrameResult& result) {
    std::ostringstream out;
    out << "X-Frame-Epoch: " << result.epoch << "\r\n";
    if (result.frame) {
        auto& f = *result.frame;
        out << "X-Surface-Id: " << f.surfaceId << "\r\nX-Frame-Id: " << f.frameId
            << "\r\nX-Render-Started-Ns: " << f.renderStartedNs << "\r\nX-Eye-Sequence: " << f.eyeSequence << "\r\n";
    }
    return out.str();
}
std::map<std::string, std::string> queryParams(const std::string& input) {
    std::map<std::string, std::string> params; std::istringstream query(input); std::string token;
    while (std::getline(query, token, '&')) { auto equal = token.find('='); if (equal != std::string::npos) params[token.substr(0, equal)] = token.substr(equal + 1); }
    return params;
}
std::uint64_t number(const std::string& value, std::uint64_t fallback = 0) {
    if (value.empty()) return fallback;
    if (value.find_first_not_of("0123456789") != std::string::npos) throw std::invalid_argument("invalid number");
    std::size_t parsed = 0; auto n = std::stoull(value, &parsed); if (parsed != value.size()) throw std::invalid_argument("invalid number"); return n;
}
struct SurfaceConnection {
    FramePublisher& publisher;
    std::string id;
    bool registered;
    SurfaceConnection(FramePublisher& p,std::string surface) : publisher(p),id(std::move(surface)),registered(p.openConnection(id)) {}
    ~SurfaceConnection() { if(registered) publisher.closeConnection(id); }
};
}
struct HttpServer::Impl {
    FramePublisher& publisher;
    std::string webRoot, status;
    std::function<void(double,double)> eyeHandler;
    std::function<void(const std::string&,double,double,double)> viewportHandler;
    std::function<void()> trackingResetHandler;
    unsigned maxConnections, sendTimeoutMs;
    std::atomic<bool> stopping{false};
    std::atomic<std::uint64_t> accepted{0}, dropped{0}, writeFailures{0};
    int listener = -1;
    std::uint16_t boundPort = 0;
    std::thread acceptThread;
    mutable std::mutex mutex;
    std::set<int> clients;
    stream_detail::TimingWindow sendTiming;
    struct ClientThread { std::thread thread; std::shared_ptr<std::atomic<bool>> done; };
    std::vector<ClientThread> threads;
    Impl(FramePublisher& p, std::string root, std::string s, unsigned max, unsigned timeout)
        : publisher(p), webRoot(std::move(root)), status(std::move(s)), maxConnections(max), sendTimeoutMs(timeout) {
        if (!max || max > 128 || !timeout) throw std::invalid_argument("invalid HTTP limits");
    }
    void recordWrite(Clock::time_point began,const std::string& id="") {
        double ms=std::chrono::duration<double,std::milli>(Clock::now()-began).count();
        { std::lock_guard<std::mutex> lock(mutex); sendTiming.add(ms); }
        if(!id.empty()) publisher.recordSend(id,ms);
    }
    bool response(int fd, int code, const std::string& type, const void* data, std::size_t bytes, const std::string& extra = "", const std::string& surfaceId="") {
        const char* reason = code == 200 ? "OK" : code == 204 ? "No Content" : code == 404 ? "Not Found" : "Bad Request";
        std::ostringstream headers;
        headers << "HTTP/1.1 " << code << ' ' << reason << "\r\nConnection: close\r\nCache-Control: no-store, no-cache, must-revalidate\r\nPragma: no-cache\r\nX-Content-Type-Options: nosniff\r\nContent-Type: "
            << type << "\r\nContent-Length: " << bytes << "\r\n" << extra << "\r\n";
        auto h = headers.str(); const auto began=Clock::now(); auto deadline = began + std::chrono::milliseconds(sendTimeoutMs);
        bool good = sendAll(fd, h.data(), h.size(), deadline) && sendAll(fd, data, bytes, deadline);
        recordWrite(began,surfaceId);
        if (!good) ++writeFailures;
        return good;
    }
    bool textResponse(int fd, int code, const std::string& text, const std::string& type = "application/json") {
        return response(fd, code, type, text.data(), text.size());
    }
    std::string readRequest(int fd) {
        std::string request; auto deadline = Clock::now() + std::chrono::milliseconds(1000);
        while (!stopping && request.size() < 16384 && Clock::now() < deadline) {
            pollfd p{fd, POLLIN, 0}; int ready = ::poll(&p, 1, 50);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || (p.revents & (POLLERR | POLLNVAL))) return "";
            if (!ready) continue;
            char buffer[2048]; auto count = ::recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
            if (count <= 0) return "";
            request.append(buffer, static_cast<std::size_t>(count));
            if (request.find("\r\n\r\n") != std::string::npos) return request;
        } return "";
    }
    void mjpeg(int fd, const std::string& id) {
        SurfaceConnection connection(publisher,id); if (!connection.registered) { textResponse(fd,404,"{\"error\":\"unknown surface\"}"); return; }
        const std::string head = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=portalframe\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
        if (!sendAll(fd, head.data(), head.size(), Clock::now() + std::chrono::milliseconds(sendTimeoutMs))) return;
        std::uint64_t after = 0; std::string epoch;
        while (!stopping) {
            // Detect a disconnected idle viewer even when publication is paused.
            char peek;
            auto readable = ::recv(fd,&peek,1,MSG_PEEK|MSG_DONTWAIT);
            if (readable == 0 || (readable < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) return;
            auto frame = publisher.latest(id, after, epoch, 100);
            if (!frame.registered) return;
            if (!frame.frame) continue;
            std::ostringstream part;
            part << "--portalframe\r\nContent-Type: image/jpeg\r\nContent-Length: " << frame.frame->jpeg.size() << "\r\n" << frameHeaders(frame) << "\r\n";
            auto header = part.str(); const auto began=Clock::now(); auto deadline = began + std::chrono::milliseconds(sendTimeoutMs);
            bool good=sendAll(fd, header.data(), header.size(), deadline) && sendAll(fd, frame.frame->jpeg.data(), frame.frame->jpeg.size(), deadline) && sendAll(fd, "\r\n", 2, deadline);
            recordWrite(began,id);
            if (!good) { ++writeFailures; return; }
            after = frame.frame->frameId; epoch = frame.epoch;
        }
    }
    void serve(int fd) {
        auto request = readRequest(fd); if (request.empty()) return;
        std::istringstream line(request); std::string method, target, version; line >> method >> target >> version;
        auto question = target.find('?'); auto path = target.substr(0, question);
        auto params = queryParams(question == std::string::npos ? "" : target.substr(question + 1));
        if(path=="/api/v1/tracking/reset") {
            if(method!="POST") { textResponse(fd,400,"{\"error\":\"POST required\"}");return; }
            std::function<void()> handler;
            {std::lock_guard<std::mutex> lock(mutex);handler=trackingResetHandler;}
            if(!handler) {textResponse(fd,400,"{\"error\":\"camera tracking reset unavailable\"}");return;}
            handler();textResponse(fd,200,"{\"accepted\":true}");return;
        }
        const std::string viewportPrefix = "/api/v1/viewport/";
        if (method == "POST" && path.rfind(viewportPrefix,0) == 0) {
            auto id = path.substr(viewportPrefix.size());
            if (!publisher.latest(id).registered) { textResponse(fd,404,"{\"error\":\"unknown surface\"}"); return; }
            std::size_t nw=0,nh=0,nd=0;
            double width=std::stod(params.at("width"),&nw),height=std::stod(params.at("height"),&nh),dpr=std::stod(params.at("dpr"),&nd);
            if (nw != params.at("width").size() || nh != params.at("height").size() || nd != params.at("dpr").size() ||
                !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(dpr) || width <= 0 || height <= 0 || dpr <= 0 || width > 32768 || height > 32768 || dpr > 16) throw std::invalid_argument("invalid viewport");
            std::function<void(const std::string&,double,double,double)> handler;
            { std::lock_guard<std::mutex> lock(mutex); handler=viewportHandler; }
            if (handler) handler(id,width,height,dpr);
            textResponse(fd,200,"{\"calibration_required\":true}"); return;
        }
        if (method == "POST" && path == "/api/v1/eye") {
            std::function<void(double,double)> handler;
            { std::lock_guard<std::mutex> lock(mutex); handler = eyeHandler; }
            if (!handler) { textResponse(fd,400,"{\"error\":\"mouse input disabled\"}"); return; }
            std::size_t nx = 0, ny = 0; double x = std::stod(params.at("x"), &nx), y = std::stod(params.at("y"), &ny);
            if (nx != params.at("x").size() || ny != params.at("y").size() || !std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1 || std::abs(y) > 1) throw std::invalid_argument("invalid mouse position");
            handler(x,y); textResponse(fd,200,"{\"accepted\":true}"); return;
        }
        if (method != "GET") { textResponse(fd,400,"{\"error\":\"GET required\"}"); return; }
        if (path == "/api/v1/surfaces") { textResponse(fd,200,publisher.surfacesJson()); return; }
        if (path == "/api/v1/status") {
            std::string s; { std::lock_guard<std::mutex> lock(mutex); s = status; }
            textResponse(fd,200,s); return;
        }
        if (path == "/api/v1/metrics") {
            std::size_t active; std::string timing;
            { std::lock_guard<std::mutex> lock(mutex); active = clients.size(); timing=sendTiming.json(); }
            std::ostringstream out;
            out << "{\"publisher\":" << publisher.metricsJson() << ",\"http\":{\"active_connections\":" << active
                << ",\"max_connections\":" << maxConnections << ",\"send_timeout_ms\":" << sendTimeoutMs
                << ",\"accepted\":" << accepted << ",\"rejected_connections\":" << dropped << ",\"write_failures\":" << writeFailures
                <<",\"send\":"<<timing<<",\"send_timing_scope\":\"one complete HTTP response or MJPEG JPEG part; includes failed/deadline writes; excludes receive/display\"}}";
            textResponse(fd,200,out.str()); return;
        }
        const std::string prefix = "/api/v1/frame/";
        if (path.rfind(prefix,0) == 0) {
            auto id=path.substr(prefix.size()); SurfaceConnection connection(publisher,id);
            if(!connection.registered) { textResponse(fd,404,"{\"error\":\"unknown surface\"}"); return; }
            auto after = number(params["after"]); auto wait = static_cast<unsigned>(std::min<std::uint64_t>(number(params["wait_ms"]),100));
            auto result = publisher.latest(id,after,params["epoch"],wait);
            if (!result.registered) { textResponse(fd,404,"{\"error\":\"unknown surface\"}"); return; }
            if (!result.frame) response(fd,204,"image/jpeg",nullptr,0,frameHeaders(result),id);
            else response(fd,200,"image/jpeg",result.frame->jpeg.data(),result.frame->jpeg.size(),frameHeaders(result),id);
            return;
        }
        if (path.rfind("/stream/",0) == 0 && path.size() > 14 && path.substr(path.size()-6) == ".mjpeg") {
            mjpeg(fd,path.substr(8,path.size()-14)); return;
        }
        std::string asset;
        if (path.rfind("/view/",0) == 0) {
            if (!publisher.latest(path.substr(6)).registered) { textResponse(fd,404,"{\"error\":\"unknown surface\"}"); return; }
            asset = "index.html";
        } else if (path == "/client.js") asset = "client.js";
        else if (path == "/style.css") asset = "style.css";
        else if (path == "/") {
            textResponse(fd,200,"<!doctype html><meta charset=utf-8><title>Portal</title><h1>Portal</h1><p>Choose a registered surface at /view/ID. <a href=/api/v1/surfaces>Surface list</a></p>","text/html; charset=utf-8"); return;
        }
        if (!asset.empty()) {
            std::ifstream file(webRoot + "/" + asset, std::ios::binary);
            if (!file) { textResponse(fd,404,"{\"error\":\"web assets missing\"}"); return; }
            std::string content((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
            textResponse(fd,200,content,asset == "client.js" ? "text/javascript; charset=utf-8" : asset == "style.css" ? "text/css" : "text/html; charset=utf-8"); return;
        }
        textResponse(fd,404,"{\"error\":\"not found\"}");
    }
    void acceptLoop() {
        while (!stopping) {
            // Completed threads are reaped continuously, so historical clients do
            // not accumulate thread objects or joinable OS resources.
            for (auto i = threads.begin(); i != threads.end();) {
                if (i->done->load()) { i->thread.join(); i = threads.erase(i); } else ++i;
            }
            pollfd p{listener,POLLIN,0}; if (::poll(&p,1,50) <= 0 || !(p.revents & POLLIN)) continue;
            int fd = ::accept(listener,nullptr,nullptr); if (fd < 0) continue;
            bool full;
            { std::lock_guard<std::mutex> lock(mutex); full = clients.size() >= maxConnections; if (!full) clients.insert(fd); }
            if (full) { ++dropped; ::close(fd); continue; }
            // A small send buffer makes low-speed tests exercise backpressure.
            int buffer = 64 * 1024; ::setsockopt(fd,SOL_SOCKET,SO_SNDBUF,&buffer,sizeof(buffer));
            ++accepted; auto done = std::make_shared<std::atomic<bool>>(false);
            threads.push_back({std::thread([this,fd,done] {
                try { serve(fd); } catch (const std::exception&) { textResponse(fd,400,"{\"error\":\"invalid request\"}"); }
                { std::lock_guard<std::mutex> lock(mutex); clients.erase(fd); ::close(fd); }
                done->store(true);
            }),done});
        }
    }
};
HttpServer::HttpServer(FramePublisher& publisher, std::string webRoot, std::string status, unsigned max, unsigned timeout)
    : impl_(new Impl(publisher,std::move(webRoot),std::move(status),max,timeout)) {}
HttpServer::~HttpServer() { stop(); }
void HttpServer::start(std::uint16_t port) {
    if (impl_->listener >= 0) throw std::logic_error("HTTP server already started");
    int fd = ::socket(AF_INET,SOCK_STREAM,0); if (fd < 0) throw std::runtime_error("HTTP socket failed");
    int yes = 1; ::setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = htons(port);
    if (::bind(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address)) || ::listen(fd,16)) { ::close(fd); throw std::runtime_error("HTTP bind/listen failed (loopback port busy?)"); }
    socklen_t size = sizeof(address); ::getsockname(fd,reinterpret_cast<sockaddr*>(&address),&size);
    impl_->boundPort = ntohs(address.sin_port); impl_->listener = fd; impl_->stopping = false;
    impl_->publisher.restartEpochs();
    impl_->acceptThread = std::thread([this] { impl_->acceptLoop(); });
}
void HttpServer::stop() {
    if (impl_->listener < 0) return;
    impl_->stopping = true;
    ::shutdown(impl_->listener,SHUT_RDWR);
    if (impl_->acceptThread.joinable()) impl_->acceptThread.join();
    ::close(impl_->listener); impl_->listener = -1;
    { std::lock_guard<std::mutex> lock(impl_->mutex); for (int fd : impl_->clients) ::shutdown(fd,SHUT_RDWR); }
    for (auto& slot : impl_->threads) if (slot.thread.joinable()) slot.thread.join();
    impl_->threads.clear();
}
std::uint16_t HttpServer::port() const { return impl_->boundPort; }
void HttpServer::setStatusJson(std::string json) { std::lock_guard<std::mutex> lock(impl_->mutex); impl_->status = std::move(json); }
void HttpServer::setEyeHandler(std::function<void(double,double)> handler) { std::lock_guard<std::mutex> lock(impl_->mutex); impl_->eyeHandler = std::move(handler); }
void HttpServer::setViewportHandler(std::function<void(const std::string&,double,double,double)> handler) { std::lock_guard<std::mutex> lock(impl_->mutex); impl_->viewportHandler = std::move(handler); }
void HttpServer::setTrackingResetHandler(std::function<void()> handler) { std::lock_guard<std::mutex> lock(impl_->mutex);impl_->trackingResetHandler=std::move(handler); }
} // namespace portal
