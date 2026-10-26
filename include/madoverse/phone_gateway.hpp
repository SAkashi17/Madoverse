#pragma once

// The stereo mode's phone listener (SPEC 13.6, F60; docs/madoverse/phone-protocol.md).
// The only listener that is not on the loopback interface: it opens while the stereo mode runs with
// phone.enabled and phone.interface set, binds only to that interface's address, speaks versioned
// JSON over WebSocket over TLS 1.3 (self-signed certificate pinned through the pairing QR code),
// accepts one-time pairing codes and registered phones only, one connected at a time, and carries
// only the markers' ids and image corners with the camera intrinsics and capture time, the clock
// exchange, and state and game messages. Messages are limited in size (4 KiB) and rate (120/s);
// anything unknown or malformed closes the connection. It never reaches the loopback API or its
// session token, and receives no camera images.
#include "madoverse/phone_eye.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace madoverse {

constexpr size_t kPhoneMaxMessageBytes = 4096;
constexpr int kPhoneMaxMessagesPerSecond = 120;
constexpr size_t kPhoneMaxMarkers = 24;
constexpr int kPhoneMaxShotsPerSecond = 5;     // more shots in a second are ignored (counted), not a protocol error
constexpr int kPhoneProtocolVersion = 1;
constexpr const char* kPhonePath = "/phone";
// WebSocket close codes the phone acts on (docs/madoverse/phone-gateway.md).
constexpr int kPhoneCloseProtocol = 4000, kPhoneClosePairing = 4001, kPhoneCloseDeviceUnknown = 4002, kPhoneCloseBusy = 4003,
              kPhoneCloseModeClosed = 4004;

// ---- Messages ---------------------------------------------------------------------------------
// code: bad_json | bad_version | unknown_type | bad_message (what the Window tells the phone before closing).
struct PhoneProtocolError : std::runtime_error {
    std::string code;
    PhoneProtocolError(std::string c, const std::string& what) : std::runtime_error(what), code(std::move(c)) {}
};

struct PhoneHello {
    std::string deviceToken;        // a registered phone; or
    std::string pairingCode;        // the QR code's one-time code (registers the phone)
    std::string deviceName, appVersion, dictionary;
    int cameraWidth = 0, cameraHeight = 0; // the sensor image
};
struct PhonePing {
    uint64_t seq = 0;
    int64_t phoneNs = 0;            // t1
    bool haveLast = false;          // the previous pong's receipt on the phone (t4)
    uint64_t lastSeq = 0;
    int64_t lastPhoneRxNs = 0;
};
// The light arrow shot through the phone's sight (the trick-art game's clear: shoot, 2026-10-26).
struct PhoneShoot {
    uint64_t seq = 0;
    int64_t phoneNs = 0;            // when the user shot (the phone's clock, as t_capture_ns)
};
struct PhoneMessage {
    enum class Type { hello, markers, ping, shoot };
    Type type = Type::markers;
    PhoneHello hello;
    PhoneMarkersFrame markers;
    PhonePing ping;
    PhoneShoot shoot;
};
// Strict: unknown keys, wrong types, out-of-range values, more than 24 markers and texts over 4 KiB
// throw PhoneProtocolError.
PhoneMessage parsePhoneMessage(const std::string& text);
// What the phone sends (the mock phone; the iPhone app writes the same).
std::string phoneHelloJson(const PhoneHello& hello);
std::string phoneMarkersJson(const PhoneMarkersFrame& frame);
std::string phonePingJson(const PhonePing& ping);
std::string phoneShootJson(const PhoneShoot& shoot);
// The Window's answer to a shot: {"v":1,"type":"shot","seq":N,"hit":true,"figure_id":ID} (no figure_id on a miss).
// Sent only in answer to a shoot, so a phone that never shoots never sees the type.
std::string phoneShotJson(uint64_t seq, const std::string& figureId);
// What the Window sends.
struct PhonePoseStatus {
    uint64_t seq = 0;               // of the last markers message
    std::string state;              // tracking | phone_stale | phone_lost (outside the range: tracking with reason out_of_range)
    bool ok = false;                // the last markers message gave a usable pose
    std::string reason;             // "" | no_markers | too_few_inliers | residual | distance | ambiguous | out_of_range | gated | ...
    std::string holdReason;         // why the eye is held: no_markers | no_messages | ""
    int markersSeen = 0, markersUsed = 0;
    bool havePose = false;          // rms_px and max_px are sent only with a pose
    double rmsPx = 0, maxPx = 0;
};
std::string phonePoseStatusJson(const PhonePoseStatus& status);
// The pose_status of the eye's status (the phone's guidance).
PhonePoseStatus phonePoseStatus(const PhoneEyeStatus& eye);
std::string phoneNoticeJson(const std::string& code, const std::string& text);
std::string phoneCodeText(const std::string& code); // the Japanese text of a notice code

// ---- Device registry (phone-devices.json, 0600, in the private directory) --------------------
struct PhoneDevice {
    std::string id, name;
    std::string tokenSha256;        // hex; the token itself is never stored
    int64_t registeredUnixS = 0, lastConnectedUnixS = 0;
    bool revoked = false;
};
class PhoneDevices {
public:
    explicit PhoneDevices(std::string path);   // reads the file when it exists (strict), else empty
    const PhoneDevice* findByToken(const std::string& token) const; // not revoked; constant-time over all
    // Registers a phone: a new id and a 256-bit token (returned once, kept only as its hash).
    std::pair<PhoneDevice, std::string> add(const std::string& name, int64_t nowUnixS);
    bool revoke(const std::string& id);
    void touch(const std::string& id, int64_t nowUnixS);
    std::vector<PhoneDevice> list() const { return devices_; }
    const std::string& path() const { return path_; }
    void save() const;                          // atomic, 0600, in a 0700 directory
private:
    std::string path_;
    std::vector<PhoneDevice> devices_;
};

// ---- One-time pairing codes (SPEC 13.6: 128 bits, phone.pairing_code_ttl_s) --------------------
class PhonePairing {
public:
    enum class Check { ok, none, expired, used, wrong };
    std::string issue(int64_t nowNs, int64_t ttlNs); // a new code replaces the previous one
    Check check(const std::string& code, int64_t nowNs) const; // without spending it
    Check redeem(const std::string& code, int64_t nowNs);
    bool active(int64_t nowNs) const { return !code_.empty() && !used_ && nowNs < expiresNs_; }
    int64_t expiresNs() const { return expiresNs_; }
private:
    std::string code_;
    int64_t expiresNs_ = 0;
    bool used_ = false;
};
const char* toString(PhonePairing::Check);

// ---- Helpers ----------------------------------------------------------------------------------
std::string randomHex(size_t bytes);            // the OS's CSPRNG (arc4random_buf, getrandom)
std::string sha256Hex(const std::string& data);
std::string websocketAccept(const std::string& key); // base64(SHA-1(key + GUID)) (RFC 6455 4.2.2)
bool constantTimeEqual(const std::string& a, const std::string& b);
// The IPv4 address of a network interface (getifaddrs); empty when it has none.
std::string interfaceAddress(const std::string& name);
bool isLoopbackAddress(const std::string& address);
int64_t phoneNowNs();                           // steady clock, the Window's clock

// ---- Byte streams: TLS for the phone; plain only on the loopback interface for tests ---------
class PhoneStream {
public:
    virtual ~PhoneStream() = default;
    // Up to size bytes within timeoutMs: > 0 read, 0 the peer closed, -1 error, -2 timeout.
    virtual long read(void* data, size_t size, int timeoutMs) = 0;
    virtual bool write(const void* data, size_t size, int timeoutMs) = 0;
    virtual void shutdown() = 0;                // wakes a blocked read from another thread
};
std::unique_ptr<PhoneStream> plainStream(int fd); // takes the descriptor
// Opens a TCP connection to host:port (the mock phone; loopback addresses only).
std::unique_ptr<PhoneStream> connectPlainLoopback(const std::string& host, int port, int timeoutMs);

// ---- WebSocket (RFC 6455) over a stream: text messages up to 4 KiB, control frames, close ------
class WebSocket {
public:
    enum class Role { server, client };         // a client masks its frames, a server must not
    WebSocket(PhoneStream& stream, Role role) : stream_(stream), role_(role) {}
    enum class Read { message, timeout, closed, error };
    struct Result {
        Read kind = Read::error;
        std::string text;                       // message
        std::string error;                      // error: too_large | bad_frame | binary | unmasked | masked
        int closeCode = 0;
    };
    // The next text message within timeoutMs (pings are answered, pongs ignored).
    Result read(int timeoutMs, size_t maxBytes = kPhoneMaxMessageBytes);
    bool send(const std::string& text, int timeoutMs = 500);
    bool sendFrame(int opcode, const std::string& payload, bool fin = true, int timeoutMs = 500); // tests craft frames
    void close(int code, int timeoutMs = 200);
    // The opening handshake. Server: reads the request (4 KiB, timeoutMs); returns the HTTP status it
    // answered (101 on success; 400, 403 with an Origin, 404 for another path than expectedPath). Client:
    // sends the request.
    int acceptHandshake(int timeoutMs, const std::string& expectedPath = kPhonePath);
    bool clientHandshake(const std::string& host, const std::string& path, int timeoutMs,
                         const std::vector<std::pair<std::string, std::string>>& extraHeaders = {});
private:
    bool fill(int timeoutMs);
    PhoneStream& stream_;
    Role role_;
    std::string buffer_, fragments_;
    bool fragmented_ = false;
    std::atomic<bool> closeSent_{false};
    std::mutex writeMutex_;
};

// ---- The listener ----------------------------------------------------------------------------
struct PhoneGatewayConfig {
    std::string interface;                      // phone.interface (bound: its IPv4 address only)
    int port = 8767;                            // 0: any free port (tests)
    int64_t pairingTtlNs = 300'000'000'000;
    std::string devicesPath;                    // <private dir>/phone-devices.json
    // tls (the phone) | plain_loopback (tests only: refused unless the interface is a loopback one).
    std::string transport = "tls";
    std::string fingerprint;                    // SHA-256 of the certificate's DER (the QR code's cert_sha256; tls)
    std::string name = "Madoverse";             // shown by the phone (the QR code's name)
    std::string dictionary;                     // of markers-stereo.json, sent in welcome
    std::vector<int> markerIds;
    int64_t helloTimeoutNs = 5'000'000'000;
    int64_t idleTimeoutNs = 5'000'000'000;      // the phone pings every second
    int64_t poseStatusIntervalNs = 100'000'000; // pose_status at most 10 Hz
};
// Accepted TLS (or plain) streams from the descriptors the listener accepts; null: the handshake failed.
using PhoneStreamFactory = std::function<std::unique_ptr<PhoneStream>(int fd, std::string& error)>;

struct PhoneGatewayStatus {
    bool listening = false;
    std::string address, transport, error, fingerprint;
    int port = 0;
    bool connected = false;
    std::string deviceId, deviceName;
    int64_t connectedSinceNs = 0;
    bool clockSynced = false;
    std::string clockMethod;                    // round_trip (ping's last_pong) | one_way (the fastest ping's arrival) | ""
    double clockOffsetMs = 0, clockRttMs = 0;
    uint64_t clockExchanges = 0;
    uint64_t connections = 0, messages = 0, markers = 0, pings = 0, clamped = 0;
    uint64_t shots = 0, shotsIgnored = 0;       // shoot messages passed on, and those over kPhoneMaxShotsPerSecond
    std::map<std::string, uint64_t> rejected;   // reason -> count (never a token or code)
    bool pairingActive = false;
    double pairingExpiresInS = 0;
    size_t devices = 0;
};

struct PhonePairingInfo {
    // {"madoverse":"phone-pairing","v":1,"host":...,"port":...,"cert_sha256":...,"code":...,"expires_unix":...,"name":...}
    std::string code, qrText;
    int64_t expiresNs = 0;
};

class PhoneGateway {
public:
    using EventSink = std::function<void(PhoneEvent)>;
    PhoneGateway(PhoneGatewayConfig config, PhoneStreamFactory factory, EventSink sink);
    ~PhoneGateway();
    PhoneGateway(const PhoneGateway&) = delete;
    PhoneGateway& operator=(const PhoneGateway&) = delete;
    // Binds the interface's address and starts accepting; throws with the reason (no such interface,
    // no IPv4 address, a plain transport off the loopback interface, the port in use).
    void start();
    void stop();                                // closes the connection (disconnected) and the listener
    PhoneGatewayStatus status() const;
    PhonePairingInfo issuePairing();
    std::vector<PhoneDevice> devices() const;
    bool revoke(const std::string& deviceId);   // disconnects it when connected
    // To the connected phone (nothing when none). pose_status is sent at most every poseStatusIntervalNs.
    void sendPoseStatus(const PhonePoseStatus& status);
    void sendNotice(const std::string& code, const std::string& text);
    void sendJson(const std::string& json);     // game and cleared (M15)
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
