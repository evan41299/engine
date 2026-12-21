#pragma once
#include <cstddef>
#include <functional>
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

    // Edit menu operations act on the whole selection (each selected tree once).
    [[nodiscard]] bool hasSelection() const;
    void copy();
    void cut();
    void paste();
    /// Copies of the selection beside the originals (same parents), selected. `offset`: moved 1 m
    /// along x so they're visibly copies (Alt+drag duplicates in place and lets the gizmo move them).
    void duplicate(bool offset = true);
    void remove();
    /// Ctrl+G: a new empty "Group" at the selection's centre (under their shared parent, if any)
    /// with the selection attached under it, keeping where everything is. Selects the group.
    void group();

    static constexpr size_t kMaxSteps = 200;
    /// Around taking a snapshot of the scene (an undo step, the saved-state check): the Sequencer
    /// takes its preview off and puts it back. afterRestore: the scene was replaced (undo, reset).
    std::function<void()> beforeSnapshot, afterSnapshot, afterRestore;

private:
    [[nodiscard]] bool editing() const; // not playing
    void restore(const std::string& state);
    [[nodiscard]] std::vector<entt::entity> roots() const; // the selection without entities under another selected one

    EditorContext& ctx_;
    std::vector<std::string> undo_, redo_;
    std::string current_; // the scene as of the last commit
    std::string saved_;   // the scene as last saved/loaded
};
