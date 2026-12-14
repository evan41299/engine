#pragma once
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

/// What the editor knows about files under a project's assets/ folder.
// (ShaderSource/Model3D/Picture: raylib already owns the names Shader, Model and Texture.)
enum class AssetKind : uint8_t { Folder, Scene, Prefab, Script, ShaderSource, MasterMaterial, MaterialInstance, Model3D, Picture, Audio, Other };

/// ImGui drag-and-drop payload type. Data: the asset's key (path relative to assets/, or
/// "engine:<path>" for engine content), NUL-terminated.
inline constexpr const char* kAssetPayload = "ENGINE_ASSET";

[[nodiscard]] inline AssetKind kindOf(const std::filesystem::path& p, bool isDirectory) {
    if (isDirectory) return AssetKind::Folder;
    const std::string name = p.filename().string();
    if (name.ends_with(".scene.json")) return AssetKind::Scene;
    if (name.ends_with(".prefab.json")) return AssetKind::Prefab;
    if (name.ends_with(".material.glsl")) return AssetKind::MasterMaterial;
    if (name.ends_with(".mat.json")) return AssetKind::MaterialInstance;
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".swag") return AssetKind::Script;
    if (ext == ".glsl" || ext == ".vs" || ext == ".fs" || ext == ".vert" || ext == ".frag" || ext == ".comp" || ext == ".wgsl")
        return AssetKind::ShaderSource;
    if (ext == ".glb" || ext == ".gltf" || ext == ".obj" || ext == ".iqm" || ext == ".vox" || ext == ".m3d") return AssetKind::Model3D;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".qoi") return AssetKind::Picture;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac" || ext == ".qoa") return AssetKind::Audio;
    return AssetKind::Other;
}

[[nodiscard]] constexpr const char* labelOf(AssetKind k) {
    switch (k) {
    case AssetKind::Folder: return "DIR";
    case AssetKind::Scene: return "SCENE";
    case AssetKind::Prefab: return "PREFAB";
    case AssetKind::Script: return "SWAG";
    case AssetKind::ShaderSource: return "SHADER";
    case AssetKind::MasterMaterial: return "MATERIAL";
    case AssetKind::MaterialInstance: return "MAT INST";
    case AssetKind::Model3D: return "MODEL";
    case AssetKind::Picture: return "IMAGE";
    case AssetKind::Audio: return "AUDIO";
    case AssetKind::Other: return "FILE";
    }
    return "";
}

/// Starting content for files created from the editor.
namespace templates {

/// A ground and a camera: enough to see something when you press Play.
inline constexpr std::string_view kScene = R"({
  "version": 1,
  "entities": [
    {
      "Tag": "Ground",
      "Transform": { "position": [0.0, -0.5, 0.0], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [20.0, 1.0, 20.0] },
      "MeshRenderer": { "model": "builtin:cube", "tint": [90, 95, 105, 255] },
      "RigidBody": { "type": "static", "density": 1.0, "friction": 0.6, "restitution": 0.0 },
      "Collider": { "shape": "box", "halfExtents": [0.5, 0.5, 0.5], "radius": 0.5, "trigger": false }
    },
    {
      "Tag": "Camera",
      "Transform": { "position": [0.0, 6.0, 12.0], "rotation": [-0.21644, 0.0, 0.0, 0.97630], "scale": [1.0, 1.0, 1.0] },
      "Camera": { "fov": 60.0, "primary": true }
    }
  ]
}
)";

[[nodiscard]] inline std::string script(std::string_view name) {
    return "// " + std::string(name) +
           ": add a Script component to an entity and pick this file. `me` is that entity.\n"
           "\n"
           "on begin\n"
           "    print \"{me} is ready\"\n"
           "\n"
           "when me.hit\n"
           "    print \"{me} hit {me.lastHit}\"\n";
}

} // namespace templates
