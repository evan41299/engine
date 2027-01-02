// The Destruction plugin's editor module: Fracture mode (Shift+6) and Project Settings > Destruction.
//
// Fracture mode: select a mesh, pick a preset (Wood, Stone, Glass, Brick), drag Pieces / Seed / Grain, click the mesh
// where it gets hit, then Smash (breaks there, as it will in the game), Shatter (everything apart) or drag Explode to
// see the pieces. Save writes its .fracture.json and makes the entity Destructible. All of it works from a gamepad:
// D-pad up/down picks a row, left/right changes it, A presses, X smashes, Y shatters.
#include <algorithm>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <memory>

#include <imgui.h>

#include <engine/physics/PhysicsWorld.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>
#include <engine/scene/Cloud.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>

#include <destruction/Destruction.hpp>

#include "EditActions.hpp"
#include "panels/Panels.hpp"
#include "EditorExtensions.hpp"
#include "EditorMode.hpp"
#include "AssetPicker.hpp"
#include "FractureEditor.hpp"
#include "Hiding.hpp"

#include <raymath.h>

namespace {

using namespace eng;

constexpr const char* kDraft = "fracture-draft";

Color hue(size_t i) { // well spread colours, piece by piece
    const float h = std::fmod(static_cast<float>(i) * 0.618034f, 1.0f) * 360.0f;
    return ColorFromHSV(h, 0.45f, 0.95f);
}

Color shade(Color c, float k) {
    return {static_cast<unsigned char>(static_cast<float>(c.r) * k), static_cast<unsigned char>(static_cast<float>(c.g) * k),
            static_cast<unsigned char>(static_cast<float>(c.b) * k), 255};
}

/// Where the fracture asset of a model goes by default: beside it ("models/crate.obj" -> "models/crate.fracture.json").
std::string defaultPath(std::string_view model) {
    std::string stem(model);
    if (stem.starts_with("builtin:")) stem = "fracture/" + stem.substr(8);
    if (const size_t dot = stem.find_last_of('.'); dot != std::string::npos && stem.find('/', dot) == std::string::npos) stem.resize(dot);
    return stem + FractureAsset::kExtension;
}

class FractureMode final : public editor::EditorMode {
public:
    void enter(EditorContext& ctx) override { retarget(ctx, ctx.selection.primary()); }
    void exit(EditorContext& ctx) override {
        release(ctx);
        if (matReady_) UnloadMaterial(mat_), matReady_ = false;
    }
    [[nodiscard]] bool picking() const override { return target_ == entt::null; }
    [[nodiscard]] bool gizmo() const override { return false; }
    [[nodiscard]] bool selectionBoxes() const override { return target_ == entt::null; }
    [[nodiscard]] bool editorKeys() const override { return target_ == entt::null; }
    [[nodiscard]] std::string status() const override {
        if (target_ == entt::null) return "Fracture: select a mesh to break";
        return "Fracture: click where it's hit | S smash  X shatter  Space reset  R reseed  1-4 presets | pad: D-pad rows, A press, X smash, Y shatter";
    }

    void frame(const editor::ModeFrame& f) override {
        EditorContext& ctx = f.ctx;
        auto& reg = ctx.scene.registry();
        if (target_ != entt::null && !reg.valid(target_)) target_ = entt::null, built_.reset();
        if (const entt::entity sel = ctx.selection.primary(); sel != entt::null && sel != target_ && reg.valid(sel) && reg.all_of<MeshRenderer>(sel))
            retarget(ctx, sel); // picked another mesh (the Outliner)
        if (target_ == entt::null) return;
        if (dirty_) rebuild(ctx);
        panel(f);
        input(f);
        step();
    }

    void drawWorld(EditorContext& ctx, const Camera3D&) override {
        if (target_ == entt::null || !built_ || preview_.empty()) return;
        if (!matReady_) mat_ = LoadMaterialDefault(), matReady_ = true;
        const auto& reg = ctx.scene.registry();
        const hierarchy::Pose pose = hierarchy::worldPose(reg, target_);
        const Vector3 pivot = reg.get<MeshRenderer>(target_).pivot;
        const auto place = [&](Vector3 offset, Vector3 pos, Quaternion rot) {
            return MatrixMultiply(MatrixMultiply(MatrixTranslate(offset.x - pivot.x, offset.y - pivot.y, offset.z - pivot.z), MatrixScale(pose.scale.x, pose.scale.y, pose.scale.z)),
                                  MatrixMultiply(QuaternionToMatrix(rot), MatrixTranslate(pos.x, pos.y, pos.z)));
        };
        if (sim_) {
            for (const SimBody& b : bodies_)
                for (const uint16_t i : b.pieces) DrawMesh(preview_[i], mat_, place({}, b.pos, b.rot));
        } else {
            const Vector3 mid = Vector3Scale(Vector3Add(built_->geometry.min, built_->geometry.max), 0.5f);
            for (size_t i = 0; i < preview_.size(); ++i) {
                const Vector3 out = Vector3Scale(Vector3Subtract(built_->geometry.pieces[i].center, mid), explode_ * 1.5f);
                DrawMesh(preview_[i], mat_, place(out, pose.position, pose.rotation));
            }
        }
        if (hasImpact_) {
            const Vector3 w = toWorld(reg, impact_);
            DrawSphere(w, 0.03f * std::max(built_->size, 0.5f), Color{255, 70, 50, 255});
        }
    }

private:
    struct SimBody {
        BodyId id = 0;
        std::vector<uint16_t> pieces;
        Vector3 pos{};
        Quaternion rot{0, 0, 0, 1};
    };
    enum Row { RPreset, RPieces, RSeed, RGrain, RExplode, RImpact, RSmash, RShatter, RReset, RSave, RCount };

    [[nodiscard]] DestructionSubsystem* sub(EditorContext& ctx) const { return ctx.scene.subsystem<DestructionSubsystem>(); }

    void retarget(EditorContext& ctx, entt::entity e) {
        release(ctx);
        auto& reg = ctx.scene.registry();
        if (e == entt::null || !reg.valid(e) || !reg.all_of<MeshRenderer>(e)) return;
        const Model* model = ctx.scene.assets().get(reg.get<MeshRenderer>(e).model);
        if (!model || model->meshCount == 0) return;
        target_ = e;
        source_ = fracture::fromModel(*model);
        const std::string key(ctx.scene.assets().key(reg.get<MeshRenderer>(e).model));
        const auto* d = reg.try_get<Destructible>(e);
        path_ = d && !d->asset.empty() ? d->asset : defaultPath(key);
        if (auto loaded = FractureAsset::load(ctx.scene.assets().path(path_))) {
            asset_ = *loaded;
        } else {
            asset_ = {};
            asset_.applyPreset("Stone");
            asset_.scale = hierarchy::worldPose(reg, e).scale; // cut at its size in the level
        }
        asset_.model = key;
        hasImpact_ = false;
        dirty_ = true;
        if (!editor::isHidden(ctx, e)) hid_ = true, editor::setHidden(ctx, std::span{&target_, 1}, true); // the pieces show instead
    }

    void release(EditorContext& ctx) {
        stopSim();
        for (Mesh& m : preview_) UnloadMesh(m);
        preview_.clear();
        built_.reset();
        if (hid_ && target_ != entt::null && ctx.scene.registry().valid(target_)) editor::setHidden(ctx, std::span{&target_, 1}, false);
        hid_ = false;
        target_ = entt::null;
    }

    void rebuild(EditorContext& ctx) {
        dirty_ = false;
        stopSim();
        DestructionSubsystem* s = sub(ctx);
        if (!s) return;
        const auto t0 = std::chrono::steady_clock::now();
        built_ = s->library().buildFrom(kDraft, asset_, source_);
        cutMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        for (Mesh& m : preview_) UnloadMesh(m);
        preview_.clear();
        if (!built_) return;
        // The preview: each piece its own colour, the cut faces the inside colour, lit from above (baked in).
        const Vector3 light = Vector3Normalize({0.4f, 1.0f, 0.25f});
        for (size_t i = 0; i < built_->count(); ++i) {
            const fracture::MeshData& md = built_->geometry.pieces[i].mesh;
            Mesh m = fracture::toMesh(md, asset_.inside);
            for (int v = 0; v < m.vertexCount; ++v) {
                const fracture::Vertex& x = md.vertices[static_cast<size_t>(v)];
                const Color c = shade(x.inside ? asset_.inside : hue(i), 0.45f + 0.55f * std::max(Vector3DotProduct(x.n, light), 0.0f));
                std::copy_n(&c.r, 4, m.colors + v * 4);
            }
            UpdateMeshBuffer(m, 3, m.colors, m.vertexCount * 4, 0);
            preview_.push_back(m);
        }
    }

    [[nodiscard]] Vector3 toWorld(const entt::registry& reg, Vector3 local) const {
        const hierarchy::Pose p = hierarchy::worldPose(reg, target_);
        const Vector3 v = Vector3Multiply(Vector3Subtract(local, reg.get<MeshRenderer>(target_).pivot), p.scale);
        return Vector3Add(Vector3RotateByQuaternion(v, p.rotation), p.position);
    }

    [[nodiscard]] Destructible settingsOf(EditorContext& ctx) const {
        const auto* d = ctx.scene.registry().try_get<Destructible>(target_);
        return d ? *d : Destructible{};
    }

    // ---- the preview simulation: its own little physics world, so the level isn't touched ----

    void stopSim() {
        sim_.reset();
        bodies_.clear();
    }

    void simulate(EditorContext& ctx, bool shatter) {
        stopSim();
        if (!built_) return;
        auto& reg = ctx.scene.registry();
        const Destructible d = settingsOf(ctx);
        const auto* rb = reg.try_get<RigidBody>(target_);
        const bool fixed = rb && rb->type != BodyType::Dynamic;
        const Vector3 at = hasImpact_ ? impact_ : Vector3{built_->geometry.max.x, (built_->geometry.min.y + built_->geometry.max.y) * 0.5f,
                                                          (built_->geometry.min.z + built_->geometry.max.z) * 0.5f};
        std::vector<destruction::Group> groups;
        std::vector<uint16_t> all(built_->count());
        for (size_t i = 0; i < all.size(); ++i) all[i] = static_cast<uint16_t>(i);
        if (shatter) {
            for (const uint16_t i : all) groups.push_back({{i}, false, true});
        } else {
            groups = destruction::breakApart(*built_, all, at, d.strength * impactScale_, d.strength, d.spread, fixed && d.anchor == Destructible::Anchor::Ground);
        }
        const hierarchy::Pose pose = hierarchy::worldPose(reg, target_);
        const Vector3 pivot = reg.get<MeshRenderer>(target_).pivot;
        sim_ = std::make_unique<PhysicsWorld>(Vec3f{0, -9.81f, 0}, nullptr);
        float ground = INFINITY; // under the mesh's lowest corner
        for (const auto& p : built_->geometry.pieces)
            for (const Vector3 c : p.hull) ground = std::min(ground, toWorld(reg, c).y);
        (void)sim_->createBody({.type = BodyType::Static, .position = {pose.position.x, ground - 0.5f, pose.position.z}, .halfExtents = {200, 0.5f, 200}});
        const Vector3 hit = toWorld(reg, at);
        for (const auto& g : groups) {
            BodyDesc desc{.type = g.anchored ? BodyType::Static : BodyType::Dynamic,
                          .position = {pose.position.x, pose.position.y, pose.position.z},
                          .rotation = {pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w},
                          .shape = ColliderShape::Hull,
                          .density = rb ? rb->density : 1.0f,
                          .userData = static_cast<uint32_t>(bodies_.size() + 1)};
            Vector3 mid{};
            for (const uint16_t i : g.pieces) {
                auto& hull = desc.hulls.emplace_back();
                for (const Vector3 c : built_->geometry.pieces[i].hull) {
                    const Vector3 v = Vector3Multiply(Vector3Subtract(c, pivot), pose.scale);
                    hull.push_back({v.x, v.y, v.z});
                }
                mid = Vector3Add(mid, built_->geometry.pieces[i].center);
            }
            SimBody b{sim_->createBody(desc), g.pieces, pose.position, pose.rotation};
            if (g.loose && !g.anchored) {
                const Vector3 away = Vector3Normalize(Vector3Subtract(toWorld(reg, Vector3Scale(mid, 1.0f / static_cast<float>(g.pieces.size()))), hit));
                const float kick = shatter ? 3.0f : std::min(1.5f * std::sqrt(impactScale_), 6.0f);
                sim_->setVelocity(b.id, {away.x * kick, away.y * kick + 1.0f, away.z * kick});
            }
            bodies_.push_back(std::move(b));
        }
        simTime_ = 0.0f;
    }

    void step() {
        if (!sim_) return;
        simTime_ += std::min(GetFrameTime(), 0.1f);
        for (int n = 0; simTime_ >= 1.0f / 60.0f && n < 4; ++n, simTime_ -= 1.0f / 60.0f) {
            sim_->step(1.0f / 60.0f, 4);
            for (const BodyMove& m : sim_->moves())
                if (m.userData >= 1 && m.userData <= bodies_.size()) {
                    SimBody& b = bodies_[m.userData - 1];
                    b.pos = {m.position.x, m.position.y, m.position.z}, b.rot = {m.rotation.x, m.rotation.y, m.rotation.z, m.rotation.w};
                }
        }
    }

    // ---- saving: the asset file, and the entity made Destructible ----

    void save(EditorContext& ctx) {
        auto& reg = ctx.scene.registry();
        const std::filesystem::path file = ctx.scene.assets().path(path_);
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        if (!asset_.save(file)) {
            saved_ = "Couldn't write " + path_;
            return;
        }
        if (DestructionSubsystem* s = sub(ctx)) s->library().forget(path_); // the game cuts it again (and caches it)
        auto& d = reg.get_or_emplace<Destructible>(target_);
        d.asset = path_;
        if (!reg.all_of<RigidBody>(target_)) reg.emplace<RigidBody>(target_); // something to hit: dynamic (a prop)
        if (!reg.all_of<Collider>(target_)) reg.emplace<Collider>(target_).shape = ColliderShape::Hull;
        if (ctx.actions) ctx.actions->commit();
        saved_ = "Saved " + path_;
    }

    // ---- the panel (mouse) and the pad ----

    void row(Row r) {
        if (!padActive_ || padRow_ != r) return;
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRect({a.x - 3, a.y - 2}, {b.x + 3, b.y + 2}, IM_COL32(255, 190, 60, 255), 3.0f, 0, 2.0f);
    }

    void panel(const editor::ModeFrame& f) {
        EditorContext& ctx = f.ctx;
        ImGui::SetNextWindowPos({f.origin.x + 12.0f, f.origin.y + 44.0f}, ImGuiCond_Appearing);
        ImGui::SetNextWindowSize({ImGui::GetFontSize() * 19, 0}, ImGuiCond_Appearing);
        if (!ImGui::Begin("Fracture##mode", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
            overPanel_ = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
            return ImGui::End();
        }
        overPanel_ = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        auto& s = asset_.settings;
        const auto changed = [&] { if (ImGui::IsItemDeactivatedAfterEdit()) dirty_ = true; };
        ImGui::TextDisabled("%s  ->  %s", ctx.scene.registry().all_of<Tag>(target_) ? ctx.scene.registry().get<Tag>(target_).name.c_str() : "mesh", path_.c_str());

        ImGui::SeparatorText("Pattern");
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine();
            if (ImGui::Button(kFracturePresets[i], {ImGui::GetFontSize() * 4.2f, 0})) asset_.applyPreset(kFracturePresets[i]), dirty_ = true;
            if (i == 0) row(RPreset);
        }
        int pattern = static_cast<int>(s.pattern);
        if (ImGui::Combo("Cells", &pattern, "Uniform (stone)\0Splinters (wood)\0Radial (glass)\0Bricks\0")) s.pattern = static_cast<fracture::Pattern>(pattern), dirty_ = true;
        ImGui::SliderInt("Pieces", &s.pieces, 2, 128), changed(), row(RPieces);
        int seed = static_cast<int>(s.seed);
        if (ImGui::InputInt("Seed", &seed)) s.seed = static_cast<uint32_t>(std::max(seed, 0)), dirty_ = true;
        row(RSeed);
        ImGui::SameLine();
        if (ImGui::SmallButton("Reseed")) s.seed = static_cast<uint32_t>(GetRandomValue(1, 1 << 30)), dirty_ = true;
        ImGui::BeginDisabled(s.pattern != fracture::Pattern::Splinters && s.pattern != fracture::Pattern::Bricks);
        ImGui::SliderFloat("Grain", &s.grain, 1.0f, 12.0f, "%.1f"), changed(), row(RGrain);
        ImGui::SetItemTooltip("Splinters: how much longer than wide; Bricks: their length to height");
        ImGui::EndDisabled();
        float inside[3] = {asset_.inside.r / 255.0f, asset_.inside.g / 255.0f, asset_.inside.b / 255.0f};
        if (ImGui::ColorEdit3("Inside", inside, ImGuiColorEditFlags_NoInputs))
            asset_.inside = {static_cast<unsigned char>(inside[0] * 255), static_cast<unsigned char>(inside[1] * 255), static_cast<unsigned char>(inside[2] * 255), 255};
        changed();
        ImGui::SetItemTooltip("The cut faces' colour (in the game: materials that use vertex colour)");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
        if (ImGui::BeginCombo("Effect", asset_.effect.empty() ? "none" : asset_.effect.c_str())) {
            if (ImGui::Selectable("none", asset_.effect.empty())) asset_.effect.clear();
            for (const std::string_view n : particles::presetNames())
                if (ImGui::Selectable(std::string(n).c_str(), asset_.effect == n)) asset_.effect = n;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The puff where it breaks: Dust (Project Settings > Destruction's dust), another built-in effect, or a cloud effect below");
        {
            static constexpr AssetKind kOther[] = {AssetKind::Other};
            std::string cloud = asset_.effect.ends_with(CloudEffect::kExtension) ? asset_.effect : std::string();
            if (editor::assetField("Cloud", cloud, {.kinds = kOther, .none = "(the effect above)", .suffix = CloudEffect::kExtension}, ctx.scene.assets()))
                asset_.effect = cloud.empty() ? "Dust" : cloud;
            ImGui::SetItemTooltip("Its own cloud effect (.cloud.json) instead: its colour as it is");
        }

        ImGui::SeparatorText("Try it");
        if (ImGui::SliderFloat("Explode", &explode_, 0.0f, 1.0f)) stopSim();
        row(RExplode);
        ImGui::SliderFloat("Impact", &impactScale_, 1.0f, 20.0f, "x%.1f strength"), row(RImpact);
        ImGui::SetItemTooltip("How hard Smash hits, in times its Strength (Destructible): just over 1 chips it, 10 blows it apart");
        if (ImGui::Button("Smash")) simulate(ctx, false);
        row(RSmash);
        ImGui::SetItemTooltip("Hit it where you clicked (red), as the game will: what's near comes loose, the rest holds in chunks");
        ImGui::SameLine();
        if (ImGui::Button("Shatter")) simulate(ctx, true);
        row(RShatter);
        ImGui::SameLine();
        if (ImGui::Button("Reset")) stopSim(), explode_ = 0.0f;
        row(RReset);
        ImGui::SameLine();
        if (ImGui::Button("Save")) save(ctx);
        row(RSave);
        ImGui::SameLine();
        if (ImGui::Button("Edit")) {
            save(ctx);
            destruction_editor::open(ctx, path_);
        }
        ImGui::SetItemTooltip("Save, then open it in the Fracture Editor: a preview of its own, its dust, every setting");
        if (built_)
            ImGui::TextDisabled("%zu pieces, %zu bonds, cut in %.0f ms%s", built_->count(), built_->geometry.bonds.size(), cutMs_,
                                hasImpact_ ? "" : " | click the mesh: where it's hit");
        if (!saved_.empty()) ImGui::TextDisabled("%s", saved_.c_str());
        ImGui::End();
    }

    void input(const editor::ModeFrame& f) {
        EditorContext& ctx = f.ctx;
        // Click the mesh: where Smash (and Radial's shards) start.
        if (f.hovered && !overPanel_ && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && built_) {
            const Vector2 m = GetMousePosition();
            const Ray ray = GetScreenToWorldRayEx({m.x - f.origin.x, m.y - f.origin.y}, f.camera, static_cast<int>(f.size.x), static_cast<int>(f.size.y));
            const auto& reg = ctx.scene.registry();
            const hierarchy::Pose pose = hierarchy::worldPose(reg, target_);
            const Vector3 pivot = reg.get<MeshRenderer>(target_).pivot;
            const Matrix world = MatrixMultiply(MatrixMultiply(MatrixTranslate(-pivot.x, -pivot.y, -pivot.z), MatrixScale(pose.scale.x, pose.scale.y, pose.scale.z)),
                                                MatrixMultiply(QuaternionToMatrix(pose.rotation), MatrixTranslate(pose.position.x, pose.position.y, pose.position.z)));
            RayCollision best{};
            best.distance = INFINITY;
            for (const Mesh& mesh : preview_)
                if (const RayCollision c = GetRayCollisionMesh(ray, mesh, world); c.hit && c.distance < best.distance) best = c;
            if (best.hit) {
                impact_ = Vector3Transform(best.point, MatrixInvert(world)), hasImpact_ = true;
                if (asset_.settings.pattern == fracture::Pattern::Radial) asset_.settings.origin = impact_, dirty_ = true;
            }
        }
        if (f.keys) {
            for (int i = 0; i < 4; ++i)
                if (IsKeyPressed(KEY_ONE + i)) asset_.applyPreset(kFracturePresets[i]), dirty_ = true;
            if (IsKeyPressed(KEY_S)) simulate(ctx, false);
            if (IsKeyPressed(KEY_X)) simulate(ctx, true);
            if (IsKeyPressed(KEY_SPACE)) stopSim(), explode_ = 0.0f;
            if (IsKeyPressed(KEY_R)) asset_.settings.seed = static_cast<uint32_t>(GetRandomValue(1, 1 << 30)), dirty_ = true;
        }
        // The pad: D-pad rows, left/right values, A presses, X smash, Y shatter.
        for (int pad = 0; pad < 4; ++pad) {
            if (!IsGamepadAvailable(pad)) continue;
            const auto pressed = [&](int b) { return IsGamepadButtonPressed(pad, b) ? 1 : 0; };
            int dx = pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) - pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT);
            const int dy = pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN) - pressed(GAMEPAD_BUTTON_LEFT_FACE_UP);
            const bool a = pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN) != 0;
            if (dx || dy || a) padActive_ = true;
            padRow_ = (padRow_ + dy + RCount) % RCount;
            if (pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) simulate(ctx, false);
            if (pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP)) simulate(ctx, true);
            if (a && padRow_ >= RSmash) dx = 1;
            if (!dx) continue;
            auto& s = asset_.settings;
            switch (static_cast<Row>(padRow_)) {
            case RPreset: preset_ = (preset_ + dx + 4) % 4, asset_.applyPreset(kFracturePresets[preset_]), dirty_ = true; break;
            case RPieces: s.pieces = std::clamp(s.pieces + dx * 2, 2, 128), dirty_ = true; break;
            case RSeed: s.seed = static_cast<uint32_t>(std::max(static_cast<int>(s.seed) + dx, 0)), dirty_ = true; break;
            case RGrain: s.grain = std::clamp(s.grain + 0.5f * static_cast<float>(dx), 1.0f, 12.0f), dirty_ = true; break;
            case RExplode: explode_ = std::clamp(explode_ + 0.1f * static_cast<float>(dx), 0.0f, 1.0f), stopSim(); break;
            case RImpact: impactScale_ = std::clamp(impactScale_ + 0.5f * static_cast<float>(dx), 1.0f, 20.0f); break;
            case RSmash: simulate(ctx, false); break;
            case RShatter: simulate(ctx, true); break;
            case RReset: stopSim(), explode_ = 0.0f; break;
            case RSave: save(ctx); break;
            case RCount: break;
            }
        }
    }

    entt::entity target_ = entt::null;
    bool hid_ = false;
    fracture::MeshData source_;
    FractureAsset asset_;
    std::string path_, saved_;
    std::shared_ptr<const BuiltFracture> built_;
    std::vector<Mesh> preview_;
    bool dirty_ = false;
    double cutMs_ = 0.0;
    float explode_ = 0.0f, impactScale_ = 3.0f;
    Vector3 impact_{};
    bool hasImpact_ = false;
    std::unique_ptr<PhysicsWorld> sim_;
    std::vector<SimBody> bodies_;
    float simTime_ = 0.0f;
    int padRow_ = 0, preset_ = 1;
    bool padActive_ = false, overPanel_ = false;
    Material mat_{};
    bool matReady_ = false;
};

bool settingsPage(ProjectSettings& project, EditorContext& ctx) {
    const auto it = project.plugins.find("Destruction");
    DebrisSettings s = it == project.plugins.end() ? DebrisSettings{} : DebrisSettings::fromJson(it->second);
    bool edit = false, done = false;
    const auto finished = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };

    ImGui::SeparatorText("Performance");
    struct Preset { const char* name; int bodies, pieces; float budget, pulverize, small; };
    static constexpr Preset kPresets[] = {{"Low", 600, 150, 6.0f, 0.5f, 0.35f},
                                          {"Medium", 1500, 300, 8.0f, 0.35f, 0.25f},
                                          {"High", 5000, 400, 10.0f, 0.25f, 0.2f},
                                          {"Ultra", 10000, 1000, 14.0f, 0.15f, 0.15f}};
    if (ImGui::BeginCombo("Quality Preset", "Apply a preset...")) {
        for (const Preset& p : kPresets)
            if (ImGui::Selectable(p.name))
                s.maxBodies = p.bodies, s.maxPieces = p.pieces, s.physicsBudget = p.budget, s.pulverize = p.pulverize, s.smallSize = p.small, edit = done = true;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Sets Max Bodies, Max Pieces, Physics Budget, Pulverize and Small Pieces together");
    if (const auto* sub = ctx.scene.subsystem<DestructionSubsystem>(); sub && ctx.scene.simulating()) { // live, while playing
        const auto& t = sub->timing();
        ImGui::TextDisabled("Now: quality %.0f%%, physics step %.1f ms (%zu loose pieces)", sub->quality() * 100.0f, t.stepMs, sub->loosePieces());
    }
    edit |= ImGui::SliderFloat("Physics Budget", &s.physicsBudget, 0.0f, 30.0f, s.physicsBudget > 0.0f ? "%.1f ms" : "off");
    finished();
    ImGui::SetItemTooltip("The physics wrangler: while a physics step (with its breaking) takes longer than this, destruction quality\n"
                          "drops: fewer bodies and pieces, more pulverized and flying without collision. It climbs back slowly when\n"
                          "there's room. ~10 ms holds 30 fps with rendering on most machines. 0: off");
    edit |= ImGui::SliderInt("Max Bodies", &s.maxBodies, 0, 20000, "%d", ImGuiSliderFlags_Logarithmic);
    finished();
    ImGui::SetItemTooltip("Stage 1: loose pieces with collision at most. Past this the oldest lose collision and shadows but keep\n"
                          "falling and bounce on the ground under them (cheap). Stage 2 is Max Pieces: fading away. 0: no limit");
    edit |= ImGui::SliderFloat("Pulverize", &s.pulverize, 0.0f, 1.0f, "%.2f");
    finished();
    ImGui::SetItemTooltip("Of the loose pieces near the impact, this share turns to dust, smallest first: fewer bodies where they'd be\n"
                          "thickest, and holes look smashed. A fracture asset can set its own");
    edit |= ImGui::SliderFloat("Pulverize Reach", &s.pulverizeReach, 0.0f, 1.0f, "%.2f");
    finished();
    ImGui::SetItemTooltip("How near the impact: of the way out to the farthest piece knocked loose");
    edit |= ImGui::SliderFloat("Pass Through", &s.passThrough, 0.0f, 2.0f, s.passThrough > 0.0f ? "under %.2f m" : "off");
    finished();
    ImGui::SetItemTooltip("Loose pieces smaller than this don't collide with each other (they still land on the ground, walls and\n"
                          "bigger pieces): a pile's contacts, most of the physics cost, drop a lot. Bigger pieces stack. 0: all collide");
    edit |= ImGui::SliderFloat("Far Distance", &s.farDistance, 0.0f, 300.0f, s.farDistance > 0.0f ? "%.0f m" : "off");
    finished();
    ImGui::SetItemTooltip("Breaks farther than this from every camera are simplified (Far Keep), and far bodies are the first\n"
                          "to lose collision when over Max Bodies. 0: off");
    edit |= ImGui::SliderFloat("Far Keep", &s.farKeep, 0.1f, 1.0f, "%.2f");
    finished();
    ImGui::SetItemTooltip("Of a far break's loose pieces, this share is kept, grown to look as much (0.5: half the pieces, each 1.26x);\n"
                          "the rest are dust. They fly without collision, moved every other physics step");

    ImGui::SeparatorText("Debris");
    int keep = static_cast<int>(s.keep);
    if (ImGui::Combo("Debris", &keep, "Stays\0Fades away\0")) s.keep = static_cast<DebrisSettings::Keep>(keep), edit = done = true;
    ImGui::SetItemTooltip("What happens to the loose pieces of broken things (what's still standing, like a wall's base, always stays)");
    ImGui::BeginDisabled(s.keep != DebrisSettings::Keep::Fade);
    edit |= ImGui::SliderFloat("Lifetime", &s.lifetime, 0.5f, 120.0f, "%.1f s");
    finished();
    ImGui::SetItemTooltip("Seconds before loose debris starts fading");
    ImGui::EndDisabled();
    edit |= ImGui::SliderFloat("Fade Time", &s.fadeTime, 0.0f, 5.0f, "%.1f s");
    finished();
    ImGui::SetItemTooltip("Seconds it takes to shrink away");
    edit |= ImGui::SliderInt("Max Pieces", &s.maxPieces, 0, 4000);
    finished();
    ImGui::SetItemTooltip("Stage 2: loose pieces at most, whatever Debris says: past this the oldest fade now (0: no limit)");
    edit |= ImGui::SliderFloat("Small Pieces", &s.smallSize, 0.0f, 1.0f, "under %.2f m");
    finished();
    ImGui::SetItemTooltip("Loose pieces smaller than this fly without collision: no physics body, they land on the ground under them "
                          "(cheap; chunks and bigger pieces keep their real shape)");
    edit |= ImGui::SliderFloat("Tiny Pieces", &s.tinySize, 0.0f, 0.5f, "under %.2f m");
    finished();
    ImGui::SetItemTooltip("Loose pieces smaller than this are gone on the break (the dust covers them)");
    edit |= ImGui::SliderFloat("Hide Under", &s.hideUnder, 0.0f, 16.0f, "%.1f px");
    finished();
    ImGui::SetItemTooltip("Pieces that would draw smaller than this many pixels across are left out, far away (0: always drawn)");
    edit |= ImGui::SliderInt("Debris Shadow Cascades", &s.shadowCascades, 0, 4);
    finished();
    ImGui::SetItemTooltip("Moving debris casts shadows into only the nearest this many shadow cascades (the far ones are too coarse to\n"
                          "show it). 0: no shadows while it moves. Settled debris casts into all of them (they're cached)");
    edit |= ImGui::SliderFloat("Break Budget", &s.breakBudget, 0.5f, 16.0f, "%.1f ms");
    finished();
    ImGui::SetItemTooltip("Breaking a physics step may take this long: more breaks than fit wait for the next steps, so a big collapse\n"
                          "spreads over a few frames instead of stalling one (the first break of a step always goes at once)");
    edit |= ImGui::Checkbox("Draw Huge Wrecks In Parts", &s.drawInAreas);
    finished();
    ImGui::SetItemTooltip("A broken thing over 16 m draws in 16 m parts, each culled on its own (off screen, hidden behind walls).\n"
                          "Costs more draw calls: only worth it for huge structures with tens of thousands of pieces. Off: one draw each");
    edit |= ImGui::SliderFloat("Still After", &s.stillAfter, 0.0f, 10.0f, "%.1f s");
    finished();
    ImGui::SetItemTooltip("Loose pieces at rest this long go still: a static body and cached shadows, nearly free (0: never). "
                          "A blast near them, or a break under them, sets them moving again");

    int gi = static_cast<int>(s.gi);
    if (ImGui::Combo("In Global Illumination", &gi, "Nothing broken\0What still stands\0What stands and big rubble\0")) s.gi = static_cast<DebrisSettings::GI>(gi), edit = done = true;
    ImGui::SetItemTooltip("What light still bounces off, and is kept out by, once a static thing breaks. Loose and moving pieces never\n"
                          "count. Nothing broken: cheapest, but light passes through what's left of a wall.\n"
                          "Global Illumination > Geometry Interval sets how soon a break shows");
    ImGui::BeginDisabled(s.gi != DebrisSettings::GI::Rubble);
    edit |= ImGui::SliderFloat("GI Rubble Size", &s.giRubbleSize, 0.0f, 5.0f, "over %.2f m");
    finished();
    ImGui::SetItemTooltip("Settled pieces at least this big count too (they have to go still first: Still After)");
    ImGui::EndDisabled();

    ImGui::SeparatorText("Throwing");
    edit |= ImGui::SliderFloat("Kick", &s.kick, 0.0f, 2.0f, "x%.2f");
    finished();
    ImGui::SetItemTooltip("Times how hard an impact throws the loose pieces (0: they just drop where they were)");
    edit |= ImGui::SliderFloat("Bounce", &s.bounce, 0.0f, 1.0f, "%.2f");
    finished();
    ImGui::SetItemTooltip("How much pieces bounce off the ground and each other (0: they land dead; the whole's own Restitution caps it)");
    edit |= ImGui::SliderFloat("Settle", &s.settle, 0.0f, 5.0f, "%.2f");
    finished();
    ImGui::SetItemTooltip("Air drag on pieces' motion and spin: higher, they tumble and roll less and come to rest sooner");

    ImGui::SeparatorText("Dust");
    static constexpr AssetKind kOther[] = {AssetKind::Other};
    if (editor::assetField("Cloud Effect", s.dust, {.kinds = kOther, .none = "Engine dust", .suffix = CloudEffect::kExtension}, ctx.scene.assets()))
        edit = done = true;
    ImGui::SetItemTooltip("What a break puffs (a .cloud.json: double-click one in the Content Browser to edit and preview it). "
                          "A fracture asset whose Effect is a .cloud.json uses that instead");
    if (ImGui::SmallButton("Edit Dust") && ctx.editEffect) {
        if (s.dust.empty()) { // the engine's: the project gets its own copy to change (the engine's stays as it is)
            static constexpr const char* kCopy = "effects/Dust.cloud.json";
            const auto to = ctx.scene.assets().path(kCopy);
            std::error_code ec;
            std::filesystem::create_directories(to.parent_path(), ec);
            if (!std::filesystem::exists(to)) std::filesystem::copy_file(ctx.scene.assets().path("engine:effects/Dust.cloud.json"), to, ec);
            if (!ec) s.dust = kCopy, edit = done = true;
        }
        if (!s.dust.empty()) ctx.editEffect(s.dust);
    }
    ImGui::SetItemTooltip("Opens the dust in the Particle System editor, with a preview. Using the engine's dust, the project gets its own\n"
                          "copy first (effects/Dust.cloud.json), set as the Cloud Effect here");
    edit |= ImGui::SliderFloat("Amount", &s.dustAmount, 0.0f, 4.0f, "x%.2f");
    finished();
    ImGui::SetItemTooltip("Times as many puffs");
    edit |= ImGui::SliderFloat("Size", &s.dustSize, 0.2f, 4.0f, "x%.2f");
    finished();
    ImGui::SetItemTooltip("Times as big");
    edit |= ImGui::SliderFloat("Crumbling", &s.crumbleTime, 0.0f, 8.0f, "%.1f s");
    finished();
    ImGui::SetItemTooltip("Seconds a break keeps crumbling dust after its first burst");
    if (ImGui::Checkbox("Cut Faces' Colour", &s.dustTint)) edit = done = true;
    ImGui::SetItemTooltip("On: each fracture asset decides whether its dust takes its inside colour (its own Cut Faces' Colour).\n"
                          "Off: no dust does, whatever the assets say");
    if (edit || done) project.plugins["Destruction"] = s.toJson();
    return done;
}

struct DestructionEditorModule final : eng::plugins::Module {
    void startup() override {
        editor::extensions::addMode({"Fracture", 6, "Break meshes into pieces: presets, smash and shatter previews, then Save makes them Destructible",
                                     [] { return std::make_unique<FractureMode>(); }});
        editor::extensions::addProjectSettingsPage({"Physics", "Destruction", "debris fracture break pieces fade stay destructible", settingsPage});
        editor::extensions::addPanel({destruction_editor::kPanel, destruction_editor::draw});
        editor::extensions::addAssetOpener({FractureAsset::kExtension, destruction_editor::open});
    }
    void shutdown() override {
        editor::extensions::removeAssetOpener(FractureAsset::kExtension);
        editor::extensions::removePanel(destruction_editor::kPanel);
        destruction_editor::close();
        editor::extensions::removeMode("Fracture");
        editor::extensions::removeProjectSettingsPage("Destruction");
    }
};

} // namespace

ENGINE_MODULE(DestructionEditor, DestructionEditorModule);
