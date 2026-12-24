#include "engine/render/ViewBuffers.hpp"

#include <optional>
#include <string>

#include <raymath.h>
#include <rlgl.h>

#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/ShaderBuild.hpp"

namespace eng {

namespace {

// Texture units past raylib's material maps (0..11); 12 is the probe atlas (MaterialLibrary).
constexpr int kAtlasUnit = 12, kNormalUnit = 13, kRawAOUnit = 15;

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
    for (Shader* s : {&shader_, &gtao_.shader, &blur_.shader})
        if (s->id && s->id != rlGetShaderIdDefault()) UnloadShader(*s);
}

void ViewBuffers::release() {
    freeTarget(gbuffer_, true); // the depth belongs to the scene target
    for (unsigned& t : extra_) {
        if (t && half_.id) rlFramebufferAttach(half_.id, 0, RL_ATTACHMENT_COLOR_CHANNEL1 + static_cast<int>(&t - extra_.data()), RL_ATTACHMENT_TEXTURE2D, 0);
        if (t) rlUnloadTexture(t);
        t = 0;
    }
    freeTarget(half_);
    freeTarget(aoRaw_);
    freeTarget(ao_);
    depth_ = 0;
}

bool ViewBuffers::ensure(int w, int h, unsigned depth) {
    if (gbuffer_.id && gbuffer_.texture.width == w && gbuffer_.texture.height == h && depth_ == depth) return true;
    release();
    // normal + view depth. 32-bit floats: a half float's 11 bits of depth step every few mm at 10 m, which
    // contact shadows and GI rebuild positions from, so a flat floor grew view-dependent blotches.
    gbuffer_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, true, depth);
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

void ViewBuffers::build(Pass& pass, const char* swaggiFile) {
    pass.tried = true;
    const std::string key = std::string("swaggi:") + swaggiFile;
    // SwaGI's shaders mark where their G-buffer decode goes with a comment; ours goes there instead.
    const shader::Reader read = [&](const std::string& k) -> std::optional<std::string> {
        auto text = materials_.read(k);
        if (text && k == key) {
            const std::string mark = "//#include \"swaggi_gbuf_common.glsl\"";
            if (const size_t at = text->find(mark); at != std::string::npos)
                text->replace(at, mark.size(), "#include \"engine:shaders/include/gtao_gbuffer.glsl\"");
        }
        return text;
    };
    const auto built = shader::preprocess(key, read, shader::native());
    pass.files.clear();
    pass.stamps.clear();
    for (const auto& k : built.files) {
        pass.files.push_back(materials_.assets().path(k));
        pass.stamps.push_back(stampOf(pass.files.back()));
    }
    const Shader s = built.problems.empty() ? LoadShaderFromMemory(nullptr, built.code.c_str()) : Shader{};
    if (!s.id || s.id == rlGetShaderIdDefault()) {
        TraceLog(LOG_WARNING, "AO: %s failed to build%s", swaggiFile, pass.shader.id ? ": keeping the last one" : ": no contact shadows");
        return;
    }
    if (pass.shader.id && pass.shader.id != rlGetShaderIdDefault()) UnloadShader(pass.shader);
    pass.shader = s;
    pass.shader.locs[SHADER_LOC_MAP_DIFFUSE] = -1; // raylib's batch would point texture0 at unit 0 (its white texture)
}

bool ViewBuffers::ready(Pass& pass, const char* swaggiFile) {
    bool changed = !pass.tried;
    for (size_t i = 0; i < pass.files.size() && !changed; ++i) changed = stampOf(pass.files[i]) != pass.stamps[i];
    if (changed) build(pass, swaggiFile);
    return pass.shader.id != 0;
}

bool ViewBuffers::resolveContactShadows(const SwagGI::AOSettings& a, const Matrix& view, const Matrix& projection) {
    if (!a.enabled || !gbuffer_.id) return false;
    if (GetTime() >= nextAOPoll_ || !gtao_.tried) {
        nextAOPoll_ = GetTime() + 0.5;
        ready(gtao_, "swaggi_gtao.fs");
        ready(blur_, "swaggi_ao_blur.fs");
    }
    if (!gtao_.shader.id || !blur_.shader.id) return false;

    const int scale = a.halfRes ? 2 : 1;
    const int w = (gbuffer_.texture.width + scale - 1) / scale, h = (gbuffer_.texture.height + scale - 1) / scale;
    if (!ao_.id || ao_.texture.width != w || ao_.texture.height != h) {
        freeTarget(aoRaw_);
        freeTarget(ao_);
        aoRaw_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, false);
        ao_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, false);
        if (!aoRaw_.id || !ao_.id) {
            freeTarget(aoRaw_);
            freeTarget(ao_);
            return false;
        }
        SetTextureFilter(aoRaw_.texture, TEXTURE_FILTER_POINT);
        SetTextureFilter(ao_.texture, TEXTURE_FILTER_POINT);
    }
    aoScale_ = scale;
    aoMultiBounce_ = a.multiBounce;

    const auto set = [](const Shader& s, const char* name, const void* v, int type) {
        if (const int loc = GetShaderLocation(s, name); loc >= 0) SetShaderValue(s, loc, v, type);
    };
    const float tanHalfFovY = 1.0f / projection.m5, aspect = projection.m5 / projection.m0;
    const Shader& g = gtao_.shader;
    set(g, "texture0", &kNormalUnit, SHADER_UNIFORM_INT);
    if (const int loc = GetShaderLocation(g, "matView"); loc >= 0) SetShaderValueMatrix(g, loc, view);
    set(g, "scale", &scale, SHADER_UNIFORM_INT);
    set(g, "tanHalfFovY", &tanHalfFovY, SHADER_UNIFORM_FLOAT);
    set(g, "aspect", &aspect, SHADER_UNIFORM_FLOAT);
    set(g, "aoRadius", &a.radius, SHADER_UNIFORM_FLOAT);
    set(g, "aoFalloff", &a.falloff, SHADER_UNIFORM_FLOAT);
    set(g, "aoSlices", &a.slices, SHADER_UNIFORM_INT);
    set(g, "aoSteps", &a.steps, SHADER_UNIFORM_INT);
    set(g, "aoStrength", &a.strength, SHADER_UNIFORM_FLOAT);
    set(g, "aoPower", &a.power, SHADER_UNIFORM_FLOAT);
    set(g, "aoMaxScreenRadius", &a.maxScreenRadius, SHADER_UNIFORM_FLOAT);
    set(g, "aoMaxDepth", &a.maxDepth, SHADER_UNIFORM_FLOAT);
    const Shader& b = blur_.shader;
    set(b, "texture0", &kRawAOUnit, SHADER_UNIFORM_INT);
    set(b, "texture1", &kNormalUnit, SHADER_UNIFORM_INT);
    set(b, "scale", &scale, SHADER_UNIFORM_INT);
    set(b, "aoBlurRadius", &a.blurRadius, SHADER_UNIFORM_INT);
    set(b, "aoMaxDepth", &a.maxDepth, SHADER_UNIFORM_FLOAT);

    bindUnit(kNormalUnit, gbuffer_.texture.id);
    for (auto [target, shader] : {std::pair{&aoRaw_, &g}, std::pair{&ao_, &b}}) {
        if (target == &ao_) bindUnit(kRawAOUnit, aoRaw_.texture.id);
        BeginTextureMode(*target);
        rlDisableColorBlend();
        BeginShaderMode(*shader);
        DrawRectangle(0, 0, w, h, WHITE); // every texel: the shaders read gl_FragCoord
        EndShaderMode();
        rlEnableColorBlend();
        EndTextureMode();
    }
    bindUnit(kRawAOUnit, 0);
    return true;
}

} // namespace eng
