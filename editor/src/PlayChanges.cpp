#include "PlayChanges.hpp"

#include <vector>

#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

namespace editor {

void PlayChanges::start(const eng::Scene& scene) {
    scene_ = &scene;
    changes_.clear();
}

void PlayChanges::note(entt::entity e, std::string_view component) {
    if (!scene_ || !scene_->registry().valid(e)) return;
    const eng::EntityId id = scene_->idOf(e);
    std::string json = eng::scene_io::componentToJson(*scene_, e, component);
    if (!id || json.empty()) return;
    const auto* tag = scene_->registry().try_get<eng::Tag>(e);
    changes_[{id.value, std::string(component)}] = {tag ? tag->name : std::string("Entity"), std::move(json)};
}

std::string PlayChanges::summary(size_t maxEntities) const {
    std::vector<std::pair<std::string, std::string>> entities; // name, "Transform, Tag"
    uint64_t last = 0;
    for (const auto& [key, c] : changes_) { // ordered by entity id: an entity's components are together
        if (entities.empty() || key.first != last) entities.emplace_back(c.entity, key.second);
        else entities.back().second += ", " + key.second;
        last = key.first;
    }
    std::string out;
    for (size_t i = 0; i < entities.size() && i < maxEntities; ++i)
        out += (i ? ", " : "") + entities[i].first + " (" + entities[i].second + ")";
    if (entities.size() > maxEntities) out += " and " + std::to_string(entities.size() - maxEntities) + " more";
    return out;
}

int PlayChanges::apply(eng::Scene& scene) const {
    int applied = 0;
    for (const auto& [key, c] : changes_) {
        const entt::entity e = scene.find(eng::EntityId{key.first});
        if (e != entt::null && eng::scene_io::componentFromJson(scene, e, key.second, c.json)) ++applied;
    }
    return applied;
}

} // namespace editor
