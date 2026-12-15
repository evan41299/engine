#pragma once
#include <algorithm>

#include <nlohmann/json.hpp>

#include "engine/render/MaterialParams.hpp"

/// JSON form of a material/post parameter value: a number, a bool, [x, y, z(, w)] or a texture key.
namespace eng::material {

[[nodiscard]] inline ParamValue paramFromJson(const nlohmann::json& j) {
    ParamValue v;
    if (j.is_boolean()) {
        v.isBool = true;
        v.v[0] = j.get<bool>() ? 1.0f : 0.0f;
    } else if (j.is_number()) {
        v.v[0] = j.get<float>();
    } else if (j.is_array()) {
        v.count = static_cast<uint8_t>(std::clamp<size_t>(j.size(), 1, 4));
        for (size_t i = 0; i < v.count; ++i) v.v[i] = j[i].is_number() ? j[i].get<float>() : 0.0f;
    } else if (j.is_string()) {
        v.count = 0;
        v.texture = j.get<std::string>();
    }
    return v;
}

[[nodiscard]] inline nlohmann::json paramToJson(const ParamValue& v) {
    if (!v.texture.empty() || v.count == 0) return v.texture;
    if (v.isBool) return v.v[0] != 0.0f;
    if (v.count == 1) return v.v[0];
    return nlohmann::json(std::vector<float>(v.v.begin(), v.v.begin() + v.count));
}

} // namespace eng::material
