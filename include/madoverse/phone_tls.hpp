#pragma once

// TLS 1.3 for the phone listener (SPEC 13.6; OpenSSL, the user's decision of 2026-10-23,
// docs/dependencies.md). The Window makes a self-signed certificate (EC P-256) the first time and
// keeps it with its key in the private directory (phone-tls-key.pem 0600, phone-tls-cert.pem);
// the phone pins the SHA-256 of the certificate's DER from the pairing QR code, so it needs no
// trust settings. Built without OpenSSL (phone_tls_stub.cpp), nothing here works and the
// listener stays closed (tls_unavailable).
#include "madoverse/phone_gateway.hpp"

#include <memory>
#include <string>

namespace madoverse {

bool phoneTlsAvailable();
std::string phoneTlsLibrary(); // "OpenSSL 4.0.3 ..." or the reason it is missing

struct PhoneTlsIdentity {
    std::string directory, keyPath, certificatePath;
    std::string fingerprint;  // SHA-256 of the certificate's DER, lower-case hex (the QR code's cert_sha256)
    bool created = false;     // made now (not found)
};
// Reads the key and the certificate from directory, or makes and writes them (the directory 0700,
// the key 0600). A key without its certificate, or files that do not match, are an error (never
// silently replaced: the paired phones pin the certificate).
PhoneTlsIdentity loadOrCreatePhoneIdentity(const std::string& directory);

// The listener's side: a TLS 1.3 (only) server handshake on an accepted descriptor.
class PhoneTlsServer {
public:
    explicit PhoneTlsServer(const PhoneTlsIdentity& identity);
    ~PhoneTlsServer();
    PhoneTlsServer(const PhoneTlsServer&) = delete;
    PhoneTlsServer& operator=(const PhoneTlsServer&) = delete;
    // Takes fd; null (fd closed) when the handshake fails or takes longer than timeoutMs.
    std::unique_ptr<PhoneStream> accept(int fd, int timeoutMs, std::string& error);
    PhoneStreamFactory factory(int timeoutMs = 5000);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A client's side: TLS 1.3 to host:port (IPv4), and the peer's certificate must have this SHA-256 (names,
// dates and chains are not looked at, as on the phone). error "fingerprint_mismatch" when it does not,
// "connect" or "tls_handshake" otherwise. The remote renderer of another Mac (remote_surface.hpp).
std::unique_ptr<PhoneStream> connectPinnedTls(const std::string& host, int port, const std::string& fingerprint, int timeoutMs,
                                              std::string& error);
// The mock phone's side (tests): the same, to the loopback interface only.
std::unique_ptr<PhoneStream> connectPhoneTls(const std::string& host, int port, const std::string& fingerprint, int timeoutMs,
                                             std::string& error);

} // namespace madoverse
