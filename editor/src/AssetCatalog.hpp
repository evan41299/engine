#pragma once
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Assets.hpp"

/// The asset pickers' list, without any UI: every file a slot could point at, and the search over it.
namespace editor {

struct AssetEntry {
    std::string key;   // what a slot stores: a path relative to assets/, or "engine:<path>"
    std::string name;  // file name
    std::string lower; // key in lower case (searched)
    AssetKind kind;
    bool engine;       // from the engine's content folder
};

/// Every known asset under `projectRoot` (keys relative to it) and `engineRoot` (keys "engine:..."),
/// skipping hidden files and folders. Project assets first, then by name.
[[nodiscard]] std::vector<AssetEntry> scanAssets(const std::filesystem::path& projectRoot, const std::filesystem::path& engineRoot);

/// Every space-separated word of `search` appears in `key`, ignoring case ("rock norm" finds
/// textures/Rock_Normal.png). An empty search matches everything.
[[nodiscard]] bool searchMatches(std::string_view key, std::string_view search);

/// Is `e` one of `kinds`, under `under` (if set), and allowed by the engine-content switch?
[[nodiscard]] bool fitsSlot(const AssetEntry& e, std::span<const AssetKind> kinds, std::string_view under, bool includeEngine, std::string_view suffix = {});

[[nodiscard]] std::string lowerCase(std::string_view s);

} // namespace editor
