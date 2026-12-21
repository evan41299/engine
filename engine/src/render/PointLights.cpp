#include "engine/render/PointLights.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

const material::GISurface& EmitterLights::surfaceOf(const std::string& material) {
    CachedSurface& c = surfaces_[material];
    if (const double now = GetTime(); c.at == 0 || now - c.at > 1.0) { // material edits show within a second
        c.surface = materials_.giSurface(material);
        c.at = now;
    }
    return c.surface;
}

const std::vector<PointLight>& EmitterLights::collect(const Scene& scene, float range) {
    lights_.clear();
    const auto& reg = scene.registry();
    const AssetManager& assets = scene.assets();
    if (assets.modelRevision() != boundsRevision_) bounds_.clear(), boundsRevision_ = assets.modelRevision();
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive, Hidden>).each()) {
        if (mr.isStatic) continue;
        const material::GISurface& s = surfaceOf(mr.material);
        const Vector3 radiance = Vector3Scale({s.emissive[0], s.emissive[1], s.emissive[2]}, s.emissiveStrength);
        if (std::max({radiance.x, radiance.y, radiance.z}) < 0.05f) continue;
        const Model* model = assets.get(mr.model);
        if (!model) continue;
        auto [it, fresh] = bounds_.try_emplace(model);
        if (fresh) it->second = GetModelBoundingBox(*model);
        const BoundingBox b = it->second;
        const Matrix world = MatrixMultiply(model->transform, hierarchy::worldMatrix(reg, e));
        Vector3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        for (int i = 0; i < 8; ++i) {
            const Vector3 p = Vector3Transform({i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z}, world);
            mn = Vector3Min(mn, p), mx = Vector3Max(mx, p);
        }
        const Vector3 size = Vector3Subtract(mx, mn);
        const float radius = std::max((size.x + size.y + size.z) / 6.0f, 0.01f);
        lights_.push_back({Vector3Scale(Vector3Add(mn, mx), 0.5f), Vector3Scale(radiance, PI * radius * radius), radius, range});
    }
    // Light components: colour (sRGB) times intensity; flicker wobbles it like a flame; the time-based
    // light functions change it here, the patterns are drawn by the shader.
    const float t = static_cast<float>(GetTime());
    for (auto [e, l] : reg.view<const Light>(entt::exclude<Inactive, Hidden>).each()) {
        lights_.push_back(pointLightOf(l, hierarchy::worldPose(reg, e), static_cast<float>(entt::to_integral(e) % 97u), t));
    }
    return lights_;
}

PointLight pointLightOf(const Light& l, const hierarchy::Pose& pose, float seed, float t) {
    using F = Light::Function;
    const Vector3 c{material::toLinear(l.color.r / 255.0f), material::toLinear(l.color.g / 255.0f), material::toLinear(l.color.b / 255.0f)};
    float k = l.intensity;
    if (l.flicker > 0.0f) {
        const float wobble = 0.5f * std::sin(t * 13.0f + seed) + 0.3f * std::sin(t * 23.7f + seed * 1.7f) + 0.2f * std::sin(t * 7.3f + seed * 0.3f);
        k *= std::max(1.0f + l.flicker * 0.5f * wobble, 0.0f);
    }
    const float speed = l.functionSpeed, amount = std::clamp(l.functionIntensity, 0.0f, 1.0f);
    const auto apply = [&](float f) { k *= 1.0f + (f - 1.0f) * amount; }; // amount 0: steady, 1: the full swing
    if (l.function == F::Pulse) apply(0.5f + 0.5f * std::sin(t * speed * 2.0f * PI));
    if (l.function == F::Strobe) apply(std::fmod(t * speed * 4.0f + seed, 1.0f) < 0.12f ? 1.0f : 0.0f);
    PointLight p{pose.position, Vector3Scale(c, k), std::max(l.radius, 0.01f), std::max(l.range, 0.1f)};
    const bool spot = l.type == Light::Type::Spot || l.function == F::Siren; // a siren is a turning beam
    if (spot) {
        Vector3 dir = Vector3RotateByQuaternion({0, 0, -1}, pose.rotation);
        if (l.function == F::Siren) { // round and round the entity's up axis, level
            const Vector3 up = Vector3RotateByQuaternion({0, 1, 0}, pose.rotation);
            dir = Vector3RotateByAxisAngle(Vector3RotateByQuaternion({0, 0, -1}, pose.rotation), up, t * speed * 2.0f * PI);
        }
        const float outer = std::clamp(l.outerAngle, 1.0f, 89.0f), inner = std::clamp(std::min(l.innerAngle, outer - 0.5f), 0.0f, 89.0f);
        p.direction = Vector3Normalize(dir);
        p.cosInner = std::cos(inner * DEG2RAD), p.cosOuter = std::cos(outer * DEG2RAD);
    }
    if (l.function == F::Blinds || l.function == F::Leaves || l.function == F::Caustics)
        p.pattern = static_cast<int>(l.function) - static_cast<int>(F::Siren), p.patternScale = std::max(l.functionScale, 0.01f), p.patternSpeed = speed, p.patternIntensity = amount;
    return p;
}

void pickPointLights(const std::vector<PointLight>& all, Vector3 eye, std::vector<PointLight>& out) {
    out = all;
    if (out.size() <= static_cast<size_t>(kMaxPointLights)) return;
    const auto score = [eye](const PointLight& l) {
        const float d = Vector3Distance(l.position, eye);
        const float brightness = std::max({l.color.x, l.color.y, l.color.z}) / std::max(d * d, l.radius * l.radius);
        return d > l.range * 1.5f ? brightness * 1e-6f : brightness; // lights whose reach the camera is far outside go last
    };
    std::ranges::nth_element(out, out.begin() + kMaxPointLights, std::ranges::greater{}, score);
    out.resize(kMaxPointLights);
}

} // namespace eng
