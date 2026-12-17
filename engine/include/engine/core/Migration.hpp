#pragma once
#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

namespace eng {

/// One upgrade of a saved-file format: turns a version `from` document into version `from + 1`.
/// Formats only move forward through these: readers only ever see the current version.
struct Migration {
    int from;
    void (*apply)(nlohmann::json& doc);
};

/// Brings `doc` up to `current` by running each step from its version (`key`, missing = 1) on, so a
/// file from any older engine loads. Throws std::runtime_error for a file from a newer engine or a
/// gap in `steps`. Returns the version the file had.
inline int upgrade(nlohmann::json& doc, std::span<const Migration> steps, int current, const std::string& what,
                   const char* key = "version") {
    const int had = doc.is_object() && doc.contains(key) && doc[key].is_number_integer() ? doc[key].get<int>() : 1;
    if (had > current) throw std::runtime_error(what + " is from a newer engine version (format " + std::to_string(had) + ")");
    for (int v = had; v < current; ++v) {
        const auto step = std::ranges::find(steps, v, &Migration::from);
        if (step == steps.end()) throw std::runtime_error(what + ": no upgrade from format " + std::to_string(v));
        step->apply(doc);
    }
    if (doc.is_object()) doc[key] = current;
    return had;
}

} // namespace eng
