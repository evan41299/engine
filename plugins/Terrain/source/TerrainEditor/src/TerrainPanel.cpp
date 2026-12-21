// The Terrain plugin's editor module: the Terrain window (presets, seed, size, shape, features,
// layers) and World Settings > Terrain.
#include <algorithm>
#include <random>

#include <imgui.h>

#include <engine/plugin/Plugins.hpp>
#include <engine/scene/Scene.hpp>

#include <terrain/TerrainSubsystem.hpp>

#include "AssetPicker.hpp"
#include "EditActions.hpp"
#include "EditorExtensions.hpp"
#include "panels/Panels.hpp"
#include "ui/NumberFields.hpp"

namespace {

using namespace eng;

/// Edits go to a working copy; the level takes it when a slider is let go (or a button is pressed),
/// so dragging doesn't regenerate the whole terrain every frame. "Live" applies while dragging.
struct Draft {
    TerrainSettings settings;
    bool editing = false; // a slider is held
    bool live = false;
};

template <class F>
void field(Draft& d, bool& apply, F&& widget, const char* tip = nullptr) {
    if (widget()) {
        d.editing = true;
        if (d.live) apply = true;
    }
    if (tip) ImGui::SetItemTooltip("%s", tip);
    if (ImGui::IsItemDeactivatedAfterEdit()) apply = true, d.editing = false;
}

void terrainPanel(EditorContext& ctx, bool* open) {
    ImGui::SetNextWindowSize({360, 640}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Terrain", open)) return ImGui::End();

    static Draft d;
    Scene& scene = ctx.scene;
    TerrainSubsystem* sub = scene.subsystem<TerrainSubsystem>();
    if (!sub) return ImGui::End();
    TerrainSettings& level = sub->settings();
    if (!d.editing) d.settings = level; // follow undo, scene loads and other panels
    TerrainSettings& t = d.settings;
    TerrainGenerator& g = t.generator;
    bool apply = false;

    if (ImGui::Checkbox("Terrain", &t.enabled)) apply = true;
    ImGui::SetItemTooltip("This level has procedural ground (saved as these settings: the heights are made when needed)");
    ImGui::SameLine();
    ImGui::Checkbox("Live", &d.live);
    ImGui::SetItemTooltip("Regenerate while dragging sliders (else when you let go)");
    ImGui::BeginDisabled(!t.enabled);

    // ---- Presets ----
    ImGui::SeparatorText("Preset");
    ImGui::PushID("presets"); // "Canyons" and "Dunes" are sliders below too: same labels, separate IDs
    const auto presets = terrainPresets();
    const float avail = ImGui::GetContentRegionAvail().x, gap = ImGui::GetStyle().ItemSpacing.x;
    const size_t columns = std::clamp(static_cast<size_t>(avail / (ImGui::CalcTextSize("Alpine Valleys").x + 20.0f)), size_t{2}, size_t{4});
    const float w = (avail - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    for (size_t i = 0; i < presets.size(); ++i) {
        const TerrainPreset& p = presets[i];
        if (i % columns) ImGui::SameLine();
        const bool current = g.preset == p.name;
        if (current) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(std::string(p.name).c_str(), {w, 0})) applyTerrainPreset(t, p.name), apply = true;
        if (current) ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", std::string(p.description).c_str());
    }
    ImGui::PopID();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 110.0f);
    field(d, apply, [&] { return ImGui::InputInt("Seed", &g.seed); }, "The same seed and settings give the same terrain on every machine");
    ImGui::SameLine();
    if (ImGui::Button("New Seed", {-1, 0})) g.seed = static_cast<int>(std::random_device{}() & 0x7fffffff), apply = true;

    // ---- Size ----
    if (ImGui::CollapsingHeader("Size & Detail", ImGuiTreeNodeFlags_DefaultOpen)) {
        const float cell = scene.world().partition.cellSize;
        field(d, apply, [&] { return ui::SliderInt("Tiles X", &t.tilesX, 1, 64); });
        field(d, apply, [&] { return ui::SliderInt("Tiles Z", &t.tilesZ, 1, 64); });
        ImGui::TextDisabled("%.2f x %.2f km (tiles are the partition's %.0f m cells)", t.tilesX * cell / 1000.0f, t.tilesZ * cell / 1000.0f, cell);
        static constexpr int kRes[] = {64, 128, 256, 512};
        if (ImGui::BeginCombo("Resolution", TextFormat("%d (%.2f m)", t.resolution, cell / t.resolution))) {
            for (const int r : kRes)
                if (ImGui::Selectable(TextFormat("%d samples per tile (%.2f m apart)", r, cell / r), r == t.resolution)) t.resolution = r, apply = true;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Height samples along a tile's edge: finer is sharper and costs more memory near the camera");
        field(d, apply, [&] { return ui::SliderFloat("Detail Distance", &t.detailDistance, 100.0f, 3000.0f, "%.0f m"); },
              "Tiles within this of the camera get full-detail meshes (coarser further in)");
        field(d, apply, [&] { return ui::SliderFloat("View Distance", &t.viewDistance, 500.0f, 16000.0f, "%.0f m"); });
        static constexpr AssetKind kMaterials[]{AssetKind::MaterialInstance, AssetKind::MasterMaterial};
        if (editor::assetField("Material", t.material, {.kinds = kMaterials, .none = "(Terrain default)"}, scene.assets())) apply = true;
        ImGui::SetItemTooltip("Make an instance of plugin:Terrain/materials/Terrain.material.glsl to restyle grass, rock, snow and sand");
    }

    // ---- Shape ----
    if (ImGui::CollapsingHeader("Shape", ImGuiTreeNodeFlags_DefaultOpen)) {
        field(d, apply, [&] { return ui::SliderFloat("Height", &g.height, 1.0f, 2000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); },
              "Relief: deepest valley to highest peak");
        field(d, apply, [&] { return ui::SliderFloat("Base Height", &g.baseHeight, -500.0f, 1000.0f, "%.0f m"); }, "The middle of that range");
        field(d, apply, [&] { return ui::SliderFloat("Feature Size", &g.scale, 50.0f, 5000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); },
              "Size of the biggest hills and mountains");
        field(d, apply, [&] { return ui::SliderInt("Octaves", &g.octaves, 1, 12); }, "Layers of detail, each half the size of the last");
        field(d, apply, [&] { return ui::SliderFloat("Roughness", &g.roughness, 0.2f, 0.75f); }, "How strong each finer layer is: smooth .. craggy");
        field(d, apply, [&] { return ui::SliderFloat("Ridges", &g.ridges, 0.0f, 1.0f); }, "Rolling .. sharp mountain ridges");
        field(d, apply, [&] { return ui::SliderFloat("Warp", &g.warp, 0.0f, 1.0f); }, "Twists the shapes so nothing looks like a grid");
        field(d, apply, [&] { return ui::SliderFloat("Erosion", &g.erosion, 0.0f, 1.0f); }, "Worn slopes and flat valley floors");
    }
    if (ImGui::CollapsingHeader("Features", ImGuiTreeNodeFlags_DefaultOpen)) {
        field(d, apply, [&] { return ui::SliderFloat("Canyons", &g.valleys, 0.0f, 1.0f); }, "Carves winding canyons and valleys");
        field(d, apply, [&] { return ui::SliderFloat("Canyon Width", &g.valleyWidth, 0.02f, 0.4f); }, "Slot canyon .. broad valley");
        field(d, apply, [&] { return ui::SliderFloat("Plateaus", &g.plateau, 0.0f, 1.0f); }, "Flattens tops into mesas");
        field(d, apply, [&] { return ui::SliderFloat("Terraces", &g.terraces, 0.0f, 1.0f); }, "Steps the slopes");
        field(d, apply, [&] { return ui::SliderInt("Terrace Steps", &g.terraceSteps, 2, 24); });
        field(d, apply, [&] { return ui::SliderFloat("Island", &g.island, 0.0f, 1.0f); }, "Sinks the terrain's edges below the sea");
        field(d, apply, [&] { return ui::SliderFloat("Sea Level", &g.seaLevel, -500.0f, 500.0f, "%.0f m"); }, "Beaches start here");
        field(d, apply, [&] { return ui::SliderFloat("Dunes", &g.dunes, 0.0f, 1.0f); }, "Wind-blown sand ridges");
        field(d, apply, [&] { return ui::SliderFloat("Dune Spacing", &g.duneSize, 10.0f, 300.0f, "%.0f m"); });
        field(d, apply, [&] { return ui::SliderFloat("Wind Direction", &g.duneDirection, 0.0f, 360.0f, "%.0f deg"); });
    }
    if (ImGui::CollapsingHeader("Layers", ImGuiTreeNodeFlags_DefaultOpen)) {
        TerrainLayers& l = t.layers;
        int ground = static_cast<int>(l.ground);
        if (ImGui::Combo("Ground", &ground, "Grass\0Sand\0")) l.ground = static_cast<TerrainLayers::Ground>(ground), apply = true;
        ImGui::SetItemTooltip("What gentle ground away from water, rock and snow is");
        field(d, apply, [&] { return ui::SliderFloat("Rock Slope", &l.rockSlope, 10.0f, 80.0f, "%.0f deg"); }, "Steeper ground is rock");
        field(d, apply, [&] { return ui::SliderFloat("Snow Line", &l.snowLine, 0.0f, 1.2f, "%.2f"); }, "Fraction of the relief above which snow lies (over 1: none)");
        field(d, apply, [&] { return ui::SliderFloat("Beach Height", &l.sandLine, 0.0f, 30.0f, "%.1f m"); }, "Sand up to this far above sea level");
        field(d, apply, [&] { return ui::SliderFloat("Blend", &l.blend, 0.0f, 1.0f); }, "Hard edges .. wide blends between layers");
    }
    ImGui::EndDisabled();

    if (apply) {
        level = t;
        if (!d.editing) ctx.actions->commit(); // one undo step per finished edit
    }

    ImGui::Separator();
    const Terrain& land = sub->terrain();
    if (land.enabled())
        ImGui::TextDisabled("%d x %d tiles, %zu in memory | heights %.0f .. %.0f m", land.tilesX(), land.tilesZ(), land.tilesInMemory(),
                            land.minHeight() + 50.0f, land.maxHeight() - 50.0f);
    ImGui::End();
}

void worldSection(EditorContext& ctx) {
    TerrainSubsystem* sub = ctx.scene.subsystem<TerrainSubsystem>();
    if (!sub) return;
    TerrainSettings& t = sub->settings();
    const float cell = ctx.scene.world().partition.cellSize;
    if (t.enabled)
        ImGui::TextDisabled("%s, seed %d, %.1f x %.1f km", t.generator.preset.c_str(), t.generator.seed, t.tilesX * cell / 1000.0f, t.tilesZ * cell / 1000.0f);
    else
        ImGui::TextDisabled("No terrain");
    if (ImGui::Button(t.enabled ? "Edit Terrain..." : "Add Terrain...")) {
        if (!t.enabled) {
            t.enabled = true;
            ctx.actions->commit();
        }
        ctx.openPanel("Terrain");
    }
}

/// Landscape mode (Shift+2, as in Unreal): the Terrain window comes forward. Picking and gizmos stay
/// (terrain features are moved with the gizmo).
struct LandscapeMode final : editor::EditorMode {
    void enter(EditorContext& ctx) override { ctx.openPanel("Terrain"); }
    [[nodiscard]] std::string status() const override { return "Landscape: the Terrain window shapes the level's terrain (presets, features, layers)"; }
};

struct TerrainEditorModule final : eng::plugins::Module {
    void startup() override {
        editor::extensions::addPanel({"Terrain", terrainPanel});
        editor::extensions::addWorldSettingsSection({"Terrain", worldSection});
        editor::extensions::addMode({"Landscape", 2, "Shape the level's terrain (the Terrain window)", [] { return std::make_unique<LandscapeMode>(); }});
    }
    void shutdown() override {
        editor::extensions::removeMode("Landscape");
        editor::extensions::removePanel("Terrain");
        editor::extensions::removeWorldSettingsSection("Terrain");
    }
};

} // namespace

ENGINE_MODULE(TerrainEditor, TerrainEditorModule);
