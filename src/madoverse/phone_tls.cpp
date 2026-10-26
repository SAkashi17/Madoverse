// TLS 1.3 for the phone listener with OpenSSL (phone_tls.hpp; docs/dependencies.md).
#include "madoverse/phone_tls.hpp"

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

int64_t msLeft(int64_t deadlineNs) { return (deadlineNs - phoneNowNs()) / 1'000'000; }

void nonBlocking(int fd) { ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK); }

// Waits for what OpenSSL asked for (SSL_ERROR_WANT_READ / WANT_WRITE); false on a socket error.
bool waitFor(int fd, int sslError, int timeoutMs) {
    pollfd p{fd, short(sslError == SSL_ERROR_WANT_WRITE ? POLLOUT : POLLIN), 0};
    const int r = ::poll(&p, 1, std::max(0, timeoutMs));
    if (r < 0) return errno == EINTR;
    return !(p.revents & (POLLERR | POLLNVAL));
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream b;
    b << in.rdbuf();
    return b.str();
}

// Created 0600 (never readable by others), synced, renamed into place.
void writePrivate(const std::string& path, const std::string& data) {
    const std::string temporary = path + ".tmp-" + randomHex(4);
    const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) throw std::runtime_error("cannot write " + temporary + ": " + std::strerror(errno));
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            ::close(fd);
            ::unlink(temporary.c_str());
            throw std::runtime_error("cannot write " + temporary);
        }
        done += size_t(n);
    }
    ::fsync(fd);
    ::close(fd);
    if (::rename(temporary.c_str(), path.c_str()) != 0) {
        ::unlink(temporary.c_str());
        throw std::runtime_error("cannot replace " + path);
    }
}

std::string pem(int (*write)(BIO*, void*), void* object) {
    BIO* bio = BIO_new(BIO_s_mem());
    if (!bio || !write(bio, object)) {
        BIO_free(bio);
        throw std::runtime_error("cannot encode the phone listener's certificate");
    }
    char* data = nullptr;
    const long size = BIO_get_mem_data(bio, &data);
    std::string out(data, size_t(size));
    BIO_free(bio);
    return out;
}
int writeKey(BIO* b, void* k) { return PEM_write_bio_PrivateKey(b, static_cast<EVP_PKEY*>(k), nullptr, nullptr, 0, nullptr, nullptr); }
int writeCertificate(BIO* b, void* x) { return PEM_write_bio_X509(b, static_cast<X509*>(x)); }

std::string fingerprintOf(X509* x) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    if (!X509_digest(x, EVP_sha256(), md, &n)) throw std::runtime_error("cannot hash the certificate");
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (unsigned int i = 0; i < n; ++i) {
        out += digits[md[i] >> 4];
        out += digits[md[i] & 15];
    }
    return out;
}

struct Owned {
    EVP_PKEY* key = nullptr;
    X509* certificate = nullptr;
    ~Owned() {
        EVP_PKEY_free(key);
        X509_free(certificate);
    }
};

// Reads (or makes) the key and certificate; the caller owns them through Owned.
void identity(const std::string& directory, PhoneTlsIdentity& id, Owned& owned) {
    namespace fs = std::filesystem;
    fs::create_directories(directory);
    ::chmod(directory.c_str(), 0700);
    id.directory = directory;
    id.keyPath = (fs::path(directory) / "phone-tls-key.pem").string();
    id.certificatePath = (fs::path(directory) / "phone-tls-cert.pem").string();
    const bool haveKey = fs::exists(id.keyPath), haveCertificate = fs::exists(id.certificatePath);
    if (haveKey != haveCertificate)
        throw std::runtime_error("phone listener: " + (haveKey ? id.certificatePath : id.keyPath) +
                                 " is missing (the paired phones pin the certificate: restore it, or remove both and pair again)");
    if (haveKey) {
        ::chmod(id.keyPath.c_str(), 0600);
        const std::string keyText = readFile(id.keyPath), certificateText = readFile(id.certificatePath);
        BIO* kb = BIO_new_mem_buf(keyText.data(), int(keyText.size()));
        BIO* cb = BIO_new_mem_buf(certificateText.data(), int(certificateText.size()));
        owned.key = PEM_read_bio_PrivateKey(kb, nullptr, nullptr, nullptr);
        owned.certificate = PEM_read_bio_X509(cb, nullptr, nullptr, nullptr);
        BIO_free(kb);
        BIO_free(cb);
        if (!owned.key || !owned.certificate || X509_check_private_key(owned.certificate, owned.key) != 1)
            throw std::runtime_error("phone listener: the key and certificate in " + directory + " cannot be read or do not match");
    } else {
        owned.key = EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256");
        owned.certificate = X509_new();
        if (!owned.key || !owned.certificate) throw std::runtime_error("phone listener: cannot make a key");
        X509* x = owned.certificate;
        X509_set_version(x, 2); // v3
        unsigned char serial[16];
        const std::string r = randomHex(16);
        for (size_t i = 0; i < 16; ++i) serial[i] = static_cast<unsigned char>(std::stoi(r.substr(2 * i, 2), nullptr, 16));
        serial[0] &= 0x7f; // positive
        BIGNUM* bn = BN_bin2bn(serial, sizeof serial, nullptr);
        BN_to_ASN1_INTEGER(bn, X509_get_serialNumber(x));
        BN_free(bn);
        X509_gmtime_adj(X509_getm_notBefore(x), -86400);
        X509_gmtime_adj(X509_getm_notAfter(x), 20L * 365 * 86400); // the phone looks at the hash only
        X509_NAME* name = X509_get_subject_name(x);
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Madoverse phone listener"), -1, -1, 0);
        X509_set_issuer_name(x, name);
        X509_set_pubkey(x, owned.key);
        if (!X509_sign(x, owned.key, EVP_sha256())) throw std::runtime_error("phone listener: cannot sign the certificate");
        writePrivate(id.keyPath, pem(writeKey, owned.key));
        writePrivate(id.certificatePath, pem(writeCertificate, owned.certificate));
        id.created = true;
    }
    id.fingerprint = fingerprintOf(owned.certificate);
}

class TlsStream : public PhoneStream {
public:
    TlsStream(SSL* ssl, int fd) : ssl_(ssl), fd_(fd) {}
    ~TlsStream() override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            SSL_shutdown(ssl_); // best effort, non-blocking
            SSL_free(ssl_);
        }
        ::close(fd_);
    }
    long read(void* data, size_t size, int timeoutMs) override {
        const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
        for (;;) {
            int error;
            {
                // One SSL object is not used by two threads at once: reads and writes take turns.
                std::lock_guard<std::mutex> lock(mutex_);
                size_t got = 0;
                const int r = SSL_read_ex(ssl_, data, size, &got);
                if (r == 1) return long(got);
                error = SSL_get_error(ssl_, r);
                ERR_clear_error();
            }
            if (error == SSL_ERROR_ZERO_RETURN) return 0;
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) return -1;
            const int64_t left = msLeft(deadline);
            if (left <= 0) return -2;
            if (!waitFor(fd_, error, int(std::min<int64_t>(left, 100)))) return -1;
        }
    }
    bool write(const void* data, size_t size, int timeoutMs) override {
        const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
        for (;;) {
            int error;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                size_t written = 0;
                const int r = SSL_write_ex(ssl_, data, size, &written);
                if (r == 1) return true;
                error = SSL_get_error(ssl_, r);
                ERR_clear_error();
            }
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) return false;
            const int64_t left = msLeft(deadline);
            if (left <= 0 || !waitFor(fd_, error, int(std::min<int64_t>(left, 100)))) return false;
        }
    }
    void shutdown() override { ::shutdown(fd_, SHUT_RDWR); }
private:
    SSL* ssl_;
    int fd_;
    std::mutex mutex_;
};

SSL_CTX* context(bool server) {
    SSL_CTX* ctx = SSL_CTX_new(server ? TLS_server_method() : TLS_client_method());
    if (!ctx) throw std::runtime_error("phone listener: cannot make a TLS context");
    // TLS 1.3 only (SPEC 13.6).
    SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_mode(ctx, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    if (server) {
        SSL_CTX_set_num_tickets(ctx, 0);
        SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
    } else SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr); // the fingerprint is checked after the handshake
    return ctx;
}

// Runs SSL_accept / SSL_connect on a non-blocking descriptor until done or the deadline.
bool handshake(SSL* ssl, int fd, bool server, int timeoutMs) {
    const int64_t deadline = phoneNowNs() + int64_t(timeoutMs) * 1'000'000;
    for (;;) {
        const int r = server ? SSL_accept(ssl) : SSL_connect(ssl);
        if (r == 1) return true;
        const int error = SSL_get_error(ssl, r);
        ERR_clear_error();
        if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) return false;
        const int64_t left = msLeft(deadline);
        if (left <= 0 || !waitFor(fd, error, int(std::min<int64_t>(left, 100)))) return false;
    }
}

} // namespace

bool phoneTlsAvailable() { return true; }
std::string phoneTlsLibrary() { return OpenSSL_version(OPENSSL_VERSION); }

PhoneTlsIdentity loadOrCreatePhoneIdentity(const std::string& directory) {
    PhoneTlsIdentity id;
    Owned owned;
    identity(directory, id, owned);
    return id;
}

struct PhoneTlsServer::Impl {
    SSL_CTX* ctx = nullptr;
    ~Impl() { SSL_CTX_free(ctx); }
};

PhoneTlsServer::PhoneTlsServer(const PhoneTlsIdentity& id) : impl_(std::make_unique<Impl>()) {
    PhoneTlsIdentity again;
    Owned owned;
    identity(id.directory, again, owned);
    if (again.fingerprint != id.fingerprint) throw std::runtime_error("phone listener: the certificate changed");
    impl_->ctx = context(true);
    if (SSL_CTX_use_certificate(impl_->ctx, owned.certificate) != 1 || SSL_CTX_use_PrivateKey(impl_->ctx, owned.key) != 1 ||
        SSL_CTX_check_private_key(impl_->ctx) != 1)
        throw std::runtime_error("phone listener: the certificate cannot be used");
}

PhoneTlsServer::~PhoneTlsServer() = default;

std::unique_ptr<PhoneStream> PhoneTlsServer::accept(int fd, int timeoutMs, std::string& error) {
    nonBlocking(fd);
    int yes = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
#ifdef SO_NOSIGPIPE
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
    SSL* ssl = SSL_new(impl_->ctx);
    if (!ssl || SSL_set_fd(ssl, fd) != 1 || !handshake(ssl, fd, true, timeoutMs)) {
        error = "tls_handshake";
        SSL_free(ssl);
        ::close(fd);
        return nullptr;
    }
    return std::make_unique<TlsStream>(ssl, fd);
}

PhoneStreamFactory PhoneTlsServer::factory(int timeoutMs) {
    return [this, timeoutMs](int fd, std::string& error) { return accept(fd, timeoutMs, error); };
}

std::unique_ptr<PhoneStream> connectPhoneTls(const std::string& host, int port, const std::string& fingerprint, int timeoutMs,
                                             std::string& error) {
    if (!isLoopbackAddress(host)) throw std::invalid_argument("the mock phone connects to the loopback interface only");
    return connectPinnedTls(host, port, fingerprint, timeoutMs, error);
}

std::unique_ptr<PhoneStream> connectPinnedTls(const std::string& host, int port, const std::string& fingerprint, int timeoutMs,
                                              std::string& error) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(uint16_t(port));
    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) throw std::invalid_argument("bad address " + host);
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        error = "socket";
        return nullptr;
    }
    nonBlocking(fd);
    int yes = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
#ifdef SO_NOSIGPIPE
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
    int soError = 0;
    socklen_t length = sizeof soError;
    pollfd p{fd, POLLOUT, 0};
    if ((::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 && errno != EINPROGRESS) || ::poll(&p, 1, timeoutMs) != 1 ||
        ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soError, &length) != 0 || soError != 0) {
        ::close(fd);
        error = "connect";
        return nullptr;
    }
    SSL_CTX* ctx = context(false);
    SSL* ssl = SSL_new(ctx);
    SSL_CTX_free(ctx); // the SSL keeps its own reference
    if (!ssl || SSL_set_fd(ssl, fd) != 1 || !handshake(ssl, fd, false, timeoutMs)) {
        error = "tls_handshake";
        SSL_free(ssl);
        ::close(fd);
        return nullptr;
    }
    X509* peer = SSL_get1_peer_certificate(ssl);
    const std::string seen = peer ? fingerprintOf(peer) : std::string();
    X509_free(peer);
    if (!constantTimeEqual(seen, fingerprint)) {
        error = "fingerprint_mismatch";
        SSL_free(ssl);
        ::close(fd);
        return nullptr;
    }
    return std::make_unique<TlsStream>(ssl, fd);
}

} // namespace madoverse
