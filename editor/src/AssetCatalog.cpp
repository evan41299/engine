#include "AssetCatalog.hpp"

#include <algorithm>
#include <cctype>

#include <engine/core/Platform.hpp>

namespace editor {

namespace fs = std::filesystem;

std::string lowerCase(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

namespace {

void scan(std::vector<AssetEntry>& out, const fs::path& root, std::string_view prefix, bool engine) {
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const bool dir = it->is_directory(ec);
        if (eng::utf8(it->path().filename()).starts_with('.')) { // hidden: .git, editor state...
            if (dir) it.disable_recursion_pending();
            continue;
        }
        if (dir) continue;
        const AssetKind kind = kindOf(it->path(), false);
        if (kind == AssetKind::Other) continue;
        std::string key = std::string(prefix) + eng::utf8Generic(fs::relative(it->path(), root, ec));
        std::string lower = lowerCase(key);
        out.push_back({std::move(key), eng::utf8(it->path().filename()), std::move(lower), kind, engine});
    }
}

} // namespace

std::vector<AssetEntry> scanAssets(const fs::path& projectRoot, const fs::path& engineRoot) {
    std::vector<AssetEntry> out;
    scan(out, projectRoot, "", false);
    scan(out, engineRoot, "engine:", true);
    std::ranges::sort(out, [](const AssetEntry& a, const AssetEntry& b) {
        if (a.engine != b.engine) return !a.engine;
        const std::string an = lowerCase(a.name), bn = lowerCase(b.name);
        return an != bn ? an < bn : a.key < b.key;
    });
    return out;
}

bool searchMatches(std::string_view key, std::string_view search) {
    const std::string k = lowerCase(key), s = lowerCase(search);
    size_t at = 0;
    while (at < s.size()) {
        const size_t end = std::min(s.find(' ', at), s.size());
        if (end > at && k.find(std::string_view(s).substr(at, end - at)) == std::string::npos) return false;
        at = end + 1;
    }
    return true;
}

bool fitsSlot(const AssetEntry& e, std::span<const AssetKind> kinds, std::string_view under, bool includeEngine, std::string_view suffix) {
    if (e.engine && !includeEngine) return false;
    if (!under.empty() && !e.key.starts_with(under)) return false;
    if (!suffix.empty() && !e.key.ends_with(suffix)) return false;
    return std::ranges::find(kinds, e.kind) != kinds.end();
}

} // namespace editor
