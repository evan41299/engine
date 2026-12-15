#include "panels/MaterialPanel.hpp"

#include <algorithm>
#include <cmath>
#include <map>

#include <imgui.h>
#include <imgui_stdlib.h>
#include <raymath.h>
#include <rlImGui.h>

#include <engine/render/MaterialLibrary.hpp>

#include "Assets.hpp"
#include "ParamWidgets.hpp"
#include "RenderImage.hpp"
#include "panels/Panels.hpp"

namespace fs = std::filesystem;

namespace {

constexpr int kPreviewSize = 256;
constexpr std::array<const char*, 3> kShapes{"builtin:sphere", "builtin:cube", "builtin:plane"};
constexpr std::array<const char*, 3> kShapeNames{"Sphere", "Cube", "Plane"};
const ImVec4 kErrorColor{1, 0.45f, 0.4f, 1}, kWarnColor{1, 0.8f, 0.35f, 1};

} // namespace

MaterialPanel::~MaterialPanel() {
    if (preview_.id) UnloadRenderTexture(preview_);
}

void MaterialPanel::open(std::string key) {
    key_ = std::move(key);
    focus_ = true;
}

const std::vector<std::string>& MaterialPanel::materials(EditorContext& ctx) {
    if (ImGui::GetTime() - listedAt_ < 2.0) return materialList_;
    listedAt_ = ImGui::GetTime();
    materialList_.clear();
    auto& assets = ctx.materials->assets();
    std::error_code ec;
    for (const fs::path& dir : {eng::engineContentDir(), assets.root()})
        for (const auto& e : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
            if (e.is_regular_file() && eng::material::isMaterial(e.path().filename().string()))
                if (auto key = assets.keyOf(e.path()); !key.empty()) materialList_.push_back(std::move(key));
    std::ranges::sort(materialList_);
    return materialList_;
}

void MaterialPanel::drawHeader(EditorContext& ctx, eng::MaterialInstance& inst, const eng::MaterialProgram& prog) {
    auto& lib = *ctx.materials;
    const bool isInstance = eng::material::isInstance(inst.key);
    ImGui::TextUnformatted(isInstance ? inst.key.c_str() : "Material (parameters show their defaults)");
    if (isInstance && inst.dirty) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Save")) lib.save(inst);
    }

    // The master material this instance is of.
    ImGui::BeginDisabled(!isInstance);
    if (ImGui::BeginCombo("Material", inst.material.c_str())) {
        for (const auto& m : materials(ctx))
            if (ImGui::Selectable(m.c_str(), m == inst.material) && m != inst.material) {
                inst.material = m;
                inst.dirty = true;
                ++inst.revision;
                lib.save(inst);
            }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();

    if (ImGui::Button("Edit Shader Code")) ctx.openCode(lib.assets().path(inst.material), 0);
    ImGui::SetItemTooltip("Opens the material's GLSL in the code editor: it recompiles as you type");
    ImGui::SameLine();
    if (ImGui::Button("Recompile")) lib.compile(inst.material);
    if (!isInstance) {
        ImGui::SameLine();
        if (ImGui::Button("Create Instance")) {
            const fs::path stem = fs::path(inst.material.substr(inst.material.find(':') + 1)).filename();
            std::string name = stem.string();
            name = name.substr(0, name.size() - eng::material::kMaterialExt.size());
            std::string key = "materials/" + name + "_Inst.mat.json";
            for (int i = 2; fs::exists(lib.assets().path(key)); ++i) key = "materials/" + name + "_Inst_" + std::to_string(i) + ".mat.json";
            if (lib.createInstance(key, inst.material)) open(key);
        }
    }

    // Compile state.
    if (prog.failed || !prog.diagnostics.empty()) {
        if (prog.failed) ImGui::TextColored(kErrorColor, prog.valid ? "Shader has errors: showing the last version that compiled" : "Shader has errors");
        for (const auto& d : prog.diagnostics) {
            ImGui::PushID(&d);
            const std::string where = d.file.empty() ? "" : d.file + (d.line ? ":" + std::to_string(d.line) : "") + "  ";
            ImGui::TextColored(d.error ? kErrorColor : kWarnColor, "%s%s", where.c_str(), d.message.c_str());
            if (!d.file.empty() && ImGui::IsItemClicked()) ctx.openCode(lib.assets().path(d.file), d.line);
            ImGui::SetItemTooltip("Click to open it in the code editor");
            ImGui::PopID();
        }
    }
}

void MaterialPanel::drawPreview(EditorContext& ctx) {
    auto& lib = *ctx.materials;
    if (!preview_.id) preview_ = LoadRenderTexture(kPreviewSize, kPreviewSize);

    const float size = std::min(ImGui::GetContentRegionAvail().x, static_cast<float>(kPreviewSize));
    const Vector3 eye = Vector3Scale({std::sin(yaw_) * std::cos(pitch_), std::sin(pitch_), std::cos(yaw_) * std::cos(pitch_)}, 2.6f);
    const Camera3D cam{eye, {0, 0, 0}, {0, 1, 0}, 35.0f, CAMERA_PERSPECTIVE};
    const Model* model = lib.assets().get(lib.assets().model(kShapes[static_cast<size_t>(previewShape_)]));

    BeginTextureMode(preview_);
    ClearBackground({38, 40, 46, 255});
    BeginMode3D(cam);
    lib.beginFrame(eye, Vector3Negate(eye), static_cast<float>(GetTime())); // looks at the origin; no shadows
    if (model) {
        const Material& m = lib.bind(key_, WHITE);
        const Matrix xf = previewShape_ == 2 ? MatrixScale(1.6f, 1.6f, 1.6f) : MatrixScale(1.2f, 1.2f, 1.2f);
        for (int i = 0; i < model->meshCount; ++i) DrawMesh(model->meshes[i], m, xf);
    }
    EndMode3D();
    EndTextureMode();

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - size) * 0.5f);
    renderImage(preview_.texture, {size, size});
    if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        yaw_ -= d.x * 0.01f;
        pitch_ = std::clamp(pitch_ + d.y * 0.01f, -1.4f, 1.4f);
    }
    ImGui::SetItemTooltip("Drag to turn");
    ImGui::SetNextItemWidth(120);
    ImGui::Combo("Preview", &previewShape_, kShapeNames.data(), static_cast<int>(kShapeNames.size()));
}

void MaterialPanel::drawParams(EditorContext& ctx, eng::MaterialInstance& inst, const eng::MaterialProgram& prog) {
    auto& lib = *ctx.materials;
    const bool editable = eng::material::isInstance(inst.key);
    if (prog.params.empty()) {
        ImGui::TextDisabled("This material has no parameters: add uniforms to its GLSL.");
        return;
    }
    ImGui::BeginDisabled(!editable);
    const ParamEdit edit = paramList(prog.params, inst.overrides, lib.assets());
    ImGui::EndDisabled();
    if (edit.changed) inst.dirty = true, ++inst.revision;
    if (edit.finished && editable) lib.save(inst);
}

// What global illumination sees on this material: one colour and glow, derived from the parameters
// unless the instance sets its own (GI rays can't run the material's GLSL).
void MaterialPanel::drawGI(EditorContext& ctx, eng::MaterialInstance& inst) {
    auto& lib = *ctx.materials;
    if (!ImGui::CollapsingHeader("Global Illumination", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const auto toSrgb = [](std::array<float, 3> c) {
        for (float& x : c) x = std::pow(std::max(x, 0.0f), 1.0f / 2.2f);
        return ImVec4(c[0], c[1], c[2], 1.0f);
    };
    const eng::material::GISurface derived = lib.derivedGISurface(inst.key);
    ImGui::BeginDisabled(inst.gi.custom);
    ImGui::ColorButton("##albedo", toSrgb(derived.albedo), ImGuiColorEditFlags_NoTooltip, {ImGui::GetFrameHeight() * 2, ImGui::GetFrameHeight()});
    ImGui::SameLine();
    ImGui::TextUnformatted("Bounce colour (from the parameters)");
    std::array<float, 3> glow = derived.emissive;
    for (float& x : glow) x *= derived.emissiveStrength;
    ImGui::ColorButton("##glow", toSrgb(glow), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_HDR, {ImGui::GetFrameHeight() * 2, ImGui::GetFrameHeight()});
    ImGui::SameLine();
    ImGui::Text("Glow x%.2f%s", static_cast<double>(derived.emissiveStrength), derived.tinted ? "   (times the MeshRenderer tint)" : "");
    ImGui::EndDisabled();

    const bool editable = eng::material::isInstance(inst.key);
    ImGui::BeginDisabled(!editable);
    bool changed = ImGui::Checkbox("Custom GI colours", &inst.gi.custom);
    ImGui::SetItemTooltip("GI rays see one average colour per material. Set it yourself when the derived one\n"
                          "doesn't match how the surface looks (textures, patterns), or to make a surface glow for GI only.");
    bool finished = changed;
    if (inst.gi.custom) {
        changed |= ImGui::ColorEdit3("GI Colour", inst.gi.albedo.data());
        finished |= ImGui::IsItemDeactivatedAfterEdit();
        changed |= ImGui::ColorEdit3("GI Glow Colour", inst.gi.emissive.data());
        finished |= ImGui::IsItemDeactivatedAfterEdit();
        changed |= ImGui::SliderFloat("GI Glow Strength", &inst.gi.emissiveStrength, 0.0f, 20.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        finished |= ImGui::IsItemDeactivatedAfterEdit();
    }
    ImGui::EndDisabled();
    if (!editable) ImGui::TextDisabled("Make a material instance to set custom GI colours.");
    if (changed) inst.dirty = true, ++inst.revision;
    if (finished && editable) lib.save(inst);
}

void MaterialPanel::draw(EditorContext& ctx, bool* visible) {
    if (!*visible) return;
    if (focus_) ImGui::SetNextWindowFocus(), focus_ = false;
    if (!ImGui::Begin("Material", visible)) return ImGui::End();
    if (!ctx.materials || key_.empty()) {
        ImGui::TextDisabled("Double-click a material instance (.mat.json) in the Content Browser,");
        ImGui::TextDisabled("or press Edit on a MeshRenderer's material.");
        return ImGui::End();
    }
    auto& lib = *ctx.materials;
    eng::MaterialInstance* inst = lib.instance(key_);
    if (!inst) {
        ImGui::TextColored(kErrorColor, "Can't read %s", key_.c_str());
        return ImGui::End();
    }
    const eng::MaterialProgram& prog = lib.program(inst->material);

    drawHeader(ctx, *inst, prog);
    ImGui::Separator();
    drawPreview(ctx);
    ImGui::Separator();
    if (ImGui::BeginChild("##params")) {
        drawParams(ctx, *inst, prog);
        drawGI(ctx, *inst);
    }
    ImGui::EndChild();
    ImGui::End();
}
