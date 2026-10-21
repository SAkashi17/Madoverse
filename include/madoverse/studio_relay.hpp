#pragma once

// The Window's relay to the Studio (SPEC 7.2): /studio/api/v1/* on the Window's own origin is
// forwarded to the Studio on 127.0.0.1:<studio_port>, on the HTTP worker that received it (never
// the render loop), with the shared secret the Studio wrote ($XDG_RUNTIME_DIR/madoverse/
// studio.secret, 0600, ours) and X-Madoverse-Via: window. Connecting may take 2 s at most; a
// Studio that is down gives 503 and the Window goes on as before.
#include "madoverse/http.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace madoverse {

std::string studioSecretPath(); // $XDG_RUNTIME_DIR/madoverse/studio.secret, else /tmp/madoverse-<uid>/studio.secret

// Jobs that want the user (SPEC 14.1: the window's short notices).
struct StudioAttention {
    std::vector<std::string> ready, decide; // preview_ready and needs_decision job ids
};

struct RelayStats {
    uint64_t requests = 0, unavailable = 0, failures = 0;
};

class StudioRelay {
public:
    explicit StudioRelay(int port, int responseTimeoutMs = 60000);
    // r.path starts with /studio/api/v1/. The Window's own Host/Origin/token checks ran before.
    HttpResponse forward(const HttpRequest& r);
    // GET /studio/api/v1/health with short limits (for the status; call off the render thread).
    bool probe();
    bool available() const { return available_.load(); }
    StudioAttention attention() const;
    int port() const { return port_; }
    RelayStats stats() const;

private:
    int port_, responseTimeoutMs_;
    std::atomic<bool> available_{false};
    std::atomic<uint64_t> requests_{0}, unavailable_{0}, failures_{0};
    mutable std::mutex attentionMutex_;
    StudioAttention attention_;
};

} // namespace madoverse
