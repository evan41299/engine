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
#include "panels/Panels.hpp"

namespace fs = std::filesystem;
using eng::material::ParamDesc;
using eng::material::ParamType;
using eng::material::ParamValue;

namespace {

constexpr int kPreviewSize = 256;
constexpr std::array<const char*, 3> kShapes{"builtin:sphere", "builtin:cube", "builtin:plane"};
constexpr std::array<const char*, 3> kShapeNames{"Sphere", "Cube", "Plane"};
const ImVec4 kErrorColor{1, 0.45f, 0.4f, 1}, kWarnColor{1, 0.8f, 0.35f, 1};

/// Edits one parameter value with the widget its type and annotations ask for.
/// Returns 0 = untouched, 1 = changing (drag in progress), 2 = finished (save now).
int widget(const ParamDesc& d, ParamValue& v, eng::AssetManager& assets) {
    const char* label = d.label.c_str();
    bool changed = false;
    switch (d.type) {
    case ParamType::Float:
        changed = d.hasRange() ? ImGui::SliderFloat(label, &v.v[0], d.min, d.max) : ImGui::DragFloat(label, &v.v[0], 0.01f);
        break;
    case ParamType::Int: {
        int i = static_cast<int>(std::lround(v.v[0]));
        if (!d.options.empty()) {
            const int n = static_cast<int>(d.options.size());
            if (ImGui::BeginCombo(label, i >= 0 && i < n ? d.options[static_cast<size_t>(i)].c_str() : "?")) {
                for (int o = 0; o < n; ++o)
                    if (ImGui::Selectable(d.options[static_cast<size_t>(o)].c_str(), o == i)) i = o, changed = true;
                ImGui::EndCombo();
            }
            v.v[0] = static_cast<float>(i);
            return changed ? 2 : 0;
        }
        changed = d.hasRange() ? ImGui::SliderInt(label, &i, static_cast<int>(d.min), static_cast<int>(d.max)) : ImGui::DragInt(label, &i);
        v.v[0] = static_cast<float>(i);
        break;
    }
    case ParamType::Bool: {
        bool b = v.v[0] != 0.0f;
        if (!ImGui::Checkbox(label, &b)) return 0;
        v.v[0] = b ? 1.0f : 0.0f;
        return 2;
    }
    case ParamType::Vec2:
        changed = d.hasRange() ? ImGui::SliderFloat2(label, v.v.data(), d.min, d.max) : ImGui::DragFloat2(label, v.v.data(), 0.01f);
        break;
    case ParamType::Vec3:
        changed = d.color ? ImGui::ColorEdit3(label, v.v.data(), ImGuiColorEditFlags_Float)
                          : (d.hasRange() ? ImGui::SliderFloat3(label, v.v.data(), d.min, d.max) : ImGui::DragFloat3(label, v.v.data(), 0.01f));
        break;
    case ParamType::Vec4:
        changed = d.color ? ImGui::ColorEdit4(label, v.v.data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar)
                          : (d.hasRange() ? ImGui::SliderFloat4(label, v.v.data(), d.min, d.max) : ImGui::DragFloat4(label, v.v.data(), 0.01f));
        break;
    case ParamType::Texture: {
        // Thumbnail (or the default's name), drop target, clear.
        const float thumb = ImGui::GetFrameHeight() * 2.0f;
        const eng::TextureHandle h = v.texture.empty() ? eng::TextureHandle{} : assets.texture(v.texture);
        if (const Texture2D* t = assets.get(h); t && t->id) rlImGuiImageSize(t, static_cast<int>(thumb), static_cast<int>(thumb));
        else ImGui::Button(d.textureDefault.c_str(), {thumb, thumb});
        int result = 0;
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::GetDragDropPayload(); p && p->IsDataType(kAssetPayload)) {
                const std::string key = static_cast<const char*>(p->Data);
                if (kindOf(key, false) == AssetKind::Picture && ImGui::AcceptDragDropPayload(kAssetPayload)) {
                    v.texture = key;
                    result = 2;
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::SetItemTooltip("Drop an image from the Content Browser here");
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(label);
        ImGui::TextDisabled("%s", v.texture.empty() ? ("(" + d.textureDefault + ")").c_str() : v.texture.c_str());
        ImGui::EndGroup();
        return result;
    }
    }
    if (!changed) return ImGui::IsItemDeactivatedAfterEdit() ? 2 : 0;
    return ImGui::IsItemDeactivatedAfterEdit() ? 2 : 1;
}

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
    rlImGuiImageRect(&preview_.texture, static_cast<int>(size), static_cast<int>(size),
                     {0, 0, static_cast<float>(kPreviewSize), -static_cast<float>(kPreviewSize)});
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
    std::string group = "\x01";
    bool groupOpen = true;
    bool save = false;
    for (const ParamDesc& d : prog.params) {
        if (d.hidden) continue;
        if (d.group != group) {
            group = d.group;
            groupOpen = group.empty() || ImGui::CollapsingHeader(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        }
        if (!groupOpen) continue;
        ImGui::PushID(d.name.c_str());
        const bool overridden = inst.overrides.contains(d.name);
        ParamValue v = inst.value(d);
        if (overridden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        const int result = widget(d, v, lib.assets());
        if (overridden) ImGui::PopStyleColor();
        if (result) {
            // Keep the value's shape in step with the declared type (old files may disagree).
            const ParamValue shape = ParamValue::of(d.type);
            v.count = shape.count;
            v.isBool = shape.isBool;
            inst.set(d.name, v);
            save |= result == 2;
        }
        if (overridden) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) {
                inst.reset(d.name);
                save = true;
            }
            ImGui::SetItemTooltip("Back to the material's default");
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();

    // Overrides the material no longer has (renamed/removed uniforms).
    std::vector<std::string> unused;
    for (const auto& [name, value] : inst.overrides)
        if (std::ranges::none_of(prog.params, [&](const ParamDesc& d) { return d.name == name; })) unused.push_back(name);
    if (!unused.empty() && ImGui::CollapsingHeader("Unused overrides")) {
        for (const auto& name : unused) {
            ImGui::PushID(name.c_str());
            ImGui::BulletText("%s", name.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) inst.reset(name), save = true;
            ImGui::PopID();
        }
    }
    if (save && editable) lib.save(inst);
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
    if (ImGui::BeginChild("##params")) drawParams(ctx, *inst, prog);
    ImGui::EndChild();
    ImGui::End();
}
