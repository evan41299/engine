// The Destruction plugin's runtime module: the Destructible component, and every Scene gets a DestructionSubsystem
// (hits, breaking, debris) while the plugin is on.
#include <engine/plugin/Plugins.hpp>

#include "destruction/Destruction.hpp"

namespace {

struct DestructionModule final : eng::plugins::Module {
    void startup() override {
        eng::destruction::registerTypes();
        eng::scene_subsystems::add("Destruction", [](eng::Scene& s) { return std::make_unique<eng::DestructionSubsystem>(s); });
    }
    void shutdown() override { eng::scene_subsystems::remove("Destruction"); }
};

} // namespace

ENGINE_MODULE(Destruction, DestructionModule);
