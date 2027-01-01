#include "engine/render/ShaderWarmup.hpp"

#include "engine/anim/Animator.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>
#include <raylib.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Effect.hpp"
#include "engine/scene/Particles.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

namespace {

using json = nlohmann::json;

/// Meshes and emitters anywhere in a prefab's JSON: {"MeshRenderer": {"material": ...}}, {"ParticleEmitter": {...}}.
void walk(const json& j, ShaderWarmup& w) {
    if (j.is_object()) {
        if (const auto mr = j.find("MeshRenderer"); mr != j.end() && mr->is_object()) {
            const std::string m = mr->value("material", std::string());
            w.add(m, MaterialVariant::Plain), w.add(m, MaterialVariant::Instanced);
            if (j.contains("Animator")) w.add(m, MaterialVariant::Pieces); // skinned (engine/anim)
        }
        if (const auto pe = j.find("ParticleEmitter"); pe != j.end() && pe->is_object())
            w.add(pe->value("material", std::string(ParticleEmitter::kUnlit)), MaterialVariant::Instanced);
        for (const auto& [k, v] : j.items()) walk(v, w);
    } else if (j.is_array()) {
        for (const json& v : j) walk(v, w);
    }
}

std::string read(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

} // namespace

void ShaderWarmup::add(std::string material, MaterialVariant variant) {
    if (seen_.emplace(material, variant).second) list_.push_back({std::move(material), variant});
}

void ShaderWarmup::clear() {
    list_.clear(), seen_.clear();
    next_ = compiled_ = 0;
}

void ShaderWarmup::gather(const Scene& scene) {
    add("", MaterialVariant::Plain), add("", MaterialVariant::Instanced); // the default (MasterLit)
    const auto& reg = scene.registry();
    for (auto [e, mr] : reg.view<const MeshRenderer>().each()) add(mr.material, MaterialVariant::Plain), add(mr.material, MaterialVariant::Instanced);
    for (auto [e, a, mr] : reg.view<const Animator, const MeshRenderer>().each()) add(mr.material, MaterialVariant::Pieces); // skinned
    for (auto [e, p] : reg.view<const ParticleEmitter>().each()) add(p.material, MaterialVariant::Instanced);
    std::vector<MaterialUse> more;
    for (const auto& sub : scene.subsystems()) sub->materialsUsed(more);
    for (MaterialUse& u : more) add(std::move(u.material), u.variant);
    gatherAssets(scene.assets());
}

void ShaderWarmup::gatherAssets(const AssetManager& assets) {
    for (const std::string_view name : particles::presetNames()) // world.effect("Explosion")
        if (const auto p = particles::preset(name)) add(p->material, MaterialVariant::Instanced);
    if (assets.root().empty()) return;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(assets.root(), std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = it->path().filename().string();
        if (name.ends_with(".prefab.json")) {
            walk(json::parse(read(it->path()), nullptr, false), *this);
        } else if (name.ends_with(Effect::kExtension)) {
            if (const auto fx = Effect::load(it->path()))
                for (const EffectEmitter& e : fx->emitters)
                    if (e.kind == EffectEmitter::Kind::Particles) add(e.particles.material, MaterialVariant::Instanced);
        }
    }
}

bool ShaderWarmup::step(MaterialLibrary& materials, double seconds) {
    const auto start = std::chrono::steady_clock::now();
    do {
        if (done()) return true;
        const MaterialUse& u = list_[next_++];
        compiled_ += materials.warm(u.material, u.variant) ? 1 : 0;
    } while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < seconds);
    return done();
}

void drawLoadingScreen(float progress, std::string_view title, std::string_view detail) {
    const int w = GetScreenWidth(), h = GetScreenHeight();
    ClearBackground({14, 15, 18, 255});
    const int barW = std::min(w * 2 / 3, 640), barH = 6, x = (w - barW) / 2, y = h / 2;
    const int size = std::max(18, h / 36);
    const std::string t(title);
    DrawText(t.c_str(), x, y - size - 14, size, {220, 222, 228, 255});
    DrawRectangle(x, y, barW, barH, {44, 47, 54, 255});
    DrawRectangle(x, y, static_cast<int>(static_cast<float>(barW) * std::clamp(progress, 0.0f, 1.0f)), barH, {120, 170, 255, 255});
    if (!detail.empty()) {
        const std::string d(detail);
        DrawText(d.c_str(), x, y + barH + 12, std::max(12, size * 2 / 3), {120, 124, 134, 255});
    }
}

} // namespace eng
