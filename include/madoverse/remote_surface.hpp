#pragma once

// A stereo-mode surface drawn by another Mac (docs/madoverse/remote-surface.md; the user's decision of
// 2026-10-26): the 2018 MacBook Air beside the MacBook Pro draws the side surface itself. The host Window
// keeps every decision (the phone's eye, the clock, the game, the sound, the library) and sends each
// cycle's immutable view (RemoteViewSample, a few hundred bytes) to the remote renderer; the remote draws
// only its surface with the same renderer from its own copy of the pack and the screens (both checked by
// SHA-256 at hello) and shows it at the cycle's present time T_N = the cycle's start + budget on the host's
// clock, converted with the clock exchange. The host still draws that surface for its own frame sets.
//
// The link is the second listener off the loopback interface (SPEC 13.6's rules): it opens while the
// stereo mode runs with remote_surfaces.enabled and remote_surfaces.interface set, binds only to that
// interface's IPv4 address (the Thunderbolt Bridge, bridge0: the cable to the Air), speaks versioned JSON
// over WebSocket over TLS 1.3 with the phone listener's self-signed certificate (pinned through the pairing
// text), accepts one-time pairing codes and registered remotes only (remote-devices.json), one at a time,
// and carries only the views, the clock exchange, the presented reports and notices. Messages are limited
// in size (16 KiB) and rate; anything unknown or malformed closes the connection. It never reaches the
// loopback API or its session token and carries no pictures.
#include "madoverse/frame.hpp"
#include "madoverse/phone_gateway.hpp"
#include "madoverse/placement_calibration.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

constexpr int kRemoteProtocolVersion = 1;
constexpr const char* kRemotePath = "/remote";
constexpr size_t kRemoteMaxMessageBytes = 16384;
constexpr int kRemoteMaxMessagesPerSecond = 300; // presented reports up to 120 Hz, pings
constexpr size_t kRemoteMaxNodes = 64;           // node transforms, cues, glows each
// WebSocket close codes the remote acts on.
constexpr int kRemoteCloseProtocol = 4000, kRemoteClosePairing = 4001, kRemoteCloseDeviceUnknown = 4002, kRemoteCloseBusy = 4003,
              kRemoteCloseModeClosed = 4004, kRemoteCloseMismatch = 4005;

// ---- The view of one cycle (host -> remote) -----------------------------------------------------
// Exactly what the renderer reads from a ViewFamily for a pack without video, so the remote's picture
// equals the host's (the same doubles: 17 significant digits; nanoseconds as integers).
struct RemoteViewSample {
    uint64_t seq = 0;                 // the host's frame-set number of the cycle
    int64_t presentNs = 0;            // T_N, the host's steady clock
    std::string surface;
    Vec3 eye{};                       // the render eye
    Vec3 edgeDimDirection{};
    double edgeDimStrength = 0;
    std::string packId;
    uint64_t packVersion = 0;
    int64_t motionTimeNs = 0;
    double fade = 1, sceneTurnRad = 0;
    Vec3 sceneTurnPivot{};
    std::vector<std::pair<std::string, portal::Mat4>> nodeTransforms;
    std::vector<EffectCue> cues;
    std::vector<NodeGlow> glows;
    bool glassDropsOn = true;
    double rainScale = 1;
    int64_t timecode = -1;
    RuntimeConfig::Phone::ScreenMarkers screenMarkers;
};
RemoteViewSample remoteViewSample(const ViewFamily& family, const std::string& surfaceId, int64_t presentNs);
// What the remote draws: the sample on its own copy of the host's screens, every surface kept as on the host
// (the screen markers' ids and seams follow the enabled surfaces), the stereo rule, only sample.surface as a
// target, not read back, no set code; surfaceSetGeneration is the remote renderer's own.
ViewFamily remoteViewFamily(const RemoteViewSample& sample, const Screens& screens, uint64_t surfaceSetGeneration);
std::string remoteViewJson(const RemoteViewSample& sample);

// ---- The other messages -------------------------------------------------------------------------
struct RemoteHello {                  // remote -> host, first
    std::string surface;
    std::string deviceToken;          // a registered remote; or
    std::string pairingCode;          // the pairing text's one-time code (registers the remote)
    std::string deviceName, appVersion;
    std::string packId;
    uint64_t packVersion = 0;
    std::string packSha256, screensSha256; // remotePackSha256, sha256File of the screens JSON
    int width = 0, height = 0;        // the surface's output size on the remote
};
struct RemotePing {                   // remote -> host; the host answers with t2 (receipt) and t3 (reply)
    uint64_t seq = 0;
    int64_t t1 = 0;                   // the remote's clock
};
struct RemotePresented {              // remote -> host, per drawn view
    uint64_t seq = 0;
    bool missed = false;              // the view came after its present time: not drawn
    double lateMs = 0;                // shown minus T_N (converted to the remote's clock); negative: early
    double renderMs = 0;              // draw until the GPU finished
};
struct RemoteMessage {
    enum class Type { hello, ping, presented };
    Type type = Type::ping;
    RemoteHello hello;
    RemotePing ping;
    RemotePresented presented;
};
// Strict, like the phone's: unknown keys, wrong types, out-of-range values, texts over 16 KiB throw
// PhoneProtocolError (codes bad_json, bad_version, unknown_type, bad_message).
RemoteMessage parseRemoteMessage(const std::string& text);
std::string remoteHelloJson(const RemoteHello& hello);
std::string remotePingJson(const RemotePing& ping);
std::string remotePresentedJson(const RemotePresented& presented);

// host -> remote: welcome, pong, view, notice, placement.
struct RemoteWelcome {
    std::string deviceId, deviceToken; // the token only right after pairing
    std::string surface;
    double budgetMs = 10;
};
struct RemotePong {
    uint64_t seq = 0;
    int64_t t1 = 0, t2 = 0, t3 = 0;
};
// The pack and screens the remote must have (the host's current ones).
struct RemoteExpected {
    std::string packId;
    uint64_t packVersion = 0;
    std::string packSha256, screensSha256;
};
// The stereo mode's placement calibration (placement_calibration.hpp, SPEC 10.7): each corrected surface's
// correction, which the remote applies to its own copy of the screens (applyPlacement). Sent after the welcome
// and whenever it changes; revision counts the host's placements. No corrections: the screens file as it is.
struct RemotePlacement {
    uint64_t revision = 0;
    std::vector<SurfaceCorrection> surfaces; // surfaceId and correction
};
struct RemoteHostMessage {
    enum class Type { welcome, pong, view, notice, placement };
    Type type = Type::view;
    RemoteWelcome welcome;
    RemotePong pong;
    RemoteViewSample view;
    std::string noticeCode, noticeText;
    // pack_mismatch to a registered remote (2026-10-26, the stages): the pack the host draws now, so the remote
    // can load it from its library and come again (no picture, only its id, version and SHA-256).
    std::optional<RemoteExpected> noticePack;
    RemotePlacement placement;
};
RemoteHostMessage parseRemoteHostMessage(const std::string& text);
std::string remoteWelcomeJson(const RemoteWelcome& welcome);
std::string remotePongJson(const RemotePong& pong);
std::string remotePlacementJson(const RemotePlacement& placement);
std::string remoteNoticeJson(const std::string& code, const RemoteExpected* pack = nullptr);
std::string remoteCodeText(const std::string& code); // the Japanese text of a notice code

// The remote's estimate of the host's clock: offset = host - remote from the exchange with the
// smallest round trip among the last 16 (NTP's formula).
class RemoteClock {
public:
    void add(int64_t t1, int64_t t2, int64_t t3, int64_t t4);
    bool synced() const { return !samples_.empty(); }
    int64_t offsetNs() const;         // add to the remote's clock to get the host's
    int64_t rttNs() const;
    size_t exchanges() const { return count_; }
private:
    struct Sample {
        int64_t offset, rtt;
    };
    std::deque<Sample> samples_;
    size_t count_ = 0;
};

// One SHA-256 of a pack directory: every regular file's relative path and SHA-256, sorted (so a copy
// made with rsync, AirDrop or a USB stick matches, and any changed file does not).
std::string remotePackSha256(const std::string& packDirectory);

// ---- The host's listener -----------------------------------------------------------------------
struct RemoteSurfaceConfig {
    std::string interface;            // remote_surfaces.interface (bound: its IPv4 address only)
    int port = 8768;                  // 0: any free port (tests)
    int64_t pairingTtlNs = 300'000'000'000;
    std::string devicesPath;          // <private dir>/remote-devices.json
    std::string transport = "tls";    // tls | plain_loopback (tests on the loopback interface only)
    std::string fingerprint;          // the certificate's SHA-256 (tls), in the pairing text
    std::string name = "Madoverse";
    std::vector<std::string> surfaces; // the surfaces another Mac may draw
    double budgetMs = 10;             // T_N = the cycle's start + budget
    int64_t helloTimeoutNs = 5'000'000'000;
    int64_t idleTimeoutNs = 5'000'000'000; // the remote pings every second
};
struct RemoteSurfaceStatus {
    bool listening = false;
    std::string address, transport, error, fingerprint;
    int port = 0;
    bool connected = false;
    std::string deviceId, deviceName, appVersion, surface;
    std::string lastClose;            // why the last remote was turned away or closed (never a token or code)
    uint64_t connections = 0, sent = 0, superseded = 0, presented = 0, missed = 0, late = 0, pings = 0;
    double lateP50Ms = 0, lateP95Ms = 0, renderP95Ms = 0; // over the last 600 presented reports
    std::map<std::string, uint64_t> rejected; // reason -> count
    bool pairingActive = false;
    double pairingExpiresInS = 0;
    size_t devices = 0;
};
struct RemotePairingInfo {
    // {"madoverse":"remote-pairing","v":1,"host":...,"port":...,"cert_sha256":...,"code":...,"expires_unix":...,"name":...}
    std::string code, text;
    int64_t expiresNs = 0;
};

class RemoteSurfaceGateway {
public:
    RemoteSurfaceGateway(RemoteSurfaceConfig config, PhoneStreamFactory factory);
    ~RemoteSurfaceGateway();
    RemoteSurfaceGateway(const RemoteSurfaceGateway&) = delete;
    RemoteSurfaceGateway& operator=(const RemoteSurfaceGateway&) = delete;
    // Binds the interface's address and starts accepting; throws with the reason.
    void start();
    void stop();                      // closes the connection (mode_closed) and the listener
    RemoteSurfaceStatus status() const;
    RemotePairingInfo issuePairing();
    std::vector<PhoneDevice> devices() const;
    bool revoke(const std::string& deviceId);
    // The pack and screens a remote must have; a connected remote that no longer matches is closed (4005).
    void setExpected(const RemoteExpected& expected);
    // True while a remote that matches is connected and welcomed for this surface.
    bool ready(const std::string& surfaceId) const;
    // Hands the view to the connection's sender (the newest replaces one not yet sent: superseded).
    void sendView(const RemoteViewSample& view);
    // The surfaces' placement for every remote: sent now to a welcomed one and after each later welcome.
    void setPlacement(const RemotePlacement& placement);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// ---- The remote's side of the link -------------------------------------------------------------
struct RemotePairingText {           // what remote-pairing text the host's POST /api/v1/remote/pairing gave
    std::string host, fingerprint, code, name;
    int port = 0;
};
RemotePairingText parseRemotePairingText(const std::string& text);

class RemoteClient {
public:
    // stream: TLS pinned to the host's certificate (connectPinnedTls), or plain on the loopback interface (tests).
    RemoteClient(std::unique_ptr<PhoneStream> stream, std::string host);
    ~RemoteClient();
    RemoteClient(const RemoteClient&) = delete;
    RemoteClient& operator=(const RemoteClient&) = delete;
    // The WebSocket handshake, hello, and the welcome; nullopt when refused (closeCode(), notice()).
    std::optional<RemoteWelcome> hello(const RemoteHello& hello, int timeoutMs = 5000);
    // After the welcome: a reader thread keeps the newest view and answers nothing itself; pings go
    // out every second (and three at once now, so the clock is synced quickly).
    void start();
    // The newest view not yet taken (older ones were superseded), waiting up to timeoutMs.
    std::optional<RemoteViewSample> takeView(int timeoutMs);
    // The newest placement not yet taken.
    std::optional<RemotePlacement> takePlacement();
    bool sendPresented(const RemotePresented& presented);
    bool closed() const;
    int closeCode() const;
    std::string notice() const;       // the last notice's code
    std::optional<RemoteExpected> noticePack() const; // the host's pack, from the last pack_mismatch notice that named it
    RemoteClock clock() const;
    int64_t localNs(int64_t hostNs) const; // the host's time on this Mac's clock (needs a synced clock)
    uint64_t superseded() const;
    void close();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
