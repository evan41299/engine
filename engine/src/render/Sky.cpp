#include "engine/render/Sky.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

#include "engine/core/Log.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/ShaderBuild.hpp"

namespace eng {

namespace {

enum Loc { SunDir, MoonDir, SunSize, CloudCover, CloudSpeed, SkyTime, Exposure, MoonFraction, HdrOutput, SkyBodies, NightBrightness, MoonBrightness, FogColor, FogDensity, FogHeight, Overcast, LocCount };
static_assert(LocCount == 16, "Sky.hpp locs_ holds one per uniform");
constexpr std::array<const char*, LocCount> kUniforms{"sunDir",  "moonDir",  "sunSize",      "cloudCover", "cloudSpeed",
                                                      "skyTime", "exposure", "moonFraction", "hdrOutput",  "skyBodies",
                                                      "nightBrightness", "moonBrightness", "fogColor", "fogDensity", "fogHeight", "overcast"};

float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

Color scaled(Color c, float k) {
    const auto l = [k](unsigned char x) { return static_cast<unsigned char>(std::clamp(std::lround(x * k), 0L, 255L)); };
    return {l(c.r), l(c.g), l(c.b), 255};
}

Color mix(Color a, Color b, float t) {
    const auto l = [t](unsigned char x, unsigned char y) { return static_cast<unsigned char>(std::lround(x + (y - x) * t)); };
    return {l(a.r, b.r), l(a.g, b.g), l(a.b, b.b), 255};
}

std::filesystem::file_time_type stampOf(const std::filesystem::path& p) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(p, ec);
    return ec ? std::filesystem::file_time_type{} : t;
}

} // namespace

SkyState evaluateSky(const SkySettings& s, double extraHours) {
    SkyState out;
    const double total = s.timeOfDay + extraHours;
    const double dayShift = std::floor(total / 24.0);
    out.localHours = static_cast<float>(total - dayShift * 24.0);
    out.date = astro::addDays({s.year, s.month, s.day}, static_cast<int>(dayShift));
    const double days = astro::daysSinceJ2000(out.date, out.localHours - s.utcOffset);
    if (s.physical) {
        out.sun = astro::sun(days, s.latitude, s.longitude);
        out.moon = astro::moon(days, s.latitude, s.longitude);
    } else { // an arc: rises 90 degrees left of sunAzimuth at 6:00, highest facing it at noon, sets at 18:00; the moon opposite
        const auto arc = [&](double hours) {
            const float a = static_cast<float>((hours - 12.0) / 12.0 * PI); // -pi at midnight, 0 at noon
            return astro::Horizontal{s.sunAzimuth * DEG2RAD + a, std::asin(std::sin(s.sunHeight * DEG2RAD) * std::cos(a))};
        };
        out.sun = arc(out.localHours), out.moon = arc(out.localHours + 12.0);
    }
    out.sunDir = astro::toDirection(out.sun);
    out.moonDir = astro::toDirection(out.moon);
    out.moonPhase = astro::moonPhase(days);
    return out;
}

Environment skyEnvironment(const Environment& base, const SkyState& sky, const SkySettings& settings) {
    Environment env = base;
    const float sunUp = smooth(-0.1f, 0.12f, sky.sunDir.y);
    const float moonUp = smooth(-0.05f, 0.1f, sky.moonDir.y) * sky.moonPhase.fraction;
    const float moon = moonUp * settings.moonBrightness; // moonlight strength, 0 when it's down or new
    const float night = settings.nightBrightness;
    if (sunUp > 0.02f || moon <= 0.0f) { // daylight (or no moon: keep the last of the sun)
        env.lightDir = Vector3Negate(sky.sunDir);
        env.lightColor = mix({255, 120, 60, 255}, {255, 244, 230, 255}, smooth(0.0f, 0.45f, sky.sunDir.y));
        env.lightIntensity = base.lightIntensity * sunUp;
    } else { // moonlight
        env.lightDir = Vector3Negate(sky.moonDir);
        env.lightColor = {160, 180, 230, 255};
        env.lightIntensity = 1.2f * moon;
    }
    // Night: a dim blue sky light (starlight and airglow) plus what the moon scatters, both settable.
    const float dusk = 1.0f - smooth(0.0f, 0.3f, std::abs(sky.sunDir.y + 0.03f));
    const float nightLight = std::min(night * 0.8f + moon * 0.5f, 3.0f); // ambient colors are linearized: keep these generous
    env.ambientSky = mix(mix({62, 82, 140, 255}, {165, 190, 225, 255}, sunUp), {230, 150, 110, 255}, dusk * 0.35f);
    env.ambientGround = mix(scaled({36, 38, 50, 255}, std::min(nightLight, 1.5f)), {70, 62, 55, 255}, sunUp);
    env.ambientIntensity = std::lerp(nightLight, base.ambientIntensity, sunUp);
    env.fogColor = mix(mix(scaled({26, 33, 56, 255}, nightLight), {150, 175, 210, 255}, sunUp), {230, 140, 90, 255}, dusk * 0.5f);
    return env;
}

SkyRenderer::~SkyRenderer() {
    if (valid_) gfx::unloadProgram(shader_);
    if (cube_.vertexCount) UnloadMesh(cube_);
    if (material_.maps) MemFree(material_.maps);
}

void SkyRenderer::compile() {
    tried_ = true;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto vs = shader::preprocess("engine:shaders/sky.vs", read, shader::native());
    const auto fs = shader::preprocess("engine:shaders/sky.fs", read, shader::native());
    files_.clear();
    stamps_.clear();
    for (const auto* b : {&vs, &fs})
        for (const auto& key : b->files) {
            files_.push_back(materials_.assets().path(key));
            stamps_.push_back(stampOf(files_.back()));
        }
    if (!vs.problems.empty() || !fs.problems.empty()) {
        TraceLog(LOG_WARNING, "SKY: can't build the sky shader (missing include?)");
        return;
    }
    const Shader s = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
    if (s.id == 0 || gfx::isDefault(s)) {
        TraceLog(LOG_WARNING, "SKY: sky shader failed to compile (see above); %s", valid_ ? "keeping the last one" : "no sky");
        return;
    }
    if (valid_) gfx::unloadProgram(shader_);
    shader_ = s;
    valid_ = true;
    for (size_t i = 0; i < kUniforms.size(); ++i) locs_[i] = gfx::uniformLocation(shader_, kUniforms[i]);
}

void SkyRenderer::draw(const Camera3D& camera, const SkySettings& settings, const SkyState& state, float exposure, float seconds, bool hdr,
                       bool bodies, const SkyFog& fog) {
    if (GetTime() >= nextPoll_) { // hot reload when the shader files change
        nextPoll_ = GetTime() + 0.5;
        bool changed = !tried_;
        for (size_t i = 0; i < files_.size() && !changed; ++i) changed = stampOf(files_[i]) != stamps_[i];
        if (changed) compile();
    }
    if (!valid_) return;
    if (!cube_.vertexCount) cube_ = GenMeshCube(2.0f, 2.0f, 2.0f);
    if (!material_.maps) material_ = LoadMaterialDefault();
    material_.shader = shader_;

    const auto set = [&](Loc l, const void* v, gfx::Uniform type) {
        if (locs_[l] >= 0) gfx::setUniform(shader_, locs_[l], v, type);
    };
    set(SunDir, &state.sunDir, gfx::Uniform::Vec3);
    set(MoonDir, &state.moonDir, gfx::Uniform::Vec3);
    set(SunSize, &settings.sunSize, gfx::Uniform::Float);
    set(CloudCover, &settings.cloudCover, gfx::Uniform::Float);
    set(CloudSpeed, &settings.cloudSpeed, gfx::Uniform::Float);
    set(SkyTime, &seconds, gfx::Uniform::Float);
    set(Exposure, &exposure, gfx::Uniform::Float);
    set(MoonFraction, &state.moonPhase.fraction, gfx::Uniform::Float);
    const int hdrOut = hdr ? 1 : 0;
    set(HdrOutput, &hdrOut, gfx::Uniform::Int);
    const int drawBodies = bodies ? 1 : 0;
    set(SkyBodies, &drawBodies, gfx::Uniform::Int);
    set(NightBrightness, &settings.nightBrightness, gfx::Uniform::Float);
    set(MoonBrightness, &settings.moonBrightness, gfx::Uniform::Float);
    set(FogColor, &fog.color, gfx::Uniform::Vec3);
    set(FogDensity, &fog.density, gfx::Uniform::Float);
    set(Overcast, &state.overcast, gfx::Uniform::Float);
    set(FogHeight, &fog.height, gfx::Uniform::Float);

    gfx::flush();
    gfx::setDepthTest(false);
    gfx::setDepthWrite(false);
    gfx::setCulling(false); // we're inside the cube
    gfx::drawMesh(cube_, material_, MatrixTranslate(camera.position.x, camera.position.y, camera.position.z));
    gfx::flush();
    gfx::setCulling(true);
    gfx::setDepthWrite(true);
    gfx::setDepthTest(true);
}

} // namespace eng
