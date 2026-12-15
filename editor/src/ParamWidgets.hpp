#pragma once
#include <string>
#include <unordered_map>
#include <vector>

#include <engine/render/MaterialParams.hpp>

namespace eng {
class AssetManager;
}

/// Editing material / post-effect parameters (uniforms with @range, @color, @enum... annotations).

/// One value with the widget its type and annotations ask for.
/// Returns 0 = untouched, 1 = changing (drag in progress), 2 = finished (save now).
int paramWidget(const eng::material::ParamDesc& d, eng::material::ParamValue& v, eng::AssetManager& assets);

struct ParamEdit {
    bool changed = false;  // overrides changed this frame (upload them)
    bool finished = false; // an edit completed (save now)
};

/// Every visible parameter, grouped by @group; overridden ones highlighted with a Reset button,
/// plus overrides the shader no longer has (removable).
ParamEdit paramList(const std::vector<eng::material::ParamDesc>& params,
                    std::unordered_map<std::string, eng::material::ParamValue>& overrides, eng::AssetManager& assets);
