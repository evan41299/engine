#pragma once
#include <array>
#include <cstdint>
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
