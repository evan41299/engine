#pragma once
#include <array>
#include "engine/render/Lods.hpp"
#include "engine/core/FileNames.hpp"
#include <compare>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <raylib.h>

namespace eng {

/// Typed, trivially copyable asset reference. 0 = invalid.
template <class T>
struct Handle {
    uint32_t id = 0;
    explicit constexpr operator bool() const noexcept { return id != 0; }
    friend constexpr auto operator<=>(Handle, Handle) = default;
};

using ModelHandle = Handle<Model>;
using TextureHandle = Handle<Texture2D>;

namespace detail {

struct StringHash {
    using is_transparent = void;
    size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
};

/// Dense, append-only cache keyed by string. Handles stay valid for the cache's
/// lifetime; repeated loads of the same key return the same handle.
template <class T>
class AssetCache {
public:
    template <class Load>
    Handle<T> acquire(std::string_view key, Load&& load) {
        if (const auto it = index_.find(key); it != index_.end()) return {it->second};
        items_.push_back(std::forward<Load>(load)(key));
        keys_.emplace_back(key);
        const auto id = static_cast<uint32_t>(items_.size());
        index_.emplace(keys_.back(), id);
        return {id};
    }

    [[nodiscard]] const T* get(Handle<T> h) const noexcept { return valid(h) ? &items_[h.id - 1] : nullptr; }
    [[nodiscard]] std::string_view key(Handle<T> h) const noexcept {
        return valid(h) ? std::string_view{keys_[h.id - 1]} : std::string_view{};
    }
    [[nodiscard]] const std::vector<std::string>& keys() const noexcept { return keys_; }
    /// The item behind a handle, to swap in place (handles and pointers stay valid).
    [[nodiscard]] T* slot(Handle<T> h) noexcept { return valid(h) ? &items_[h.id - 1] : nullptr; }

    template <class Unload>
    void clear(Unload&& unload) {
        for (auto& item : items_) unload(item);
        items_.clear();
        keys_.clear();
        index_.clear();
    }

private:
    [[nodiscard]] bool valid(Handle<T> h) const noexcept { return h.id != 0 && h.id <= items_.size(); }

    std::vector<T> items_;
    std::vector<std::string> keys_;
    std::unordered_map<std::string, uint32_t, StringHash, std::equal_to<>> index_;
};

} // namespace detail

/// The engine's own content folder (lit shader template, MasterLit...): "content" next to the
/// executable when shipped, else the repo's content/ folder. Keys "engine:<path>" live here.
[[nodiscard]] std::filesystem::path engineContentDir();
/// SwaGI's GLSL (extern/swaggi/shaders; content/swaggi when shipped). Keys "swaggi:<file>" live here.
[[nodiscard]] std::filesystem::path swaggiShaderDir();

/// Owns all GPU-side assets. Must be created after the window (needs a GL context).
/// Keys are "builtin:<name>", "engine:<path in engineContentDir()>", "plugin:<Name>/<path in its content/>",
/// "swaggi:<file>" or a path
/// relative to the asset root.
class AssetManager {
public:
    static constexpr std::array<std::string_view, 8> kBuiltinModels{"builtin:cube",  "builtin:sphere", "builtin:plane",  "builtin:cylinder",
                                                                    "builtin:cone",  "builtin:wedge",  "builtin:stairs", "builtin:quad"};

    explicit AssetManager(std::filesystem::path root);
    ~AssetManager();
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    /// Serve assets from another folder (switching projects). Unloads everything: every handle
    /// from before is invalid, so clear scenes first.
    void setRoot(std::filesystem::path root);
    /// Increments on setRoot(): lets caches holding handles notice they went stale.
    [[nodiscard]] uint32_t generation() const noexcept { return generation_; }

    /// File behind a key ("engine:" resolved). Empty for builtin keys.
    [[nodiscard]] std::filesystem::path path(std::string_view key) const;
    /// Inverse of path(): "engine:..." for engine content, relative for project files, else "".
    [[nodiscard]] std::string keyOf(const std::filesystem::path& file) const;

    [[nodiscard]] ModelHandle model(std::string_view key);
    [[nodiscard]] TextureHandle texture(std::string_view key);

    [[nodiscard]] const Model* get(ModelHandle h) const noexcept { return models_.get(h); }
    [[nodiscard]] const Texture2D* get(TextureHandle h) const noexcept { return textures_.get(h); }
    [[nodiscard]] std::string_view key(ModelHandle h) const noexcept { return models_.key(h); }
    [[nodiscard]] std::string_view key(TextureHandle h) const noexcept { return textures_.key(h); }
    [[nodiscard]] const std::vector<std::string>& modelKeys() const noexcept { return models_.keys(); }
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

    /// Puts `model` in place of what `key` holds (loading it first if needed): every entity using the
    /// key shows the new mesh; handles and Model pointers stay valid. Takes ownership; the old one is
    /// unloaded. The Modeling mode's live edits use this.
    ModelHandle replaceModel(std::string_view key, Model model);
    /// A model made in code (fracture pieces, generated meshes) under `key` (use a prefix no file has, such
    /// as "builtin:fracture/..."): no file is read, its LOD chain is just itself. An existing key is replaced
    /// in place. Takes ownership.
    ModelHandle addModel(std::string_view key, Model model);
    /// Puts `image`'s pixels in place of what `key` holds (loading it first if needed), filtered as its
    /// file's settings say. Same size: the same GL texture, updated; else a new one (textureRevision()
    /// bumps so materials pick it up). Doesn't take `image`. The Pixel Editor's live edits use this.
    TextureHandle replaceTexture(std::string_view key, const Image& image);
    [[nodiscard]] uint64_t textureRevision() const noexcept { return textureRevision_; }
    /// A picture's `<file>.texture.json` says {"filter": "point"}: sharp pixels (pixel art), no mipmaps.
    [[nodiscard]] static bool pointFiltered(const std::filesystem::path& picture);

    /// Increments on replaceModel(): caches of anything derived from model data (bounds, LODs) drop it.
    [[nodiscard]] uint64_t modelRevision() const noexcept { return modelRevision_; }

    /// The model's LOD chain (Lods.hpp), built the first time it's asked for: read from the project's
    /// .engine/cache/lod when the file and its settings haven't changed, else generated and cached.
    [[nodiscard]] const LodChain& lods(ModelHandle h) const;

private:
    std::filesystem::path root_;
    mutable files::CaseFix caseFix_; // path() stays const: the cache is an implementation detail
    uint32_t generation_ = 0;
    uint64_t modelRevision_ = 0;
    uint64_t textureRevision_ = 0;
    detail::AssetCache<Model> models_;
    detail::AssetCache<Texture2D> textures_;
    mutable std::unordered_map<uint32_t, LodChain> lods_; // by model handle: a cache, so const access builds it
};

} // namespace eng
