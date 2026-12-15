#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

/// A material's parameters, read from its GLSL: every `uniform` in the material file is one,
/// with its initializer as the default and a trailing comment for how it's edited:
///
///     // @group(Surface)
///     uniform float roughness = 0.5;   // @range(0,1)
///     uniform vec3 tint = vec3(1.0);   // @color @label(Tint Color)
///     uniform int mode = 0;            // @enum(Fast, Pretty)
///     uniform sampler2D mask;          // @default(black)
///
/// Pure text processing (no GPU), so it's unit-tested headless.
namespace eng::material {

inline constexpr std::string_view kMaterialExt = ".material.glsl"; // the GLSL ("master material")
inline constexpr std::string_view kInstanceExt = ".mat.json";      // parameter overrides of one
inline constexpr std::string_view kPostExt = ".post.glsl";         // a post-process effect (same parameter rules)
inline constexpr std::string_view kDefaultMaterial = "engine:materials/MasterLit.material.glsl";

enum class ParamType : uint8_t { Float, Int, Bool, Vec2, Vec3, Vec4, Texture };

[[nodiscard]] constexpr int components(ParamType t) {
    switch (t) {
    case ParamType::Vec2: return 2;
    case ParamType::Vec3: return 3;
    case ParamType::Vec4: return 4;
    case ParamType::Texture: return 0;
    default: return 1;
    }
}

/// One value, self-describing so an instance round-trips even while its material doesn't
/// compile: numbers (count 1..4), a bool, or a texture asset key.
struct ParamValue {
    std::array<float, 4> v{};
    uint8_t count = 1;
    bool isBool = false;
    std::string texture;

    [[nodiscard]] static ParamValue of(ParamType t);
    friend bool operator==(const ParamValue&, const ParamValue&) = default;
};

struct ParamDesc {
    std::string name;
    std::string label;  // display name (from @label or the name, "roughnessScale" -> "Roughness Scale")
    std::string group;  // section in the editor ("" = none)
    ParamType type = ParamType::Float;
    ParamValue value;   // default
    float min = 0, max = 0; // slider range when max > min
    bool color = false;
    bool hidden = false;
    std::vector<std::string> options; // @enum names (Int)
    std::string textureDefault = "white"; // white | black | gray | normal
    int line = 0;

    [[nodiscard]] bool hasRange() const noexcept { return max > min; }
};

/// What global illumination sees where a probe ray hits a surface with this material: one average
/// colour and glow (GI rays can't run the material's GLSL). Linear RGB. Maps 1:1 onto SwagGI::Material.
struct GISurface {
    std::array<float, 3> albedo{0.8f, 0.8f, 0.8f};
    std::array<float, 3> emissive{0.0f, 0.0f, 0.0f};
    float emissiveStrength = 0.0f;
    bool tinted = true; // multiply albedo by the MeshRenderer tint (false when the material ignores it)
    friend bool operator==(const GISurface&, const GISurface&) = default;
};

/// An instance's own GI colours (its .mat.json "gi"), replacing the ones derived from parameters.
/// Colours are sRGB, like the editor's colour pickers.
struct GIOverride {
    bool custom = false;
    std::array<float, 3> albedo{0.8f, 0.8f, 0.8f};
    std::array<float, 3> emissive{1.0f, 1.0f, 1.0f};
    float emissiveStrength = 0.0f;
    friend bool operator==(const GIOverride&, const GIOverride&) = default;
};

/// The GI surface of a material from its parameters (`value` gives each one's current value):
///   albedo   <- the first colour named albedo / baseColor / color / diffuse / mainColor, mixed halfway
///               toward secondColor by colorVariation (a pattern between two colours averages out)
///   emission <- emissiveColor / emissive / emission / glowColor  x  emissiveStrength / emissionStrength /
///               emissiveIntensity / glowStrength / glow (no strength parameter: the colour itself),
///               halved by emissiveMask (glowing only in part of a pattern)
///   tinted   <- a bool named multiplyTint (default: tinted)
/// Matching ignores case and underscores. No albedo parameter: 0.8 grey.
[[nodiscard]] GISurface deriveGI(const std::vector<ParamDesc>& params, const std::function<const ParamValue&(const ParamDesc&)>& value);
/// An override's surface (sRGB -> linear); `tinted` is kept from the derived one.
[[nodiscard]] GISurface giFrom(const GIOverride& o, bool tinted);

/// Parameters in declaration order. Uniforms of unknown types (mat4, arrays...) are skipped.
[[nodiscard]] std::vector<ParamDesc> parse(std::string_view source);

/// "roughnessScale" / "roughness_scale" -> "Roughness Scale"
[[nodiscard]] std::string prettyName(std::string_view name);

/// sRGB color component (0..1) -> linear, for @color params.
[[nodiscard]] float toLinear(float srgb);

[[nodiscard]] bool isMaterial(std::string_view key);
[[nodiscard]] bool isInstance(std::string_view key);
[[nodiscard]] bool isPost(std::string_view key);

/// Starting text for a new material file.
[[nodiscard]] std::string materialTemplate();
/// Starting text for a new post effect (.post.glsl).
[[nodiscard]] std::string postTemplate();

} // namespace eng::material
