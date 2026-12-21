#include "engine/render/PostChain.hpp"

#include <algorithm>

#include <rlgl.h>

#include "engine/core/Profiler.hpp"

namespace eng {

namespace {

constexpr int kDepthFormat = 19; // what raylib reports for depth attachments
constexpr int kHdrFormat = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, kLdrFormat = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;

} // namespace

/// A color target, optionally with a depth texture: its own (sharedDepth == 0) or shared. Depth is a
/// texture, not a renderbuffer, so the depth+normal prepass can share it and passes can read it.
RenderTexture2D makeTarget(int w, int h, int format, bool withDepth, unsigned sharedDepth) {
    RenderTexture2D t{};
    t.id = rlLoadFramebuffer();
    if (!t.id) return t;
    t.texture = {rlLoadTexture(nullptr, w, h, format, 1), w, h, 1, format};
    rlFramebufferAttach(t.id, t.texture.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    if (withDepth) {
        const unsigned depth = sharedDepth ? sharedDepth : rlLoadTextureDepth(w, h, false);
        t.depth = {depth, w, h, 1, kDepthFormat};
        rlFramebufferAttach(t.id, depth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    }
    if (!t.texture.id || !rlFramebufferComplete(t.id)) {
        if (sharedDepth) rlFramebufferAttach(t.id, 0, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
        UnloadRenderTexture(t);
        return {};
    }
    SetTextureFilter(t.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureWrap(t.texture, TEXTURE_WRAP_CLAMP);
    return t;
}

void freeTarget(RenderTexture2D& t, bool sharedDepth) {
    if (!t.id) return;
    if (sharedDepth) rlFramebufferAttach(t.id, 0, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    UnloadRenderTexture(t);
    rlDisableFramebuffer();
    t = {};
}

namespace {

bool sized(const RenderTexture2D& t, int w, int h) { return t.id && t.texture.width == w && t.texture.height == h; }

/// Draws `src` over all of the current target (flipping: render textures are stored upside down).
void blit(const Texture2D& src, Vector2 size) {
    DrawTexturePro(src, {0, 0, static_cast<float>(src.width), -static_cast<float>(src.height)}, {0, 0, size.x, size.y}, {0, 0}, 0.0f, WHITE);
}

} // namespace

PostChain::~PostChain() {
    releaseTargets();
    if (bloomShader_.id) UnloadShader(bloomShader_);
    if (dofShader_.id) UnloadShader(dofShader_);
}

void PostChain::releaseTargets() {
    for (auto& t : ldr_) freeTarget(t, true);
    for (auto& t : out_) freeTarget(t);
    for (auto& t : bloom_) freeTarget(t);
    bloom_.clear();
    for (auto& t : dofHalf_) freeTarget(t);
    freeTarget(dofOut_, true);
    freeTarget(scene_); // owns the depth
}

void PostChain::syncEffect(Effect& e, const PostEffect& s) {
    if (e.settings.shader != s.shader) e.stageRevision = ~0ull;
    if (e.settings.shader != s.shader || e.settings.params != s.params) {
        e.instance.material = s.shader;
        e.instance.overrides = s.params;
        ++e.instance.revision; // re-upload on the next pass
    }
    e.settings = s;
}

void PostChain::setSettings(const PostSettings& s) {
    if (s.hdr != settings_.hdr) hdrFailed_ = false, releaseTargets(); // retry the format asked for
    settings_ = s;
    syncEffect(tonemap_, s.tonemap);
    effects_.resize(s.effects.size());
    for (size_t i = 0; i < s.effects.size(); ++i) {
        if (!effects_[i]) effects_[i] = std::make_unique<Effect>();
        syncEffect(*effects_[i], s.effects[i]);
    }
}

RenderTexture2D& PostChain::sceneTarget(int w, int h) {
    const int format = settings_.hdr && !hdrFailed_ ? kHdrFormat : kLdrFormat;
    if (sized(scene_, w, h) && sceneFormat_ == format) return scene_;
    releaseTargets(); // everything else shares its depth or its size
    scene_ = makeTarget(w, h, format, true);
    if (!scene_.id && format == kHdrFormat) {
        TraceLog(LOG_WARNING, "POST: this GPU can't render to 16-bit float targets: using 8-bit (no bloom)");
        hdrFailed_ = true;
        scene_ = makeTarget(w, h, kLdrFormat, true);
    }
    sceneFormat_ = scene_.id ? scene_.texture.format : 0;
    hdrActive_ = sceneFormat_ == kHdrFormat;
    for (auto& t : ldr_) t = makeTarget(w, h, kLdrFormat, true, scene_.depth.id);
    return scene_;
}

bool PostChain::pass(Effect& e, const Texture2D& src, RenderTexture2D& dst, const Frame& f, Vector2 size) {
    MaterialProgram* p = materials_.post(e.settings.shader, e.instance);
    if (!p) return false; // never compiled (missing file, error): skipped, the image passes through untouched
    Locs& l = locs_[p->key];
    if (l.revision != p->revision) {
        const auto loc = [&](const char* n) { return GetShaderLocation(p->shader, n); };
        l = {p->revision,          loc("resolution"),     loc("renderResolution"), loc("time"),      loc("exposure"),
             loc("bloomTex"),      loc("bloomIntensity"), loc("depthNormalTex"),   loc("hasDepth"),  loc("cameraPos"),
             loc("cameraForward"), loc("cameraRight"),    loc("cameraUp")};
    }
    const float bloomOn = hdrActive_ && settings_.bloom.intensity > 0.0f && !bloom_.empty() ? settings_.bloom.intensity / static_cast<float>(bloom_.size()) : 0.0f;
    BeginTextureMode(dst);
    BeginShaderMode(p->shader);
    if (l.resolution >= 0) SetShaderValue(p->shader, l.resolution, &size, SHADER_UNIFORM_VEC2);
    if (l.renderResolution >= 0) SetShaderValue(p->shader, l.renderResolution, &f.render, SHADER_UNIFORM_VEC2);
    if (l.time >= 0) SetShaderValue(p->shader, l.time, &f.time, SHADER_UNIFORM_FLOAT);
    if (l.exposure >= 0) SetShaderValue(p->shader, l.exposure, &f.exposure, SHADER_UNIFORM_FLOAT);
    if (l.bloomIntensity >= 0) SetShaderValue(p->shader, l.bloomIntensity, &bloomOn, SHADER_UNIFORM_FLOAT);
    if (l.bloomTex >= 0) SetShaderValueTexture(p->shader, l.bloomTex, bloomOn > 0.0f ? bloom_.front().texture : src);
    if (l.depthTex >= 0) { // the prepass G-buffer: depth effects (an unused sampler still needs a texture)
        const int has = view_.gbuffer ? 1 : 0;
        if (l.hasDepth >= 0) SetShaderValue(p->shader, l.hasDepth, &has, SHADER_UNIFORM_INT);
        Texture2D g = src;
        if (view_.gbuffer) g.id = view_.gbuffer;
        SetShaderValueTexture(p->shader, l.depthTex, g);
        for (const auto& [loc, v] : {std::pair{l.cameraPos, view_.position}, std::pair{l.cameraForward, view_.forward}, std::pair{l.cameraRight, view_.right}, std::pair{l.cameraUp, view_.up}})
            if (loc >= 0) SetShaderValue(p->shader, loc, &v, SHADER_UNIFORM_VEC3);
    }
    for (const auto& [slot, tex] : e.instance.textures)
        SetShaderValueTexture(p->shader, p->shader.locs[SHADER_LOC_MAP_DIFFUSE + slot], tex);
    blit(src, size);
    EndShaderMode();
    EndTextureMode();
    ++passes_;
    return true;
}

Shader PostChain::compileInternal(const char* file) const {
    const shader::Reader read = [this](const std::string& k) { return materials_.read(k); };
    const auto vs = shader::preprocess("engine:shaders/post.vs", read, shader::native());
    const auto fs = shader::preprocess(std::string("engine:shaders/") + file, read, shader::native());
    if (!vs.problems.empty() || !fs.problems.empty()) return TraceLog(LOG_WARNING, "POST: content/shaders/%s missing", file), Shader{};
    Shader s = LoadShaderFromMemory(vs.code.c_str(), fs.code.c_str());
    if (!s.id || s.id == rlGetShaderIdDefault()) return TraceLog(LOG_WARNING, "POST: content/shaders/%s failed to compile", file), Shader{};
    return s;
}

bool PostChain::compileBloom() {
    bloomTried_ = true;
    bloomShader_ = compileInternal("bloom.fs");
    if (!bloomShader_.id) return false;
    bloomTexel_ = GetShaderLocation(bloomShader_, "texel");
    bloomMode_ = GetShaderLocation(bloomShader_, "mode");
    bloomThreshold_ = GetShaderLocation(bloomShader_, "threshold");
    return true;
}

void PostChain::ensureBloom(int w, int h, int format) {
    const int levels = std::clamp(settings_.bloom.levels, 1, 8);
    std::vector<std::array<int, 2>> sizes;
    for (int i = 0, bw = w / 2, bh = h / 2; i < levels && bw >= 2 && bh >= 2; ++i, bw /= 2, bh /= 2) sizes.push_back({bw, bh});
    bool same = sizes.size() == bloom_.size();
    for (size_t i = 0; same && i < sizes.size(); ++i) same = sized(bloom_[i], sizes[i][0], sizes[i][1]) && bloom_[i].texture.format == format;
    if (same) return;
    for (auto& t : bloom_) freeTarget(t);
    bloom_.clear();
    for (const auto& [bw, bh] : sizes) bloom_.push_back(makeTarget(bw, bh, format, false));
    std::erase_if(bloom_, [](const RenderTexture2D& t) { return !t.id; });
}

void PostChain::bloom(const Texture2D& scene) {
    if (!bloomTried_) compileBloom();
    if (!bloomShader_.id) return bloom_.clear();
    ensureBloom(scene.width, scene.height, scene.format);
    if (bloom_.empty()) return;
    const BloomSettings& b = settings_.bloom;
    const float knee = std::max(b.threshold * b.knee, 1e-4f);
    const Vector4 threshold{b.threshold, b.threshold - knee, 2.0f * knee, 0.25f / knee};
    SetShaderValue(bloomShader_, bloomThreshold_, &threshold, SHADER_UNIFORM_VEC4);
    const auto run = [&](const Texture2D& src, RenderTexture2D& dst, int mode, bool add) {
        const Vector2 texel{1.0f / static_cast<float>(src.width), 1.0f / static_cast<float>(src.height)};
        BeginTextureMode(dst);
        if (add) BeginBlendMode(BLEND_ADDITIVE);
        BeginShaderMode(bloomShader_);
        SetShaderValue(bloomShader_, bloomTexel_, &texel, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomShader_, bloomMode_, &mode, SHADER_UNIFORM_INT);
        blit(src, {static_cast<float>(dst.texture.width), static_cast<float>(dst.texture.height)});
        EndShaderMode();
        if (add) EndBlendMode();
        EndTextureMode();
        ++passes_;
    };
    run(scene, bloom_[0], 0, false);
    for (size_t i = 1; i < bloom_.size(); ++i) run(bloom_[i - 1].texture, bloom_[i], 1, false);
    for (size_t i = bloom_.size() - 1; i > 0; --i) run(bloom_[i].texture, bloom_[i - 1], 2, true); // each level adds the blurrier one below
}

bool PostChain::depthOfField() {
    if (!view_.dof || !view_.gbuffer || !scene_.id) return false;
    if (!dofTried_) {
        dofTried_ = true;
        dofShader_ = compileInternal("dof.fs");
        const auto loc = [&](const char* n) { return GetShaderLocation(dofShader_, n); };
        if (dofShader_.id)
            dofTexel_ = loc("texel"), dofMode_ = loc("mode"), dofParams_ = loc("dof"), dofHeight_ = loc("height"), dofGBuffer_ = loc("gbuffer"), dofBlur_ = loc("blurTex");
    }
    if (!dofShader_.id) return false;
    const int w = scene_.texture.width, h = scene_.texture.height, hw = std::max(w / 2, 1), hh = std::max(h / 2, 1);
    for (auto& t : dofHalf_)
        if (!sized(t, hw, hh) || t.texture.format != sceneFormat_) freeTarget(t), t = makeTarget(hw, hh, sceneFormat_, false);
    if (!sized(dofOut_, w, h) || dofOut_.texture.format != sceneFormat_) freeTarget(dofOut_, true), dofOut_ = makeTarget(w, h, sceneFormat_, true, scene_.depth.id);
    if (!dofHalf_[0].id || !dofHalf_[1].id || !dofOut_.id) return false;

    const lens::DepthOfField& d = *view_.dof;
    // Blur radius cap in half res pixels; the spiral's step keeps the tap count near 48 whatever the radius.
    const float maxHalf = std::max(d.maxBlur * static_cast<float>(h) * 0.5f, 1.0f);
    const Vector4 params{d.autoFocus ? 0.0f : d.focusDistance, d.cocScale, maxHalf, std::max(maxHalf * maxHalf / 96.0f, 0.5f)};
    const float height = static_cast<float>(h);
    Texture2D gbuffer = scene_.texture;
    gbuffer.id = view_.gbuffer;
    const auto run = [&](const Texture2D& src, RenderTexture2D& dst, int mode) {
        const Vector2 texel{1.0f / static_cast<float>(src.width), 1.0f / static_cast<float>(src.height)};
        BeginTextureMode(dst);
        BeginShaderMode(dofShader_);
        rlDisableColorBlend(); // alpha carries the blur radius: written, not blended
        SetShaderValue(dofShader_, dofTexel_, &texel, SHADER_UNIFORM_VEC2);
        SetShaderValue(dofShader_, dofMode_, &mode, SHADER_UNIFORM_INT);
        SetShaderValue(dofShader_, dofParams_, &params, SHADER_UNIFORM_VEC4);
        SetShaderValue(dofShader_, dofHeight_, &height, SHADER_UNIFORM_FLOAT);
        SetShaderValueTexture(dofShader_, dofGBuffer_, gbuffer);
        SetShaderValueTexture(dofShader_, dofBlur_, mode == 2 ? dofHalf_[1].texture : src);
        blit(src, {static_cast<float>(dst.texture.width), static_cast<float>(dst.texture.height)});
        EndShaderMode(); // draws (with blending off)
        rlEnableColorBlend();
        EndTextureMode();
        ++passes_;
    };
    run(scene_.texture, dofHalf_[0], 0);
    run(dofHalf_[0].texture, dofHalf_[1], 1);
    run(scene_.texture, dofOut_, 2);
    return true;
}

RenderTexture2D& PostChain::runRender(float time, float exposure) {
    passes_ = 0;
    const Vector2 size{static_cast<float>(scene_.texture.width), static_cast<float>(scene_.texture.height)};
    const Frame f{time, exposure, size};
    RenderTexture2D* cur = &scene_;
    {
        ENG_PROFILE_GPU("Depth of Field");
        if (depthOfField()) cur = &dofOut_;
    }
    RenderTexture2D* const hdrImage = cur;
    int next = 0;
    const auto apply = [&](Effect& e) {
        if (pass(e, cur->texture, ldr_[static_cast<size_t>(next)], f, size)) cur = &ldr_[static_cast<size_t>(next)], next ^= 1;
    };
    if (hdrActive_) {
        ENG_PROFILE_GPU("Bloom");
        if (settings_.bloom.intensity > 0.0f) bloom(hdrImage->texture);
    }
    if (hdrActive_) {
        ENG_PROFILE_GPU("Tonemap");
        apply(tonemap_);
        if (cur == hdrImage) { // tonemapper missing/broken: a plain copy so effects still get display colors
            BeginTextureMode(ldr_[0]);
            blit(hdrImage->texture, size);
            EndTextureMode();
            cur = &ldr_[0], next = 1;
        }
    }
    ENG_PROFILE_GPU("Effects");
    for (auto& e : effects_) {
        if (e->stageRevision != materials_.program(e->settings.shader).revision) { // read `// @stage(output)` again after edits
            const auto src = materials_.read(e->settings.shader);
            e->outputStage = src && src->find("@stage(output)") != std::string::npos;
            e->stageRevision = materials_.program(e->settings.shader).revision;
        }
        if (e->settings.enabled && !e->outputStage) apply(*e);
    }
    return *cur;
}

const Texture2D& PostChain::runOutput(const RenderTexture2D& image, int outW, int outH, float time, bool pixelated) {
    SetTextureFilter(image.texture, pixelated ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
    const bool any = std::ranges::any_of(effects_, [](const auto& e) { return e->settings.enabled && e->outputStage; });
    if (!any) {
        for (auto& t : out_) freeTarget(t);
        return image.texture;
    }
    ENG_PROFILE_GPU("Output Effects");
    outW = std::max(outW, 1), outH = std::max(outH, 1);
    for (auto& t : out_)
        if (!sized(t, outW, outH)) freeTarget(t), t = makeTarget(outW, outH, kLdrFormat, false);
    const Vector2 size{static_cast<float>(outW), static_cast<float>(outH)};
    BeginTextureMode(out_[0]); // the upscale
    blit(image.texture, size);
    EndTextureMode();
    ++passes_;
    const Frame f{time, 1.0f, {static_cast<float>(image.texture.width), static_cast<float>(image.texture.height)}};
    size_t cur = 0;
    for (auto& e : effects_)
        if (e->settings.enabled && e->outputStage && pass(*e, out_[cur].texture, out_[cur ^ 1], f, size)) cur ^= 1;
    return out_[cur].texture;
}

} // namespace eng
