#include "engine/project/Project.hpp"

#include <algorithm>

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
        if (const auto it = j.find("settings"); it != j.end() && it->is_object()) {
            ProjectSettings& s = p.settings;
            s.physicsRate = std::clamp(it->value("physicsRate", s.physicsRate), 10, 1000);
            s.physicsSubSteps = std::clamp(it->value("physicsSubSteps", s.physicsSubSteps), 1, 16);
            s.scriptRate = std::clamp(it->value("scriptRate", s.scriptRate), 1, 1000);
            s.renderScale = std::clamp(it->value("renderScale", s.renderScale), 0.1f, 2.0f);
            s.maxFps = std::max(0, it->value("maxFps", s.maxFps));
            s.vsync = it->value("vsync", s.vsync);
            s.windowWidth = std::max(320, it->value("windowWidth", s.windowWidth));
            s.windowHeight = std::max(200, it->value("windowHeight", s.windowHeight));
            s.fullscreen = it->value("fullscreen", s.fullscreen);
            s.msaa = it->value("msaa", s.msaa);
            if (const auto l = it->find("lighting"); l != it->end() && l->is_object()) {
                LightingSettings& lt = s.lighting;
                lt.method = illuminationFrom(l->value("method", std::string(toString(lt.method)))).value_or(lt.method);
                if (const auto sh = l->find("shadows"); sh != l->end() && sh->is_object()) {
                    ShadowSettings& d = lt.shadows;
                    d.cascades = std::clamp(sh->value("cascades", d.cascades), 1, ShadowSettings::kMaxCascades);
                    d.resolution = std::clamp(sh->value("resolution", d.resolution), 256, 8192);
                    d.distance = std::clamp(sh->value("distance", d.distance), 1.0f, 1000.0f);
                    d.splitLambda = std::clamp(sh->value("splitLambda", d.splitLambda), 0.0f, 1.0f);
                    d.bias = sh->value("bias", d.bias);
                    d.normalBias = sh->value("normalBias", d.normalBias);
                    d.softness = std::clamp(sh->value("softness", d.softness), 0, 3);
                    d.strength = std::clamp(sh->value("strength", d.strength), 0.0f, 1.0f);
                    d.blend = std::clamp(sh->value("blend", d.blend), 0.0f, 0.5f);
                }
            }
        }
        return p;
    } catch (const json::exception& ex) {
        fail(error, std::string(kFileName) + ": " + ex.what());
        return std::nullopt;
    }
}

bool Project::save(std::string* error) const {
    const ProjectSettings& s = settings;
    const ShadowSettings& sh = s.lighting.shadows;
    const json j{{"format", kFormat},
                 {"name", name},
                 {"startupScene", startupScene},
                 {"settings",
                  {{"physicsRate", s.physicsRate}, {"physicsSubSteps", s.physicsSubSteps}, {"scriptRate", s.scriptRate},
                   {"renderScale", s.renderScale}, {"maxFps", s.maxFps}, {"vsync", s.vsync}, {"windowWidth", s.windowWidth},
                   {"windowHeight", s.windowHeight}, {"fullscreen", s.fullscreen}, {"msaa", s.msaa},
                   {"lighting",
                    {{"method", toString(s.lighting.method)},
                     {"shadows",
                      {{"cascades", sh.cascades}, {"resolution", sh.resolution}, {"distance", sh.distance},
                       {"splitLambda", sh.splitLambda}, {"bias", sh.bias}, {"normalBias", sh.normalBias},
                       {"softness", sh.softness}, {"strength", sh.strength}, {"blend", sh.blend}}}}}}}};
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
