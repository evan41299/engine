#include "engine/render/ViewBuffers.hpp"

#include <raymath.h>
#include <rlgl.h>

#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/ShaderBuild.hpp"

namespace eng {

namespace {

// Texture units past raylib's material maps (0..11); 12 is the probe atlas (MaterialLibrary).
constexpr int kAtlasUnit = 12, kNormalUnit = 13;

std::filesystem::file_time_type stampOf(const std::filesystem::path& p) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(p, ec);
    return ec ? std::filesystem::file_time_type{} : t;
}

Vector3 linear(Color c, float k) {
    return {material::toLinear(c.r / 255.0f) * k, material::toLinear(c.g / 255.0f) * k, material::toLinear(c.b / 255.0f) * k};
}

void bindUnit(int unit, unsigned texture) {
    rlActiveTextureSlot(unit);
    if (texture) rlEnableTexture(texture);
    else rlDisableTexture();
    rlActiveTextureSlot(0);
}

} // namespace

ViewBuffers::~ViewBuffers() {
    release();
    if (shader_.id && shader_.id != rlGetShaderIdDefault()) UnloadShader(shader_);
}

void ViewBuffers::release() {
    freeTarget(gbuffer_, true); // the depth belongs to the scene target
    for (unsigned& t : extra_) {
        if (t && half_.id) rlFramebufferAttach(half_.id, 0, RL_ATTACHMENT_COLOR_CHANNEL1 + static_cast<int>(&t - extra_.data()), RL_ATTACHMENT_TEXTURE2D, 0);
        if (t) rlUnloadTexture(t);
        t = 0;
    }
    freeTarget(half_);
    depth_ = 0;
}

bool ViewBuffers::ensure(int w, int h, unsigned depth) {
    if (gbuffer_.id && gbuffer_.texture.width == w && gbuffer_.texture.height == h && depth_ == depth) return true;
    release();
    gbuffer_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, true, depth); // normal + view depth
    half_ = makeTarget(std::max(1, (w + 1) / 2), std::max(1, (h + 1) / 2), PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, false);
    if (half_.id) // irradiance as a + b . n takes three RGBA16F targets (written together: MRT)
        for (size_t i = 0; i < extra_.size(); ++i) {
            extra_[i] = rlLoadTexture(nullptr, half_.texture.width, half_.texture.height, PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, 1);
            rlFramebufferAttach(half_.id, extra_[i], RL_ATTACHMENT_COLOR_CHANNEL1 + static_cast<int>(i), RL_ATTACHMENT_TEXTURE2D, 0);
        }
    if (!gbuffer_.id || !half_.id || !extra_[0] || !extra_[1] || !rlFramebufferComplete(half_.id)) {
        release();
        return false;
    }
    SetTextureFilter(gbuffer_.texture, TEXTURE_FILTER_POINT); // texelFetch only
    SetTextureFilter(half_.texture, TEXTURE_FILTER_POINT);
    depth_ = depth;
    return true;
}

void ViewBuffers::compile() {
    tried_ = true;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto fs = shader::preprocess("engine:shaders/gi_resolve.fs", read, shader::native());
    files_.clear();
    stamps_.clear();
    for (const auto& key : fs.files) {
        files_.push_back(materials_.assets().path(key));
        stamps_.push_back(stampOf(files_.back()));
    }
    if (!fs.problems.empty()) {
        TraceLog(LOG_WARNING, "GI: can't build gi_resolve.fs (missing include?): per-pixel GI");
        return;
    }
    const Shader s = LoadShaderFromMemory(nullptr, fs.code.c_str());
    if (!s.id || s.id == rlGetShaderIdDefault()) {
        TraceLog(LOG_WARNING, "GI: gi_resolve.fs failed to compile (see above)%s", shader_.id ? ": keeping the last one" : ": per-pixel GI");
        return;
    }
    if (shader_.id && shader_.id != rlGetShaderIdDefault()) UnloadShader(shader_);
    shader_ = s;
    const auto at = [&](const char* name) { return GetShaderLocation(shader_, name); };
    locs_ = {at("sceneNormals"), at("swaggiAtlas"), at("fullSize"), at("viewPos"), at("viewForward"), at("viewRight"),
             at("viewUp"), at("ambientSky"), at("ambientGround"), at("giFocus"), at("giIntensity"), at("swaggiLevelCount"), at("swaggiProbeDim"), at("swaggiLevelSpacing"),
             at("swaggiLevelBase"), at("swaggiLatticeOffset"), at("swaggiLevelFade"), at("swaggiNormalBias"), at("swaggiVisMargin")};
}

bool ViewBuffers::resolveGI(const GIFrame& gi, const Environment& env, const Matrix& view, const Matrix& projection, Vector3 eye, Vector3 forward) {
    if (!gi.active() || !gbuffer_.id) return false;
    if (GetTime() >= nextPoll_) { // hot reload with the shader files
        nextPoll_ = GetTime() + 0.5;
        bool changed = !tried_;
        for (size_t i = 0; i < files_.size() && !changed; ++i) changed = stampOf(files_[i]) != stamps_[i];
        if (changed) compile();
    }
    if (!shader_.id) return false;

    const auto set = [&](int loc, const void* v, int type) {
        if (loc >= 0) SetShaderValue(shader_, loc, v, type);
    };
    // Camera basis from the view matrix rows (MatrixLookAt: right, up, back), scaled by the projection's
    // half-fov tangents; the depth terms linearize the depth buffer.
    const Vector3 right = Vector3Scale({view.m0, view.m4, view.m8}, 1.0f / projection.m0);
    const Vector3 up = Vector3Scale({view.m1, view.m5, view.m9}, 1.0f / projection.m5);
    const Vector3 back{view.m2, view.m6, view.m10};
    const Vector2 full{static_cast<float>(gbuffer_.texture.width), static_cast<float>(gbuffer_.texture.height)};
    (void)forward;
    const Vector3 sky = linear(env.ambientSky, env.ambientIntensity), ground = linear(env.ambientGround, env.ambientIntensity);
    const Vector3 fwd = Vector3Negate(back); // the forward the prepass drew with (lit shaders use the same camera)
    set(locs_.normals, &kNormalUnit, SHADER_UNIFORM_INT);
    set(locs_.atlas, &kAtlasUnit, SHADER_UNIFORM_INT);
    set(locs_.viewRight, &right, SHADER_UNIFORM_VEC3);
    set(locs_.viewUp, &up, SHADER_UNIFORM_VEC3);
    set(locs_.fullSize, &full, SHADER_UNIFORM_VEC2);
    set(locs_.viewPos, &eye, SHADER_UNIFORM_VEC3);
    set(locs_.viewForward, &fwd, SHADER_UNIFORM_VEC3);
    set(locs_.sky, &sky, SHADER_UNIFORM_VEC3);
    set(locs_.ground, &ground, SHADER_UNIFORM_VEC3);
    set(locs_.focus, gi.focus.data(), SHADER_UNIFORM_VEC3);
    set(locs_.intensity, &gi.intensity, SHADER_UNIFORM_FLOAT);
    set(locs_.levelCount, &gi.levels.count, SHADER_UNIFORM_INT);
    set(locs_.probeDim, gi.levels.dim, SHADER_UNIFORM_IVEC3);
    if (locs_.spacing >= 0) SetShaderValueV(shader_, locs_.spacing, gi.levels.spacing, SHADER_UNIFORM_FLOAT, SwagGI::MAX_GPU_LEVELS);
    if (locs_.base >= 0) SetShaderValueV(shader_, locs_.base, gi.levels.base, SHADER_UNIFORM_IVEC3, SwagGI::MAX_GPU_LEVELS);
    set(locs_.offset, &gi.levels.offset, SHADER_UNIFORM_FLOAT);
    set(locs_.fade, &gi.levels.fade, SHADER_UNIFORM_FLOAT);
    set(locs_.normalBias, &gi.normalBias, SHADER_UNIFORM_FLOAT);
    set(locs_.visMargin, &gi.visMargin, SHADER_UNIFORM_FLOAT);

    BeginTextureMode(half_);
    rlDisableColorBlend(); // data, not colors to blend
    rlActiveDrawBuffers(3);
    bindUnit(kAtlasUnit, gi.texture);
    bindUnit(kNormalUnit, gbuffer_.texture.id);
    BeginShaderMode(shader_);
    DrawRectangle(0, 0, half_.texture.width, half_.texture.height, WHITE); // every texel: the shader reads gl_FragCoord
    EndShaderMode(); // draws the batch, still unblended into all three
    rlActiveDrawBuffers(1);
    rlEnableColorBlend();
    EndTextureMode();
    return true;
}

} // namespace eng
