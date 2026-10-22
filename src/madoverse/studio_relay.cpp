#include "madoverse/studio_relay.hpp"

#include "madoverse/json.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0 // macOS: FD_CLOEXEC is set with fcntl after socket()
#endif

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr size_t kMaxResponseBytes = 32u << 20; // previews are a few MB at most

struct Fd {
    int fd = -1;
    ~Fd() {
        if (fd >= 0) ::close(fd);
    }
};

// The secret only when the file is ours and private (another user's file is never trusted).
std::string readSecret() {
    const std::string path = studioSecretPath();
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0 || st.st_uid != ::getuid() || (st.st_mode & 077) != 0) return {};
    std::ifstream in(path);
    std::string secret;
    std::getline(in, secret);
    while (!secret.empty() && (secret.back() == '\n' || secret.back() == '\r' || secret.back() == ' ')) secret.pop_back();
    return secret.size() >= 32 ? secret : std::string();
}

struct Reply {
    int status = 0;
    std::string contentType, body;
};

// One HTTP/1.1 exchange with Connection: close. Throws on connect failure ("unavailable") or
// on a broken answer.
Reply exchange(int port, const std::string& request, int connectTimeoutMs, int responseTimeoutMs) {
    Fd s;
    s.fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s.fd < 0) throw std::runtime_error("socket");
#if defined(__APPLE__)
    ::fcntl(s.fd, F_SETFD, FD_CLOEXEC);
#endif
    const int flags = ::fcntl(s.fd, F_GETFL, 0);
    ::fcntl(s.fd, F_SETFL, flags | O_NONBLOCK);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(s.fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        if (errno != EINPROGRESS) throw std::runtime_error("unavailable");
        pollfd p{s.fd, POLLOUT, 0};
        if (::poll(&p, 1, connectTimeoutMs) != 1) throw std::runtime_error("unavailable");
        int err = 0;
        socklen_t len = sizeof err;
        ::getsockopt(s.fd, SOL_SOCKET, SO_ERROR, &err, &len);
        if (err != 0) throw std::runtime_error("unavailable");
    }
    auto waitFor = [&](short events) {
        pollfd p{s.fd, events, 0};
        if (::poll(&p, 1, responseTimeoutMs) != 1) throw std::runtime_error("the Studio did not answer in time");
    };
    for (size_t sent = 0; sent < request.size();) {
        waitFor(POLLOUT);
        const ssize_t n = ::send(s.fd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            throw std::runtime_error("send to the Studio failed");
        }
        sent += size_t(n);
    }
    std::string data;
    char buffer[65536];
    for (;;) {
        waitFor(POLLIN);
        const ssize_t n = ::recv(s.fd, buffer, sizeof buffer, 0);
        if (n == 0) break;
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            throw std::runtime_error("receive from the Studio failed");
        }
        data.append(buffer, size_t(n));
        if (data.size() > kMaxResponseBytes) throw std::runtime_error("the Studio's answer is too large");
    }
    const size_t headerEnd = data.find("\r\n\r\n");
    if (data.rfind("HTTP/1.", 0) != 0 || headerEnd == std::string::npos) throw std::runtime_error("malformed answer from the Studio");
    Reply r;
    r.status = std::atoi(data.c_str() + 9);
    std::istringstream headers(data.substr(0, headerEnd));
    std::string line;
    size_t contentLength = std::string::npos;
    while (std::getline(headers, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = line.substr(0, colon), value = line.substr(colon + 1);
        for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
        while (!value.empty() && value.front() == ' ') value.erase(0, 1);
        if (name == "content-type") r.contentType = value;
        if (name == "content-length") contentLength = std::strtoull(value.c_str(), nullptr, 10);
    }
    r.body = data.substr(headerEnd + 4);
    if (contentLength != std::string::npos && r.body.size() != contentLength) throw std::runtime_error("truncated answer from the Studio");
    if (r.status < 100 || r.status > 599) throw std::runtime_error("malformed status from the Studio");
    return r;
}

HttpResponse jsonError(int status, const std::string& message) { return {status, "application/json", "{\"error\":" + jsonQuote(message) + "}", {}}; }

} // namespace

std::string studioSecretPath() {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (runtime && *runtime) return std::string(runtime) + "/madoverse/studio.secret";
    return "/tmp/madoverse-" + std::to_string(::getuid()) + "/studio.secret";
}

StudioRelay::StudioRelay(int port, int responseTimeoutMs) : port_(port), responseTimeoutMs_(responseTimeoutMs) {}

RelayStats StudioRelay::stats() const { return {requests_.load(), unavailable_.load(), failures_.load()}; }

HttpResponse StudioRelay::forward(const HttpRequest& r) {
    ++requests_;
    if (port_ <= 0) {
        ++unavailable_;
        return jsonError(503, "no Studio is configured (studio_port 0)");
    }
    if (r.method != "GET" && r.method != "POST") return jsonError(405, "method not allowed");
    const std::string secret = readSecret();
    if (secret.empty()) {
        ++unavailable_;
        available_ = false;
        return jsonError(503, "the Studio is not running");
    }
    std::ostringstream req;
    req << r.method << ' ' << r.path << (r.query.empty() ? "" : "?" + r.query) << " HTTP/1.1\r\nHost: 127.0.0.1:" << port_
        << "\r\nX-Madoverse-Relay-Secret: " << secret << "\r\nX-Madoverse-Via: window\r\nContent-Type: application/json\r\nContent-Length: "
        << r.body.size() << "\r\nConnection: close\r\n\r\n"
        << r.body;
    try {
        Reply reply = exchange(port_, req.str(), 2000, responseTimeoutMs_);
        available_ = true;
        return {reply.status, reply.contentType.empty() ? "application/octet-stream" : reply.contentType, std::move(reply.body), {}};
    } catch (const std::exception& e) {
        if (std::string(e.what()) == "unavailable") {
            ++unavailable_;
            available_ = false;
            return jsonError(503, "the Studio is not running");
        }
        ++failures_;
        return jsonError(502, e.what());
    }
}

bool StudioRelay::probe() {
    const std::string secret = port_ > 0 ? readSecret() : std::string();
    bool ok = false;
    if (!secret.empty()) {
        try {
            const std::string req = "GET /studio/api/v1/health HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port_) +
                                    "\r\nX-Madoverse-Relay-Secret: " + secret + "\r\nX-Madoverse-Via: window\r\nConnection: close\r\n\r\n";
            const Reply reply = exchange(port_, req, 1000, 2000);
            ok = reply.status == 200;
            if (ok) {
                // {"attention": {"preview_ready": [...], "needs_decision": [...]}} (older Studios: none).
                StudioAttention a;
                try {
                    const Json body = Json::parse(reply.body);
                    if (const Json* at = body.isObject() ? body.find("attention") : nullptr; at && at->isObject()) {
                        auto ids = [&](const char* key, std::vector<std::string>& out) {
                            if (const Json* v = at->find(key); v && v->isArray())
                                for (const auto& x : v->items())
                                    if (x.isString()) out.push_back(x.string());
                        };
                        ids("preview_ready", a.ready);
                        ids("needs_decision", a.decide);
                    }
                } catch (const std::exception&) {
                }
                std::lock_guard<std::mutex> lock(attentionMutex_);
                attention_ = a;
            }
        } catch (const std::exception&) {
            ok = false;
        }
    }
    available_ = ok;
    return ok;
}

StudioAttention StudioRelay::attention() const {
    std::lock_guard<std::mutex> lock(attentionMutex_);
    return attention_;
}

} // namespace madoverse
