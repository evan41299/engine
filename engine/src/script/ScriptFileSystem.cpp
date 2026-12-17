#include "script/ScriptFileSystem.hpp"

#include <raylib.h>
#include "engine/core/Platform.hpp"

#include "engine/assets/AssetManager.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace eng {

namespace fs = std::filesystem;

ScriptFileSystem::ScriptFileSystem(fs::path root) : root_(std::move(root)), engine_(engineContentDir() / "swag") {}

bool ScriptFileSystem::resolve(FStringView path, fs::path& out, FString* outError, bool forWrite) const {
    FString normalized;
    if (!SwagPath::Normalize(path, normalized, outError)) return false;
    const fs::path rel = eng::fromUtf8(normalized.S).relative_path();
    std::error_code ec;
    std::string onDisk;
    out = forWrite ? root_ / rel : caseFix_.resolve(root_, eng::utf8Generic(rel), &onDisk);
    if (!onDisk.empty())
        TraceLog(LOG_WARNING, "SCRIPT: '%s' is spelled '/%s' on disk; loading it, but fix the import (case matters on Linux)",
                 normalized.S.c_str(), onDisk.c_str());
    if (!forWrite && normalized.S.starts_with("/lib/") && !fs::exists(out, ec) && fs::exists(engine_ / rel, ec)) out = engine_ / rel;
    return true;
}

FString ScriptFileSystem::toGamePath(const fs::path& real) const {
    const auto rel = fs::relative(real, root_);
    if (!rel.empty() && *rel.begin() != "..") return FString("/" + eng::utf8Generic(rel));
    return FString("/" + eng::utf8Generic(fs::relative(real, engine_))); // an engine library
}

bool ScriptFileSystem::Read(FStringView path, FString& outText, FString& outError) const {
    fs::path real;
    if (!resolve(path, real, &outError)) return false;
    std::ifstream in(real, std::ios::binary);
    if (!in) {
        outError = FString::Printf("There's no file %s", FString(path).S.c_str());
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    outText = FString(ss.str());
    return true;
}

bool ScriptFileSystem::Write(FStringView path, const FString& text, FString& outError) {
    fs::path real;
    if (!resolve(path, real, &outError, true)) return false;
    std::error_code ec;
    fs::create_directories(real.parent_path(), ec);
    // All-or-nothing: write a temp file, then rename over the target.
    const fs::path tmp = real.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text.S;
        if (!out) {
            outError = FString::Printf("Couldn't write %s", real.string().c_str());
            return false;
        }
    }
    fs::rename(tmp, real, ec);
    if (ec) outError = FString(ec.message());
    return !ec;
}

bool ScriptFileSystem::Delete(FStringView path, FString& outError) {
    fs::path real;
    if (!resolve(path, real, &outError, true)) return false;
    std::error_code ec;
    fs::remove_all(real, ec);
    if (ec) outError = FString(ec.message());
    return !ec;
}

bool ScriptFileSystem::Exists(FStringView path) const {
    fs::path real;
    std::error_code ec;
    return resolve(path, real) && fs::is_regular_file(real, ec);
}

void ScriptFileSystem::List(FStringView dir, FStringView extension, TArray<FString>& outPaths) const {
    fs::path real;
    std::error_code ec;
    if (!resolve(dir, real) || !fs::is_directory(real, ec)) return;
    const std::string ext{FString(extension).S};
    std::vector<std::string> found;
    for (const auto& entry : fs::recursive_directory_iterator(real, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string p = toGamePath(entry.path()).S;
        if (ext.empty() || p.ends_with(ext)) found.push_back(p);
    }
    std::ranges::sort(found);
    for (auto& p : found) outPaths.Add(FString(std::move(p)));
}

bool ScriptFileSystem::MakeFolder(FStringView path, FString& outError) {
    fs::path real;
    if (!resolve(path, real, &outError, true)) return false;
    std::error_code ec;
    fs::create_directories(real, ec);
    if (ec) outError = FString(ec.message());
    return !ec;
}

} // namespace eng
