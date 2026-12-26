#include "engine/render/SkyCapture.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <raymath.h>

#include "engine/core/Profiler.hpp"

namespace eng {

namespace {

constexpr float kStaleCos = 0.99996f; // ~0.5 degrees

/// Half float -> float (for the 16-bit fallback target).
float halfToFloat(uint16_t h) {
    const uint32_t sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1Fu, mant = h & 0x3FFu;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) bits = sign;
        else { // subnormal: renormalize
            int e = -1;
            uint32_t m = mant;
            do { ++e, m <<= 1; } while ((m & 0x400u) == 0);
            bits = sign | static_cast<uint32_t>(127 - 15 - e) << 23 | (m & 0x3FFu) << 13;
        }
    } else if (exp == 31) bits = sign | 0x7F800000u | mant << 13;
    else bits = sign | (exp + 112u) << 23 | mant << 13;
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

} // namespace

const std::array<SkyCapture::Face, 6>& SkyCapture::faces() noexcept {
    // right = forward x up, matching MatrixLookAt's camera x axis.
    static const std::array<Face, 6> kFaces = [] {
        const std::array<std::pair<Vector3, Vector3>, 6> fu{{{{1, 0, 0}, {0, 1, 0}},
                                                              {{-1, 0, 0}, {0, 1, 0}},
                                                              {{0, 1, 0}, {0, 0, -1}},
                                                              {{0, -1, 0}, {0, 0, 1}},
                                                              {{0, 0, 1}, {0, 1, 0}},
                                                              {{0, 0, -1}, {0, 1, 0}}}};
        std::array<Face, 6> out{};
        for (size_t i = 0; i < 6; ++i) out[i] = {fu[i].first, Vector3CrossProduct(fu[i].first, fu[i].second), fu[i].second};
        return out;
    }();
    return kFaces;
}

SkyCapture::~SkyCapture() {
    if (target_.id) UnloadRenderTexture(target_);
}

bool SkyCapture::stale(const SkySettings& settings, const SkyState& state) const noexcept {
    return !valid() || settings.enabled != last_.enabled || Vector3DotProduct(state.sunDir, last_.sun) < kStaleCos ||
           Vector3DotProduct(state.moonDir, last_.moon) < kStaleCos || std::abs(state.moonPhase.fraction - last_.phase) > 0.02f ||
           std::abs(settings.cloudCover - last_.cover) > 0.01f || std::abs(settings.nightBrightness - last_.night) > 0.01f ||
           std::abs(settings.moonBrightness - last_.moonGlow) > 0.01f || std::abs(state.overcast - last_.overcast) > 0.02f;
}

bool SkyCapture::ensureTarget() {
    if (target_.id) return true;
    for (const int format : {PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, PIXELFORMAT_UNCOMPRESSED_R16G16B16A16}) {
        RenderTexture2D t{};
        t.id = gfx::createFramebuffer();
        t.texture = {gfx::createTexture(nullptr, kFaceSize, kFaceSize, format, 1), kFaceSize, kFaceSize, 1, format};
        gfx::attach(t.id, t.texture.id, 0);
        if (t.texture.id && gfx::framebufferComplete(t.id)) {
            gfx::bindFramebuffer(0);
            target_ = t;
            return true;
        }
        UnloadRenderTexture(t);
        gfx::bindFramebuffer(0);
    }
    TraceLog(LOG_WARNING, "SKY: can't render to a float target: no sky capture for GI");
    return false;
}

bool SkyCapture::capture(const SkySettings& settings, const SkyState& state, float seconds) {
    ENG_PROFILE_GPU("Sky Capture");
    if (!ensureTarget()) return false;
    constexpr size_t kTexels = static_cast<size_t>(kFaceSize) * kFaceSize;
    std::vector<float> pixels(6 * kTexels * 3, 0.0f);
    const bool half = target_.texture.format == PIXELFORMAT_UNCOMPRESSED_R16G16B16A16;
    for (size_t f = 0; f < 6; ++f) {
        const Face& face = faces()[f];
        const Camera3D cam{{0, 0, 0}, face.forward, face.up, 90.0f, CAMERA_PERSPECTIVE};
        BeginTextureMode(target_);
        ClearBackground(BLACK);
        if (settings.enabled) {
            BeginMode3D(cam);
            sky_.draw(cam, settings, state, 1.0f, seconds, true, false);
            EndMode3D();
        }
        EndTextureMode();
        void* data = gfx::readPixels(target_.texture.id, kFaceSize, kFaceSize, target_.texture.format);
        if (!data) return false;
        float* out = pixels.data() + f * kTexels * 3;
        for (size_t i = 0; i < kTexels; ++i)
            for (size_t c = 0; c < 3; ++c)
                out[i * 3 + c] = half ? halfToFloat(static_cast<const uint16_t*>(data)[i * 4 + c]) : static_cast<const float*>(data)[i * 4 + c];
        MemFree(data);
    }
    pixels_ = std::move(pixels);
    last_ = {state.sunDir, state.moonDir, state.moonPhase.fraction, settings.cloudCover, settings.nightBrightness, settings.moonBrightness,
             state.overcast, settings.enabled};
    ++version_;
    return true;
}

Vector3 SkyCapture::radiance(Vector3 dir) const noexcept {
    if (pixels_.empty()) return {};
    size_t best = 0;
    float bestDot = -2.0f;
    for (size_t f = 0; f < 6; ++f)
        if (const float d = Vector3DotProduct(dir, faces()[f].forward); d > bestDot) bestDot = d, best = f;
    if (bestDot <= 0.0f) return {};
    const Face& face = faces()[best];
    const float s = static_cast<float>(kFaceSize);
    const float x = std::clamp((Vector3DotProduct(dir, face.right) / bestDot + 1.0f) * 0.5f * s - 0.5f, 0.0f, s - 1.0f);
    const float y = std::clamp((Vector3DotProduct(dir, face.up) / bestDot + 1.0f) * 0.5f * s - 0.5f, 0.0f, s - 1.0f);
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
    const int x1 = std::min(x0 + 1, kFaceSize - 1), y1 = std::min(y0 + 1, kFaceSize - 1);
    const float tx = x - static_cast<float>(x0), ty = y - static_cast<float>(y0);
    const float* base = pixels_.data() + best * static_cast<size_t>(kFaceSize * kFaceSize) * 3;
    const auto at = [&](int px, int py, size_t c) { return base[(static_cast<size_t>(py) * kFaceSize + static_cast<size_t>(px)) * 3 + c]; };
    float rgb[3];
    for (size_t c = 0; c < 3; ++c)
        rgb[c] = std::lerp(std::lerp(at(x0, y0, c), at(x1, y0, c), tx), std::lerp(at(x0, y1, c), at(x1, y1, c), tx), ty);
    return {rgb[0], rgb[1], rgb[2]};
}

} // namespace eng
