#include "madoverse/http.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0 // macOS: FD_CLOEXEC is set with fcntl after socket()
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <list>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace madoverse {
namespace {

using Clock = std::chrono::steady_clock;
constexpr size_t kMaxHeaderBytes = 16384, kMaxBodyBytes = 65536;

bool sendAll(int fd, const char* data, size_t size, Clock::time_point deadline) {
    while (size) {
        if (Clock::now() >= deadline) return false;
        const ssize_t sent = ::send(fd, data, size, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent > 0) {
            data += sent;
            size -= size_t(sent);
            continue;
        }
        if (sent < 0 && errno == EINTR) continue;
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            pollfd item{fd, POLLOUT, 0};
            if (remaining > 0 && ::poll(&item, 1, int(std::min<int64_t>(remaining, 100))) >= 0 &&
                !(item.revents & (POLLERR | POLLHUP | POLLNVAL)))
                continue;
        }
        return false;
    }
    return true;
}

const char* reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 410: return "Gone";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Status";
    }
}

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

std::string urlDecode(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
            out += char(std::stoi(text.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else if (text[i] == '+') out += ' ';
        else out += text[i];
    }
    return out;
}

std::string jsonQuote(const std::string& s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
        else out << c;
    }
    out << '"';
    return out.str();
}

struct HttpServer::Impl {
    Handler handler;
    int maxConnections, sendTimeoutMs;
    int listener = -1;
    uint16_t boundPort = 0;
    std::atomic<bool> stopping{false};
    std::thread acceptThread;
    mutable std::mutex mutex;
    HttpStats stats;
    struct Client {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::list<Client> clients;

    Impl(Handler h, int max, int timeout) : handler(std::move(h)), maxConnections(max), sendTimeoutMs(timeout) {
        if (!handler || max < 1 || max > 1024 || timeout < 1) throw std::invalid_argument("invalid HTTP server limits");
    }

    bool respond(int fd, const HttpResponse& r) {
        std::ostringstream head;
        head << "HTTP/1.1 " << r.status << ' ' << reason(r.status)
             << "\r\nConnection: close\r\nCache-Control: no-store, no-cache, must-revalidate\r\nPragma: no-cache\r\n"
                "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nContent-Type: "
             << r.contentType << "\r\nContent-Length: " << r.body.size() << "\r\n";
        for (const auto& [name, value] : r.headers) head << name << ": " << value << "\r\n";
        head << "\r\n";
        const std::string h = head.str();
        const auto deadline = Clock::now() + std::chrono::milliseconds(sendTimeoutMs);
        const bool good = sendAll(fd, h.data(), h.size(), deadline) && sendAll(fd, r.body.data(), r.body.size(), deadline);
        if (!good) {
            std::lock_guard<std::mutex> lock(mutex);
            ++stats.writeFailures;
        }
        return good;
    }

    // Reads the head and (bounded) body within one second; false on timeout, overflow or close.
    bool readRequest(int fd, HttpRequest& request, int& error) {
        std::string data;
        const auto deadline = Clock::now() + std::chrono::milliseconds(1000);
        size_t headEnd = std::string::npos, contentLength = 0;
        while (!stopping && Clock::now() < deadline) {
            if (headEnd != std::string::npos && data.size() >= headEnd + 4 + contentLength) break;
            pollfd p{fd, POLLIN, 0};
            const int ready = ::poll(&p, 1, 50);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || (p.revents & (POLLERR | POLLNVAL))) return false;
            if (!ready) continue;
            char buffer[4096];
            const ssize_t count = ::recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
            if (count <= 0) return false;
            data.append(buffer, size_t(count));
            if (headEnd == std::string::npos) {
                headEnd = data.find("\r\n\r\n");
                if (headEnd == std::string::npos && data.size() > kMaxHeaderBytes) {
                    error = 413;
                    return false;
                }
                if (headEnd != std::string::npos) {
                    std::istringstream lines(data.substr(0, headEnd));
                    std::string line;
                    std::getline(lines, line);
                    std::istringstream first(line);
                    std::string target, version;
                    first >> request.method >> target >> version;
                    if (request.method.empty() || target.empty() || target[0] != '/' || version.rfind("HTTP/1.", 0) != 0) {
                        error = 400;
                        return false;
                    }
                    const auto question = target.find('?');
                    request.path = urlDecode(target.substr(0, question));
                    request.query = question == std::string::npos ? "" : target.substr(question + 1);
                    while (std::getline(lines, line)) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        const auto colon = line.find(':');
                        if (colon == std::string::npos) continue;
                        std::string value = line.substr(colon + 1);
                        value.erase(0, value.find_first_not_of(' '));
                        request.headers[lower(line.substr(0, colon))] = value;
                    }
                    const auto length = request.headers.find("content-length");
                    if (length != request.headers.end()) {
                        try {
                            contentLength = size_t(std::stoull(length->second));
                        } catch (...) {
                            error = 400;
                            return false;
                        }
                        if (contentLength > kMaxBodyBytes) {
                            error = 413;
                            return false;
                        }
                    }
                }
            }
        }
        if (headEnd == std::string::npos || data.size() < headEnd + 4 + contentLength) return false;
        request.body = data.substr(headEnd + 4, contentLength);
        std::istringstream query(request.query);
        std::string token;
        while (std::getline(query, token, '&')) {
            const auto equal = token.find('=');
            if (equal != std::string::npos) request.params[urlDecode(token.substr(0, equal))] = urlDecode(token.substr(equal + 1));
        }
        return true;
    }

    std::string sessionToken;

    // Constant time in the token length: no early exit on the first differing byte.
    static bool sameToken(const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return false;
        unsigned char diff = 0;
        for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
        return diff == 0;
    }

    bool allowedHost(const std::string& host) const {
        const std::string port = std::to_string(boundPort);
        return host == "127.0.0.1:" + port || host == "localhost:" + port;
    }

    void serve(int fd) {
        HttpRequest request;
        int error = 0;
        if (!readRequest(fd, request, error)) {
            if (error) {
                std::lock_guard<std::mutex> lock(mutex);
                ++stats.badRequests;
            }
            if (error) respond(fd, {error, "application/json", "{\"error\":\"bad request\"}", {}});
            return;
        }
        const auto host = request.headers.find("host");
        if (host == request.headers.end() || !allowedHost(host->second)) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                ++stats.hostRejected;
            }
            respond(fd, {403, "application/json", "{\"error\":\"host not allowed\"}", {}});
            return;
        }
        if (request.method != "GET" && request.method != "HEAD") {
            // A browser always sends Origin with these; it must be this server's own origin.
            // Clients that are not browsers send none and are held to the token alone.
            const auto origin = request.headers.find("origin");
            const std::string port = std::to_string(boundPort);
            if (origin != request.headers.end() && origin->second != "http://127.0.0.1:" + port &&
                origin->second != "http://localhost:" + port) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    ++stats.originRejected;
                }
                respond(fd, {403, "application/json", "{\"error\":\"origin not allowed\"}", {}});
                return;
            }
            // The session token is only in pages this server served; another site cannot read it.
            const auto token = request.headers.find("x-madoverse-token");
            if (!sessionToken.empty() && (token == request.headers.end() || !sameToken(token->second, sessionToken))) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    ++stats.tokenRejected;
                }
                respond(fd, {403, "application/json", "{\"error\":\"session token required\"}", {}});
                return;
            }
        }
        HttpResponse response;
        try {
            response = handler(request);
        } catch (const std::exception& e) {
            response = {500, "application/json", "{\"error\":" + jsonQuote(e.what()) + "}", {}};
        }
        if (request.method == "HEAD") response.body.clear();
        respond(fd, response);
        std::lock_guard<std::mutex> lock(mutex);
        ++stats.served;
    }

    void reap() {
        for (auto it = clients.begin(); it != clients.end();) {
            if (*it->done) {
                it->thread.join();
                it = clients.erase(it);
            } else ++it;
        }
    }

    void acceptLoop() {
        while (!stopping) {
            pollfd p{listener, POLLIN, 0};
            if (::poll(&p, 1, 100) <= 0) {
                std::lock_guard<std::mutex> lock(mutex);
                reap();
                continue;
            }
            const int fd = ::accept(listener, nullptr, nullptr);
            if (fd < 0) continue;
            std::lock_guard<std::mutex> lock(mutex);
            reap();
            ++stats.accepted;
            if (int(clients.size()) >= maxConnections) {
                ++stats.overLimit;
                const std::string busy = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
                sendAll(fd, busy.data(), busy.size(), Clock::now() + std::chrono::milliseconds(50));
                ::close(fd);
                continue;
            }
            auto done = std::make_shared<std::atomic<bool>>(false);
            clients.push_back({std::thread([this, fd, done] {
                                   serve(fd);
                                   ::shutdown(fd, SHUT_RDWR);
                                   ::close(fd);
                                   *done = true;
                               }),
                               done});
        }
    }
};

HttpServer::HttpServer(Handler handler, int maxConnections, int sendTimeoutMs)
    : impl_(std::make_unique<Impl>(std::move(handler), maxConnections, sendTimeoutMs)) {}

HttpServer::~HttpServer() { stop(); }

void HttpServer::setSessionToken(std::string token) { impl_->sessionToken = std::move(token); }

void HttpServer::start(uint16_t port) {
    auto& p = *impl_;
    if (p.listener >= 0) throw std::runtime_error("HTTP server already started");
    p.listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (p.listener < 0) throw std::runtime_error("cannot create socket");
#if defined(__APPLE__)
    ::fcntl(p.listener, F_SETFD, FD_CLOEXEC);
#endif
    const int yes = 1;
    ::setsockopt(p.listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // loopback only (SPEC 7.2)
    address.sin_port = htons(port);
    if (::bind(p.listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || ::listen(p.listener, 64) != 0) {
        const std::string message = std::string("cannot listen on 127.0.0.1:") + std::to_string(port) + ": " + std::strerror(errno);
        ::close(p.listener);
        p.listener = -1;
        throw std::runtime_error(message);
    }
    socklen_t length = sizeof(address);
    ::getsockname(p.listener, reinterpret_cast<sockaddr*>(&address), &length);
    p.boundPort = ntohs(address.sin_port);
    p.stopping = false;
    p.acceptThread = std::thread([&p] { p.acceptLoop(); });
}

void HttpServer::stop() {
    auto& p = *impl_;
    p.stopping = true;
    if (p.acceptThread.joinable()) p.acceptThread.join();
    if (p.listener >= 0) {
        ::close(p.listener);
        p.listener = -1;
    }
    std::list<Impl::Client> remaining;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        remaining.swap(p.clients);
    }
    for (auto& c : remaining) c.thread.join();
}

uint16_t HttpServer::port() const { return impl_->boundPort; }

HttpStats HttpServer::stats() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    HttpStats s = impl_->stats;
    s.active = 0;
    for (const auto& c : impl_->clients) s.active += *c.done ? 0 : 1;
    return s;
}

} // namespace madoverse
