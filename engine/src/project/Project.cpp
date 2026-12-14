#include "engine/project/Project.hpp"

#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace eng {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

} // namespace

std::optional<Project> Project::load(const fs::path& path, std::string* error) {
    std::error_code ec;
    const fs::path file = fs::is_directory(path, ec) ? path / kFileName : path;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        fail(error, "No " + std::string(kFileName) + " in " + file.parent_path().string());
        return std::nullopt;
    }
    try {
        const json j = json::parse(in);
        if (j.value("format", 0) > kFormat) {
            fail(error, "This project was made by a newer engine version");
            return std::nullopt;
        }
        Project p;
        p.root = fs::absolute(file.parent_path(), ec).lexically_normal();
        p.name = j.value("name", p.root.filename().string());
        p.startupScene = j.value("startupScene", p.startupScene);
        return p;
    } catch (const json::exception& ex) {
        fail(error, std::string(kFileName) + ": " + ex.what());
        return std::nullopt;
    }
}

bool Project::save(std::string* error) const {
    const json j{{"format", kFormat}, {"name", name}, {"startupScene", startupScene}};
    std::ofstream out(file(), std::ios::binary | std::ios::trunc);
    out << j.dump(2) << '\n';
    return out ? true : fail(error, "Couldn't write " + file().string());
}

std::optional<Project> Project::create(const fs::path& root, std::string name, std::string* error) {
    std::error_code ec;
    if (fs::exists(root / kFileName, ec)) {
        fail(error, "There's already a project in " + root.string());
        return std::nullopt;
    }
    Project p;
    p.root = fs::absolute(root, ec).lexically_normal();
    p.name = std::move(name);
    for (const char* folder : kAssetFolders) fs::create_directories(p.assets() / folder, ec);
    if (ec) {
        fail(error, "Couldn't create " + p.assets().string() + ": " + ec.message());
        return std::nullopt;
    }
    std::ofstream(p.root / ".gitignore") << ".engine/\n";
    if (!p.save(error)) return std::nullopt;
    return p;
}

} // namespace eng
