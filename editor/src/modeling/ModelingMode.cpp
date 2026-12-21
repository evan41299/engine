#include "modeling/ModelingMode.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <raymath.h>
#include <rlgl.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/FileNames.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include "EditActions.hpp"
#include "ViewportTools.hpp"
#include "panels/Panels.hpp"

namespace editor {

namespace {

using namespace eng;
using mesh::EditMesh;
using mesh::Mode;

constexpr const char* kBlockout = "engine:materials/Blockout.mat.json";
constexpr const char* kMarker = "# modeling mesh"; // made here: safe to edit in place when only one entity uses it
constexpr Color kSelected{255, 160, 40, 255};
constexpr Color kAxis[3]{{230, 70, 70, 255}, {90, 200, 90, 255}, {80, 140, 240, 255}};

ModelingMode::KeyFn gPressed = [](int k) { return IsKeyPressed(k); };
ModelingMode::KeyFn gDown = [](int k) { return IsKeyDown(k); };
bool shift() { return gDown(KEY_LEFT_SHIFT) || gDown(KEY_RIGHT_SHIFT); }
bool ctrl() { return gDown(KEY_LEFT_CONTROL) || gDown(KEY_RIGHT_CONTROL); }
bool alt() { return gDown(KEY_LEFT_ALT) || gDown(KEY_RIGHT_ALT); }
bool plain() { return !shift() && !ctrl() && !alt(); }
bool pressed(int key) { return gPressed(key); }

Vector3 axisVector(int a) { return a == 0 ? Vector3{1, 0, 0} : a == 1 ? Vector3{0, 1, 0} : Vector3{0, 0, 1}; }

/// A project .obj this editor can write (not built-in, engine or plugin content).
bool writable(std::string_view key) {
    return !key.starts_with("builtin:") && !key.starts_with("engine:") && !key.starts_with("plugin:") && key.ends_with(".obj");
}

std::string readFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

/// The `# source:` line of a mesh this mode made ("" if none).
std::string sourceOf(const std::string& text) {
    const size_t at = text.find("# source: ");
    if (at == std::string::npos) return {};
    const size_t end = text.find_first_of("\r\n", at);
    return text.substr(at + 10, end == std::string::npos ? std::string::npos : end - at - 10);
}

void writeMesh(const AssetManager& assets, const std::string& key, const EditMesh& m, const std::string& source) {
    const std::filesystem::path file = assets.path(key);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << kMarker << "\n";
    if (!source.empty()) out << "# source: " << source << "\n";
    out << mesh::toObj(m);
}

/// A GPU model of the mesh (flat shaded, box UVs). An empty mesh gets one invisible triangle.
Model buildModel(const EditMesh& m) {
    mesh::Triangles t = mesh::triangles(m);
    if (t.positions.empty()) t.positions.assign(3, Vector3{}), t.normals.assign(3, Vector3{0, 1, 0}), t.uvs.assign(3, Vector2{});
    Mesh gm{};
    gm.vertexCount = static_cast<int>(t.positions.size());
    gm.triangleCount = gm.vertexCount / 3;
    const auto alloc = [](size_t floats) { return static_cast<float*>(MemAlloc(static_cast<unsigned>(floats * sizeof(float)))); };
    gm.vertices = alloc(t.positions.size() * 3), gm.normals = alloc(t.normals.size() * 3), gm.texcoords = alloc(t.uvs.size() * 2);
    std::memcpy(gm.vertices, t.positions.data(), t.positions.size() * sizeof(Vector3));
    std::memcpy(gm.normals, t.normals.data(), t.normals.size() * sizeof(Vector3));
    std::memcpy(gm.texcoords, t.uvs.data(), t.uvs.size() * sizeof(Vector2));
    GenMeshTangents(&gm);
    UploadMesh(&gm, false);
    return LoadModelFromMesh(gm);
}

/// Any model's triangles (in model space), for making an editable copy of it.
EditMesh fromModel(const Model& model) {
    std::vector<Vector3> positions;
    std::vector<uint32_t> indices;
    for (int i = 0; i < model.meshCount; ++i) {
        const Mesh& m = model.meshes[i];
        if (!m.vertices) continue;
        const auto base = static_cast<uint32_t>(positions.size());
        for (int v = 0; v < m.vertexCount; ++v)
            positions.push_back(Vector3Transform({m.vertices[v * 3], m.vertices[v * 3 + 1], m.vertices[v * 3 + 2]}, model.transform));
        if (m.indices)
            for (int k = 0; k < m.triangleCount * 3; ++k) indices.push_back(base + m.indices[k]);
        else
            for (int k = 0; k < m.vertexCount; ++k) indices.push_back(base + static_cast<uint32_t>(k));
    }
    return mesh::fromTriangles(positions, indices);
}

/// meshes/<name>.obj that doesn't exist yet.
std::string freshKey(const AssetManager& assets, std::string_view name) {
    std::string stem;
    for (const char c : name) stem += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    if (stem.empty()) stem = "Mesh";
    for (int n = 1;; ++n) {
        const std::string key = "meshes/" + stem + (n == 1 ? "" : "_" + std::to_string(n)) + ".obj";
        if (!std::filesystem::exists(assets.path(key))) return key;
    }
}

/// Entities in the scene whose mesh is `key`.
std::vector<entt::entity> usersOf(const Scene& scene, std::string_view key) {
    std::vector<entt::entity> out;
    for (auto [e, mr] : scene.registry().view<const MeshRenderer>().each())
        if (scene.assets().key(mr.model) == key) out.push_back(e);
    return out;
}

void refreshBodies(Scene& scene, std::string_view key) { // hull colliders follow the new shape
    for (const entt::entity e : usersOf(scene, key))
        if (scene.registry().all_of<Collider>(e)) scene.invalidateBody(e);
}

float distToSegment(Vector2 p, Vector2 a, Vector2 b) {
    const Vector2 ab = Vector2Subtract(b, a);
    const float t = std::clamp(Vector2DotProduct(Vector2Subtract(p, a), ab) / std::max(Vector2DotProduct(ab, ab), 1e-6f), 0.0f, 1.0f);
    return Vector2Distance(p, Vector2Add(a, Vector2Scale(ab, t)));
}

Vector2 mouse() {
    const ImVec2 m = ImGui::GetIO().MousePos;
    return {m.x, m.y};
}

} // namespace

void ModelingMode::setKeySource(KeyFn p, KeyFn d) { gPressed = p, gDown = d; }

// ---- view ---------------------------------------------------------------------------------------

entt::entity ModelingMode::entity(const EditorContext& ctx) const { return edit_ ? ctx.scene.find(edit_->entity) : entt::entity{entt::null}; }

Matrix ModelingMode::world(const EditorContext& ctx) const {
    const entt::entity e = entity(ctx);
    return e == entt::null ? MatrixIdentity() : hierarchy::worldMatrix(ctx.scene.registry(), e);
}

Vector2 ModelingMode::screen(Vector3 w) const {
    const Vector2 s = GetWorldToScreenEx(w, cam_, static_cast<int>(size_.x), static_cast<int>(size_.y));
    return {origin_.x + s.x, origin_.y + s.y};
}

bool ModelingMode::inFront(Vector3 w) const {
    return Vector3DotProduct(Vector3Subtract(w, cam_.position), Vector3Normalize(Vector3Subtract(cam_.target, cam_.position))) > 0.01f;
}

void ModelingMode::refreshView(const EditorContext& ctx) {
    if (!edit_) return;
    const bool moved = Vector3Distance(cam_.position, viewEye_) > 1e-5f || Vector3Distance(cam_.target, viewTarget_) > 1e-5f;
    if (viewRevision_ == revision_ && !moved) return;
    const EditMesh& m = edit_->mesh;
    const Matrix w = world(ctx);
    if (viewRevision_ != revision_) {
        worldVerts_.resize(m.verts.size());
        tris_.clear(), triFace_.clear();
        for (size_t f = 0; f < m.faces.size(); ++f)
            for (const uint32_t v : mesh::triangulate(m, f)) tris_.push_back(v), triFace_.push_back(static_cast<uint32_t>(f));
    }
    for (size_t v = 0; v < m.verts.size(); ++v) worldVerts_[v] = Vector3Transform(m.verts[v], w);
    viewRevision_ = revision_, viewEye_ = cam_.position, viewTarget_ = cam_.target;
    // What the camera sees of each vertex: nothing of the mesh in front of it (X-ray: everything).
    visible_.assign(m.verts.size(), 1);
    if (xray_ || m.verts.size() * tris_.size() / 3 > 4'000'000) return;
    for (size_t v = 0; v < m.verts.size(); ++v) {
        const Vector3 to = Vector3Subtract(worldVerts_[v], cam_.position);
        const float dist = Vector3Length(to);
        const Ray ray{cam_.position, Vector3Scale(to, 1.0f / std::max(dist, 1e-6f))};
        for (size_t t = 0; t + 2 < tris_.size(); t += 3) {
            if (tris_[t] == v || tris_[t + 1] == v || tris_[t + 2] == v) continue;
            const RayCollision hit = GetRayCollisionTriangle(ray, worldVerts_[tris_[t]], worldVerts_[tris_[t + 1]], worldVerts_[tris_[t + 2]]);
            if (hit.hit && hit.distance < dist - 1e-3f * std::max(dist, 1.0f)) {
                visible_[v] = 0;
                break;
            }
        }
    }
}

std::optional<uint32_t> ModelingMode::nearestVert(Vector2 m) const {
    std::optional<uint32_t> best;
    float bestD = 14.0f;
    for (uint32_t v = 0; v < worldVerts_.size(); ++v)
        if (visible_[v] && inFront(worldVerts_[v]))
            if (const float d = Vector2Distance(screen(worldVerts_[v]), m); d < bestD) bestD = d, best = v;
    return best;
}

std::optional<mesh::Edge> ModelingMode::nearestEdge(Vector2 m, bool visibleOnly) const {
    std::optional<mesh::Edge> best;
    float bestD = 12.0f;
    for (const mesh::Edge e : edit_->mesh.edges()) {
        if (visibleOnly && !(visible_[e.a] && visible_[e.b])) continue;
        if (!inFront(worldVerts_[e.a]) || !inFront(worldVerts_[e.b])) continue;
        if (const float d = distToSegment(m, screen(worldVerts_[e.a]), screen(worldVerts_[e.b])); d < bestD) bestD = d, best = e;
    }
    return best;
}

std::optional<size_t> ModelingMode::faceUnder(Vector2 m) const {
    const Ray ray = GetScreenToWorldRayEx({m.x - origin_.x, m.y - origin_.y}, cam_, static_cast<int>(size_.x), static_cast<int>(size_.y));
    std::optional<size_t> best;
    float bestD = 1e30f;
    for (size_t t = 0; t + 2 < tris_.size(); t += 3) {
        const RayCollision hit = GetRayCollisionTriangle(ray, worldVerts_[tris_[t]], worldVerts_[tris_[t + 1]], worldVerts_[tris_[t + 2]]);
        if (hit.hit && hit.distance < bestD) bestD = hit.distance, best = triFace_[t];
    }
    return best;
}

// ---- edit sessions --------------------------------------------------------------------------------

bool ModelingMode::beginEdit(EditorContext& ctx, entt::entity e) {
    auto& reg = ctx.scene.registry();
    auto* mr = e == entt::null ? nullptr : reg.try_get<MeshRenderer>(e);
    AssetManager& assets = ctx.scene.assets();
    const Model* model = mr ? assets.get(mr->model) : nullptr;
    if (!model) {
        note_ = "Select a mesh to edit (Shift+A adds one)";
        return false;
    }
    const std::string key(assets.key(mr->model));
    Session s;
    s.entity = ctx.scene.idOf(e);
    std::string text = writable(key) ? readFile(assets.path(key)) : std::string{};
    std::optional<EditMesh> geometry = text.empty() ? std::nullopt : mesh::fromObj(text);
    if (!geometry) geometry = fromModel(*model);
    s.mesh = std::move(*geometry);
    s.startKey = key, s.initial = s.mesh;
    // Its own already (made here, nobody else in the level uses it): edit in place. Else a copy, so
    // the entities sharing the original stay as they are.
    const bool own = writable(key) && text.starts_with(kMarker) && usersOf(ctx.scene, key).size() == 1;
    if (own) {
        s.key = key, s.source = sourceOf(text);
        note_.clear();
    } else {
        s.source = text.starts_with(kMarker) && !sourceOf(text).empty() ? sourceOf(text) : key;
        s.key = freshKey(assets, reg.all_of<Tag>(e) ? reg.get<Tag>(e).name : "Mesh");
        writeMesh(assets, s.key, s.mesh, s.source);
        mr->model = assets.model(s.key);
        ctx.actions->commit(); // the entity now uses its copy: one undo step
        note_ = "Editing a copy (" + s.key + "); the original is untouched. Shift+P pushes the edit to it";
    }
    s.sel.resize(s.mesh);
    edit_ = std::move(s);
    ++revision_;
    upload(ctx);
    return true;
}

void ModelingMode::endEdit(EditorContext& ctx) {
    if (!edit_) return;
    if (modal_.kind != Modal::None) endModal(ctx, true);
    cutting_ = box_ = pressed_ = false;
    save(ctx);
    refreshBodies(ctx.scene, edit_->key);
    edit_.reset();
}

void ModelingMode::cancelEdit(EditorContext& ctx) {
    if (!edit_) return;
    if (modal_.kind != Modal::None) endModal(ctx, false);
    cutting_ = box_ = pressed_ = false;
    Scene& scene = ctx.scene;
    AssetManager& assets = scene.assets();
    if (edit_->key != edit_->startKey) { // Tab made a copy: everyone on it goes back to the original, the copy goes
        const std::string copy = edit_->key;
        for (const entt::entity e : usersOf(scene, copy)) {
            scene.registry().get<MeshRenderer>(e).model = assets.model(edit_->startKey);
            if (scene.registry().all_of<Collider>(e)) scene.invalidateBody(e);
        }
        std::error_code ec;
        std::filesystem::remove(assets.path(copy), ec);
        ctx.actions->commit();
    } else { // it was this entity's own: back to its shape before Tab (a push included)
        edit_->mesh = edit_->initial;
        upload(ctx), save(ctx);
        refreshBodies(scene, edit_->key);
    }
    edit_.reset();
    note_ = "Edit cancelled";
}

void ModelingMode::exit(EditorContext& ctx) {
    if (modal_.kind != Modal::None) endModal(ctx, false);
    endEdit(ctx);
}

void ModelingMode::push() {
    edit_->undo.push_back({edit_->mesh, edit_->sel, edit_->mode});
    if (edit_->undo.size() > 200) edit_->undo.erase(edit_->undo.begin());
    edit_->redo.clear();
}

void ModelingMode::upload(EditorContext& ctx) {
    ++revision_;
    edit_->sel.resize(edit_->mesh);
    ctx.scene.assets().replaceModel(edit_->key, buildModel(edit_->mesh));
}

void ModelingMode::save(EditorContext& ctx) {
    if (edit_) writeMesh(ctx.scene.assets(), edit_->key, edit_->mesh, edit_->source);
}

bool ModelingMode::undo(EditorContext& ctx) {
    if (!edit_) return false;
    if (!edit_->undo.empty()) {
        edit_->redo.push_back({edit_->mesh, edit_->sel, edit_->mode});
        auto& [m, s, md] = edit_->undo.back();
        edit_->mesh = std::move(m), edit_->sel = std::move(s), edit_->mode = md;
        edit_->undo.pop_back();
        upload(ctx), save(ctx);
    }
    return true; // while editing a mesh, Ctrl+Z is the mesh's (never the level's)
}

bool ModelingMode::redo(EditorContext& ctx) {
    if (!edit_) return false;
    if (!edit_->redo.empty()) {
        edit_->undo.push_back({edit_->mesh, edit_->sel, edit_->mode});
        auto& [m, s, md] = edit_->redo.back();
        edit_->mesh = std::move(m), edit_->sel = std::move(s), edit_->mode = md;
        edit_->redo.pop_back();
        upload(ctx), save(ctx);
    }
    return true;
}

void ModelingMode::pushToOriginal(EditorContext& ctx) {
    if (!edit_) return;
    if (edit_->source.empty()) {
        note_ = "This mesh is an original: nothing to push to";
        return;
    }
    Scene& scene = ctx.scene;
    AssetManager& assets = scene.assets();
    const std::string src = edit_->source;
    if (writable(src) && std::filesystem::exists(assets.path(src))) {
        // Into the original file (keeping its own header: it may be a copy of something too).
        const std::string text = readFile(assets.path(src));
        const std::string copyKey = edit_->key;
        writeMesh(assets, src, edit_->mesh, text.starts_with(kMarker) ? sourceOf(text) : std::string{});
        if (!text.starts_with(kMarker)) { // an outside .obj: keep it a plain one (no marker)
            std::ofstream(assets.path(src), std::ios::binary | std::ios::trunc) << mesh::toObj(edit_->mesh);
        }
        assets.replaceModel(src, buildModel(edit_->mesh));
        if (auto* mr = scene.registry().try_get<MeshRenderer>(entity(ctx))) mr->model = assets.model(src);
        edit_->key = src, edit_->source = text.starts_with(kMarker) ? sourceOf(text) : std::string{};
        if (usersOf(scene, copyKey).empty()) { // the copy is spent
            std::error_code ec;
            std::filesystem::remove(assets.path(copyKey), ec);
        }
        refreshBodies(scene, src);
        note_ = "Pushed to " + src + ": every entity using it has the edit";
    } else {
        // A built-in or imported model can't be written: the level's users of it take this mesh.
        int n = 0;
        for (const entt::entity e : usersOf(scene, src)) {
            scene.registry().get<MeshRenderer>(e).model = assets.model(edit_->key);
            if (scene.registry().all_of<Collider>(e)) scene.invalidateBody(e);
            ++n;
        }
        note_ = src + " can't be changed (built-in or imported): " + std::to_string(n) + " other entit" + (n == 1 ? "y" : "ies") +
                " in this level now use" + (n == 1 ? "s" : "") + " " + edit_->key;
    }
    ctx.actions->commit();
}

void ModelingMode::setSelectMode(Mode m) {
    edit_->sel.sync(edit_->mesh, edit_->mode == Mode::Faces ? Mode::Faces : Mode::Verts);
    edit_->mode = m;
    edit_->sel.sync(edit_->mesh, m);
}

// ---- modal transforms -------------------------------------------------------------------------------

void ModelingMode::beginModal(const ModeFrame& f, Modal::Kind kind, std::optional<Vector3> along) {
    Modal m;
    m.kind = kind, m.along = along, m.start = mouse();
    auto& reg = f.ctx.scene.registry();
    if (edit_) {
        if (kind == Modal::Inset) {
            m.ring = modal_.ring;
            for (const auto& r : m.ring) m.pivot = Vector3Add(m.pivot, Vector3Transform(r.center, world(f.ctx)));
            if (m.ring.empty()) return;
            m.pivot = Vector3Scale(m.pivot, 1.0f / static_cast<float>(m.ring.size()));
        } else {
            m.verts = edit_->sel.selectedVerts();
            if (m.verts.empty()) {
                note_ = "Nothing selected";
                return;
            }
            const Matrix w = world(f.ctx);
            for (const uint32_t v : m.verts) {
                m.base.push_back(Vector3Transform(edit_->mesh.verts[v], w));
                m.pivot = Vector3Add(m.pivot, m.base.back());
            }
            m.pivot = Vector3Scale(m.pivot, 1.0f / static_cast<float>(m.verts.size()));
        }
    } else {
        for (const entt::entity e : f.ctx.selection.roots([&](entt::entity a, entt::entity b) { return hierarchy::isAncestor(reg, a, b); }))
            if (reg.valid(e) && reg.all_of<TransformComponent>(e)) {
                m.entities.emplace_back(e, hierarchy::worldMatrix(reg, e));
                m.pivot = Vector3Add(m.pivot, hierarchy::worldPose(reg, e).position);
            }
        if (m.entities.empty()) return;
        m.pivot = Vector3Scale(m.pivot, 1.0f / static_cast<float>(m.entities.size()));
    }
    modal_ = std::move(m);
    updateModal(f);
}

void ModelingMode::updateModal(const ModeFrame& f) {
    Modal& m = modal_;
    EditorContext& ctx = f.ctx;
    // keys: axis locks, typed numbers, confirm / cancel
    for (int a = 0; a < 3; ++a)
        if (m.kind != Modal::Inset && pressed(KEY_X + a)) {
            const bool planar = shift();
            if (m.axis == a && m.planar == planar) m.axis = -1;
            else m.axis = a, m.planar = planar;
            m.along.reset();
        }
    for (int d = 0; d < 10; ++d)
        if (pressed(KEY_ZERO + d) || pressed(KEY_KP_0 + d)) m.typed += static_cast<char>('0' + d);
    if ((pressed(KEY_PERIOD) || pressed(KEY_KP_DECIMAL)) && m.typed.find('.') == std::string::npos) m.typed += '.';
    if (pressed(KEY_MINUS) || pressed(KEY_KP_SUBTRACT)) m.typed = m.typed.starts_with('-') ? m.typed.substr(1) : "-" + m.typed;
    if (pressed(KEY_BACKSPACE) && !m.typed.empty()) m.typed.pop_back();
    const bool typing = !m.typed.empty() && m.typed != "-" && m.typed != "." && m.typed != "-.";
    const float typedValue = typing ? std::strtof(m.typed.c_str(), nullptr) : 0.0f;
    const bool snapping = f.snap.on != ctrl();

    const Vector2 now = mouse();
    const Vector2 s0 = screen(m.pivot);
    const Vector3 forward = Vector3Normalize(Vector3Subtract(cam_.target, cam_.position));
    Matrix xf = MatrixIdentity();
    char shown[96] = "";
    const auto about = [&](Matrix inner) {
        return MatrixMultiply(MatrixMultiply(MatrixTranslate(-m.pivot.x, -m.pivot.y, -m.pivot.z), inner), MatrixTranslate(m.pivot.x, m.pivot.y, m.pivot.z));
    };
    const auto snapTo = [](float v, float step) { return step > 0.0f ? std::round(v / step) * step : v; };
    if (m.kind == Modal::Grab) {
        Vector3 d{};
        const std::optional<Vector3> dir = m.axis >= 0 && !m.planar ? std::optional{axisVector(m.axis)} : m.along;
        if (dir) {
            float t = 0.0f;
            if (typing) {
                t = typedValue;
            } else {
                const Vector2 sd = Vector2Subtract(screen(Vector3Add(m.pivot, *dir)), s0);
                t = Vector2DotProduct(Vector2Subtract(now, m.start), sd) / std::max(Vector2DotProduct(sd, sd), 1e-3f);
                if (snapping) t = snapTo(t, f.snap.move);
            }
            d = Vector3Scale(*dir, t);
            std::snprintf(shown, sizeof shown, "%.3f m along %s", t, m.axis >= 0 ? (m.axis == 0 ? "X" : m.axis == 1 ? "Y" : "Z") : "the normal");
        } else if (typing) {
            d = {typedValue, 0, 0}; // Blender: a number with no axis is along X
            std::snprintf(shown, sizeof shown, "%.3f m along X", typedValue);
        } else {
            const Vector3 n = m.planar ? axisVector(m.axis) : forward; // the plane it slides in
            const auto onPlane = [&](Vector2 p) {
                const Ray r = GetScreenToWorldRayEx({p.x - origin_.x, p.y - origin_.y}, cam_, static_cast<int>(size_.x), static_cast<int>(size_.y));
                const float denom = Vector3DotProduct(r.direction, n);
                const float t = std::fabs(denom) > 1e-6f ? Vector3DotProduct(Vector3Subtract(m.pivot, r.position), n) / denom : 0.0f;
                return Vector3Add(r.position, Vector3Scale(r.direction, t));
            };
            d = Vector3Subtract(onPlane(now), onPlane(m.start));
            if (snapping) d = {snapTo(d.x, f.snap.move), snapTo(d.y, f.snap.move), snapTo(d.z, f.snap.move)};
            std::snprintf(shown, sizeof shown, "D %.3f  %.3f  %.3f m", d.x, d.y, d.z);
        }
        xf = MatrixTranslate(d.x, d.y, d.z);
    } else if (m.kind == Modal::Rotate) {
        const Vector3 toCam = Vector3Negate(forward);
        const Vector3 a = m.axis >= 0 ? axisVector(m.axis) : toCam;
        float deg = 0.0f;
        if (typing) {
            deg = typedValue;
        } else {
            const float turned = std::atan2(now.y - s0.y, now.x - s0.x) - std::atan2(m.start.y - s0.y, m.start.x - s0.x);
            deg = -turned * RAD2DEG * (Vector3DotProduct(a, toCam) >= 0.0f ? 1.0f : -1.0f); // follows the mouse round
            deg = std::remainder(deg, 360.0f);
            if (snapping) deg = snapTo(deg, f.snap.rotate);
        }
        xf = about(MatrixRotate(a, deg * DEG2RAD));
        std::snprintf(shown, sizeof shown, "%.1f deg%s", deg, m.axis >= 0 ? (m.axis == 0 ? " about X" : m.axis == 1 ? " about Y" : " about Z") : "");
    } else if (m.kind == Modal::Scale) {
        float k = typing ? typedValue : Vector2Distance(now, s0) / std::max(Vector2Distance(m.start, s0), 1.0f);
        if (!typing && snapping) k = snapTo(k, f.snap.scale);
        Vector3 v{k, k, k};
        if (m.axis >= 0 && !m.planar) v = {m.axis == 0 ? k : 1.0f, m.axis == 1 ? k : 1.0f, m.axis == 2 ? k : 1.0f};
        else if (m.axis >= 0) (m.axis == 0 ? v.x : m.axis == 1 ? v.y : v.z) = 1.0f;
        xf = about(MatrixScale(v.x, v.y, v.z));
        std::snprintf(shown, sizeof shown, "x %.3f", k);
    } else if (m.kind == Modal::Inset) {
        float amount = typing ? typedValue : 1.0f - Vector2Distance(now, s0) / std::max(Vector2Distance(m.start, s0), 1.0f);
        amount = std::clamp(amount, 0.0f, 0.99f);
        if (!typing && snapping) amount = snapTo(amount, 0.05f);
        mesh::insetAmount(edit_->mesh, m.ring, amount);
        std::snprintf(shown, sizeof shown, "%.0f%% in", amount * 100.0f);
    }
    m.shown = shown;
    if (m.kind != Modal::Inset) {
        if (edit_) {
            const Matrix inv = MatrixInvert(world(ctx));
            for (size_t i = 0; i < m.verts.size(); ++i) edit_->mesh.verts[m.verts[i]] = Vector3Transform(Vector3Transform(m.base[i], xf), inv);
        } else {
            for (const auto& [e, base] : m.entities)
                if (ctx.scene.registry().valid(e)) hierarchy::setWorldMatrix(ctx.scene.registry(), e, MatrixMultiply(base, xf));
        }
    }
    if (edit_) upload(ctx);

    const bool confirm = pressed(KEY_ENTER) || pressed(KEY_KP_ENTER) || ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool cancel = pressed(KEY_ESCAPE) || ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    if (confirm || cancel) endModal(ctx, confirm);
}

void ModelingMode::endModal(EditorContext& ctx, bool confirm) {
    Modal m = std::exchange(modal_, {});
    auto& reg = ctx.scene.registry();
    if (edit_) {
        if (!confirm && !edit_->undo.empty()) { // back to before it (and before the extrude / duplicate / inset that started it)
            auto& [mm, s, md] = edit_->undo.back();
            edit_->mesh = std::move(mm), edit_->sel = std::move(s), edit_->mode = md;
            edit_->undo.pop_back();
        }
        upload(ctx), save(ctx);
        return;
    }
    for (const auto& [e, base] : m.entities) {
        if (!reg.valid(e)) continue;
        if (!confirm) hierarchy::setWorldMatrix(reg, e, base);
        if (reg.all_of<Collider>(e)) ctx.scene.invalidateBody(e);
    }
    if (confirm) ctx.actions->commit();
}

// ---- keys ---------------------------------------------------------------------------------------------

void ModelingMode::objectKeys(const ModeFrame& f) {
    EditorContext& ctx = f.ctx;
    auto& reg = ctx.scene.registry();
    if (pressed(KEY_TAB) && plain()) {
        beginEdit(ctx, ctx.selection.primary());
        return;
    }
    if (plain() && pressed(KEY_G)) return beginModal(f, Modal::Grab);
    if (plain() && pressed(KEY_R)) return beginModal(f, Modal::Rotate);
    if (plain() && pressed(KEY_S)) return beginModal(f, Modal::Scale);
    if (shift() && !ctrl() && pressed(KEY_D) && !ctx.selection.empty()) {
        ctx.actions->duplicate(false);
        return beginModal(f, Modal::Grab);
    }
    if ((plain() && pressed(KEY_X)) || pressed(KEY_DELETE)) ctx.actions->remove();
    if (plain() && pressed(KEY_A)) {
        ctx.selection.clear();
        for (auto [e, mr] : reg.view<const MeshRenderer>().each()) ctx.selection.add(e);
    }
    if (alt() && pressed(KEY_A)) ctx.selection.clear();
    if (shift() && !ctrl() && pressed(KEY_A)) ImGui::OpenPopup("##modelingAdd");
    if (pressed(KEY_KP_DECIMAL) && !ctx.selection.empty()) {
        BoundingBox box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (const entt::entity e : ctx.selection.all())
            if (reg.valid(e)) {
                const BoundingBox b = viewport::worldBounds(ctx.scene, e);
                box = {Vector3Min(box.min, b.min), Vector3Max(box.max, b.max)};
            }
        if (box.min.x <= box.max.x && ctx.focus) ctx.focus(Vector3Lerp(box.min, box.max, 0.5f), Vector3Distance(box.min, box.max) * 0.5f);
    }
}

void ModelingMode::addShape(const ModeFrame& f, std::string_view shape, Vector2 at2) {
    EditorContext& ctx = f.ctx;
    cam_ = f.camera, origin_ = f.origin, size_ = f.size, press_ = at2;
    const auto made = mesh::primitive(shape);
    if (!made) return;
    if (edit_) { // into the mesh being edited, under the mouse (else at its middle)
        push();
        Vector3 at{};
        const Ray r = GetScreenToWorldRayEx({press_.x - origin_.x, press_.y - origin_.y}, cam_, static_cast<int>(size_.x), static_cast<int>(size_.y));
        if (const auto hit = viewport::raycastSurface(ctx.scene, r)) at = Vector3Transform(hit->point, MatrixInvert(world(ctx)));
        const uint32_t first = mesh::append(edit_->mesh, *made, at);
        edit_->sel = {};
        edit_->sel.resize(edit_->mesh);
        for (uint32_t v = first; v < edit_->mesh.verts.size(); ++v) edit_->sel.verts[v] = 1;
        edit_->sel.sync(edit_->mesh, Mode::Verts);
        edit_->sel.sync(edit_->mesh, edit_->mode);
        upload(ctx), save(ctx);
        return;
    }
    // A new entity with its own mesh, standing on what's under the mouse.
    AssetManager& assets = ctx.scene.assets();
    const std::string key = freshKey(assets, shape);
    writeMesh(assets, key, *made, {});
    const Ray r = GetScreenToWorldRayEx({press_.x - origin_.x, press_.y - origin_.y}, cam_, static_cast<int>(size_.x), static_cast<int>(size_.y));
    Vector3 at = Vector3Add(r.position, Vector3Scale(r.direction, 6.0f));
    if (const auto hit = viewport::raycastSurface(ctx.scene, r)) at = hit->point;
    else if (r.direction.y < -1e-4f) at = Vector3Add(r.position, Vector3Scale(r.direction, -r.position.y / r.direction.y));
    float lowest = 0.0f;
    for (const Vector3 v : made->verts) lowest = std::min(lowest, v.y);
    at.y -= lowest;
    auto& reg = ctx.scene.registry();
    const entt::entity e = ctx.scene.create(std::string(shape));
    reg.get<TransformComponent>(e).position = at;
    reg.emplace<MeshRenderer>(e, MeshRenderer{assets.model(key), WHITE, kBlockout, false});
    reg.emplace<RigidBody>(e, RigidBody{.type = BodyType::Static});
    reg.emplace<Collider>(e).shape = ColliderShape::Hull;
    ctx.selection.set(e);
    ctx.actions->commit();
    note_ = "Added " + key + " (Tab edits it)";
}

void ModelingMode::editKeys(const ModeFrame& f) {
    EditorContext& ctx = f.ctx;
    Session& s = *edit_;
    if (pressed(KEY_TAB) && plain()) return endEdit(ctx);
    if (plain()) {
        if (pressed(KEY_ONE)) setSelectMode(Mode::Verts);
        if (pressed(KEY_TWO)) setSelectMode(Mode::Edges);
        if (pressed(KEY_THREE)) setSelectMode(Mode::Faces);
    }
    const auto changed = [&] { upload(ctx), save(ctx); };
    if (plain() && pressed(KEY_A)) s.sel.selectAll(s.mesh, s.mode);
    if (alt() && pressed(KEY_A)) s.sel.clear();
    if (ctrl() && !shift() && pressed(KEY_I)) { // invert
        auto& flags = s.mode == Mode::Faces ? s.sel.faces : s.sel.verts;
        for (uint8_t& x : flags) x = x ? 0 : 1;
        s.sel.sync(s.mesh, s.mode);
    }
    if (ctrl() && pressed(KEY_L)) mesh::selectLinked(s.mesh, s.sel, s.mode);
    if (alt() && pressed(KEY_Z)) xray_ = !xray_, viewRevision_ = 0;
    if (shift() && !ctrl() && pressed(KEY_P)) return pushToOriginal(ctx);
    if (shift() && !ctrl() && pressed(KEY_A)) ImGui::OpenPopup("##modelingAdd");
    if (pressed(KEY_KP_DECIMAL)) {
        BoundingBox box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        const auto vs = s.sel.any() ? s.sel.selectedVerts() : std::vector<uint32_t>{};
        for (uint32_t v = 0; v < worldVerts_.size(); ++v)
            if (vs.empty() || s.sel.vert(v)) box = {Vector3Min(box.min, worldVerts_[v]), Vector3Max(box.max, worldVerts_[v])};
        if (box.min.x <= box.max.x && ctx.focus) ctx.focus(Vector3Lerp(box.min, box.max, 0.5f), Vector3Distance(box.min, box.max) * 0.5f);
    }
    if (plain() && pressed(KEY_G)) return beginModal(f, Modal::Grab);
    if (plain() && pressed(KEY_R)) return beginModal(f, Modal::Rotate);
    if (plain() && pressed(KEY_S)) return beginModal(f, Modal::Scale);
    if (!s.sel.any() && !(ctrl() && pressed(KEY_R)) && !(shift() && pressed(KEY_N))) return; // the rest work on a selection
    if (plain() && pressed(KEY_E)) {
        push();
        const auto dir = mesh::extrude(s.mesh, s.sel, s.mode);
        upload(ctx);
        std::optional<Vector3> along;
        if (dir) {
            const Matrix w = world(ctx);
            along = Vector3Normalize(Vector3Subtract(Vector3Transform(*dir, w), Vector3Transform({}, w)));
        }
        return beginModal(f, Modal::Grab, along);
    }
    if (plain() && pressed(KEY_I)) {
        push();
        modal_.ring = mesh::inset(s.mesh, s.sel);
        if (modal_.ring.empty()) {
            s.undo.pop_back();
            note_ = "Inset works on faces (3 for face select)";
            return;
        }
        s.mode = Mode::Faces;
        upload(ctx);
        return beginModal(f, Modal::Inset);
    }
    if ((plain() && pressed(KEY_X)) || pressed(KEY_DELETE)) push(), mesh::remove(s.mesh, s.sel, s.mode), changed();
    if (plain() && pressed(KEY_F)) {
        push();
        if (mesh::fill(s.mesh, s.sel, s.mode)) changed();
        else s.undo.pop_back(), note_ = "Fill needs 2 or more selected vertices that aren't joined yet";
    }
    if (plain() && pressed(KEY_M)) push(), mesh::merge(s.mesh, s.sel, s.mode), changed();
    if (shift() && !ctrl() && pressed(KEY_D)) {
        push();
        mesh::duplicate(s.mesh, s.sel, s.mode);
        upload(ctx);
        return beginModal(f, Modal::Grab);
    }
    if (ctrl() && pressed(KEY_R)) cutting_ = true, cutEdge_.reset();
    if (shift() && pressed(KEY_N)) push(), mesh::recalcNormals(s.mesh), changed();
    if (alt() && pressed(KEY_N)) push(), mesh::flip(s.mesh, s.sel, s.mode), changed();
}

// ---- mouse ----------------------------------------------------------------------------------------------

void ModelingMode::editMouse(const ModeFrame& f) {
    Session& s = *edit_;
    const Vector2 m = mouse();
    if (f.hovered && !overlayHot_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) pressed_ = true, press_ = m;
    if (!pressed_) return;
    if (!box_ && Vector2Distance(m, press_) > 5.0f) box_ = true;
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left)) return;
    pressed_ = false;
    const bool add = shift(), take = ctrl();
    if (box_) {
        box_ = false;
        const Vector2 lo{std::min(m.x, press_.x), std::min(m.y, press_.y)}, hi{std::max(m.x, press_.x), std::max(m.y, press_.y)};
        const auto in = [&](Vector3 w) {
            const Vector2 p = screen(w);
            return inFront(w) && p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y;
        };
        if (!add && !take) s.sel.clear();
        const uint8_t to = take ? 0 : 1;
        if (s.mode == Mode::Faces) {
            for (size_t fi = 0; fi < s.mesh.faces.size(); ++fi) {
                const Vector3 c = Vector3Transform(s.mesh.faceCenter(fi), world(f.ctx));
                if (!in(c)) continue;
                const auto under = xray_ ? std::optional<size_t>{fi} : faceUnder(screen(c));
                if (under && *under == fi) s.sel.faces[fi] = to;
            }
        } else if (s.mode == Mode::Edges) {
            for (const mesh::Edge e : s.mesh.edges())
                if (visible_[e.a] && visible_[e.b] && in(worldVerts_[e.a]) && in(worldVerts_[e.b])) s.sel.verts[e.a] = s.sel.verts[e.b] = to;
        } else {
            for (uint32_t v = 0; v < worldVerts_.size(); ++v)
                if (visible_[v] && in(worldVerts_[v])) s.sel.verts[v] = to;
        }
        s.sel.sync(s.mesh, s.mode);
        return;
    }
    // A click: the nearest element (Shift toggles it, else it's the only one).
    if (s.mode == Mode::Verts) {
        const auto v = nearestVert(m);
        if (!add) s.sel.clear();
        if (v) s.sel.verts[*v] = add ? !s.sel.verts[*v] : 1;
    } else if (s.mode == Mode::Edges) {
        const auto e = nearestEdge(m, !xray_);
        const bool was = e && s.sel.edgeSelected(*e);
        if (!add) s.sel.clear();
        if (e) s.sel.verts[e->a] = s.sel.verts[e->b] = add && was ? 0 : 1;
    } else {
        const auto fi = faceUnder(m);
        if (!add) s.sel.clear();
        if (fi) s.sel.faces[*fi] = add ? !s.sel.faces[*fi] : 1;
    }
    s.sel.sync(s.mesh, s.mode);
}

void ModelingMode::cutFrame(const ModeFrame& f) {
    cutEdge_ = f.hovered ? nearestEdge(mouse(), false) : std::nullopt;
    if (pressed(KEY_ESCAPE) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) cutting_ = false;
    if (cutEdge_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        push();
        if (mesh::loopCut(edit_->mesh, edit_->sel, *cutEdge_).empty()) edit_->undo.pop_back(), note_ = "No quads across that edge to cut";
        else edit_->mode = Mode::Edges, upload(f.ctx), save(f.ctx);
        cutting_ = false;
    }
}

// ---- frame -----------------------------------------------------------------------------------------------

void ModelingMode::toolbar(const ModeFrame& f) {
    overlayHot_ = false;
    ImGui::SetCursorScreenPos({f.origin.x + 8.0f, f.origin.y + 12.0f + ImGui::GetFrameHeight()});
    const auto button = [&](const char* label, bool on, const char* tip) {
        ImGui::PushStyleColor(ImGuiCol_Button, on ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive) : ImVec4(0.08f, 0.08f, 0.1f, 0.75f));
        const bool clicked = ImGui::Button(label);
        ImGui::PopStyleColor();
        overlayHot_ |= ImGui::IsItemHovered();
        ImGui::SetItemTooltip("%s", tip);
        ImGui::SameLine();
        return clicked;
    };
    if (button(edit_ ? "Edit Mesh" : "Object", edit_.has_value(), "Tab: edit the selected mesh / back to objects")) {
        if (edit_) endEdit(f.ctx);
        else beginEdit(f.ctx, f.ctx.selection.primary());
    }
    if (edit_) {
        if (button("Vertex", edit_->mode == Mode::Verts, "1: select vertices")) setSelectMode(Mode::Verts);
        if (button("Edge", edit_->mode == Mode::Edges, "2: select edges")) setSelectMode(Mode::Edges);
        if (button("Face", edit_->mode == Mode::Faces, "3: select faces")) setSelectMode(Mode::Faces);
        if (button("X-Ray", xray_, "Alt+Z: see and select through the mesh")) xray_ = !xray_, viewRevision_ = 0;
        if (!edit_->source.empty() && button("Push to Original", false, "Shift+P: put this edit into the mesh it was copied from")) pushToOriginal(f.ctx);
    }
    if (button("Add", false, "Shift+A: add a shape")) press_ = {f.origin.x + f.size.x * 0.5f, f.origin.y + f.size.y * 0.5f}, ImGui::OpenPopup("##modelingAdd");
    ImGui::NewLine();
}

void ModelingMode::frame(const ModeFrame& f) {
    ctx_ = &f.ctx;
    cam_ = f.camera, origin_ = f.origin, size_ = f.size, snap_ = f.snap;
    EditorContext& ctx = f.ctx;
    if (edit_ && (entity(ctx) == entt::null || !ctx.scene.registry().all_of<MeshRenderer>(entity(ctx)))) {
        edit_.reset(), modal_ = {}; // undone or deleted under us
    }
    refreshView(ctx);
    if (modal_.kind == Modal::None) toolbar(f);

    if (ImGui::BeginPopup("##modelingAdd")) {
        ImGui::TextDisabled(edit_ ? "Add to this mesh" : "Add a mesh");
        for (const std::string_view name : mesh::primitiveNames())
            if (ImGui::MenuItem(std::string(name).c_str())) addShape(f, name, press_);
        ImGui::EndPopup();
    }

    if (modal_.kind != Modal::None) updateModal(f);
    else if (cutting_ && edit_) cutFrame(f);
    else if (f.keys && !ImGui::IsPopupOpen("##modelingAdd") && plain() && pressed(KEY_ESCAPE)) {
        cancelEdit(ctx); // Esc: drop the edit, back to Selection mode
        if (ctx.setMode) ctx.setMode("Selection");
        return;
    } else if (f.keys && !ImGui::IsPopupOpen("##modelingAdd")) {
        if (shift() && pressed(KEY_A)) press_ = mouse();
        edit_ ? editKeys(f) : objectKeys(f);
    }
    if (edit_ && modal_.kind == Modal::None && !cutting_) editMouse(f);
    if (!edit_) return;
    refreshView(ctx);

    // 2D on top: vertices (or face dots), the box being dragged
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Session& s = *edit_;
    if (s.mode == Mode::Verts)
        for (uint32_t v = 0; v < worldVerts_.size(); ++v) {
            if (!visible_[v] || !inFront(worldVerts_[v])) continue;
            const Vector2 p = screen(worldVerts_[v]);
            const float r = s.sel.vert(v) ? 3.5f : 2.5f;
            dl->AddRectFilled({p.x - r, p.y - r}, {p.x + r, p.y + r}, s.sel.vert(v) ? IM_COL32(255, 160, 40, 255) : IM_COL32(15, 15, 18, 255));
        }
    if (s.mode == Mode::Faces)
        for (size_t fi = 0; fi < s.mesh.faces.size(); ++fi) {
            const Vector3 c = Vector3Transform(s.mesh.faceCenter(fi), world(ctx));
            if (!inFront(c)) continue;
            const Vector2 p = screen(c);
            dl->AddCircleFilled({p.x, p.y}, 2.5f, s.sel.face(fi) ? IM_COL32(255, 160, 40, 255) : IM_COL32(15, 15, 18, 200));
        }
    if (box_) {
        const Vector2 m = mouse();
        dl->AddRectFilled({press_.x, press_.y}, {m.x, m.y}, IM_COL32(255, 255, 255, 25));
        dl->AddRect({press_.x, press_.y}, {m.x, m.y}, IM_COL32(255, 255, 255, 160));
    }
}

void ModelingMode::drawWorld(EditorContext& ctx, const Camera3D& cam) {
    if (!edit_) { // object mode: the selected meshes as a light orange wireframe (no boxes)
        const auto& reg = ctx.scene.registry();
        for (const entt::entity e : ctx.selection.all()) {
            const auto* mr = reg.valid(e) ? reg.try_get<MeshRenderer>(e) : nullptr;
            const Model* model = mr ? ctx.scene.assets().get(mr->model) : nullptr;
            if (!model) continue;
            Model m = *model;
            m.transform = MatrixMultiply(model->transform, hierarchy::worldMatrix(reg, e));
            DrawModelWires(m, {0, 0, 0}, 1.0f, Color{255, 160, 40, e == ctx.selection.primary() ? uint8_t{170} : uint8_t{90}});
        }
    }
    if (modal_.kind != Modal::None && modal_.axis >= 0) { // the locked axis through the pivot
        const Vector3 a = Vector3Scale(axisVector(modal_.axis), 1000.0f);
        DrawLine3D(Vector3Subtract(modal_.pivot, a), Vector3Add(modal_.pivot, a), kAxis[modal_.axis]);
    }
    if (!edit_ || worldVerts_.size() != edit_->mesh.verts.size()) return;
    const Session& s = *edit_;
    const auto lift = [&](Vector3 p) { return Vector3Lerp(p, cam.position, 0.003f); }; // over the faces, not into them
    if (xray_) rlDrawRenderBatchActive(), rlDisableDepthTest();
    // selected faces, tinted
    for (size_t t = 0; t + 2 < tris_.size(); t += 3)
        if (s.sel.face(triFace_[t])) DrawTriangle3D(lift(worldVerts_[tris_[t]]), lift(worldVerts_[tris_[t + 1]]), lift(worldVerts_[tris_[t + 2]]), Color{255, 150, 40, 70});
    for (const mesh::Edge e : s.mesh.edges())
        DrawLine3D(lift(worldVerts_[e.a]), lift(worldVerts_[e.b]), s.sel.edgeSelected(e) && s.mode != Mode::Faces ? kSelected : Color{20, 20, 24, 255});
    if (s.mode == Mode::Faces) // a selected face's border
        for (size_t fi = 0; fi < s.mesh.faces.size(); ++fi)
            if (s.sel.face(fi))
                for (size_t i = 0; i < s.mesh.faces[fi].size(); ++i)
                    DrawLine3D(lift(worldVerts_[s.mesh.faces[fi][i]]), lift(worldVerts_[s.mesh.faces[fi][(i + 1) % s.mesh.faces[fi].size()]]), kSelected);
    if (cutting_ && cutEdge_) { // where the loop cut would go: through the middle of each ring quad
        std::vector<mesh::Edge> ring = mesh::edgeRing(s.mesh, *cutEdge_);
        for (const mesh::Face& q : s.mesh.faces) {
            if (q.size() != 4) continue;
            for (int k = 0; k < 2; ++k) {
                const mesh::Edge e0 = mesh::edge(q[k], q[k + 1]), e1 = mesh::edge(q[k + 2], q[(k + 3) % 4]);
                if (std::ranges::binary_search(ring, e0) && std::ranges::binary_search(ring, e1))
                    DrawLine3D(lift(Vector3Lerp(worldVerts_[e0.a], worldVerts_[e0.b], 0.5f)), lift(Vector3Lerp(worldVerts_[e1.a], worldVerts_[e1.b], 0.5f)),
                               Color{255, 230, 60, 255});
            }
        }
    }
    if (xray_) rlDrawRenderBatchActive(), rlEnableDepthTest();
    (void)ctx;
}

std::string ModelingMode::status() const {
    if (modal_.kind != Modal::None) {
        static constexpr const char* kName[]{"", "Move", "Rotate", "Scale", "Inset"};
        std::string line = std::string(kName[modal_.kind]) + ": " + modal_.shown;
        if (!modal_.typed.empty()) line += "  [" + modal_.typed + "]";
        line += modal_.kind == Modal::Inset ? "   Mouse in/out or type (0-1)" : "   X/Y/Z lock an axis (Shift+: the other two), type a number, Ctrl snaps";
        return line + ", Enter/click confirms, Esc/right-click cancels";
    }
    if (cutting_) return "Loop cut: point at an edge, click to cut the ring across it. Esc/right-click cancels";
    std::string line;
    if (!edit_) {
        line = "Modeling: click/drag to select, Tab edit the mesh, G/R/S move/rotate/scale, Shift+A add, Shift+D duplicate, X delete, Ctrl+M material, Esc back to Selection";
    } else {
        static constexpr const char* kSel[]{"Vertex", "Edge", "Face"};
        line = std::string("Edit Mesh (") + kSel[static_cast<int>(edit_->mode)] +
               "): 1/2/3 select, G/R/S, E extrude, I inset, Ctrl+R loop cut, F fill, M merge, X delete, Shift+D duplicate, Ctrl+L linked, "
               "Shift+N normals, Alt+Z x-ray, Tab done, Esc cancel";
        if (!edit_->source.empty()) line += ", Shift+P push to original";
    }
    return note_.empty() ? line : line + "\n" + note_;
}

} // namespace editor
