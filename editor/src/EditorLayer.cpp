#include "ui/NumberFields.hpp"
#include "AssetPicker.hpp"
#include "Hiding.hpp"
#include "sequencer/Sequencer.hpp"
#include "EditorLayer.hpp"

#include <engine/anim/Animator.hpp>
#include "Keymap.hpp"
#include "ModelMaterial.hpp"
#include "engine/scene/CameraLens.hpp"
#include "EditorExtensions.hpp"
#include "modeling/ModelingMode.hpp"
#include "SelectionMode.hpp"
#include "DockTabs.hpp"
#include "quickmenu/QuickMenuSettings.hpp"
#include "PluginsWindow.hpp"
#include <engine/plugin/Plugins.hpp>
#include <engine/game/Registry.hpp>

#include "InputBindingsUI.hpp"
#include "NameCheck.hpp"
#include "FieldInspector.hpp"
#include "code/SwagAssist.hpp"
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <cfloat>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h> // BeginViewportSideBar
// ImGuizmo.h needs imgui.h first (kept in its own block so include sorting can't swap them).
#include <ImGuizmo.h>

#include <imgui_stdlib.h>
#include <rlImGui.h>

#include <engine/core/Profiler.hpp>
#include <engine/core/Application.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/gfx/Gfx.hpp>
#include <engine/scene/Effect.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include "Assets.hpp"
#include "PrefabEditor.hpp"
#include "RenderImage.hpp"
#include "ViewportTools.hpp"

using namespace eng;

namespace {

using viewport::ctrlDown;
using viewport::shiftDown;

/// A button that looks pressed while `active` (tool selection).
bool toggleButton(const char* label, bool active) {
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::Button(label);
    if (active) ImGui::PopStyleColor();
    return clicked;
}

} // namespace

// ---- lifecycle ---------------------------------------------------------------------------------

void EditorLayer::onAttach(Application& app) {
    app_ = &app;
    workspace_ = std::make_unique<Workspace>(); // before the first ImGui frame: loads the saved layout
    editor::keymap::load(workspace_->configDir() / "keymap.json"); // the user's own shortcuts (Edit > Keyboard Shortcuts)
    editor::bindEngineContentToggle(&workspace_->prefs().pickerEngineContent);
    editor::bindBrowseTo([this](const std::string& key) { // Ctrl+B / the magnifier buttons
        if (!browser_.reveal(key)) return;
        *workspace_->open(Workspace::ContentBrowser) = true;
        ImGui::SetWindowFocus("Content Browser");
    });
    ui::configureNumberFields(); // click a number field to type in it (ui/NumberFields.hpp)
    settings_.init(workspace_->configDir());   // style.ini (or the Engine theme)
    scene_ = std::make_unique<Scene>(app.assets());
    scripts_ = std::make_unique<ScriptSystem>(app.assets().root(), app.input(), app.audio());
    ctx_ = std::make_unique<EditorContext>(EditorContext{*scene_, *scripts_, {}, entt::null, {}, nullptr, {}, {}, {}, {}, &app.materials(), {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}});
    ctx_->scenePath = [this] { return scenePath_; };
    ctx_->setMode = [this](const std::string& name) { pendingMode_ = name; };
    ctx_->focus = [this](Vector3 center, float radius) { camera_.focus(center, std::max(radius, 0.25f)); };
    ctx_->pilot = [this](entt::entity e) { pilot(e); };
    ctx_->viewAngles = [this](float yaw, float pitch, bool relative) {
        if (relative) yaw += camera_.yaw() * RAD2DEG, pitch += camera_.pitch() * RAD2DEG;
        camera_.orbitTo(yaw * DEG2RAD, pitch * DEG2RAD);
    };
    actions_ = std::make_unique<EditActions>(*ctx_);
    ctx_->actions = actions_.get();
    ctx_->openScene = [this](const std::filesystem::path& f) { openScene(f); };
    ctx_->placeAsset = [this](const std::string& asset, Vector3 at) { placeAsset(asset, at); };
    ctx_->openCode = [this](const std::filesystem::path& file, int line) { openCode(file, line); };
    prefab_ = std::make_unique<PrefabEditor>(app.assets(), app.materials(), app.input(), app.audio(), [&app] { app.allowInputThroughUi(); });
    ctx_->openPrefab = [this](const std::filesystem::path& file) {
        prefab_->open(file);
        *workspace_->open(Workspace::Prefab) = true;
    };
    ctx_->openPanel = [this](const std::string& name) {
        *workspace_->open(name) = true;
        ImGui::SetWindowFocus(name.c_str());
    };
    ctx_->editMaterial = [this](const std::string& key) {
        material_.open(key);
        *workspace_->open(Workspace::Material) = true;
    };
    pipeline_ = std::make_unique<RenderPipeline>(app.materials());
    session_ = std::make_unique<GameSession>(*scene_, *scripts_, app.input());
    registerConsole();
    // Interactable options' "call" / "condition" pickers: the target's script functions, then its components' actions.
    editor::callSuggestions() = [this](const eng::Scene& scene, entt::entity target) {
        std::vector<std::string> out;
        if (const auto* script = scene.registry().try_get<eng::Script>(target); script && !script->path.empty()) out = scripts_->functions(script->path);
        for (std::string& a : eng::Interactions::actionsFor(scene, target)) out.push_back(std::move(a));
        return out;
    };
    gameView_ = std::make_unique<GameView>(app.materials(), pipeline_.get()); // one view: the editor's pipeline (GI stays warm)
    gizmoOp_ = ImGuizmo::TRANSLATE;
    // Built-in modes (plugins add theirs, e.g. Landscape on 2). Unreal's numbers.
    editor::extensions::addMode({"Selection", 1, "Select, move, rotate and scale things (the gizmo: W/E/R, G shows it; M moves Blender-style; H hides)",
                                 [] { return std::make_unique<editor::SelectionMode>(); }});
    editor::extensions::addPanel({"Pixel Editor", [this](EditorContext& c, bool* open) { pixel_.draw(c, open); }});
    editor::extensions::addPanel({"Sequencer", [this](EditorContext& c, bool* open) {
                                      static constexpr eng::seq::Interp kModes[]{eng::seq::Interp::Smooth, eng::seq::Interp::Linear, eng::seq::Interp::Constant};
                                      float& pref = workspace_->prefs().sequencerNewKeys; // 0 Smooth, 1 Linear, 2 Constant
                                      sequencer_.newKeys = kModes[std::clamp(static_cast<int>(pref), 0, 2)];
                                      sequencer_.draw(c, open);
                                      pref = static_cast<float>(std::ranges::find(kModes, sequencer_.newKeys) - std::begin(kModes));
                                  }});
    profiler_.bench.start = [this] { startBench(); };
    ctx_->runState = [this] { return !playing() ? 0 : runMode_ == RunMode::Simulate ? 1 : 2; };
    ctx_->viewportImage = [this] { return viewportImage_; };
    ctx_->remote.holder = [this](EntityId id) { return coopHolder(id); };
    ctx_->remote.record = [this](int member, const std::string& label, EntityId id, const std::string& before) {
        const entt::entity e = scene_->find(id);
        editor::EditStep step{label, {}};
        step.edits.push_back({id, {}, before, editor::CoopHistory::capture(*scene_, e)});
        if (e != entt::null)
            if (const entt::entity up = hierarchy::parentOf(scene_->registry(), e); up != entt::null) step.edits.back().parent = scene_->idOf(up);
        coopHistory_.record(member, std::move(step));
        if (!playing()) actions_->commit();
    };
    ctx_->remote.step = [this](int member, bool undo) {
        const auto blocked = [this](EntityId id) { return coopHolder(id) >= 0; };
        std::string what = undo ? coopHistory_.undo(member, *scene_, blocked) : coopHistory_.redo(member, *scene_, blocked);
        if (!what.empty()) {
            ctx_->selection.prune(scene_->registry());
            if (!playing()) actions_->commit();
        }
        return what;
    };
    ctx_->remote.counts = [this](int member) { return std::pair{coopHistory_.undoCount(member), coopHistory_.redoCount(member)}; };
    ctx_->editEffect = [this](const std::string& key) { effects_.open(key); };
    ctx_->projectSettings = &project_.settings;
    ctx_->openSequence = [this](const std::string& key) {
        sequencer_.open(*ctx_, key);
        ctx_->openPanel("Sequencer");
    };
    // Undo steps and the unsaved-changes check see the level without the Sequencer's preview.
    sequencer_.pose = &pose_;
    pose_.onPosed = [this](entt::entity e, const std::string& property, const nlohmann::json& before, const nlohmann::json& after) {
        sequencer_.keyPose(*ctx_, e, property, before, after);
    };
    actions_->beforeSnapshot = [this] { sequencer_.restoreScene(*ctx_); };
    actions_->afterSnapshot = [this] { sequencer_.reapply(*ctx_); };
    actions_->afterRestore = [this] { sequencer_.sceneReplaced(); };
    struct PaintMode final : editor::EditorMode { // Unreal's Mesh Paint slot: painting textures, in the Pixel Editor
        void enter(EditorContext& c) override { c.openPanel("Pixel Editor"); }
        [[nodiscard]] std::string status() const override { return "Paint: draw pixel art and sprite textures in the Pixel Editor (Ctrl+N new, Ctrl+O open, Ctrl+S save)"; }
    };
    editor::extensions::addMode({"Paint", 4, "Paint pixel art and sprite textures (the Pixel Editor)", [] { return std::make_unique<PaintMode>(); }});
    editor::extensions::addMode({"Modeling", 5, "Build and edit meshes in the level, with Blender's keys (Tab: edit the mesh)",
                                 [] { return std::make_unique<editor::ModelingMode>(); }});
    app.events().sink<FileDropped>().connect<&EditorLayer::onFileDropped>(*this);

    // Which project: the one asked for, else the most recent that still exists, else the Demo.
    bool opened = requested_ && openProject(*requested_);
    for (const std::string& recent : workspace_->recentProjects()) {
        if (opened) break;
        opened = openProject(recent);
    }
    if (!opened && !openProject(defaultProjectDir())) TraceLog(LOG_ERROR, "EDITOR: no project could be opened");
}

void EditorLayer::onDetach() {
    app_->events().sink<FileDropped>().disconnect<&EditorLayer::onFileDropped>(*this);
    mode_->exit(*ctx_); // a mesh being edited is saved
    mode_ = std::make_unique<editor::EditorMode>();
    session_->stop(); // before the scene it points at goes away
    scripts_->stop();
    session_.reset();
    gameView_.reset();
    actions_.reset();
    ctx_.reset();
    scene_.reset();
    scripts_.reset();
    pipeline_.reset();
    workspace_.reset(); // saves imgui.ini; must happen before ImGui shuts down
}

// ---- projects and scene files ------------------------------------------------------------------

bool EditorLayer::openProject(const std::filesystem::path& path) {
    std::string error;
    auto project = Project::load(path, &error);
    if (!project) {
        TraceLog(LOG_WARNING, "EDITOR: can't open project %s: %s", eng::utf8(path).c_str(), error.c_str());
        return false;
    }
    if (playing()) stop();
    code_.closeAll(); // the user already chose what to do with unsaved tabs (guard)
    prefab_->close();
    scene_->clear(); // every asset handle is about to become invalid
    ctx_->selection.clear();
    app_->assets().setRoot(project->assets());
    if (!std::getenv("ENGINE_NO_SHADER_CACHE")) eng::gfx::setProgramCache(project->root / ".engine" / "cache" / "shaders"); // per project
    scripts_->setAssetRoot(project->assets());
    browser_.setRoot(project->assets(), project->scratch() / "trash");
    ctx_->prefabDir = project->assets() / "prefabs";
    project_ = std::move(*project);
    applyPlugins();
    applyProjectSettings();
    workspace_->addRecentProject(project_.root.string());
    TraceLog(LOG_INFO, "EDITOR: opened project %s (%s)", project_.name.c_str(), eng::utf8(project_.root).c_str());
    reportNonPortableNames(project_.assets());
    reportGameCode();

    std::error_code ec;
    app_->input().setLogGamepads(true); // for now: every pad press in the Log (Project Settings > Players turns it off)
    setMode(modeName_); // the starting mode for real (mode_ was a blank placeholder: Selection's M did nothing until you switched modes)
    if (std::filesystem::exists(project_.startupScenePath(), ec)) loadScene(project_.startupScenePath());
    else newScene();
    // ENGINE_OPEN_ASSET=<key>: open that asset in its editor (a plugin's too) as the project opens (handy with --frames
    // --screenshot to look at a window from a script).
    if (std::getenv("ENGINE_FULLSCREEN")) setFullscreen(true); // the viewport alone (as F11), for scripted screenshots
    if (const char* key = std::getenv("ENGINE_OPEN_ASSET")) {
        const std::string k = key;
        if (const auto* opener = editor::extensions::assetOpener(k)) opener->open(*ctx_, k);
        else if (k.ends_with(eng::Effect::kExtension) || k.ends_with(eng::CloudEffect::kExtension)) effects_.open(k);
    }
    return true;
}

void EditorLayer::applyPlugins() {
    eng::plugins::manager().load(project_.root, project_.plugins);
    for (const auto& d : eng::plugins::manager().plugins())
        if (const auto missing = eng::plugins::manager().missingModules(d.name, true); !missing.empty() && eng::plugins::manager().enabled(d.name))
            TraceLog(LOG_WARNING, "PLUGINS: %s is on, but this editor wasn't built with its module %s: rebuild the editor", d.name.c_str(),
                     missing.front().c_str());
}

void EditorLayer::reportNonPortableNames(const std::filesystem::path& assets) {
    constexpr std::size_t kShown = 20;
    const auto issues = eng::files::audit(assets);
    for (std::size_t i = 0; i < std::min(issues.size(), kShown); ++i)
        TraceLog(LOG_WARNING, "PROJECT: assets/%s: %s", issues[i].path.c_str(), issues[i].problem.c_str());
    if (issues.size() > kShown) TraceLog(LOG_WARNING, "PROJECT: ...and %zu more file names that won't work on every OS", issues.size() - kShown);
}

bool EditorLayer::gameCodeBuiltIn() const {
    std::error_code ec;
    return std::filesystem::weakly_canonical(project_.root, ec) == std::filesystem::weakly_canonical(game::builtInProject(), ec);
}

void EditorLayer::reportGameCode() const {
    std::error_code ec;
    bool hasCode = false;
    for (auto it = std::filesystem::recursive_directory_iterator(project_.root / "code", ec); !ec && it != decltype(it){}; it.increment(ec))
        hasCode |= it->path().extension() == ".cpp";
    if (hasCode && !gameCodeBuiltIn())
        TraceLog(LOG_WARNING, "PROJECT: %s has C++ in code/ that isn't built into this editor (it has %s's). Its C++ components are "
                              "kept unchanged but can't be edited or run. Rebuild with -DENGINE_PROJECT=%s",
                 project_.name.c_str(), eng::utf8(game::builtInProject().filename()).c_str(), eng::utf8(project_.root).c_str());
}

void EditorLayer::openScene(const std::filesystem::path& file) {
    guard([this, file] { loadScene(file); });
}

void EditorLayer::loadScene(const std::filesystem::path& file) {
    if (playing()) stop();
    mode_->exit(*ctx_); // what it was working on belongs to the old scene
    ctx_->selection.clear();
    if (!scene_io::load(*scene_, file)) {
        TraceLog(LOG_ERROR, "EDITOR: couldn't load scene %s", eng::utf8(file).c_str());
        return;
    }
    scenePath_ = file;
    actions_->reset(true);
    scripts_->validate(*scene_);
    mode_->enter(*ctx_);
    warm_.gather(*scene_); // its shaders compile behind the loading overlay (onUpdate): no hitches when it plays
}

void EditorLayer::newScene() {
    if (playing()) stop();
    mode_->exit(*ctx_);
    ctx_->selection.clear();
    scene_io::fromJson(*scene_, templates::kScene);
    scenePath_.clear(); // untitled until Save As
    actions_->reset(false);
    scripts_->validate(*scene_);
    mode_->enter(*ctx_);
}

/// Over the whole editor while a level's shaders compile: what's left, so the frames that take a while explain themselves.
void EditorLayer::shaderOverlay() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(vp->Pos, {vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y}, IM_COL32(10, 11, 14, 215));
    const float barW = std::min(vp->Size.x * 0.5f, 520.0f), x = vp->Pos.x + (vp->Size.x - barW) * 0.5f, y = vp->Pos.y + vp->Size.y * 0.5f;
    const char* title = "Preparing shaders";
    draw->AddText({x, y - ImGui::GetTextLineHeight() - 10}, IM_COL32(220, 222, 228, 255), title);
    draw->AddRectFilled({x, y}, {x + barW, y + 5}, IM_COL32(44, 47, 54, 255));
    draw->AddRectFilled({x, y}, {x + barW * warm_.progress(), y + 5}, IM_COL32(120, 170, 255, 255));
    const std::string detail = TextFormat("%zu / %zu  %s", static_cast<size_t>(warm_.progress() * static_cast<float>(warm_.total())), warm_.total(),
                                          std::string(warm_.current()).c_str());
    draw->AddText({x, y + 14}, IM_COL32(120, 124, 134, 255), detail.c_str());
}

void EditorLayer::materialPicker() {
    auto& reg = scene_->registry();
    if (std::exchange(materialPick_, false)) {
        const auto* mr = reg.valid(ctx_->selection.primary()) ? reg.try_get<MeshRenderer>(ctx_->selection.primary()) : nullptr;
        bool any = mr != nullptr;
        for (const entt::entity e : ctx_->selection.all()) any |= reg.valid(e) && reg.all_of<MeshRenderer>(e);
        if (!any) return TraceLog(LOG_INFO, "EDITOR: Ctrl+M picks a material for the selected meshes: select one first");
        materialKey_ = mr ? mr->material : std::string{};
        ImGui::OpenPopup("##materialPicker");
    }
    static constexpr AssetKind kMaterials[]{AssetKind::MaterialInstance, AssetKind::MasterMaterial};
    if (!editor::assetPickerPopup("##materialPicker", materialKey_, {.kinds = kMaterials, .engineAlways = true, .none = "MasterLit (default)"}, scene_->assets()))
        return;
    for (const entt::entity e : ctx_->selection.all())
        if (auto* mr = reg.valid(e) ? reg.try_get<MeshRenderer>(e) : nullptr) mr->material = materialKey_;
    actions_->commit();
}

void EditorLayer::setMode(std::string_view name) {
    const auto& all = editor::extensions::modes();
    const auto it = std::ranges::find(all, name, &editor::extensions::Mode::name);
    if (it == all.end() || !it->make) return;
    mode_->exit(*ctx_);
    mode_ = it->make();
    modeName_ = it->name;
    mode_->enter(*ctx_);
}

// The toolbar's Mode menu (Unreal's): every mode, with its Shift+number.
void EditorLayer::modeMenu() {
    if (std::ranges::find(editor::extensions::modes(), modeName_, &editor::extensions::Mode::name) == editor::extensions::modes().end())
        setMode("Selection"); // its plugin went away
    const std::string label = modeName_ + "  v###mode";
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(modeName_ == "Selection" ? ImGuiCol_Button : ImGuiCol_ButtonActive));
    if (ImGui::Button(label.c_str())) ImGui::OpenPopup("##modes");
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("Editor mode: what the viewport's tools and keys do. Shift+1 Selection, Shift+2 Landscape, Shift+4 Paint, Shift+5 Modeling (Unreal's keys)");
    if (ImGui::BeginPopup("##modes")) {
        for (const auto& m : editor::extensions::modes()) {
            const std::string keys = "Shift+" + std::to_string(m.slot);
            if (ImGui::MenuItem(m.name.c_str(), keys.c_str(), m.name == modeName_, !playing())) setMode(m.name);
            if (!m.tip.empty()) ImGui::SetItemTooltip("%s", m.tip.c_str());
        }
        ImGui::EndPopup();
    }
}

void EditorLayer::buildDemoScene() {
    scene_->clear();
    auto& reg = scene_->registry();
    auto& assets = app_->assets();
    const auto cube = assets.model("builtin:cube");
    const auto sphere = assets.model("builtin:sphere");

    auto make = [&](const char* name, Vector3 pos, Vector3 scale, ModelHandle model, Color tint, const char* material) {
        const entt::entity e = scene_->create(name);
        auto& t = reg.get<TransformComponent>(e);
        t.position = pos;
        t.scale = scale;
        reg.emplace<MeshRenderer>(e, model, tint, std::string("materials/") + material + ".mat.json");
        return e;
    };

    const entt::entity ground = make("Ground", {0, -0.5f, 0}, {24, 1, 24}, cube, {90, 95, 105, 255}, "Stone");
    reg.emplace<RigidBody>(ground, BodyType::Static);
    reg.emplace<Collider>(ground);

    const entt::entity player = make("Player", {0, 1, 0}, {1, 1, 1}, cube, {70, 140, 240, 255}, "Player");
    reg.emplace<RigidBody>(player).lockRotation = true; // stays upright, and so does its camera
    reg.emplace<Collider>(player);
    reg.emplace<Script>(player, "player.swag");

    const entt::entity coin = make("Coin", {0, 0.8f, -4}, {0.6f, 0.6f, 0.6f}, sphere, {250, 200, 40, 255}, "Gold");
    reg.emplace<RigidBody>(coin, BodyType::Static);
    reg.emplace<Collider>(coin, ColliderShape::Sphere).trigger = true;
    reg.emplace<Script>(coin, "coin.swag");

    const entt::entity spinner = make("Spinner", {-5, 1.5f, -2}, {1, 3, 0.4f}, cube, {200, 90, 160, 255}, "Lava");
    reg.emplace<RigidBody>(spinner, BodyType::Kinematic);
    reg.emplace<Collider>(spinner);
    reg.emplace<Script>(spinner, "spinner.swag");

    const entt::entity spawner = scene_->create("Spawner");
    reg.get<TransformComponent>(spawner).position = {5, 8, -3};
    reg.emplace<Script>(spawner, "spawner.swag");

    for (int i = 0; i < 4; ++i) {
        const entt::entity box = make("Crate", {4, 0.5f + static_cast<float>(i), 2}, {1, 1, 1}, cube,
                                      ColorFromHSV(30.0f + static_cast<float>(i) * 12.0f, 0.55f, 0.85f), "Wood");
        reg.emplace<RigidBody>(box);
        reg.emplace<Collider>(box);
    }

    const entt::entity cam = scene_->create("Camera");
    auto& ct = reg.get<TransformComponent>(cam);
    ct.position = {0, 9, 13};
    ct.rotation = QuaternionFromEuler(-32.0f * DEG2RAD, 0, 0);
    reg.emplace<CameraComponent>(cam);
    hierarchy::attach(reg, cam, player); // follows the player; movement is relative to it
}

// ---- scene / play mode -------------------------------------------------------------------------

void EditorLayer::setMouseCaptured(bool on) {
    mouseCaptured_ = on;
    ImGuiIO& io = ImGui::GetIO();
    if (on) {
        DisableCursor();
        // Clicks go to the game, not the panels. NoMouseCursorChange matters too: otherwise the
        // ImGui backend shows the cursor again every frame, undoing the capture.
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
        focusViewport_ = true;
    } else {
        if (IsCursorHidden()) EnableCursor();
        io.ConfigFlags &= ~(ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange);
    }
}

void EditorLayer::play(const eng::PlayStart& how) {
    while (!warm_.step(app_->materials(), 1.0)) {} // Play while the overlay is still up: the rest now
    runMode_ = how.players == 0 ? RunMode::Simulate : coop_ && how.players > 0 ? RunMode::CoopPlay : RunMode::Play; // what Restart repeats
    if (modeName_ != "Selection") modeBeforePlay_ = modeName_, setMode("Selection"); // back after Stop
    placement_.cancel(*scene_); // nothing half-placed goes into Play
    radial_.close();
    actions_->commit(); // the pre-play state is an undo step of its own
    sequencer_.stopPreview(*ctx_); // Play starts from the level as it is (its SequencePlayers play)
    if (workspace_->prefs().captureMouse && how.players != 0 && !coop_) setMouseCaptured(true); // simulating: nobody to steer
    skyClockAtPlay_ = scene_->skyClock();
    snapshot_ = scene_io::toJson(*scene_);
    playChanges_.start(*scene_); // edits made by hand from here on: Stop offers to keep them (Simulate: keeps them)
    if (runMode_ == RunMode::Simulate || coop_) coopHistory_.beginSimulation(); // co-op edits made while it runs stick
    scene_->debug().clear();
    editor::PlayChanges::active() = &playChanges_;
    app_->input().setMap(project_.input); // each run starts from the project's bindings, not the last run's input.bind()s
    scripts_->clearMessages();
    paused_ = false;
    scene_->setSimulating(true);
    gameView_->configure(playSettings(app_->safeMode() ? safeSettings(project_.settings) : project_.settings, *scene_)); // split screen or not, per level
    session_->start(project_.settings, how); // local players (the level's own if it overrides them), C++ Start systems, scripts
}

void EditorLayer::stop() {
    setPadEditing(false);
    for (auto& m : coopMembers_) coopFinish(*m), m->radial.close();
    session_->stop();
    setMouseCaptured(false); // also frees a mouse a script locked
    scene_->setSkyClock(skyClockAtPlay_); // the sky goes back with the rest of the level
    scene_->setSimulating(false);
    paused_ = false;
    editor::PlayChanges::active() = nullptr;
    playChanges_.stop();
    scene_->debug().clear(); // the game's debug drawing ends with it
    std::vector<EntityId> selected; // handles change on reload, ids don't
    for (const entt::entity e : ctx_->selection.all()) selected.push_back(scene_->idOf(e));
    scene_io::fromJson(*scene_, snapshot_); // always back to the level as it was before Play...
    ctx_->selection.clear();
    const bool replayed = coopHistory_.simulating() && coopHistory_.endSimulation(*scene_) > 0; // ...then co-op edits made while simulating
    for (const EntityId id : selected) ctx_->selection.add(scene_->find(id));
    ctx_->selection.prune(scene_->registry());
    scripts_->validate(*scene_);
    if (runMode_ == RunMode::Simulate || coop_) {
        if (!playChanges_.empty()) keepPlayChanges(true); // simulating is editing: what you changed stays
    } else if (!playChanges_.empty()) openPopup_ = Popup::KeepPlayChanges; // ...then the edits made during it, if wanted
    if (replayed) actions_->commit();
    if (!modeBeforePlay_.empty()) setMode(std::exchange(modeBeforePlay_, {}));
}

void EditorLayer::keepPlayChanges(bool keep) {
    if (keep) {
        const int applied = playChanges_.apply(*scene_);
        for (auto [ent, body] : scene_->registry().view<PhysicsBody>().each()) scene_->invalidateBody(ent);
        actions_->commit(); // one undo step: Ctrl+Z takes them back out
        TraceLog(LOG_INFO, "EDITOR: kept %d edit%s made during Play", applied, applied == 1 ? "" : "s");
    }
    playChanges_.clear();
}

void EditorLayer::save() {
    placement_.cancel(*scene_); // what's being placed isn't part of the level yet
    if (scenePath_.empty()) { // untitled: ask for a name first
        openPopup_ = Popup::SaveAs;
        return;
    }
    if (playing()) { // save the level as it was before Play (never mid-simulation), and keep playing
        std::ofstream out(scenePath_, std::ios::binary | std::ios::trunc);
        if (!(out << snapshot_)) return TraceLog(LOG_ERROR, "EDITOR: couldn't save %s", eng::utf8(scenePath_).c_str());
        actions_->markSaved(); // the snapshot is the last committed (pre-Play) state
        TraceLog(LOG_INFO, "EDITOR: saved %s (the level as it was before Play)", eng::utf8(scenePath_).c_str());
        return;
    }
    actions_->commit();
    sequencer_.restoreScene(*ctx_); // the level as it is, not as the Sequencer's preview has it
    const bool saved = scene_io::save(*scene_, scenePath_);
    sequencer_.reapply(*ctx_);
    if (!saved) {
        TraceLog(LOG_ERROR, "EDITOR: couldn't save %s", eng::utf8(scenePath_).c_str());
        return;
    }
    actions_->markSaved();
    TraceLog(LOG_INFO, "EDITOR: saved %s", eng::utf8(scenePath_).c_str());
    if (afterSave_) std::exchange(afterSave_, nullptr)(); // "Save" in the unsaved-changes prompt
}

void EditorLayer::saveAs(const std::string& name) {
    const std::string file = name.ends_with(".scene.json") ? name : name + ".scene.json";
    scenePath_ = project_.assets() / "scenes" / file;
    save();
}

void EditorLayer::reload() {
    if (scenePath_.empty()) return;
    if (playing()) stop();
    ctx_->selection.clear();
    if (!scene_io::load(*scene_, scenePath_)) TraceLog(LOG_WARNING, "EDITOR: couldn't reload %s", eng::utf8(scenePath_).c_str());
    actions_->reset(true);
    scripts_->validate(*scene_);
}

void EditorLayer::guard(std::function<void()> then, bool scripts) {
    actions_->commit();
    if (!actions_->dirty() && !(scripts && (code_.hasUnsaved() || prefab_->hasUnsaved()))) return then();
    afterSave_ = std::move(then);
    guardScripts_ = scripts;
    openPopup_ = Popup::Discard;
}

void EditorLayer::requestClose() {
    guard([this] { app_->quit(); }, true);
}

void EditorLayer::openCode(const std::filesystem::path& file, int line) {
    const auto& prefs = workspace_->prefs();
    std::string ext = file.extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool cpp = ext == ".cpp" || ext == ".hpp" || ext == ".h" || ext == ".cc" || ext == ".cxx" || ext == ".inl" || ext == ".hh";
    if (cpp ? !prefs.cppBuiltIn : !prefs.builtInCodeEditor) return openExternally(file, line, cpp ? prefs.cppEditor : prefs.externalEditor);
    code_.open(file, line);
    *workspace_->open(Workspace::Code) = true;
}

void EditorLayer::openExternally(const std::filesystem::path& file, int line, const std::string& command) {
    if (command.empty()) {
        OpenURL(("file://" + file.string()).c_str());
        return;
    }
    // Fill the template; the path is quoted for the platform's shell.
    const std::string quoted = eng::platform::shellQuote(eng::utf8(file));
    std::string cmd = command;
    auto fill = [&](std::string_view key, const std::string& value) {
        for (size_t at = cmd.find(key); at != std::string::npos; at = cmd.find(key, at + value.size())) cmd.replace(at, key.size(), value);
    };
    fill("{file}", quoted);
    fill("{line}", std::to_string(std::max(line, 1)));
    if (command.find("{file}") == std::string::npos) cmd += " " + quoted;
    TraceLog(LOG_INFO, "EDITOR: %s", cmd.c_str());
    if (!eng::platform::launchDetached(cmd)) TraceLog(LOG_WARNING, "EDITOR: couldn't run the external editor");
}

std::string EditorLayer::sceneLabel() const {
    return scenePath_.empty() ? "Untitled scene" : eng::utf8Generic(std::filesystem::relative(scenePath_, project_.assets()));
}

void EditorLayer::placeAsset(const std::string& asset, Vector3 at) {
    const std::filesystem::path file = project_.assets() / asset;
    entt::entity e = entt::null;
    switch (kindOf(file, false)) {
    case AssetKind::Prefab: {
        std::ifstream in(file, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        try {
            e = scene_io::instantiate(*scene_, text);
        } catch (const std::exception& ex) {
            TraceLog(LOG_ERROR, "EDITOR: %s: %s", asset.c_str(), ex.what());
            return;
        }
        break;
    }
    case AssetKind::Model3D:
        e = scene_->create(file.stem().string());
        scene_->registry().emplace<MeshRenderer>(e, app_->assets().model(asset)).material = editor::modelMaterial(project_.assets(), asset); // a glTF's own look
        break;
    default: return;
    }
    scene_->registry().get<TransformComponent>(e).position = at;
    ctx_->selection.set(e);
    actions_->commit();
}

void EditorLayer::onFileDropped(const FileDropped& e) { browser_.importFiles({e.path}); }

// ---- per frame ---------------------------------------------------------------------------------

void EditorLayer::onFixedUpdate(float dt) {
    if (paused_ && !stepOnce_) return;
    stepOnce_ = false;
    if (playing()) session_->fixedUpdate(dt); // physics, then the game ticks (GameSession has the order)
    else scene_->fixedUpdate(dt);
}

bool EditorLayer::uiMayIdle() const { return !playing() && !coop_ && !sequencer_.isPlaying(); }

void EditorLayer::onUpdate(float dt) {
    if (!warm_.done()) (void)warm_.step(app_->materials(), 0.03); // the loading overlay (drawImGui): ~30 ms of compiling a frame
    app_->setUiIdleRate(workspace_->prefs().uiIdleRate);
    if (static int cap = -1; static_cast<int>(workspace_->prefs().maxFps) != cap) SetTargetFPS(cap = static_cast<int>(workspace_->prefs().maxFps));
    benchTick();
    // The Swag headers for the C++ API (content/swag/api): written at start, again when C++ registers more (a plugin).
    static size_t components = ~size_t{0};
    if (components != eng::game::registry().components().size()) {
        components = eng::game::registry().components().size();
        code::SwagAssist::writeHeaders(scripts_->api(), eng::engineContentDir() / "swag" / "api", project_.assets() / "api");
    }
    for (const auto& t : editor::extensions::tickers()) t.tick(*ctx_); // plugins' per-frame work (the Web Edit's requests)
    if (!pendingMode_.empty()) setMode(std::exchange(pendingMode_, {})); // asked for from inside a mode: not under its feet
    applyRunRequest(); // simulate / play / stop / restart / co-op, from commands and the console
    scripts_->pollHotReload(dt);
    if (playing() && !paused_) session_->frame(dt); // presentation-only C++ systems
    app_->setTimeScale(playing() ? scene_->timeScale() : 1.0f); // time.scale from scripts
    if (!gameCamActive_) camera_.update(viewportHovered_ && !gizmoHot_ && !boxSelecting_ && !quickMenuBusy() && !mode().busy(), dt); // Alt+drag on the gizmo duplicates, not orbits
    if (coop_) coopUpdate(dt);
    else gamepad(dt);
    sequencer_.update(*ctx_, dt, *workspace_->open("Sequencer") && !playing()); // before the pilot: a camera cut can take the view
    if (!playing()) eng::anim::refresh(*scene_); // rigged characters posed as the Sequencer / BonePose has them (Play: GameSession)
    updatePilot();
    editor::syncHidden(*ctx_, playing()); // after undo/redo (entities remade), and off during Play
    // The editor's time-of-day preview (in Play the scene's fixed step moves the sky: it's game state).
    if (scene_->skyPreview() && !playing()) scene_->advanceSky(dt);
    if (!playing()) eng::particles::update(scene_->registry(), dt), eng::effects::update(*scene_, dt); // the editor previews emitters (Play: GameSession)
    shortcuts();

    if (const std::string title = windowTitle(); title != osTitle_) {
        osTitle_ = title;
        SetWindowTitle(title.c_str()); // taskbar / alt-tab
    }
}

void EditorLayer::setPadEditing(bool on) {
    if (padEditing_ == on) return;
    padEditing_ = on;
    bool& gameCam = workspace_->prefs().gameCamera;
    if (on) { // the pads drive the editor; the game waits for them (keys and mouse: as Shift+F1 left them)
        gameCamBeforePadEdit_ = std::exchange(gameCam, false);
        if (mouseCaptured_) setMouseCaptured(false);
    } else {
        gameCam = gameCamBeforePadEdit_;
        placement_.cancel(*scene_), radial_.close();
        if (playing() && workspace_->prefs().captureMouse) setMouseCaptured(true);
    }
    app_->input().setGamepadsBlocked(on);
}

void EditorLayer::gamepad(float dt) {
    pad_.update();
    if (playing() && !padEditing_ && runMode_ != RunMode::Simulate) { // the game has the pads; Share: edit while playing
        if (pad_.sharePressed()) setPadEditing(true);
        return;
    }
    if (playing() && pad_.sharePressed()) return setPadEditing(false); // back to the game
    // Start: Play / Stop; L3: fast; Back: fly to the pick (or what's aimed at); R3: the mode wheel (quickMenuFrame)
    if (pad_.pressed(GAMEPAD_BUTTON_MIDDLE_RIGHT) && !pad_.down(GAMEPAD_BUTTON_MIDDLE_LEFT) && !mode().busy() && !radial_.isOpen()) return playing() ? stop() : play();
    if (pad_.pressed(GAMEPAD_BUTTON_LEFT_THUMB)) padFast_ = !padFast_;
    if (pad_.pressed(GAMEPAD_BUTTON_MIDDLE_LEFT) && !pad_.down(GAMEPAD_BUTTON_MIDDLE_RIGHT) && !padModes_.wheelOpen()) {
        entt::entity e = ctx_->selection.primary();
        if (e == entt::null) e = viewport::pick(*scene_, renderCam_, {static_cast<float>(viewportW_) / 2.0f, static_cast<float>(viewportH_) / 2.0f}, viewportW_, viewportH_);
        if (e != entt::null && scene_->registry().valid(e)) framePick(camera_, e);
    }
    if (gameCamActive_ || radial_.isOpen() || mode().busy() || padModes_.wheelOpen()) return; // the menu has the sticks
    const bool placing = placement_.active(); // LB / RB and the D-pad turn and size it
    const float rise = placing ? 0.0f : (pad_.down(GAMEPAD_BUTTON_RIGHT_TRIGGER_1) ? 1.0f : 0.0f) - (pad_.down(GAMEPAD_BUTTON_LEFT_TRIGGER_1) ? 1.0f : 0.0f);
    const bool nudging = padModes_.holdsLeftStick(ctx_->selection.primary() != entt::null); // Precise: the stick moves the pick
    camera_.padFly(nudging ? Vector2{} : pad_.leftStick(), pad_.rightStick(), rise, padFast_, dt);
    if (!placing && !padModes_.holdsDpadUpDown()) {
        if (pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP)) camera_.scaleFlySpeed(1.25f);
        if (pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) camera_.scaleFlySpeed(0.8f);
    }
}

void EditorLayer::framePick(EditorCamera& camera, entt::entity e) {
    auto& reg = scene_->registry();
    BoundingBox b{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (const entt::entity x : eng::hierarchy::subtree(reg, e))
        if (reg.all_of<eng::MeshRenderer>(x)) {
            const BoundingBox xb = viewport::worldBounds(*scene_, x);
            b.min = Vector3Min(b.min, xb.min), b.max = Vector3Max(b.max, xb.max);
        }
    if (b.min.x > b.max.x) { // nothing drawn (a light): around where it is
        const Vector3 p = eng::hierarchy::worldPose(reg, e).position;
        b = {Vector3SubtractValue(p, 0.5f), Vector3AddValue(p, 0.5f)};
    }
    camera.focus(Vector3Scale(Vector3Add(b.min, b.max), 0.5f), Vector3Length(Vector3Subtract(b.max, b.min)) * 0.5f);
}

void EditorLayer::shortcuts() {
    // Every key here is a command in the keymap (Edit > Keyboard Shortcuts: Keymap.cpp has the defaults); what's
    // around each is when it applies.
    namespace km = editor::keymap;
    if (km::recording()) return; // the next keys are being recorded as a shortcut
    // Play: Esc stops (and gives the mouse back); Shift+F1 frees the mouse but keeps playing.
    if (playing() && km::pressed("play.stop")) return stop();
    if (playing() && km::pressed("play.freeMouse")) setMouseCaptured(!mouseCaptured_); // free / take back
    if (km::pressed("view.debugOverlay")) toggleDebugOverlay(); // works with the mouse captured: keep playing
    if (!playing() && IsCursorHidden() && IsKeyPressed(KEY_ESCAPE)) EnableCursor(); // a script locked it
    if (km::pressed("play.toggle")) playing() ? stop() : play();
    if (km::pressed("play.coop") && !ImGui::GetIO().WantTextInput) runRequest_ = coop_ ? RunRequest::CoopOff : RunRequest::CoopOn; // co-op editing
    if (km::pressed("play.pause") && playing()) paused_ = !paused_;
    if (km::pressed("play.step") && playing()) paused_ = stepOnce_ = true;

    if (quickMenuBusy() || spaceHeld_) return; // the quick menu and placing have the keys (Esc, Enter, arrows, numbers)
    // Typing: keys belong to the field / code. The prefab editor handles its own keys.
    if (ImGui::GetIO().WantTextInput || code_.focused() || prefab_->focused() || pixel_.focused() || sequencer_.focused()) return; // these have their own (Ctrl+S...)
    if (!playing() && !mode().busy()) // modes: their slots (Shift+1..9, Unreal's)
        for (const auto& m : editor::extensions::modes())
            if (m.slot >= 1 && m.slot <= 9 && km::pressed("mode.slot" + std::to_string(m.slot)) && m.name != modeName_) {
                setMode(m.name);
                return;
            }
    if (km::pressed("viewport.pilot")) { // pilot the selected camera (Unreal's Ctrl+Shift+P), again to stop
        pilot(ctx_->piloting != entt::null ? entt::null : ctx_->selection.primary());
        return;
    }
    if (km::pressed("edit.palette")) palette_.open();
    if (km::pressed("edit.openAsset")) palette_.open("/");
    if (km::pressed("view.fullscreen")) setFullscreen(!fullscreen_);
    for (const auto& [id, mode] : {std::pair{"view.wireframe", eng::ViewMode::Wireframe}, std::pair{"view.unlit", eng::ViewMode::Unlit},
                                   std::pair{"view.lit", eng::ViewMode::Lit}, std::pair{"view.lightingOnly", eng::ViewMode::LightingOnly}})
        if (km::pressed(id)) workspace_->prefs().viewMode = eng::viewModeInfo(mode).name;
    if (km::pressed("edit.materialPick") && !playing()) materialPick_ = true; // a material for the selected meshes
    if (km::pressed("file.save")) save();
    if (km::pressed("app.quit")) requestClose();
    const bool inSettings = focusedWindowIs(Workspace::kWindow[Workspace::ProjectSettings]); // Project Settings undo their own edits
    if (km::pressed("edit.undo") && !(inSettings && undoSettings(false)) && !mode().undo(*ctx_)) actions_->undo();
    if (km::pressed("edit.redo") && !(inSettings && undoSettings(true)) && !mode().redo(*ctx_)) actions_->redo();
    if (km::pressed("edit.browseTo") && !focusedWindowIs("Material")) { // the Material panel browses to its own
        if (const std::string key = selectedAssetKey(); !key.empty()) editor::browseTo(key);
        return;
    }
    if (browser_.focused()) return; // its keys (F2, Delete, Enter) are for files
    // F frames the selection from the Hierarchy, or from the viewport (hovered or focused) unless the mode has its own F
    // (Modeling's Fill), as in Unreal.
    if (km::pressed("viewport.focus") && !camera_.capturingMouse() && !(playing() && mouseCaptured_)) {
        const bool fromList = focusedWindowIs("Hierarchy") || hoveredWindowIs("Hierarchy");
        const bool fromView = (viewportHovered_ || focusedWindowIs(Workspace::kWindow[Workspace::Viewport]) || focusedWindowIs(kFullscreenViewport)) &&
                              (playing() || (mode().editorKeys() && !mode().busy()));
        if (fromList || fromView) return focusSelection();
    }
    if (!playing() && (!mode().editorKeys() || mode().busy())) return; // the mode has its own (ModeFrame), or is mid-move
    if (km::pressed("edit.copy")) actions_->copy();
    if (km::pressed("edit.cut")) actions_->cut();
    if (km::pressed("edit.paste")) actions_->paste();
    if (km::pressed("edit.duplicate")) actions_->duplicate();
    if (!playing() && splines_.keys(*scene_)) return actions_->commit(); // Delete / Esc on a selected spline point
    if (!playing() && pose_.keys(*scene_)) return actions_->commit();    // ...on a picked bone
    if (km::pressed("edit.delete")) actions_->remove();
    if (km::pressed("edit.selectNone")) ctx_->selection.clear();
    if (km::pressed("edit.group")) actions_->group();
    if (km::pressed("edit.selectAll")) selectAll();
    if (km::pressed("edit.rename")) renameSelection();
    if (km::pressed("edit.drop")) dropSelection();

    // Hide the selection in the editor's view (again: shows it), show everything; from the viewport or the Hierarchy.
    if (!playing() && (viewportHovered_ || focusedWindowIs("Hierarchy")) && !camera_.capturingMouse()) {
        if (km::pressed("viewport.showAll")) editor::showAll(*ctx_);
        else if (km::pressed("viewport.hide")) editor::toggleHidden(*ctx_, ctx_->selection.all());
    }
    if (!viewportHovered_ || camera_.capturingMouse()) return;
    if (km::pressed("viewport.gizmos")) workspace_->prefs().showGizmos = !workspace_->prefs().showGizmos, gizmosAuto_ = false; // works in Play too

    // Tool keys only while the viewport has the mouse (not while flying, or while the game has the mouse).
    if (playing() && mouseCaptured_) return;
    if (km::pressed("viewport.translate")) gizmoOp_ = ImGuizmo::TRANSLATE;
    if (km::pressed("viewport.rotate")) gizmoOp_ = ImGuizmo::ROTATE;
    if (km::pressed("viewport.scale")) gizmoOp_ = ImGuizmo::SCALE;
}

const char* viewModeShortcut(eng::ViewMode m) {
    const char* id = m == eng::ViewMode::Wireframe ? "view.wireframe" : m == eng::ViewMode::Unlit ? "view.unlit" : m == eng::ViewMode::Lit ? "view.lit"
                     : m == eng::ViewMode::LightingOnly ? "view.lightingOnly" : nullptr;
    if (!id) return nullptr;
    const char* keys = editor::keymap::label(id);
    return *keys ? keys : nullptr;
}

eng::ViewOptions EditorLayer::viewOptions() const {
    const Workspace::Prefs& p = workspace_->prefs();
    eng::ViewOptions v{eng::viewModeNamed(p.viewMode), p.showStaticMeshes, p.showMovableMeshes, p.showSky, p.showFog, p.showShadows, p.showGI,
                       p.showContactShadows, p.showReflections, p.showPostProcessing};
    v.weather = p.showWeather, v.snowCaps = p.showSnowCaps;
    // Editing, the editor is a debug view; in Play, what the player sees unless the overlay is on.
    const bool debug = playing() ? p.debugOverlay && eng::DebugDraw::kEnabled : p.showGizmos; // G (game view) hides them while editing too
    v.debugDrawing = v.debugMeshes = debug;
    v.collision = p.showCollision || (playing() && debug);
    for (size_t at = 0; at < p.hiddenDebugChannels.size();) { // "ai,physics"
        const size_t comma = std::min(p.hiddenDebugChannels.find(',', at), p.hiddenDebugChannels.size());
        if (comma > at) v.hiddenChannels.push_back(p.hiddenDebugChannels.substr(at, comma - at));
        at = comma + 1;
    }
    return v;
}

void EditorLayer::toggleDebugOverlay() {
    if (!eng::DebugDraw::kEnabled) return TraceLog(LOG_WARNING, "EDITOR: this build has no dev tools (ENGINE_DEV_TOOLS=OFF): no debug overlay");
    workspace_->prefs().debugOverlay = !workspace_->prefs().debugOverlay;
}

viewport::OverlayFlags EditorLayer::overlayFlags() const {
    const Workspace::Prefs& p = workspace_->prefs();
    return {p.showHelpers, p.showCameraArms, p.showSelection, p.showBounds};
}

// The viewport's View Mode and Show buttons and their menus. True while the mouse is over them or a
// menu is open (so clicks there don't select in the scene).
bool EditorLayer::viewMenus() {
    Workspace::Prefs& p = workspace_->prefs();
    const eng::ViewMode current = eng::viewModeNamed(p.viewMode);
    bool hot = false;
    const auto button = [&](const char* label, const char* popup, bool highlighted) {
        if (highlighted) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        else ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(20, 20, 24, 190));
        if (ImGui::Button(label)) ImGui::OpenPopup(popup);
        ImGui::PopStyleColor();
        hot |= ImGui::IsItemHovered();
    };
    char label[64];
    std::snprintf(label, sizeof label, "%s  v###viewmode", eng::viewModeInfo(current).name);
    button(label, "##viewmode", current != eng::ViewMode::Lit); // highlighted: not the normal image
    ImGui::SetItemTooltip("View Mode: what the viewport shows. Lit is the normal image.\nAlt+4 Lit, Alt+3 Unlit, Alt+2 Wireframe, Alt+6 Lighting Only (as in Unreal)");
    if (ImGui::BeginPopup("##viewmode")) {
        hot = true;
        const char* group = "";
        for (const eng::ViewModeInfo& m : eng::kViewModes) {
            if (std::strcmp(group, m.group) != 0) {
                group = m.group;
                ImGui::SeparatorText(group);
            }
            if (ImGui::MenuItem(m.name, viewModeShortcut(m.mode), m.mode == current)) p.viewMode = m.name;
            ImGui::SetItemTooltip("%s", m.tip);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool allShown = p.showStaticMeshes && p.showMovableMeshes && p.showSky && p.showFog && p.showShadows && p.showGI &&
                          p.showContactShadows && p.showReflections && p.showPostProcessing && p.showWeather && p.showSnowCaps;
    button("Show  v###show", "##show", !allShown); // highlighted: something's hidden
    ImGui::SetItemTooltip("Show: what this viewport draws. Doesn't change the level or Project Settings");
    if (ImGui::BeginPopup("##show")) {
        hot = true;
        const auto flag = [](const char* name, bool& on, const char* tip) {
            ImGui::MenuItem(name, nullptr, &on);
            ImGui::SetItemTooltip("%s", tip);
        };
        ImGui::SeparatorText("Meshes");
        flag("Static Meshes", p.showStaticMeshes, "Meshes marked Static (walls, floors, props that never move)");
        flag("Movable Meshes", p.showMovableMeshes, "Every other mesh");
        ImGui::SeparatorText("Lighting & Effects");
        flag("Sky", p.showSky, "The sky backdrop (its light still counts)");
        flag("Fog", p.showFog, "World Settings' fog");
        flag("Shadows", p.showShadows, "Cascaded or blob shadows");
        flag("Global Illumination", p.showGI, "Bounced light (when it's on in Project Settings)");
        flag("Contact Shadows", p.showContactShadows, "Ambient occlusion in creases (when it's on)");
        flag("Planar Reflections", p.showReflections, "Mirror-like reflections (when they're on)");
        flag("Post Processing", p.showPostProcessing, "Tonemapping, bloom and the project's effects");
        flag("Weather", p.showWeather, "World Settings' weather: rain, snow and wetness (falling rain and snow in Lit only)");
        ImGui::BeginDisabled(!p.showWeather);
        flag("Raised Snow", p.showSnowCaps, "The snow standing on static meshes (shows in Wireframe too; the painted snow stays)");
        ImGui::EndDisabled();
        ImGui::SeparatorText("Editor");
        flag("Grid", p.showGrid, "The ground grid");
        flag("Helpers", p.showHelpers, "Boxes for things with no mesh: cameras, spawn points, empties");
        flag("Camera Arms", p.showCameraArms, "Where each arm holds its camera");
        flag("Selection", p.showSelection, "Boxes around what's selected");
        flag("Collision", p.showCollision, "Colliders as physics sees them: green moving, blue static, yellow triggers (the debug overlay shows them too)");
        flag("Bounds", p.showBounds, "Every mesh's bounding box");
        flag("World Partition", p.showPartition, "The partition's cells (World Settings): crossed out in red while put away during Play");
        ImGui::SeparatorText("Debug");
        ImGui::BeginDisabled(!eng::DebugDraw::kEnabled);
        if (ImGui::MenuItem("Debug Overlay in Play", editor::keymap::label("view.debugOverlay"), p.debugOverlay)) toggleDebugOverlay();
        ImGui::SetItemTooltip("During Play: debug drawing (debug.* from scripts, scene.debug() from C++), \"Debug only\" meshes\n"
                              "and collision. While editing they always show. Builds without dev tools (release) have none of it.");
        const auto channels = scene_->debug().channels();
        if (channels.empty()) ImGui::TextDisabled("  Channels appear here once something draws in one");
        for (const std::string& ch : channels) { // debug.channel = "ai": on/off by name
            const std::string key = "," + p.hiddenDebugChannels + ",";
            bool shown = key.find("," + ch + ",") == std::string::npos;
            if (ImGui::MenuItem(("  " + ch).c_str(), nullptr, &shown, true)) {
                std::string list;
                for (const std::string& other : channels) {
                    const bool hide = other == ch ? !shown : key.find("," + other + ",") != std::string::npos;
                    if (hide) list += (list.empty() ? "" : ",") + other;
                }
                p.hiddenDebugChannels = list;
            }
            ImGui::SetItemTooltip("Debug drawing in channel \"%s\" (debug.channel = \"%s\" in scripts)", ch.c_str(), ch.c_str());
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        if (ImGui::MenuItem("Show Everything")) {
            p.hiddenDebugChannels.clear();
            p.showStaticMeshes = p.showMovableMeshes = p.showSky = p.showFog = p.showShadows = p.showGI = p.showContactShadows = p.showReflections =
                p.showPostProcessing = p.showWeather = p.showSnowCaps = p.showGrid = p.showHelpers = p.showCameraArms = p.showSelection = true;
        }
        ImGui::EndPopup();
    }
    return hot || ImGui::IsPopupOpen("##viewmode") || ImGui::IsPopupOpen("##show");
}

void EditorLayer::focusSelection() {
    const auto& reg = scene_->registry();
    BoundingBox box{{FLT_MAX, FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX, -FLT_MAX}};
    for (const entt::entity e : ctx_->selection.all())
        if (reg.valid(e)) {
            const BoundingBox b = viewport::worldBounds(*scene_, e);
            box = {Vector3Min(box.min, b.min), Vector3Max(box.max, b.max)};
        }
    if (box.min.x > box.max.x) return;
    camera_.focus(Vector3Scale(Vector3Add(box.min, box.max), 0.5f), std::max(Vector3Distance(box.min, box.max) * 0.5f, 0.5f));
}

void EditorLayer::selectAll() {
    ctx_->selection.clear();
    for (auto [e, tag] : scene_->registry().view<const Tag>().each()) ctx_->selection.add(e);
}

void EditorLayer::renameSelection() {
    if (ctx_->selection.size() != 1 || !scene_->registry().valid(ctx_->selection.primary())) return;
    ctx_->renaming = ctx_->selection.primary();
    *workspace_->open(Workspace::Hierarchy) = true;
    ImGui::SetWindowFocus(Workspace::kWindow[Workspace::Hierarchy]);
}

void EditorLayer::dropSelection() {
    if (viewport::dropToSurface(*scene_, ctx_->selection) > 0) actions_->commit();
}

void EditorLayer::onRender(float alpha) {
    if (viewportW_ <= 0 || viewportH_ <= 0) return;
    ENG_PROFILE("Viewport");

    // No blending outside simulation or while paused: there's no motion between steps to show.
    const float blend = playing() && !paused_ ? alpha : 1.0f;
    renderCam_ = camera_.camera();
    gameCamActive_ = false;
    const bool gizmos = editingView() && workspace_->prefs().showGizmos;
    const eng::ViewOptions view = viewOptions(); // View Mode and Show menus: this viewport only
    pipeline_->setView(view);
    gameView_->setView(view);
    const viewport::OverlayFlags flags = overlayFlags();
    // Play through the game's cameras: every local player's view (split screen), HUDs, listeners.
    if (coop_ && coopRender(blend)) return; // co-op: a view per controller
    if (playing() && workspace_->prefs().gameCamera && runMode_ != RunMode::Simulate && primaryCamera(*scene_, blend)) {
        gameCamActive_ = true;
        viewportImage_ = gameView_->render(
            *scene_, blend, viewportW_, viewportH_, GameView::PlayingMask{app_->input().playingMask()},
            [this](std::optional<PlayerId> only, int, int) { drawHud(scripts_->hud(), only); },
            gizmos ? std::function<void()>([this, flags] { viewport::drawHelpers(*scene_, ctx_->selection, flags); }) : std::function<void()>{});
        renderCam_ = gameView_->views().front().camera; // picking and drops use the first view
        session_->viewsDrawn(*gameView_, viewportW_, viewportH_, &app_->audio());
        return;
    }

    // Render resolution, post processing and the upscale come from Project Settings. Editor helpers
    // go in after post processing (not tonemapped or dithered) but still behind geometry.
    RenderPipeline::Overlays overlays;
    if (gizmos)
        overlays.world = [this, flags] {
            if (!gameCamActive_ && workspace_->prefs().showGrid) DrawGrid(40, 1.0f);
            placement_.drawWorld(*scene_);
            if (workspace_->prefs().showPartition) {
                const auto away = session_->partition().unloadedCells();
                viewport::drawPartition(*scene_, renderCam_.position, away);
            }
            viewport::OverlayFlags shown = flags;
            if (!playing() && !mode().selectionBoxes()) shown.selection = false; // the mode shows it its own way
            viewport::drawHelpers(*scene_, ctx_->selection, shown);
            if (!playing()) mode().drawWorld(*ctx_, renderCam_), splines_.draw(*scene_, ctx_->selection, renderCam_);
        };
    if (playing())
        overlays.screen = [this] {
            const auto [rw, rh] = pipeline_->resolution().size(viewportW_, viewportH_);
            scripts_->setScreenSize(rw, rh);
            drawHud(scripts_->hud()); // what scripts drew with `hud`
        };
    // Piloting a camera, or looking through one (a VCam): its lens's depth of field (in Play without the game camera: none).
    const eng::CameraComponent* piloted = ctx_->piloting != entt::null && !playing() ? scene_->registry().try_get<eng::CameraComponent>(ctx_->piloting) : nullptr;
    if (const entt::entity through = ctx_->lookThrough; !piloted && through != entt::null && (!playing() || runMode_ == RunMode::Simulate) && scene_->registry().valid(through))
        if ((piloted = scene_->registry().try_get<eng::CameraComponent>(through))) {
            const auto pose = eng::hierarchy::worldPose(scene_->registry(), through);
            renderCam_.position = pose.position;
            renderCam_.target = Vector3Add(pose.position, eng::forwardOf(pose.rotation));
            renderCam_.up = Vector3RotateByQuaternion({0, 1, 0}, pose.rotation);
            renderCam_.fovy = eng::lens::verticalFov(*piloted, viewportAspect());
        }
    pipeline_->setDepthOfField(piloted ? eng::lens::depthOfField(*piloted, viewportAspect()) : std::nullopt);
    viewportImage_ = pipeline_->render(*scene_, blend, renderCam_, viewportW_, viewportH_, overlays);
}

// ---- viewport: picking + gizmo -----------------------------------------------------------------

void EditorLayer::viewportDrop(Vector2 origin) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
        const std::string asset = static_cast<const char*>(payload->Data);
        const ImVec2 m = ImGui::GetMousePos();
        const Vector2 local{m.x - origin.x, m.y - origin.y};
        switch (kindOf(asset, false)) {
        case AssetKind::Scene: openScene(project_.assets() / asset); break;
        case AssetKind::Prefab:
        case AssetKind::Model3D: {
            // Where the mouse ray meets the ground (terrain), else the ground plane (y = 0), else 10 m ahead.
            const Ray ray = GetScreenToWorldRayEx(local, renderCam_, viewportW_, viewportH_);
            const float t = ray.direction.y < -1e-4f ? -ray.position.y / ray.direction.y : 10.0f;
            const auto ground = scene_->raycastGround(ray.position, ray.direction);
            placeAsset(asset, ground ? *ground : Vector3Add(ray.position, Vector3Scale(ray.direction, t)));
            break;
        }
        case AssetKind::MasterMaterial:
        case AssetKind::MaterialInstance: // onto an entity: paint it with that material
            if (const entt::entity e = hitTest(local); e != entt::null)
                if (auto* mr = scene_->registry().try_get<MeshRenderer>(e)) {
                    mr->material = asset;
                    ctx_->selection.set(e);
                    actions_->commit();
                }
            break;
        case AssetKind::Script: // onto an entity: give it that script
            if (const entt::entity e = hitTest(local); e != entt::null && asset.starts_with("scripts/")) {
                scene_->registry().emplace_or_replace<Script>(e, asset.substr(std::string_view("scripts/").size()));
                ctx_->selection.set(e);
                actions_->commit();
                scripts_->validate(*scene_);
            }
            break;
        default: break;
        }
    }
    ImGui::EndDragDropTarget();
}

entt::entity EditorLayer::hitTest(Vector2 local) const { return viewport::pick(*scene_, renderCam_, local, viewportW_, viewportH_); }

void EditorLayer::drawGizmo(Vector2 origin, Vector2 size) {
    const Workspace::Prefs& p = workspace_->prefs();
    if (!editingView() || !p.showGizmos) return;
    viewport::gizmo(*scene_, ctx_->selection, renderCam_, origin, size, {gizmoOp_, p.gizmoWorld, p.snap, p.snapMove, p.snapRotate, p.snapScale}, this,
                    [this] { if (ImGui::GetIO().KeyAlt) actions_->duplicate(false); }); // Alt+drag: move copies, leave the originals
}

void EditorLayer::drawViewport() {
    bool* open = workspace_->open(Workspace::Viewport);
    viewportHovered_ = false;
    if (!*open && !fullscreen_) {
        viewportW_ = viewportH_ = 0;
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    if (focusViewport_) {
        ImGui::SetNextWindowFocus();
        focusViewport_ = false;
    }
    bool windowShown;
    if (fullscreen_) { // the whole window, over where the dock space would be (it's kept alive, untouched)
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->Pos), ImGui::SetNextWindowSize(vp->Size), ImGui::SetNextWindowViewport(vp->ID);
        windowShown = ImGui::Begin(kFullscreenViewport, nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    } else {
        windowShown = ImGui::Begin(Workspace::kWindow[Workspace::Viewport], open);
    }
    if (windowShown) {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        viewportW_ = static_cast<int>(size.x);
        viewportH_ = static_cast<int>(size.y);
        if (viewportImage_.id) {
            renderImage(viewportImage_, {static_cast<float>(viewportW_), static_cast<float>(viewportH_)});
            const ImVec2 min = ImGui::GetItemRectMin();
            const bool imageHovered = ImGui::IsItemHovered();
            viewportDrop({min.x, min.y});
            // The quick menu (hold Space) and placing by pointing: while either is on, it has the mouse.
            const bool quick = (!playing() || padEditing_ || runMode_ == RunMode::Simulate) && mode().picking() && !mode().busy() && quickMenuFrame({min.x, min.y}, {size.x, size.y}, imageHovered);
            if (pad_.active() && (!playing() || padEditing_ || runMode_ == RunMode::Simulate) && !radial_.isOpen()) { // a gamepad aims with the middle of the view
                const ImVec2 c{min.x + size.x / 2.0f, min.y + size.y / 2.0f};
                ImDrawList& dl = *ImGui::GetWindowDrawList();
                for (const ImU32 col : {IM_COL32(0, 0, 0, 160), IM_COL32(255, 255, 255, 230)}) {
                    const float w = col == IM_COL32(0, 0, 0, 160) ? 3.0f : 1.5f;
                    dl.AddLine({c.x - 9, c.y}, {c.x - 3, c.y}, col, w), dl.AddLine({c.x + 3, c.y}, {c.x + 9, c.y}, col, w);
                    dl.AddLine({c.x, c.y - 9}, {c.x, c.y - 3}, col, w), dl.AddLine({c.x, c.y + 3}, {c.x, c.y + 9}, col, w);
                }
            }
            // Spline points first (Selection mode): a click on one, or Ctrl+click to add one, isn't the picker's.
            bool splineUsed = false;
            if (!playing() && !placement_.active() && mode().gizmo() && mode().picking()) {
                const Workspace::Prefs& sp = workspace_->prefs();
                const bool splineKeys = !camera_.capturingMouse() && !ImGui::GetIO().WantTextInput;
                splineUsed = splines_.frame(*scene_, ctx_->selection, renderCam_, {min.x, min.y}, {size.x, size.y}, imageHovered, splineKeys, sp.snap, sp.snapMove);
                splineUsed |= pose_.frame(*scene_, ctx_->selection, renderCam_, {min.x, min.y}, {size.x, size.y}, imageHovered && !splineUsed);
            }
            if (!placement_.active() && (playing() || mode().gizmo()) && (playing() || (!splines_.pointSelected() && !pose_.boneSelected())))
                drawGizmo({min.x, min.y}, {size.x, size.y});

            // Time of day, top-right of the viewport (when the level has a sky).
            bool overOverlay = false;
            if (scene_->world().sky.enabled) {
                const ImVec2 at{min.x + size.x - 250.0f, min.y + 6.0f};
                ImGui::SetCursorScreenPos(at);
                ImGui::GetWindowDrawList()->AddRectFilled({at.x - 4, at.y - 3}, {at.x + 246, at.y + ImGui::GetFrameHeight() + 3}, IM_COL32(20, 20, 24, 170), 4.0f);
                panels::skyTime(*ctx_, true);
                const ImVec2 m = ImGui::GetIO().MousePos;
                overOverlay = m.x >= at.x - 4 && m.x <= at.x + 246 && m.y >= at.y - 3 && m.y <= at.y + ImGui::GetFrameHeight() + 3;
            }

            // View Mode and Show menus, top-left (like Unreal's).
            ImGui::SetCursorScreenPos({min.x + 8.0f, min.y + 6.0f});
            overOverlay |= viewMenus();

            // Mouse freed during Play: you're editing live; a button (or Shift+F1) hands it back.
            if (playing() && !mouseCaptured_) {
                ImGui::SetCursorScreenPos({min.x + 8.0f, min.y + 12.0f + ImGui::GetFrameHeight()});
                if (ImGui::Button("Back to game (Shift+F1)")) setMouseCaptured(true);
                overOverlay |= ImGui::IsItemHovered();
                ImGui::SameLine();
                ImGui::TextColored({1, 0.85f, 0.4f, 1}, "Editing live: click to select, W/E gizmos, G shows them");
            }

            if (!playing()) { // the editor mode: its keys, mouse and overlay
                // Keys go to the mode with the mouse over the picture, even when an item claims the hover
                // (the gizmo under the cursor, which is right where you'd point to move something).
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const bool overPicture = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                                         mp.x >= min.x && mp.y >= min.y && mp.x < min.x + size.x && mp.y < min.y + size.y;
                const bool keys = (imageHovered || overPicture) && !camera_.capturingMouse() && !ImGui::GetIO().WantTextInput && !quickMenuBusy();
                const Workspace::Prefs& wp = workspace_->prefs();
                mode().frame({*ctx_, renderCam_, {min.x, min.y}, {size.x, size.y}, imageHovered && !overOverlay && !quick, keys,
                              {wp.snap, wp.snapMove, wp.snapRotate, wp.snapScale}});
                std::string status = mode().status();
                if (const auto* tag = ctx_->piloting != entt::null ? scene_->registry().try_get<eng::Tag>(ctx_->piloting) : nullptr)
                    status = "Piloting " + tag->name + ": fly to move it (Ctrl+Shift+P stops)" + (status.empty() ? "" : "   |   " + status);
                if (!status.empty()) {
                    const ImVec2 at{min.x + 8.0f, min.y + size.y - ImGui::GetFrameHeight() - 4.0f};
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 ts = ImGui::CalcTextSize(status.c_str());
                    dl->AddRectFilled({at.x - 5, at.y - 3}, {at.x + ts.x + 5, at.y + ts.y + 3}, IM_COL32(20, 20, 24, 200), 4.0f);
                    dl->AddText(at, IM_COL32(230, 230, 235, 255), status.c_str());
                }
            }
            materialPicker();
            if (editingView() && (playing() || mode().picking())) {
                boxSelecting_ = picker_.update(*scene_, ctx_->selection, renderCam_, {min.x, min.y}, {size.x, size.y},
                                               imageHovered && !overOverlay && !quick && !mode().busy() && !splineUsed);
                // Picking something brings hidden gizmos back (also in Play); clicking nothing / the sky
                // hides them again if that's how they came back. G (by hand) keeps them either way.
                bool& shown = workspace_->prefs().showGizmos;
                if (gizmosAuto_ && !shown) gizmosAuto_ = false; // turned off by hand meanwhile
                if (picker_.picked() == viewport::Picker::Picked::Something && !shown) shown = gizmosAuto_ = true;
                if (picker_.picked() == viewport::Picker::Picked::Nothing && gizmosAuto_) shown = gizmosAuto_ = false;
            }
            gizmoHot_ = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
        }
        viewportHovered_ = ImGui::IsWindowHovered();
        if (mouseCaptured_) viewportHovered_ = true; // the hidden cursor is "in" the game
        // While dragging the camera (or playing), keyboard goes to the viewport, and ImGui must not
        // treat WASD/QE as text navigation.
        // Freed during Play (Shift+F1) the game doesn't get input: you're editing, and W/E/R/F are tools.
        if ((viewportHovered_ || camera_.capturingMouse()) && !(playing() && !mouseCaptured_) && !console_.open()) {
            app_->allowInputThroughUi();
            ImGui::SetNextFrameWantCaptureKeyboard(false);
        } else if (viewportHovered_) {
            ImGui::SetNextFrameWantCaptureKeyboard(false); // tool keys still reach the editor
        }
    } else {
        viewportW_ = viewportH_ = 0;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// ---- UI ----------------------------------------------------------------------------------------

std::string EditorLayer::windowTitle() const {
    std::string t = project_.name + " - " + sceneLabel();
    if (actions_->dirty()) t += " *";
    if (playing()) t += paused_ ? "  [Paused]" : "  [Playing]";
    return t;
}

void EditorLayer::menuBar() {
    if (!ImGui::BeginMainMenuBar()) return;
    Workspace::Prefs& prefs = workspace_->prefs();
    EditActions& edit = *actions_;

    if (ImGui::BeginMenu("File")) {
        fileMenu();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const bool sel = edit.hasSelection();
        if (ImGui::MenuItem("Undo", editor::keymap::label("edit.undo"), false, edit.canUndo())) edit.undo();
        if (ImGui::MenuItem("Redo", editor::keymap::label("edit.redo"), false, edit.canRedo())) edit.redo();
        ImGui::Separator();
        if (ImGui::MenuItem("Cut", editor::keymap::label("edit.cut"), false, sel)) edit.cut();
        if (ImGui::MenuItem("Copy", editor::keymap::label("edit.copy"), false, sel)) edit.copy();
        if (ImGui::MenuItem("Paste", editor::keymap::label("edit.paste"))) edit.paste();
        if (ImGui::MenuItem("Duplicate", editor::keymap::label("edit.duplicate"), false, sel)) edit.duplicate();
        if (ImGui::MenuItem("Delete", editor::keymap::label("edit.delete"), false, sel)) edit.remove();
        if (ImGui::MenuItem("Rename", editor::keymap::label("edit.rename"), false, ctx_->selection.size() == 1)) renameSelection();
        if (ImGui::MenuItem("Group", editor::keymap::label("edit.group"), false, sel)) edit.group();
        if (ImGui::MenuItem("Drop to Surface", editor::keymap::label("edit.drop"), false, sel)) dropSelection();
        ImGui::SetItemTooltip("Move the selection straight down onto whatever is under it");
        ImGui::Separator();
        if (ImGui::MenuItem("Select All", editor::keymap::label("edit.selectAll"))) selectAll();
        if (ImGui::MenuItem("Select None", editor::keymap::label("edit.selectNone"), false, sel)) ctx_->selection.clear();
        if (ImGui::MenuItem("Focus Selection", editor::keymap::label("viewport.focus"), false, sel)) focusSelection();
        ImGui::Separator();
        if (ImGui::MenuItem("Command Palette...", editor::keymap::label("edit.palette"))) palette_.open();
        if (ImGui::MenuItem("Open Asset...", editor::keymap::label("edit.openAsset"))) palette_.open("/");
        if (ImGui::MenuItem("Fullscreen", editor::keymap::label("view.fullscreen"), fullscreen_)) setFullscreen(!fullscreen_);
        ImGui::SetItemTooltip("Search actions, entities, assets and settings pages, and run or open one");
        if (ImGui::MenuItem("Keyboard Shortcuts...")) keymapOpen_ = true;
        ImGui::SetItemTooltip("See and change the editor's keys (Unreal's Editor Preferences > Keyboard Shortcuts)");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Show Gizmos", editor::keymap::label("viewport.gizmos"), &prefs.showGizmos);
        ImGui::MenuItem("Capture Mouse in Play", nullptr, &prefs.captureMouse);
        ImGui::SetItemTooltip("Play focuses the viewport and hides the mouse for the game. Esc stops; Shift+F1 frees the mouse.");
        ImGui::MenuItem("Game Camera in Play", nullptr, &prefs.gameCamera);
        ImGui::MenuItem("Gizmo in World Space", nullptr, &prefs.gizmoWorld);
        ImGui::MenuItem("Snap", nullptr, &prefs.snap);
        ImGui::Separator();
        ImGui::MenuItem("Custom Title Bar", nullptr, &prefs.customTitleBar);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Window")) {
        workspace_->windowMenu();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Layout")) {
        workspace_->layoutMenu();
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Settings", nullptr, *workspace_->open(Workspace::Settings)))
        *workspace_->open(Workspace::Settings) = !*workspace_->open(Workspace::Settings);

    panels::consoleAlerts(*ctx_, workspace_->open(Workspace::Console)); // "N script errors" / "N log errors": click to see them
    if (chrome_.titleBar(windowTitle().c_str())) requestClose();
    ImGui::EndMainMenuBar();
}

void EditorLayer::toolBar() {
    const float height = ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y * 2.0f;
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::BeginViewportSideBar("##ToolBar", ImGui::GetMainViewport(), ImGuiDir_Up, height, kFlags)) {
        ImGui::End();
        return;
    }
    Workspace::Prefs& p = workspace_->prefs();

    modeMenu();
    ImGui::SameLine();
    if (!mode().gizmo()) ImGui::BeginDisabled();
    // Transform tools
    if (toggleButton("Move (W)", gizmoOp_ == ImGuizmo::TRANSLATE)) gizmoOp_ = ImGuizmo::TRANSLATE;
    ImGui::SameLine();
    if (toggleButton("Rotate (E)", gizmoOp_ == ImGuizmo::ROTATE)) gizmoOp_ = ImGuizmo::ROTATE;
    ImGui::SameLine();
    if (toggleButton("Scale (R)", gizmoOp_ == ImGuizmo::SCALE)) gizmoOp_ = ImGuizmo::SCALE;
    ImGui::SetItemTooltip("The scale gizmo. M moves Blender-style (X/Y/Z lock an axis, type a number, click or Enter to finish)");
    ImGui::SameLine();
    if (ImGui::Button(p.gizmoWorld ? "World" : "Local")) p.gizmoWorld = !p.gizmoWorld;
    ImGui::SetItemTooltip("Gizmo axes: the object's own (Local) or the world's");
    ImGui::SameLine();
    ImGui::Checkbox("Gizmos (G)", &p.showGizmos);
    ImGui::SameLine();
    ImGui::Checkbox("Snap", &p.snap);
    ImGui::SetItemTooltip("Hold Ctrl to flip snapping while dragging");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    if (gizmoOp_ == ImGuizmo::ROTATE) ui::DragFloat("##snap", &p.snapRotate, 1.0f, 1.0f, 90.0f, "%.0f deg");
    else if (gizmoOp_ == ImGuizmo::SCALE) ui::DragFloat("##snap", &p.snapScale, 0.01f, 0.01f, 10.0f, "%.2f");
    else ui::DragFloat("##snap", &p.snapMove, 0.05f, 0.05f, 100.0f, "%.2f m");
    if (!mode().gizmo()) ImGui::EndDisabled();

    // Play controls, centred
    const float playW = 220.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 24.0f, ImGui::GetWindowWidth() * 0.5f - playW * 0.5f));
    if (playing() ? toggleButton("Stop (F5)", true) : ImGui::Button("Play (F5)")) playing() ? stop() : play();
    ImGui::SameLine();
    ImGui::BeginDisabled(!playing());
    if (toggleButton(paused_ ? "Resume (F6)" : "Pause (F6)", paused_)) paused_ = !paused_;
    ImGui::SameLine();
    if (ImGui::Button("Step (F7)")) paused_ = stepOnce_ = true;
    ImGui::EndDisabled();

    // Right side
    const float rightW = 300.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 24.0f, ImGui::GetWindowWidth() - rightW));
    ImGui::BeginDisabled(!eng::DebugDraw::kEnabled);
    if (ImGui::Checkbox("Debug (Shift+F2)", &p.debugOverlay) && !eng::DebugDraw::kEnabled) p.debugOverlay = false;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(eng::DebugDraw::kEnabled ? "The debug overlay during Play: debug drawing, \"Debug only\" meshes and collision.\n"
                                                     "Shift+F2 toggles it with the mouse still captured: keep playing while you look."
                                                   : "This build has no dev tools (ENGINE_DEV_TOOLS=OFF)");
    ImGui::SameLine();
    ImGui::Checkbox("Game camera", &p.gameCamera);
    ImGui::SetItemTooltip("During Play, look through the scene's primary Camera");
    ImGui::End();
}

namespace {

template <size_t N>
void setText(std::array<char, N>& buf, std::string_view text) {
    buf.fill('\0');
    std::copy_n(text.begin(), std::min(text.size(), N - 1), buf.begin());
}

/// Every scene file in the project, relative to assets/.
std::vector<std::string> sceneFiles(const std::filesystem::path& assets) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::recursive_directory_iterator(assets, ec))
        if (e.is_regular_file() && kindOf(e.path(), false) == AssetKind::Scene)
            out.push_back(eng::utf8Generic(std::filesystem::relative(e.path(), assets)));
    std::ranges::sort(out);
    return out;
}

enum class Choice { None, Ok, Cancel };

/// OK / Cancel row; Enter (when `submitted`) counts as OK, Escape as Cancel.
Choice okCancel(const char* ok, bool enabled, bool submitted = false) {
    ImGui::Spacing();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(ok) || (submitted && enabled);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (pressed) return Choice::Ok;
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) return Choice::Cancel;
    return Choice::None;
}

} // namespace

void EditorLayer::fileMenu() {
    if (ImGui::MenuItem("New Scene")) guard([this] { newScene(); });
    if (ImGui::BeginMenu("Open Scene")) {
        const auto scenes = sceneFiles(project_.assets());
        if (scenes.empty()) ImGui::TextDisabled("No scenes in this project yet");
        for (const std::string& rel : scenes)
            if (ImGui::MenuItem(rel.c_str(), nullptr, project_.assets() / rel == scenePath_)) openScene(project_.assets() / rel);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Save Scene", editor::keymap::label("file.save"))) save();
    if (ImGui::MenuItem("Save Scene As...")) {
        setText(text1_, scenePath_.empty() ? "main" : scenePath_.filename().string());
        openPopup_ = Popup::SaveAs;
    }
    if (ImGui::MenuItem("Reload Scene", nullptr, false, !scenePath_.empty())) guard([this] { reload(); });
    if (ImGui::MenuItem("Set as Startup Scene", nullptr, false, !scenePath_.empty())) {
        project_.startupScene = sceneLabel();
        project_.save();
    }
    ImGui::SetItemTooltip("The scene the game opens with (now: %s)", project_.startupScene.c_str());
    if (ImGui::MenuItem("Package Game...", nullptr, packageOpen_)) packageOpen_ = true;
    ImGui::SetItemTooltip("Build the game into a folder that runs without the editor");
    if (ImGui::MenuItem("New Demo Scene"))
        guard([this] {
            newScene();
            buildDemoScene();
            actions_->reset(false);
            scripts_->validate(*scene_);
        });
    ImGui::Separator();
    if (ImGui::MenuItem("New Project...")) {
        setText(text1_, "MyGame");
        setText(text2_, project_.root.parent_path().string());
        openPopup_ = Popup::NewProject;
    }
    if (ImGui::MenuItem("Open Project...")) {
        setText(text1_, project_.root.parent_path().string() + "/");
        openPopup_ = Popup::OpenProject;
    }
    if (ImGui::BeginMenu("Recent Projects", workspace_->recentProjects().size() > 1)) {
        const std::vector<std::string> recent = workspace_->recentProjects(); // copy: opening reorders the list
        for (const std::string& entry : recent) {
            const std::filesystem::path path = entry;
            if (path == project_.root) continue;
            if (ImGui::MenuItem(eng::utf8(path.filename()).c_str(), eng::utf8(path).c_str()))
                guard([this, path] {
                    if (!openProject(path)) workspace_->removeRecentProject(path.string());
                }, true);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Project Settings...")) *workspace_->open(Workspace::ProjectSettings) = true;
    if (ImGui::MenuItem("Show Project Folder")) OpenURL(("file://" + project_.root.string()).c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Quit", editor::keymap::label("app.quit"))) requestClose();
}

void EditorLayer::popups() {
    static constexpr const char* kTitle[] = {"", "Unsaved Changes", "Save Scene As", "New Project", "Open Project", "Project Settings", "Keep Play Changes?"};
    if (openPopup_ != Popup::None) {
        ImGui::OpenPopup(kTitle[static_cast<int>(openPopup_)]);
        openPopup_ = Popup::None;
        popupError_.clear();
    }
    auto modal = [](Popup p) { return ImGui::BeginPopupModal(kTitle[static_cast<int>(p)], nullptr, ImGuiWindowFlags_AlwaysAutoResize); };
    auto focusFirst = [] { if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(); };
    auto error = [this] { if (!popupError_.empty()) ImGui::TextColored({1.0f, 0.45f, 0.4f, 1}, "%s", popupError_.c_str()); };

    if (modal(Popup::KeepPlayChanges)) { // Stop, after edits made during Play: Enter = the project's default
        const bool def = project_.settings.keepPlayChanges;
        ImGui::Text("Keep the changes you made during Play?");
        ImGui::TextDisabled("%s", playChanges_.summary().c_str());
        ImGui::TextDisabled("Only your own edits (Inspector, gizmo, End, renames), as you left them; not what the game did.");
        ImGui::Spacing();
        const auto choice = [&](const char* label, bool keep) {
            if (keep == def) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const bool pressed = ImGui::Button(label, {ImGui::GetFontSize() * 9, 0});
            if (keep == def) ImGui::PopStyleColor(), ImGui::SetItemDefaultFocus();
            return pressed;
        };
        std::optional<bool> answer;
        if (choice(def ? "Keep (Enter)" : "Keep", true)) answer = true;
        ImGui::SameLine();
        if (choice(def ? "Discard (Esc)" : "Discard (Enter)", false)) answer = false;
        if (!ImGui::IsWindowAppearing()) { // not the Esc that stopped Play
            if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) answer = def;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) answer = false;
        }
        if (answer) {
            ImGui::CloseCurrentPopup();
            keepPlayChanges(*answer);
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::Discard)) {
        const bool scene = actions_->dirty(), scripts = guardScripts_ && (code_.hasUnsaved() || prefab_->hasUnsaved());
        ImGui::Text("Save changes to %s%s%s?", scene ? sceneLabel().c_str() : "", scene && scripts ? " and " : "",
                    scripts ? "open scripts/prefab" : "");
        ImGui::Spacing();
        if (ImGui::Button("Save")) {
            ImGui::CloseCurrentPopup();
            if (scripts) code_.saveAll(), prefab_->save();
            if (scene && scenePath_.empty()) { // name it first; save() then runs the waiting action
                setText(text1_, "main");
                openPopup_ = Popup::SaveAs;
            } else if (scene) {
                save();
            } else if (auto then = std::exchange(afterSave_, nullptr)) {
                then();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't Save")) {
            ImGui::CloseCurrentPopup();
            if (auto then = std::exchange(afterSave_, nullptr)) then();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            afterSave_ = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::SaveAs)) {
        ImGui::TextDisabled("Saved in assets/scenes/");
        focusFirst();
        const bool enter = ImGui::InputText("Name", text1_.data(), text1_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string name = text1_.data();
        const bool valid = editor::portableName(name);
        switch (okCancel("Save", valid, enter)) {
        case Choice::Ok: ImGui::CloseCurrentPopup(); saveAs(name); break;
        case Choice::Cancel: afterSave_ = nullptr; ImGui::CloseCurrentPopup(); break;
        case Choice::None: break;
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::NewProject)) {
        focusFirst();
        ImGui::InputText("Name", text1_.data(), text1_.size());
        ImGui::InputText("Location", text2_.data(), text2_.size());
        const std::filesystem::path root = std::filesystem::path(text2_.data()) / text1_.data();
        ImGui::TextDisabled("Creates %s", eng::utf8(root).c_str());
        const bool nameOk = editor::portableName(text1_.data());
        error();
        if (const Choice c = okCancel("Create", nameOk && text2_[0]); c == Choice::Ok) {
            if (auto created = Project::create(root, text1_.data(), &popupError_)) {
                ImGui::CloseCurrentPopup();
                guard([this, root] { openProject(root); }, true);
            }
        } else if (c == Choice::Cancel) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::OpenProject)) {
        ImGui::TextDisabled("The folder that holds project.json");
        focusFirst();
        const bool enter = ImGui::InputText("Folder", text1_.data(), text1_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        error();
        if (const Choice c = okCancel("Open", text1_[0] != '\0', enter); c == Choice::Ok) {
            const std::filesystem::path path = text1_.data();
            if (Project::load(path, &popupError_)) {
                ImGui::CloseCurrentPopup();
                guard([this, path] { openProject(path); }, true);
            }
        } else if (c == Choice::Cancel) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

}

void EditorLayer::applyProjectSettings() {
    const ProjectSettings& s = project_.settings;
    app_->setFixedDt(1.0f / static_cast<float>(s.physicsRate));
    // Restarting the threads waits for their work: once the slider is let go, not every step of a drag.
    if (!ImGui::IsAnyItemActive()) app_->setWorkerThreads(s.workerThreads); // physics picks it up at the next Play
    scene_->setSubSteps(s.physicsSubSteps);
    const ProjectSettings render = app_->safeMode() ? safeSettings(s) : s; // --safe: never written back to project.json
    pipeline_->configure(render);
    gameView_->configure(playing() ? playSettings(render, *scene_) : render); // the level's own player setup in Play
    prefab_->setLighting(render.lighting);
    if (!playing() && app_->input().map() != project_.input) app_->input().setMap(project_.input);
}

// Project Settings' categories. Each page edits project_ in place and returns true when an edit
// finished (the window saves then). Keywords are what the search box finds a page by.
void EditorLayer::buildSettingsPages() {
    ProjectSettings& s = project_.settings;
    const auto add = [&](const char* group, const char* name, const char* keywords, std::function<bool()> draw) {
        settingsPages_.push_back({group, name, keywords, std::move(draw)});
    };
    const auto finished = [] { return ImGui::IsItemDeactivatedAfterEdit(); };

    add("Project", "General", "name startup scene", [this, finished] {
        bool done = false;
        ImGui::InputText("Name", &project_.name);
        done |= finished();
        static constexpr AssetKind kScenes[]{AssetKind::Scene};
        if (editor::assetField("Startup Scene", project_.startupScene, {.kinds = kScenes, .engineContent = false}, app_->assets()) &&
            !project_.startupScene.empty())
            done = true;
        ImGui::SetItemTooltip("The scene the shipped game opens with");
        return done;
    });
    add("Project", "C++", "code components systems build", [this] {
        if (gameCodeBuiltIn())
            ImGui::TextDisabled("code/: %d .cpp file(s) built in: %zu component(s), %zu system(s)", game::builtInSourceCount(),
                                game::registry().components().size(), game::registry().systems().size());
        else
            ImGui::TextDisabled("This editor carries %s's code/; rebuild with -DENGINE_PROJECT for this one's",
                                eng::utf8(game::builtInProject().filename()).c_str());
        ImGui::SetItemTooltip("Every .cpp in <project>/code is compiled into the editor and the player (ENGINE_COMPONENT, ENGINE_SYSTEM)");
        return false;
    });

    add("Editor", "Quick Menu", "radial pie space blockout shapes prefabs world actions swag commands", [this] {
        const quickmenu::SettingsContext qc{app_->assets(),
                                            [this](const std::string& command) { return scripts_->checkCommand(command, editorDevices()); },
                                            [this](const std::string& command, const std::string& label) { runEditorCommand(command, label); }};
        return quickmenu::drawSettings(project_.quickMenu, qc);
    });
    add("Game", "Simulation", "physics rate sub-steps script tick worker threads jobs", [&s, finished] {
        bool done = false;
        ui::SliderInt("Physics Rate", &s.physicsRate, 15, 240, "%d steps/s");
        done |= finished();
        ImGui::SetItemTooltip("Physics steps per second. Higher = steadier fast objects and stacks, more CPU.");
        ui::SliderInt("Physics Sub-steps", &s.physicsSubSteps, 1, 8);
        done |= finished();
        ImGui::SetItemTooltip("Solver iterations inside each step: more = stiffer stacks and joints");
        ui::SliderInt("Script Rate", &s.scriptRate, 10, 240, "%d ticks/s");
        done |= finished();
        ImGui::SetItemTooltip("How often `when tick` runs (deltaTime = 1 / rate). Collisions between ticks still arrive.");
        done |= ImGui::Checkbox("Keep Play Changes by Default", &s.keepPlayChanges);
        ImGui::SetItemTooltip("When Play stops after you edited things during it (Inspector, gizmo, End, renames), the editor\n"
                              "asks whether to keep those edits. This is what Enter answers; Esc always discards.");
        const int autoWorkers = static_cast<int>(Jobs::autoWorkers());
        ui::SliderInt("Worker Threads", &s.workerThreads, -1, std::max(autoWorkers * 2, 4),
                         s.workerThreads < 0 ? TextFormat("auto (%d)", autoWorkers) : s.workerThreads == 0 ? "off (main thread)" : "%d");
        done |= finished();
        ImGui::SetItemTooltip("Threads the physics step is spread over, besides the main thread. Auto = CPU cores - 1, up to 8.\n"
                              "Takes effect at the next Play. Physics results are the same for any count.");
        return done;
    });
    add("Game", "Players", "local players join split screen layout shared gi gamepad keyboard", [this, &s] {
        bool done = false;
        if (ui::SliderInt("Local Players", &s.localPlayers, 1, kMaxPlayers)) s.maxPlayers = std::max(s.maxPlayers, s.localPlayers), done = true;
        ImGui::SetItemTooltip("Players on one machine when the game starts. Scripts: world.playerCount");
        if (ui::SliderInt("Can Join Up To", &s.maxPlayers, s.localPlayers, kMaxPlayers)) done = true;
        ImGui::SetItemTooltip("During Play, Start on a free gamepad (or Enter on a free keyboard) adds a player, up to this many.\n"
                              "Bind an action called \"join\" (the Input page) to choose other buttons.");
        if (std::max(s.localPlayers, s.maxPlayers) > 1) {
            done |= ImGui::Checkbox("Players Can Leave", &s.allowLeaving);
            ImGui::SetItemTooltip("Back on a pad (Backspace on the keyboard) drops that player out; bind \"leave\" to change.\n"
                                  "A level can have its own setup: World Settings > Players > Own player setup");
            done |= ImGui::Checkbox("Split Screen", &s.splitScreen);
            ImGui::SetItemTooltip("A view per player, through a camera they own. Off: everyone shares one view\n"
                                  "(a camera nobody owns), like top-down co-op.");
            if (s.splitScreen) {
                int layout = static_cast<int>(s.splitLayout);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(150);
                if (ImGui::Combo("##layout", &layout, "Side by side\0Stacked\0")) s.splitLayout = static_cast<SplitLayout>(layout), done = true;
                ImGui::SetItemTooltip("Two or three players. Four always get a 2x2 grid");
                done |= ImGui::Checkbox("Shared GI", &s.splitScreenGI);
                ImGui::SetItemTooltip("Split views share one GI, centred between the players: about the cost of one player's GI.\n"
                                      "Players far apart get its coarser levels. Off: split views use only the sun and sky light");
            }
        }
        if (bool log = app_->input().logGamepads(); ImGui::Checkbox("Log controller input", &log)) app_->input().setLogGamepads(log);
        ImGui::SetItemTooltip("Every gamepad button, and every stick or trigger past half way, goes to the Log (Console > Log): to test a pad");
        if (s.localPlayers > 1) {
            const auto devices = Input::autoAssign(s.localPlayers, [&] {
                uint8_t mask = 0;
                for (int g = 0; g < DeviceState::kGamepads; ++g) mask |= IsGamepadAvailable(g) ? static_cast<uint8_t>(1u << g) : 0;
                return mask;
            }());
            ImGui::SeparatorText("Devices right now");
            for (int p = 0; p < s.localPlayers; ++p) {
                std::string what = devices[static_cast<size_t>(p)].keyboardMouse ? "keyboard & mouse" : "";
                for (int g = 0; g < DeviceState::kGamepads; ++g)
                    if (devices[static_cast<size_t>(p)].gamepads & (1u << g)) what += (what.empty() ? "" : " + ") + std::string("gamepad ") + std::to_string(g + 1);
                ImGui::TextDisabled("Player %d: %s", p + 1, what.empty() ? "waiting for a gamepad" : what.c_str());
            }
        }
        return done;
    });
    add("Game", "Input", "actions bindings keys gamepad mouse axis", [this] { return editor::inputBindings(project_.input); });
    add("Game", "Game Window", "size fullscreen max fps vsync", [&s, finished] {
        bool done = false;
        int size[2] = {s.windowWidth, s.windowHeight};
        if (ImGui::InputInt2("Size", size)) s.windowWidth = std::max(320, size[0]), s.windowHeight = std::max(200, size[1]);
        done |= finished();
        done |= ImGui::Checkbox("Fullscreen", &s.fullscreen);
        ui::SliderInt("Max FPS", &s.maxFps, 0, 360, s.maxFps == 0 ? "unlimited" : "%d");
        done |= finished();
        done |= ImGui::Checkbox("VSync", &s.vsync);
        ImGui::TextDisabled("These apply to the shipped game (the editor's own Max FPS is in Settings > General > Performance).");
        return done;
    });

    add("Rendering", "Rendering", "resolution render scale pixel height pixelated upscale anti-aliasing msaa depth prepass",
        [this, &s] { return renderSettings_.resolution(s); });
    add("Rendering", "Meshes", "lod lods level of detail simplified pixel error cross-fade instancing minimum group",
        [this, &s] { return renderSettings_.meshes(s); });
    add("Rendering", "Shadows & Lights", "illumination cascaded shadows blob far shadows bias softness glowing emitters point lights",
        [this, &s] { return renderSettings_.lighting(s.lighting); });
    add("Rendering", "Global Illumination", "gi probes bounce sky light swagi intensity", [this, &s] { return renderSettings_.globalIllumination(s.lighting.gi); });
    add("Rendering", "Contact Shadows", "ambient occlusion ao gtao creases", [this, &s] { return renderSettings_.contactShadows(s.lighting.contactShadows); });
    add("Rendering", "Planar Reflections", "mirror water floor puddles quality", [this, &s] { return renderSettings_.reflections(s.lighting.reflections); });
    add("Rendering", "Post Processing", "bloom tonemapping exposure effects retro crt preset hdr", [this, &s] { return renderSettings_.post(s, *ctx_); });
    for (const auto& page : editor::extensions::projectSettingsPages()) // plugins' own
        add(page.group.c_str(), page.name.c_str(), page.keywords.c_str(), [this, draw = page.draw, &s] { return draw(s, *ctx_); });
    settingsPagesGeneration_ = editor::extensions::projectSettingsGeneration();
}

// Project-wide settings, saved in project.json the moment an edit finishes.
bool EditorLayer::undoSettings(bool redo) {
    auto& from = redo ? settingsRedo_ : settingsUndo_;
    auto& to = redo ? settingsUndo_ : settingsRedo_;
    if (from.empty()) return false;
    to.push_back(settingsState());
    const SettingsState& s = from.back();
    project_.settings = s.settings, project_.input = s.input, project_.quickMenu = s.quickMenu;
    from.pop_back();
    settingsSaved_ = settingsState();
    applyProjectSettings();
    settingsPages_.clear(); // pages that cache what they show rebuild from the restored values
    std::string error;
    if (!project_.save(&error)) TraceLog(LOG_ERROR, "EDITOR: %s", error.c_str());
    return true;
}

void EditorLayer::drawProjectSettings() {
    bool* open = workspace_->open(Workspace::ProjectSettings);
    if (!*open) return;
    if (settingsPagesGeneration_ != editor::extensions::projectSettingsGeneration()) settingsPages_.clear(); // a plugin came or went
    if (settingsPages_.empty()) buildSettingsPages();
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 52, ImGui::GetFontSize() * 36}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(Workspace::kWindow[Workspace::ProjectSettings], open)) return ImGui::End();
    bool done = false;
    if (ImGui::BeginChild("##pages", {0, -ImGui::GetFrameHeightWithSpacing()}))
        done = editor::settingsPages("project", settingsPages_, workspace_->prefs().settingsPage, settingsSearch_);
    ImGui::EndChild();

    applyProjectSettings(); // live: the editor's Play uses them right away
    if (!settingsSaved_) settingsSaved_ = settingsState();
    if (done) {
        settingsUndo_.push_back(std::move(*settingsSaved_)), settingsRedo_.clear(); // one step per finished edit
        if (settingsUndo_.size() > 100) settingsUndo_.erase(settingsUndo_.begin());
        settingsSaved_ = settingsState();
        std::string error;
        if (!project_.save(&error)) TraceLog(LOG_ERROR, "EDITOR: %s", error.c_str());
    }
    ImGui::TextDisabled("Saved to %s", eng::utf8(project_.file()).c_str());
    ImGui::End();
}

void EditorLayer::drawStats() {
    bool* open = workspace_->open(Workspace::Stats);
    if (!*open) return;
    if (ImGui::Begin(Workspace::kWindow[Workspace::Stats], open)) {
        ImGui::Text("FPS: %d  (%.2f ms)", GetFPS(), static_cast<double>(GetFrameTime()) * 1000.0);
        ImGui::Text("Entities: %zu", scene_->registry().view<const Tag>().size());
        ImGui::Text("Bodies: %u", scene_->physics().bodyCount());
        const FrameStats& fs = pipeline_->stats();
        ImGui::Text("Draw calls: %u (+%u shadow)", fs.scene.drawCalls, fs.scene.shadowDrawCalls);
        ImGui::Text("Culled: %u off screen, %u hidden behind others", fs.scene.culled, fs.scene.occluded);
        ImGui::SetItemTooltip("Meshes not drawn this frame: outside the view, or behind what was drawn (Occlusion Culling). Both still cast shadows");
        if (fs.scene.instancedDrawCalls + fs.scene.shadowInstancedDrawCalls > 0) {
            ImGui::Text("  instanced: %u drawing %u meshes (+%u shadow)", fs.scene.instancedDrawCalls, fs.scene.instances, fs.scene.shadowInstancedDrawCalls);
            ImGui::SetItemTooltip("Identical meshes with the same material, drawn with one call each (Project Settings > Rendering > Meshes)");
        }
        if (fs.scene.lodFading > 0 || fs.scene.lodLevels[1] + fs.scene.lodLevels[2] + fs.scene.lodLevels[3] > 0) {
            const auto& l = fs.scene.lodLevels;
            ImGui::Text("LOD levels: %u / %u / %u / %u%s", l[0], l[1], l[2], l[3] + l[4] + l[5] + l[6] + l[7], fs.scene.lodFading ? " (fading)" : "");
            ImGui::SetItemTooltip("Visible meshes drawn at LOD0 / 1 / 2 / 3+");
        }
        ImGui::Text("Render: %dx%d, %u post passes", fs.width, fs.height, fs.postPasses);
        if (ImGui::SmallButton("Open Profiler")) *workspace_->open(Workspace::Profiler) = true;
        ImGui::SetItemTooltip("Where the frame time goes: CPU and GPU zones, per frame and averaged");
        ImGui::Text("Script instructions/step: %u", scripts_->instructionsLastStep());
        ImGui::Text("Fly speed: %.1f", static_cast<double>(camera_.flySpeed()));
        ImGui::TextDisabled("RMB look + WASD/QE fly, Shift fast\nAlt+LMB orbit, MMB pan, wheel zoom, F focus\n"
                            "LMB select, W/E/R move/rotate/scale gizmo, M move (Blender's G), G gizmos, H hide");
    }
    ImGui::End();
}

void EditorLayer::onBeforeImGui() { workspace_->beforeFrame(); }

void EditorLayer::onImGui() {
    if (!warm_.done()) shaderOverlay();
    chrome_.setCustom(workspace_->prefs().customTitleBar);
    ImGuizmo::BeginFrame();
    editor::dockTabKeys(); // Ctrl+Tab: the focused dock area's next tab
    // Something new selected (viewport, hierarchy, Sequencer, a controller): its Inspector tab comes to the
    // front of its dock area, without taking the keyboard from where you are.
    if (static entt::entity shown = entt::null; ctx_->selection.primary() != shown) {
        shown = ctx_->selection.primary();
        if (ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); shown != entt::null && w && w->DockNode && w->DockNode->TabBar)
            w->DockNode->TabBar->NextSelectedTabId = w->TabId;
    }

    if (coop_) { // co-op editing: the views full window, nothing else
        coopImGui();
        popups();
        console_.draw();
        return;
    }
    if (fullscreen_) { // F11 / Ctrl+F: the viewport alone, the panels' layout kept for coming back
        workspace_->dockSpace(true);
        drawViewport();
        workspace_->popups();
        popups();
        palette_.draw([this](std::vector<editor::PaletteItem>& items) { paletteItems(items); });
        editor::keymap::window(&keymapOpen_);
        console_.draw();
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::IsKeyReleased(ImGuiKey_Enter) || ImGui::IsKeyReleased(ImGuiKey_KeypadEnter))
            actions_->commit();
        return;
    }
    // Each panel its own zone in the Profiler, under UI Build: a slow one shows by name.
    const auto timed = []([[maybe_unused]] std::string_view zone, auto&& draw) {
        ENG_PROFILE_DYNAMIC(zone);
        draw();
    };
    timed("UI: Menu & Toolbar", [&] {
        menuBar();
        toolBar();
        workspace_->dockSpace(); // after the bars: it fills what they leave
    });
    timed("UI: Viewport", [&] { drawViewport(); });
    timed("UI: Hierarchy", [&] { panels::hierarchy(*ctx_, workspace_->open(Workspace::Hierarchy)); });
    timed("UI: Inspector", [&] { panels::inspector(*ctx_, workspace_->open(Workspace::Inspector)); });
    timed("UI: Console", [&] { panels::console(*ctx_, workspace_->open(Workspace::Console)); });
    timed("UI: World Settings", [&] { panels::worldSettings(*ctx_, workspace_->open(Workspace::WorldSettings)); });
    for (const auto& p : editor::extensions::panels()) // plugins' panels
        if (bool* open = workspace_->open(p.name, p.openByDefault); *open) timed("UI: " + p.name, [&] { p.draw(*ctx_, open); });
    timed("UI: Plugins", [&] {
        if (pluginsWindow(project_, workspace_->open(Workspace::Plugins))) applyPlugins();
    });
    timed("UI: Content Browser", [&] {
        browser_.setZoom(workspace_->prefs().browserZoom);
        browser_.draw(*ctx_, workspace_->open(Workspace::ContentBrowser));
        workspace_->prefs().browserZoom = browser_.zoom(); // remembered in imgui.ini
    });
    timed("UI: Code", [&] {
        const Workspace::Prefs& prefs = workspace_->prefs();
        code_.draw(*ctx_, workspace_->open(Workspace::Code),
                   {prefs.codeFontSize, static_cast<int>(prefs.codeTabSize), prefs.codeWhitespace, prefs.codeMiniMap, prefs.codeLight});
    });
    timed("UI: Settings", [&] { settings_.draw(*workspace_, workspace_->open(Workspace::Settings)); });
    timed("UI: Material", [&] { material_.draw(*ctx_, workspace_->open(Workspace::Material)); });
    timed("UI: Particle System", [&] { effects_.draw(*ctx_); });
    if (!playing()) scene_->tickClouds(GetFrameTime()); // previews (Cloud Effect > Puff) puff and end outside Play too
    timed("UI: Prefab", [&] { prefab_->draw(*ctx_, workspace_->open(Workspace::Prefab)); });
    timed("UI: Stats", [&] { drawStats(); });
    timed("UI: Profiler", [&] { profiler_.draw(workspace_->open(Workspace::Profiler)); });
    timed("UI: Project Settings", [&] { drawProjectSettings(); });
    timed("UI: Package Game", [&] { drawPackageWindow(); });
    timed("UI: Popups & Palette", [&] {
        workspace_->popups();
        popups();
        palette_.draw([this](std::vector<editor::PaletteItem>& items) { paletteItems(items); });
        editor::keymap::window(&keymapOpen_);
        chrome_.edges();
        console_.draw(); // ` : over everything
    });

    // An edit is "done" when the mouse or Enter/Tab is released: record it as one undo step.
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::IsKeyReleased(ImGuiKey_Enter) ||
        ImGui::IsKeyReleased(ImGuiKey_KeypadEnter) || ImGui::IsKeyReleased(ImGuiKey_Tab))
        actions_->commit();
}

void EditorLayer::pilot(entt::entity e) {
    auto& reg = scene_->registry();
    if (ctx_->piloting != entt::null) { // stop: the camera keeps where it was flown to, one undo step
        ctx_->piloting = entt::null;
        camera_.setFov(EditorCamera::kDefaultFov);
        actions_->commit();
    }
    if (e == entt::null || !reg.valid(e) || !reg.all_of<eng::CameraComponent, eng::TransformComponent>(e) || playing()) return;
    ctx_->piloting = e;
    pilotPose_.reset(); // updatePilot() jumps the view there
}

void EditorLayer::updatePilot() {
    const entt::entity e = ctx_->piloting;
    if (e == entt::null) return;
    auto& reg = scene_->registry();
    if (playing() || !reg.valid(e) || !reg.all_of<eng::CameraComponent, eng::TransformComponent>(e)) return pilot(entt::null);
    const auto& cam = reg.get<eng::CameraComponent>(e);
    camera_.setFov(eng::lens::verticalFov(cam, viewportAspect()));
    const auto pose = eng::hierarchy::worldPose(reg, e);
    const Camera3D& view = camera_.camera();
    const auto same = [](Vector3 a, Vector3 b) { return Vector3DistanceSqr(a, b) < 1e-10f; };
    if (!pilotPose_ || !same(pose.position, pilotPose_->first) || !same(eng::forwardOf(pose.rotation), pilotPose_->second)) {
        camera_.lookFrom(pose.position, eng::forwardOf(pose.rotation)); // started, or moved some other way (gizmo, Inspector)
    } else if (!same(view.position, pose.position) || !same(Vector3Normalize(Vector3Subtract(view.target, view.position)), pilotPose_->second)) {
        // flown: the entity follows, upright (its -Z down the view)
        const Quaternion q = QuaternionFromMatrix(MatrixInvert(MatrixLookAt(view.position, view.target, {0, 1, 0})));
        eng::hierarchy::setWorldPose(reg, e, view.position, q);
    }
    const auto now = eng::hierarchy::worldPose(reg, e);
    pilotPose_ = {now.position, eng::forwardOf(now.rotation)};
}

float EditorLayer::viewportAspect() const noexcept {
    return viewportH_ > 0 ? static_cast<float>(viewportW_) / static_cast<float>(viewportH_) : 0.0f;
}


std::string EditorLayer::selectedAssetKey() const {
    // The asset the selection is made of, Unreal's way: its mesh, else its particle material, else its script.
    const auto& reg = scene_->registry();
    const entt::entity e = ctx_->selection.primary();
    if (e == entt::null || !reg.valid(e)) return {};
    if (const auto* mr = reg.try_get<eng::MeshRenderer>(e)) return std::string(app_->assets().key(mr->model));
    if (const auto* p = reg.try_get<eng::ParticleEmitter>(e)) return p->material;
    if (const auto* sc = reg.try_get<eng::Script>(e); sc && !sc->path.empty()) return "scripts/" + sc->path;
    return {};
}

bool EditorLayer::hoveredWindowIs(const char* name) {
    const ImGuiWindow* w = ImGui::GetCurrentContext()->HoveredWindow;
    return w && w->RootWindow && std::string_view(w->RootWindow->Name) == name;
}

void EditorLayer::setFullscreen(bool on) {
    fullscreen_ = on;
    if (IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) != on) ToggleBorderlessWindowed(); // the whole screen, no OS frame
    focusViewport_ = true;
}

bool EditorLayer::focusedWindowIs(const char* name) {
    const ImGuiWindow* w = ImGui::GetCurrentContext()->NavWindow;
    return w && w->RootWindow && std::string_view(w->RootWindow->Name) == name;
}
