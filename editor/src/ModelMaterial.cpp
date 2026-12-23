#include "ModelMaterial.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <nlohmann/json.hpp>

#include <engine/assets/Gltf.hpp>
#include <engine/core/Platform.hpp>
#include <engine/render/MaterialParams.hpp>

namespace editor {
namespace fs = std::filesystem;

namespace {
float toSrgb(float linear) { return std::pow(std::clamp(linear, 0.0f, 1.0f), 1.0f / 2.2f); } // MasterLit's colours are picked in sRGB
} // namespace

std::string modelMaterial(const fs::path& assetsRoot, std::string_view modelKey) {
    std::string ext = eng::utf8(fs::path(modelKey).extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if ((ext != ".glb" && ext != ".gltf") || modelKey.find(':') != std::string_view::npos) return {};
    const fs::path model = assetsRoot / eng::fromUtf8(modelKey);
    std::string key(modelKey.substr(0, modelKey.size() - ext.size()));
    const std::string stem = key;
    key += eng::material::kInstanceExt;
    std::error_code ec;
    if (fs::exists(assetsRoot / eng::fromUtf8(key), ec)) return key;
    const auto m = eng::gltf::mainMaterial(model, assetsRoot / eng::fromUtf8(stem + "_albedo"));
    if (!m) return {};
    nlohmann::json p{{"baseColor", {toSrgb(m->baseColor[0]), toSrgb(m->baseColor[1]), toSrgb(m->baseColor[2])}},
                     {"metallic", m->metallic}, {"roughness", std::clamp(m->roughness, 0.03f, 1.0f)}};
    if (!m->albedo.empty())
        if (const fs::path rel = fs::relative(m->albedo, assetsRoot, ec); !ec && !rel.empty() && !eng::utf8(rel).starts_with(".."))
            p["useAlbedoMap"] = true, p["mapByUV"] = true, p["albedoMap"] = eng::utf8Generic(rel);
    if (const float glow = std::max({m->emissive[0], m->emissive[1], m->emissive[2]}); glow > 0.0f) {
        p["emissiveColor"] = {toSrgb(m->emissive[0] / glow), toSrgb(m->emissive[1] / glow), toSrgb(m->emissive[2] / glow)};
        p["emissiveStrength"] = glow;
    }
    if (m->doubleSided) p["twoSided"] = true;
    std::ofstream out(assetsRoot / eng::fromUtf8(key), std::ios::binary);
    out << nlohmann::json{{"material", eng::material::kDefaultMaterial}, {"params", p}}.dump(2) << '\n';
    return out ? key : std::string{};
}

} // namespace editor
