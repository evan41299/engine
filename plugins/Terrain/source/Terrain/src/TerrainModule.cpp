// The Terrain plugin's runtime module: every Scene gets a TerrainSubsystem while the plugin is on.
#include <engine/plugin/Plugins.hpp>

#include "terrain/TerrainSubsystem.hpp"

namespace {

struct TerrainModule final : eng::plugins::Module {
    void startup() override {
        eng::scene_subsystems::add("Terrain", [](eng::Scene& s) { return std::make_unique<eng::TerrainSubsystem>(s); });
    }
    void shutdown() override { eng::scene_subsystems::remove("Terrain"); }
};

} // namespace

ENGINE_MODULE(Terrain, TerrainModule);
