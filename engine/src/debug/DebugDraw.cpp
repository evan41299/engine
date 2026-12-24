#include "engine/debug/DebugDraw.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cmath>


#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

#if ENG_DEV_TOOLS

void DebugDraw::add(Kind kind, Vector3 a, Vector3 b, float radius, const Style& s, std::string_view text, Quaternion rot) {
    uint16_t channel = 0;
    if (!s.channel.empty()) {
        auto it = std::ranges::find(channels_, s.channel);
        if (it == channels_.end()) {
            channels_.emplace_back(s.channel);
            it = channels_.end() - 1;
        }
        channel = static_cast<uint16_t>(it - channels_.begin() + 1); // index + 1: 0 is "no channel"
    }
    if (shapes_.size() >= kMaxShapes) shapes_.erase(shapes_.begin(), shapes_.begin() + static_cast<std::ptrdiff_t>(kMaxShapes / 4));
    shapes_.push_back({kind, s.onTop, channel, s.color, s.duration, a, b, radius, rot, std::string(text)});
}

void DebugDraw::beginStep(float dt) {
    // A shape whose time had run out by the end of the last tick goes (one-tick shapes: life 0).
    std::erase_if(shapes_, [&](Shape& s) {
        const float had = s.life;
        s.life -= dt;
        return had <= 0.0f;
    });
}

bool DebugDraw::hidden(const Shape& s, std::span<const std::string> hiddenChannels) const {
    return s.channel && std::ranges::find(hiddenChannels, channels_[s.channel - 1]) != hiddenChannels.end();
}

void DebugDraw::draw(std::span<const std::string> hiddenChannels) const {
    if (shapes_.empty()) return;
    for (const bool top : {false, true}) {
        if (top) gfx::flush(), gfx::setDepthTest(false);
        for (const Shape& s : shapes_) {
            if (s.onTop != top || s.kind == Kind::Text || hidden(s, hiddenChannels)) continue;
            switch (s.kind) {
            case Kind::Line: DrawLine3D(s.a, s.b, s.color); break;
            case Kind::Arrow: {
                DrawLine3D(s.a, s.b, s.color);
                const Vector3 d = Vector3Subtract(s.b, s.a);
                const float len = Vector3Length(d);
                if (len < 1e-4f) break;
                const Vector3 dir = Vector3Scale(d, 1.0f / len);
                const float head = std::min(len * 0.25f, 0.35f);
                const Vector3 side = Vector3Normalize(std::fabs(dir.y) < 0.95f ? Vector3CrossProduct(dir, {0, 1, 0}) : Vector3CrossProduct(dir, {1, 0, 0}));
                const Vector3 up = Vector3CrossProduct(side, dir), back = Vector3Subtract(s.b, Vector3Scale(dir, head));
                for (const Vector3 o : {side, Vector3Negate(side), up, Vector3Negate(up)})
                    DrawLine3D(s.b, Vector3Add(back, Vector3Scale(o, head * 0.45f)), s.color);
                break;
            }
            case Kind::Sphere: DrawSphereWires(s.a, s.radius, 8, 12, s.color); break;
            case Kind::Box: {
                gfx::pushMatrix();
                gfx::translate(s.a.x, s.a.y, s.a.z);
                Vector3 axis;
                float angle;
                QuaternionToAxisAngle(s.rotation, &axis, &angle);
                if (angle != 0.0f) gfx::rotate(angle * RAD2DEG, axis.x, axis.y, axis.z);
                DrawCubeWiresV({0, 0, 0}, Vector3Scale(s.b, 2.0f), s.color);
                gfx::popMatrix();
                break;
            }
            case Kind::Point: {
                constexpr float r = 0.08f;
                for (const Vector3 o : {Vector3{r, 0, 0}, Vector3{0, r, 0}, Vector3{0, 0, r}})
                    DrawLine3D(Vector3Subtract(s.a, o), Vector3Add(s.a, o), s.color);
                break;
            }
            case Kind::Text: break;
            }
        }
        if (top) gfx::flush(), gfx::setDepthTest(true);
    }
}

void DebugDraw::drawText(const Camera3D& camera, int w, int h, std::span<const std::string> hiddenChannels) const {
    const Vector3 forward = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    const int size = std::max(10, h / 45);
    for (const Shape& s : shapes_) {
        if (s.kind != Kind::Text || hidden(s, hiddenChannels)) continue;
        if (Vector3DotProduct(Vector3Subtract(s.a, camera.position), forward) <= 0.1f) continue; // behind the camera
        const Vector2 p = GetWorldToScreenEx(s.a, camera, w, h);
        const int x = static_cast<int>(p.x) - MeasureText(s.text.c_str(), size) / 2, y = static_cast<int>(p.y) - size / 2;
        DrawText(s.text.c_str(), x + 1, y + 1, size, {0, 0, 0, 200}); // a shadow: readable on anything
        DrawText(s.text.c_str(), x, y, size, s.color);
    }
}

#endif

void drawCollision(const Scene& scene) {
    const auto& reg = scene.registry();
    for (auto [e, col] : reg.view<const Collider>(entt::exclude<Inactive>).each()) {
        const auto pose = hierarchy::worldPose(reg, e);
        const auto* body = reg.try_get<RigidBody>(e);
        const Color c = col.trigger ? Color{255, 220, 60, 255} : !body || body->type == BodyType::Static ? Color{90, 170, 255, 255} : Color{80, 255, 120, 255};
        const Vector3 s = pose.scale;
        if (col.shape == ColliderShape::Box || col.shape == ColliderShape::Hull) { // a hull: its bounds
            gfx::pushMatrix();
            gfx::translate(pose.position.x, pose.position.y, pose.position.z);
            Vector3 axis;
            float angle;
            QuaternionToAxisAngle(pose.rotation, &axis, &angle);
            if (angle != 0.0f) gfx::rotate(angle * RAD2DEG, axis.x, axis.y, axis.z);
            DrawCubeWiresV({0, 0, 0}, Vector3Scale(Vector3Multiply(col.halfExtents, s), 2.0f), c);
            gfx::popMatrix();
        } else if (col.shape == ColliderShape::Capsule) { // as Scene and PhysicsWorld build it
            const float r = col.radius * std::max(s.x, s.z), half = std::max(col.halfExtents.y * s.y - r, 0.001f);
            const Vector3 up = Vector3RotateByQuaternion({0, half, 0}, pose.rotation);
            DrawCapsuleWires(Vector3Subtract(pose.position, up), Vector3Add(pose.position, up), r, 8, 4, c);
        } else {
            DrawSphereWires(pose.position, col.radius * std::max({s.x, s.y, s.z}), 8, 12, c);
        }
    }
}

} // namespace eng
