#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>

#include <nlohmann/json.hpp>

#include <engine/scene/Sequence.hpp>

struct EditorContext;
class PoseEditing;

namespace editor {

/// The Sequencer panel (Unreal's): edits a sequence (engine/scene/Sequence.hpp) and previews it on
/// the level.
///
/// Previewing changes the level, so it's undone around anything that keeps the level: undo
/// steps and saving see the level without it (restoreScene / reapply, called by EditActions'
/// hooks), Play stops it. The level's own values come back when the panel closes.
///
/// Auto-key: with it on, any change to the selection or to an animated property (Inspector, gizmo,
/// flying a piloted camera) is keyed at the playhead; a property that wasn't animated gets a track
/// (and, past the start, a key at 0 with what it was).
class Sequencer {
public:
    void open(EditorContext& ctx, const std::string& key);
    void draw(EditorContext& ctx, bool* visible);
    /// Every frame: playback, auto-key, and applying the sequence when the playhead moved.
    /// `active`: the panel is open and the game isn't playing (else the preview stops).
    void update(EditorContext& ctx, float dt, bool active);
    /// The level without the preview (for undo snapshots and saving), and the preview back on.
    void restoreScene(EditorContext& ctx);
    void reapply(EditorContext& ctx);
    /// The level was replaced (undo, load): what it holds now is its own (un-previewed) state.
    void sceneReplaced();
    void stopPreview(EditorContext& ctx);

    [[nodiscard]] bool previewing() const noexcept { return previewing_; }
    [[nodiscard]] bool focused() const noexcept { return focused_; }
    [[nodiscard]] bool isPlaying() const noexcept { return playing_; }
    [[nodiscard]] bool dirty() const noexcept { return dirty_; }
    [[nodiscard]] const std::string& key() const noexcept { return key_; }
    [[nodiscard]] eng::seq::Sequence& sequence() noexcept { return seq_; }
    [[nodiscard]] float time() const noexcept { return time_; }
    void setTime(float t);
    bool autoKey = false;
    PoseEditing* pose = nullptr; ///< the viewport's pose tools (the toolbar's Pose button turns them on)
    /// A pose tool changed a BonePose property: keyed at the playhead (Auto-key or not: posing is animating here).
    void keyPose(EditorContext& ctx, entt::entity e, const std::string& property, const nlohmann::json& before, const nlohmann::json& after);
    bool lockCamera = true; // look through the camera cut track's camera (piloting it)
    bool save(EditorContext& ctx);

private:
    struct Restore {
        eng::EntityId id;
        std::string component, property;
        nlohmann::json value;
    };
    struct Baseline {
        eng::EntityId id;
        nlohmann::json components;
    };
    struct KeyRef {
        int track = -1; // -1: the camera cut row
        int key = -1;
    };
    /// A row of the timeline: the cut row, an entity (binding), one of its components, or a track.
    struct Row {
        enum class Type : uint8_t { Cut, Entity, Component, Track, Animation } type = Type::Cut; // Animation: its clip sections
        int binding = -1;
        std::string component = {};
        int track = -1;
    };

    void captureRestore(EditorContext& ctx);
    void detectEdits(EditorContext& ctx);
    void rebuildBaseline(EditorContext& ctx);
    void applyNow(EditorContext& ctx);
    void keyChange(EditorContext& ctx, eng::EntityId id, const std::string& component, const std::string& property, const nlohmann::json& before,
                   const nlohmann::json& after);
    int addTrack(EditorContext& ctx, entt::entity e, const std::string& component, const std::string& property);
    /// Adds the entity (its row) with Transform's tracks keyed at the playhead, as Unreal does. Returns its binding.
    int addEntity(EditorContext& ctx, entt::entity e);
    void removeEntity(int binding);
    /// `e`'s properties of `component` (or every component's when empty) as menu items that add a track.
    void propertyMenu(EditorContext& ctx, entt::entity e, const std::string& component);
    [[nodiscard]] std::vector<Row> rows() const;
    size_t key(eng::seq::Track& t, float time, const eng::seq::Value& v); ///< sets a key (a new track's first: newKeys)
    void select(EditorContext& ctx, entt::entity e);                     ///< in the level, its Inspector tab up front
    [[nodiscard]] std::string groupKey(int binding, const std::string& component = {}) const;
    [[nodiscard]] std::string label(EditorContext& ctx, const eng::seq::Binding& b) const;
    [[nodiscard]] float snap(float t) const;

    void toolbar(EditorContext& ctx);
    void addTrackMenu(EditorContext& ctx);
    void keyStrip(EditorContext& ctx);
    void timeline(EditorContext& ctx);
    void poseTools(EditorContext& ctx);
    /// A menu of the clips `e` can play; picking one adds a section of it at the playhead (or sets `into`'s clip).
    void clipMenu(EditorContext& ctx, entt::entity e, int binding, eng::seq::ClipSection* into = nullptr);
    void animationRow(EditorContext& ctx, int binding, float y, float rowH, float x0, float x1, float pps);

    std::string key_;
    eng::seq::Sequence seq_;
    bool dirty_ = false, focused_ = false;
    float time_ = 0.0f;
    bool playing_ = false, loop_ = true;
    bool previewing_ = false, restored_ = false, needApply_ = true;
    std::vector<Restore> restore_;
    std::vector<Baseline> baseline_;
    std::optional<KeyRef> selected_;
    int selectedTrack_ = -1;
    bool draggingKey_ = false;
    int dragSection_ = -1, dragEdge_ = 0; // a clip section being dragged (edge: 0 whole, 1 its end)
    float dragFrom_ = 0.0f, dragStart_ = 0.0f, dragEnd_ = 0.0f;
    entt::entity pilotedByUs_ = entt::null;
public:
    eng::seq::Interp newKeys = eng::seq::Interp::Smooth; ///< a track's first key (the editor keeps the choice)

private:
    std::vector<std::string> collapsed_; // groupKey()s of folded entity / component rows
    std::string status_;
    // Bake
    std::string bakeName_ = "Baked", bakePack_;
    bool bakeRootMotion_ = false;
};

} // namespace editor
