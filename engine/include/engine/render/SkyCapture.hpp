#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include <raylib.h>

#include "engine/render/Sky.hpp"

namespace eng {

class MaterialLibrary;

/// The sky as global illumination sees it: rendered into a small cubemap (six 32x32 faces) and
/// read back, so CPU code (probe rays that escape the level) can look up its radiance in any
/// direction. Leaves out the sun and moon: GI adds those as lights. Linear HDR, before exposure.
///
///     if (capture.stale(sky, state)) capture.capture(sky, state, seconds);   // main thread, between frames
///     grid.setSky([&](SwagGI::Vec3 d) { auto c = capture.radiance({d.x, d.y, d.z}); return SwagGI::RGB{c.x, c.y, c.z}; });
class SkyCapture {
public:
    static constexpr int kFaceSize = 32;

    explicit SkyCapture(MaterialLibrary& materials) noexcept : sky_(materials) {}
    ~SkyCapture();
    SkyCapture(const SkyCapture&) = delete;
    SkyCapture& operator=(const SkyCapture&) = delete;

    /// The sky has changed enough since the last capture to show in GI: never captured, the sun or
    /// moon moved more than about half a degree, the moon's phase, the cloud cover or the night/moon brightness changed.
    /// (Clouds drifting don't count: GI can't see that.)
    [[nodiscard]] bool stale(const SkySettings& settings, const SkyState& state) const noexcept;

    /// Renders the six faces and reads them back. Needs a GL context; call outside BeginTextureMode.
    /// Waits for the GPU to finish those draws (tiny, but don't do it every frame: check stale()).
    bool capture(const SkySettings& settings, const SkyState& state, float seconds);

    /// Radiance from world direction `dir` (needn't be unit length), bilinear within a face.
    /// Black before the first capture. Read-only: safe from any number of threads.
    [[nodiscard]] Vector3 radiance(Vector3 dir) const noexcept;

    [[nodiscard]] bool valid() const noexcept { return !pixels_.empty(); }
    /// Bumps on every capture: refresh whatever was built from the sky (e.g. its SH) when it changes.
    [[nodiscard]] uint64_t version() const noexcept { return version_; }

    struct Face {
        Vector3 forward, right, up; // the camera that rendered it; pixel (x, y) looks along
                                    // forward + right * u + up * v, u/v in -1..1, row 0 at the bottom
    };
    [[nodiscard]] static const std::array<Face, 6>& faces() noexcept;

private:
    bool ensureTarget();

    SkyRenderer sky_;
    RenderTexture2D target_{};
    std::vector<float> pixels_; // face-major, rows bottom-up, RGB
    uint64_t version_ = 0;
    struct Key {
        Vector3 sun{}, moon{};
        float phase = -1, cover = -1, night = -1, moonGlow = -1, overcast = -1;
        bool enabled = false;
    } last_;
};

} // namespace eng
