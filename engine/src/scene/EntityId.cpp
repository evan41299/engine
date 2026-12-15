#include <charconv>
#include <chrono>
#include <random>

#include "engine/scene/Components.hpp"

namespace eng {

EntityId EntityId::generate() {
    // Per thread (scripts may spawn off the main thread later): seeded from the OS and the clock.
    thread_local std::mt19937_64 rng{std::random_device{}() ^
                                     static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())};
    uint64_t v = 0;
    while (v == 0) v = rng();
    return {v};
}

std::string EntityId::str() const {
    std::string out(16, '0');
    char buf[16];
    const auto [end, ec] = std::to_chars(buf, buf + 16, value, 16);
    std::copy(buf, end, out.end() - (end - buf)); // zero-padded: ids sort and diff as fixed-width text
    return out;
}

std::optional<EntityId> EntityId::parse(std::string_view hex) {
    uint64_t v = 0;
    const auto [end, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), v, 16);
    if (ec != std::errc{} || end != hex.data() + hex.size() || hex.empty() || hex.size() > 16 || v == 0) return std::nullopt;
    return EntityId{v};
}

} // namespace eng
