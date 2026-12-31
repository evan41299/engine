#pragma once
// The Particle System editor (Unreal's Niagara editor, small): one window for a particle system (.fx.json), a stack of
// emitters played together. Left, a live preview in a little world of its own (the real renderer, particles and cloud
// puffs as the game draws them), looping while you tune; right, the emitter stack (enable, solo, reorder, add from the
// built-in looks, remove) and the selected emitter's settings: sprite particles (spawn, motion, life, look) or a cloud
// (billowing dust / smoke / steam), each with its offset and start delay. A .cloud.json opens here as one cloud emitter.
// Opened from the Content Browser (double-click, New Particle System).
#include <memory>
#include <string>

#include <entt/entity/entity.hpp>

#include <engine/scene/Effect.hpp>

struct EditorContext;

namespace editor {

class PreviewWorld;

class ParticleSystemEditor {
public:
    ParticleSystemEditor();
    ~ParticleSystemEditor();
    void open(std::string key);
    void draw(EditorContext& ctx);
    [[nodiscard]] bool isOpen() const noexcept { return open_; }

private:
    void load(EditorContext& ctx);
    bool save(EditorContext& ctx);
    void preview(EditorContext& ctx, float width, float height);
    void stack(EditorContext& ctx);
    void properties(EditorContext& ctx);
    /// What plays: the asset with Solo and Enabled applied.
    [[nodiscard]] std::shared_ptr<const eng::Effect> playing() const;
    void replay();
    /// After an edit: the emitters' new settings into what's playing (structure changed: start over).
    void edited();

    std::string key_;
    eng::Effect effect_;
    int selected_ = 0, solo_ = -1;
    bool open_ = false, focus_ = false, dirty_ = false, loop_ = true;
    float speed_ = 1.0f, gap_ = 0.0f;
    std::string status_;
    std::unique_ptr<PreviewWorld> view_;
    entt::entity player_ = entt::null;
};

} // namespace editor
