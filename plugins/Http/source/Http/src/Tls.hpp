#pragma once
// HTTPS's pieces (Mbed TLS): the library's setup and a self-signed certificate for this machine.
#include <optional>
#include <string>
#include <vector>

namespace eng::http::tls {

[[nodiscard]] constexpr bool available() noexcept {
#ifdef ENGINE_HTTP_TLS
    return true;
#else
    return false;
#endif
}

/// Once, before anything uses Mbed TLS: its locks (our own on Windows) and PSA crypto (TLS 1.3).
bool init();

struct Pem {
    std::string cert, key;
};
/// A certificate for `hosts` (names and IPv4 addresses: "localhost", "192.168.1.20"), valid for two
/// years, signed by its own key (EC P-256). Browsers warn once ("not private") until it's trusted.
[[nodiscard]] std::optional<Pem> selfSigned(const std::vector<std::string>& hosts, std::string* error = nullptr);

} // namespace eng::http::tls
