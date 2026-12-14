#pragma once
#include <cstddef>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>

struct EditorContext;

/// Edit menu operations and undo history.
///
/// Undo is snapshot-based: every committed step stores the whole scene as JSON. Scenes here are
/// small, so this is cheap, can't drift out of sync with the scene, and covers every kind of edit
/// (inspector, gizmo, hierarchy, paste) without each one recording its own command. If scenes grow
/// large, the next step is diffing snapshots or switching to per-component commands.
class EditActions {
public:
    explicit EditActions(EditorContext& ctx) : ctx_(ctx) {}

    /// The scene was replaced (load, new scene): it becomes the baseline. saved = it matches disk.
    void reset(bool saved);
    /// Records the scene as an undo step if it changed since the last one. No-op while playing.
    void commit();
    void markSaved();
    [[nodiscard]] bool dirty() const noexcept { return current_ != saved_; }

    [[nodiscard]] bool canUndo() const noexcept;
    [[nodiscard]] bool canRedo() const noexcept;
    void undo();
    void redo();

    [[nodiscard]] bool hasSelection() const;
    void copy();
    void cut();
    void paste();
    void duplicate();
    void remove();

    static constexpr size_t kMaxSteps = 200;

private:
    [[nodiscard]] bool editing() const; // not playing
    void restore(const std::string& state);
    void pasteText(const std::string& json, entt::entity parent);

    EditorContext& ctx_;
    std::vector<std::string> undo_, redo_;
    std::string current_; // the scene as of the last commit
    std::string saved_;   // the scene as last saved/loaded
};
