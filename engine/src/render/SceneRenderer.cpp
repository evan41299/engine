#include "engine/render/SceneRenderer.hpp"

#include "engine/assets/AssetManager.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

namespace {

// Minimal lit shader: one directional light + ambient. raylib binds mvp/matModel/matNormal,
// texture0 and colDiffuse automatically by name.
constexpr const char* kVert = R"(#version 330
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
uniform mat4 mvp;
uniform mat4 matNormal;
out vec2 fragTexCoord;
out vec3 fragNormal;
void main() {
    fragTexCoord = vertexTexCoord;
    fragNormal = normalize((matNormal * vec4(vertexNormal, 0.0)).xyz);
    gl_Position = mvp * vec4(vertexPosition, 1.0);
})";

constexpr const char* kFrag = R"(#version 330
in vec2 fragTexCoord;
in vec3 fragNormal;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 lightDir;
out vec4 finalColor;
void main() {
    vec4 albedo = texture(texture0, fragTexCoord) * colDiffuse;
    float ndl = max(dot(normalize(fragNormal), -lightDir), 0.0);
    finalColor = vec4(albedo.rgb * (0.3 + 0.7 * ndl), albedo.a);
})";

} // namespace

std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha) {
    const auto& reg = scene.registry();
    std::optional<Camera3D> fallback;
    for (auto [e, cam, t] : reg.view<const CameraComponent, const TransformComponent>().each()) {
        TransformComponent pose = t;
        if (const auto* prev = reg.try_get<PreviousPose>(e)) {
            pose.position = Vector3Lerp(prev->position, t.position, alpha);
            pose.rotation = QuaternionNlerp(prev->rotation, t.rotation, alpha);
        }
        const Camera3D c{pose.position, Vector3Add(pose.position, forwardOf(pose)),
                         Vector3RotateByQuaternion({0, 1, 0}, pose.rotation), cam.fov, CAMERA_PERSPECTIVE};
        if (cam.primary) return c;
        if (!fallback) fallback = c;
    }
    return fallback;
}

SceneRenderer::SceneRenderer() : shader_(LoadShaderFromMemory(kVert, kFrag)) {
    lightDirLoc_ = GetShaderLocation(shader_, "lightDir");
    setLightDirection({-0.4f, -1.0f, -0.3f});
}

SceneRenderer::~SceneRenderer() { UnloadShader(shader_); }

void SceneRenderer::setLightDirection(Vector3 dir) noexcept {
    const Vector3 n = Vector3Normalize(dir);
    SetShaderValue(shader_, lightDirLoc_, &n, SHADER_UNIFORM_VEC3);
}

RenderStats SceneRenderer::draw(const Scene& scene, float alpha) {
    RenderStats stats;
    const auto& reg = scene.registry();
    const auto& assets = scene.assets();

    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>().each()) {
        const Model* src = assets.get(mr.model);
        if (!src) continue;

        TransformComponent pose = t;
        if (const auto* prev = reg.try_get<PreviousPose>(e)) {
            pose.position = Vector3Lerp(prev->position, t.position, alpha);
            pose.rotation = QuaternionNlerp(prev->rotation, t.rotation, alpha);
        }

        // Model is a small POD of pointers: copy it to set a per-draw transform.
        // All scene models share the lit shader, so patching the shared material is intended.
        Model m = *src;
        for (int i = 0; i < m.materialCount; ++i) m.materials[i].shader = shader_;
        m.transform = MatrixMultiply(src->transform, pose.matrix());
        DrawModel(m, Vector3Zero(), 1.0f, mr.tint);
        stats.drawCalls += static_cast<uint32_t>(m.meshCount);
    }
    return stats;
}

} // namespace eng
