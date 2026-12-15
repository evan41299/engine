#include "engine/core/FileNames.hpp"

#include "engine/core/Platform.hpp"

#include <algorithm>
#include <array>
#include <ranges>
#include <unordered_map>

namespace eng::files {

namespace fs = std::filesystem;

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::ranges::equal(a, b, {}, lower, lower);
}

std::string folded(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), lower);
    return out;
}

/// CON, PRN, AUX, NUL, COM1-9, LPT1-9: Windows devices, with or without an extension.
bool reservedDevice(std::string_view name) {
    const std::string_view stem = name.substr(0, name.find('.'));
    static constexpr std::array<std::string_view, 4> kPlain{"con", "prn", "aux", "nul"};
    if (std::ranges::any_of(kPlain, [&](std::string_view d) { return iequals(stem, d); })) return true;
    return stem.size() == 4 && (iequals(stem.substr(0, 3), "com") || iequals(stem.substr(0, 3), "lpt")) && stem[3] >= '1' &&
           stem[3] <= '9';
}

} // namespace

std::string_view nameProblem(std::string_view name) {
    if (name.empty()) return "the name is empty";
    if (name == "." || name == "..") return "'.' and '..' aren't names";
    if (name.size() > 255) return "the name is longer than 255 bytes";
    for (const char c : name) {
        if (static_cast<unsigned char>(c) < 32) return "control characters aren't allowed";
        if (std::string_view(R"(<>:"/\|?*)").contains(c)) return R"(Windows doesn't allow < > : " / \ | ? *)";
    }
    if (name.back() == ' ' || name.back() == '.') return "Windows drops a trailing space or dot";
    if (reservedDevice(name)) return "Windows reserves CON, PRN, AUX, NUL, COM1-9 and LPT1-9";
    return {};
}

std::string onDiskSpelling(const fs::path& root, std::string_view rel) {
    std::string out;
    fs::path dir = root;
    for (const auto part : rel | std::views::split('/')) {
        const std::string_view want(part.begin(), part.end());
        if (want.empty() || want == ".") continue;
        std::string found;
        std::error_code ec;
        if (want == "..") found = "..";
        else
            for (const auto& entry : fs::directory_iterator(dir, ec)) {
                const std::string name = utf8(entry.path().filename());
                if (name == want) { found = name; break; } // exact always wins over a case-only match
                if (found.empty() && iequals(name, want)) found = name;
            }
        if (found.empty()) return {};
        dir /= fromUtf8(found);
        out += out.empty() ? found : "/" + found;
    }
    return out;
}

std::filesystem::path CaseFix::resolve(const fs::path& root, std::string_view rel, std::string* misspelled) {
    std::scoped_lock lock(mutex_);
    if (const auto it = found_.find(rel); it != found_.end()) return it->second;
    const std::string disk = onDiskSpelling(root, rel);
    if (disk.empty()) return root / fromUtf8(rel); // missing: don't cache, it may be created later
    if (misspelled && disk != rel) *misspelled = disk;
    return found_.emplace(rel, root / fromUtf8(disk)).first->second;
}

void CaseFix::clear() {
    std::scoped_lock lock(mutex_);
    found_.clear();
}

std::vector<Issue> audit(const fs::path& root, std::size_t maxRelative) {
    std::vector<Issue> issues;
    std::unordered_map<std::string, std::string> seen; // folded relative path -> first spelling
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string rel = utf8Generic(fs::relative(it->path(), root, ec));
        if (const auto problem = nameProblem(utf8(it->path().filename())); !problem.empty())
            issues.push_back({rel, std::string(problem)});
        if (rel.size() > maxRelative)
            issues.push_back({rel, "the path is " + std::to_string(rel.size()) + " bytes long: Windows may not reach it"});
        if (auto [first, fresh] = seen.try_emplace(folded(rel), rel); !fresh)
            issues.push_back({rel, "differs from '" + first->second + "' only in case: one overwrites the other on Windows and macOS"});
    }
    return issues;
}

} // namespace eng::files
