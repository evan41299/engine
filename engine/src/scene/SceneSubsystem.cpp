#include "engine/scene/SceneSubsystem.hpp"

#include <algorithm>

namespace eng::scene_subsystems {

namespace {
std::vector<Entry>& entries() {
    static std::vector<Entry> list;
    return list;
}
uint64_t gGeneration = 1;
} // namespace

void add(std::string name, Factory factory) {
    remove(name);
    entries().push_back({std::move(name), std::move(factory)});
    ++gGeneration;
}

void remove(std::string_view name) {
    if (std::erase_if(entries(), [&](const Entry& e) { return e.name == name; })) ++gGeneration;
}

const std::vector<Entry>& all() { return entries(); }

uint64_t generation() { return gGeneration; }

} // namespace eng::scene_subsystems
