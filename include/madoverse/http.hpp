#pragma once

// Loopback HTTP/1.1 server for the Window (SPEC 7.2, 13.3, 13.4, F23). One thread per connection
// up to a fixed limit, bounded request size, read and write deadlines, Connection: close.
// Requests whose Host is not this listener, and state-changing requests from another Origin,
// are rejected before any handler runs (DNS rebinding and cross-site requests).
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

struct HttpRequest {
    std::string method, path, query, body;
    std::map<std::string, std::string> headers; // lower-case names
    std::map<std::string, std::string> params;  // decoded query parameters
};

struct HttpResponse {
    int status = 200;
    std::string contentType = "application/json";
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct HttpStats {
    uint64_t accepted = 0, served = 0, overLimit = 0, badRequests = 0, hostRejected = 0, originRejected = 0, tokenRejected = 0, writeFailures = 0;
    int active = 0;
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;
    HttpServer(Handler handler, int maxConnections, int sendTimeoutMs);
    ~HttpServer();
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;
    // State-changing requests (anything but GET/HEAD) must carry this X-Madoverse-Token
    // (SPEC 7.2); empty: no token check. Set before start().
    void setSessionToken(std::string token);
    // Binds 127.0.0.1:port (0 picks a free port) and starts accepting.
    void start(uint16_t port);
    void stop();
    uint16_t port() const;
    HttpStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

std::string urlDecode(const std::string& text);
std::string jsonQuote(const std::string& text);

} // namespace madoverse
