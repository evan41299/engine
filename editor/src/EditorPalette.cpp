// What the command palette (Ctrl+P) lists: the editor's actions, the scene's entities, the project's
// (and the engine's) assets, and the Project Settings pages.
#include <ImGuizmo.h>

#include <engine/core/Platform.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>

#include "AssetCatalog.hpp"
#include "EditorLayer.hpp"
#include <engine/scene/Cloud.hpp>
#include <engine/scene/Effect.hpp>
#include "AssetPicker.hpp"
#include "EditorExtensions.hpp"
#include "Keymap.hpp"
#include "code/Languages.hpp"

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Application.hpp>

using namespace eng;
using editor::PaletteItem;

void EditorLayer::paletteItems(std::vector<PaletteItem>& out) {
    EditActions& edit = *actions_;
    Workspace::Prefs& prefs = workspace_->prefs();
    const bool sel = edit.hasSelection();
    const auto action = [&](std::string label, std::string shortcut, std::function<void()> run, bool enabled = true, std::string detail = {}) {
        out.push_back({PaletteItem::Action, std::move(label), std::move(detail), std::move(shortcut), std::move(run), enabled});
    };

    // Actions (the menus' and shortcuts', in one place).
    action("Save Scene", editor::keymap::label("file.save"), [this] { save(); });
    action("New Scene", "", [this] { guard([this] { newScene(); }); });
    action("Keyboard Shortcuts", "", [this] { keymapOpen_ = true; }, true, "see and change the editor's keys");
    action("Reload Scene", "", [this] { guard([this] { reload(); }); }, !scenePath_.empty());
    action(playing() ? "Stop" : "Play", editor::keymap::label("play.toggle"), [this] { playing() ? stop() : play(); });
    action(paused_ ? "Resume" : "Pause", editor::keymap::label("play.pause"), [this] { paused_ = !paused_; }, playing());
    action("Undo", editor::keymap::label("edit.undo"), [&edit] { edit.undo(); }, edit.canUndo());
    action("Redo", editor::keymap::label("edit.redo"), [&edit] { edit.redo(); }, edit.canRedo());
    action("Cut", editor::keymap::label("edit.cut"), [&edit] { edit.cut(); }, sel);
    action("Copy", editor::keymap::label("edit.copy"), [&edit] { edit.copy(); }, sel);
    action("Paste", editor::keymap::label("edit.paste"), [&edit] { edit.paste(); });
    action("Duplicate", editor::keymap::label("edit.duplicate"), [&edit] { edit.duplicate(); }, sel);
    action("Delete", editor::keymap::label("edit.delete"), [&edit] { edit.remove(); }, sel);
    action("Rename", editor::keymap::label("edit.rename"), [this] { renameSelection(); }, ctx_->selection.size() == 1);
    action("Group", editor::keymap::label("edit.group"), [&edit] { edit.group(); }, sel, "attach the selection under a new empty");
    action("Drop to Surface", editor::keymap::label("edit.drop"), [this] { dropSelection(); }, sel);
    action("Select All", editor::keymap::label("edit.selectAll"), [this] { selectAll(); });
    action("Select None", "Esc", [this] { ctx_->selection.clear(); }, sel);
    action("Focus Selection", "F", [this] { focusSelection(); }, sel);
    action("Move Tool", "W", [this] { gizmoOp_ = ImGuizmo::TRANSLATE; });
    action("Rotate Tool", "E", [this] { gizmoOp_ = ImGuizmo::ROTATE; });
    action("Scale Tool", "R", [this] { gizmoOp_ = ImGuizmo::SCALE; });
    action(prefs.showGizmos ? "Hide Gizmos" : "Show Gizmos", "G", [&prefs] { prefs.showGizmos = !prefs.showGizmos; });
    action(prefs.gizmoWorld ? "Gizmo in Local Space" : "Gizmo in World Space", "", [&prefs] { prefs.gizmoWorld = !prefs.gizmoWorld; });
    action(prefs.snap ? "Snap Off" : "Snap On", "", [&prefs] { prefs.snap = !prefs.snap; });
    action("Reset Layout", "", [this] { workspace_->resetLayout(); });
    for (const eng::ViewModeInfo& m : eng::kViewModes) // View Mode menu
        action(std::string("View Mode: ") + m.name, viewModeShortcut(m.mode) ? viewModeShortcut(m.mode) : "",
               [&prefs, name = m.name] { prefs.viewMode = name; }, true, m.tip);
    action(prefs.showCollision ? "Hide Collision" : "Show Collision", "", [&prefs] { prefs.showCollision = !prefs.showCollision; });
    action(prefs.showBounds ? "Hide Bounds" : "Show Bounds", "", [&prefs] { prefs.showBounds = !prefs.showBounds; });
    action(prefs.debugOverlay ? "Debug Overlay Off" : "Debug Overlay On", editor::keymap::label("view.debugOverlay"), [this] { toggleDebugOverlay(); }, eng::DebugDraw::kEnabled,
           "debug drawing, Debug only meshes and collision during Play");
    for (int p = 0; p < Workspace::PanelCount; ++p) // every panel: open (and bring to front)
        action(std::string("Show ") + Workspace::kWindow[p], "", [this, p] {
            *workspace_->open(static_cast<Workspace::Panel>(p)) = true;
            ImGui::SetWindowFocus(Workspace::kWindow[p]);
        });

    // Entities: select it and frame it.
    for (auto [e, tag] : scene_->registry().view<const Tag>().each()) {
        const entt::entity parent = hierarchy::parentOf(scene_->registry(), e);
        const auto* ptag = parent == entt::null ? nullptr : scene_->registry().try_get<Tag>(parent);
        out.push_back({PaletteItem::Entity, tag.name, ptag ? "under " + ptag->name : std::string{}, {}, [this, e] {
                           ctx_->selection.set(e);
                           focusSelection();
                       }});
    }

    // Assets: opened the way the Content Browser opens them.
    for (const editor::AssetEntry& a : editor::scanAssets(app_->assets().root(), eng::engineContentDir())) {
        if (a.kind == AssetKind::Folder) continue;
        const std::filesystem::path file = app_->assets().path(a.key);
        std::function<void()> run;
        switch (a.kind) {
        case AssetKind::Scene: run = [this, file] { openScene(file); }; break;
        case AssetKind::Prefab: run = [this, file] { ctx_->openPrefab(file); }; break;
        case AssetKind::Model3D: // the Rig Editor (RigTools) if it's on, else where it is in the Content Browser
            if (const auto* rig = editor::extensions::assetOpener(a.key + ".rig.json")) run = [this, rig, key = a.key] { rig->open(*ctx_, key + ".rig.json"); };
            else run = [key = a.key] { editor::browseTo(key); };
            break;
        case AssetKind::MasterMaterial:
        case AssetKind::MaterialInstance: run = [this, key = a.key] { ctx_->editMaterial(key); }; break;
        case AssetKind::Sequence: run = [this, key = a.key] { if (ctx_->openSequence) ctx_->openSequence(key); }; break;
        case AssetKind::Picture:
        case AssetKind::Audio: run = [key = a.key] { editor::browseTo(key); }; break;
        default:
            if (const auto* opener = editor::extensions::assetOpener(a.key)) run = [this, opener, key = a.key] { opener->open(*ctx_, key); }; // a plugin's type
            else if ((a.key.ends_with(eng::Effect::kExtension) || a.key.ends_with(eng::CloudEffect::kExtension)) && ctx_->editEffect)
                run = [this, key = a.key] { ctx_->editEffect(key); };
            else if (code::isCodeFile(file)) run = [this, file] { openCode(file, 0); };
        }
        if (!run) continue;
        out.push_back({PaletteItem::Asset, a.name, a.key, {}, std::move(run)});
    }

    // Project Settings pages.
    if (settingsPages_.empty()) buildSettingsPages();
    for (const editor::SettingsPage& page : settingsPages_)
        out.push_back({PaletteItem::Setting, std::string(page.name), std::string("Project Settings > ") + page.group, {}, [this, name = std::string(page.name)] {
                           workspace_->prefs().settingsPage = name;
                           *workspace_->open(Workspace::ProjectSettings) = true;
                           ImGui::SetWindowFocus(Workspace::kWindow[Workspace::ProjectSettings]);
                       }});
}
