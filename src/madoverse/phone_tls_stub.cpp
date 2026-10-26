// Built without OpenSSL (Ubuntu without libssl-dev; docs/dependencies.md): the phone listener
// cannot open, and says why (tls_unavailable).
#include "madoverse/phone_tls.hpp"

#include <stdexcept>

namespace madoverse {

namespace {
const char* kMissing = "built without OpenSSL (Ubuntu: sudo apt install libssl-dev, then rebuild)";
}

bool phoneTlsAvailable() { return false; }
std::string phoneTlsLibrary() { return kMissing; }

PhoneTlsIdentity loadOrCreatePhoneIdentity(const std::string&) { throw std::runtime_error(std::string("tls_unavailable: ") + kMissing); }

struct PhoneTlsServer::Impl {};
PhoneTlsServer::PhoneTlsServer(const PhoneTlsIdentity&) { throw std::runtime_error(std::string("tls_unavailable: ") + kMissing); }
PhoneTlsServer::~PhoneTlsServer() = default;
std::unique_ptr<PhoneStream> PhoneTlsServer::accept(int, int, std::string& error) {
    error = "tls_unavailable";
    return nullptr;
}
PhoneStreamFactory PhoneTlsServer::factory(int) {
    return [](int, std::string& error) -> std::unique_ptr<PhoneStream> {
        error = "tls_unavailable";
        return nullptr;
    };
}

std::unique_ptr<PhoneStream> connectPhoneTls(const std::string&, int, const std::string&, int, std::string& error) {
    error = "tls_unavailable";
    return nullptr;
}

std::unique_ptr<PhoneStream> connectPinnedTls(const std::string&, int, const std::string&, int, std::string& error) {
    error = "tls_unavailable";
    return nullptr;
}

} // namespace madoverse
