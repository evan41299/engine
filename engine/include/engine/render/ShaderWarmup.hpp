#pragma once
// Shaders compiled up front, behind a loading screen, instead of in the middle of play: the first draw with a material
// (a particle effect's, a broken wall's pieces) compiles its program then, a hitch of tens to hundreds of ms (more on
// some drivers, which only finish at that first draw). gather() lists every material variant the level can draw with:
// its meshes and emitters, what its subsystems add (Destruction's pieces), and what the project can spawn into it
// (prefabs, particle systems, the built-in effects); step() compiles them a few at a time so the screen can show
// progress. Compiled programs are also kept on disk (gfx::setProgramCache): the next run loads them quickly.
//
//     ShaderWarmup warm;
//     warm.gather(scene);
//     while (!warm.step(materials, 0.02)) drawLoadingScreen(warm.progress(), "Preparing shaders", warm.current());
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/scene/SceneSubsystem.hpp"

namespace eng {

class AssetManager;
class MaterialLibrary;
class Scene;

class ShaderWarmup {
public:
    /// Everything the level and what can be spawned into it draws with (added to what's listed already).
    void gather(const Scene& scene);
    void add(std::string material, MaterialVariant variant);
    /// Compiles for about `seconds` (at least one): true when all are done.
    bool step(MaterialLibrary& materials, double seconds);
    [[nodiscard]] bool done() const noexcept { return next_ >= list_.size(); }
    [[nodiscard]] float progress() const noexcept { return list_.empty() ? 1.0f : static_cast<float>(next_) / static_cast<float>(list_.size()); }
    [[nodiscard]] size_t total() const noexcept { return list_.size(); }
    /// What it's compiling next (a material key, for the screen).
    [[nodiscard]] std::string_view current() const noexcept { return done() ? std::string_view{} : std::string_view(list_[next_].material); }
    /// Variants that really compiled (the rest were ready).
    [[nodiscard]] size_t compiled() const noexcept { return compiled_; }
    void clear();

private:
    void gatherAssets(const AssetManager& assets);
    std::vector<MaterialUse> list_;
    std::set<std::pair<std::string, MaterialVariant>> seen_;
    size_t next_ = 0, compiled_ = 0;
};

/// The loading screen: the whole window, a title, a bar, what it's on. Between BeginDrawing / EndDrawing.
void drawLoadingScreen(float progress, std::string_view title, std::string_view detail = {});

} // namespace eng
