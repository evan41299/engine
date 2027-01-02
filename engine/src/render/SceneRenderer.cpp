#include <chrono>
#include "engine/gfx/Gfx.hpp"
#include "engine/render/SceneRenderer.hpp"
#include "engine/render/Occlusion.hpp"
#include "engine/anim/Animator.hpp"
#include "engine/render/Pieces.hpp"
#include "engine/render/Clouds.hpp"
#include "engine/scene/SceneSubsystem.hpp"
#include "engine/render/ShaderBuild.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <numeric>


#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/CameraRig.hpp"
#include "engine/scene/CameraLens.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Particles.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

entt::entity playerCameraEntity(const Scene& scene, PlayerId player) {
    const auto& reg = scene.registry();
    for (const entt::entity e : reg.view<const SequenceCamera, const CameraComponent>()) return e; // a sequence's camera cut
    entt::entity best = entt::null;
    int bestRank = 1 << 30;
    for (auto [e, cam] : reg.view<const CameraComponent>().each()) {
        if (!reg.all_of<TransformComponent>(e)) continue;
        const PlayerId owner = hierarchy::ownerOf(reg, e);
        // theirs, then shared, then anyone's; primary first within each; then the oldest entity
        const int rank = (owner == player ? 0 : owner == kAnyPlayer ? 2 : 4) + (cam.primary ? 0 : 1);
        if (rank < bestRank || (rank == bestRank && entt::to_integral(e) < entt::to_integral(best))) best = e, bestRank = rank;
    }
    return best;
}

std::optional<Camera3D> playerCamera(const Scene& scene, PlayerId player, float alpha, float aspect) {
    const auto& reg = scene.registry();
    const entt::entity best = playerCameraEntity(scene, player);
    if (best == entt::null) return std::nullopt;
    const auto pose = hierarchy::worldPose(reg, best, alpha); // a camera attached to a player follows it
    const Camera3D c{pose.position, Vector3Add(pose.position, forwardOf(pose.rotation)),
                     Vector3RotateByQuaternion({0, 1, 0}, pose.rotation), lens::verticalFov(reg.get<CameraComponent>(best), aspect), CAMERA_PERSPECTIVE};
    const auto* shake = reg.try_get<CameraShake>(best);
    return shake ? applyShake(c, shake->trauma, GetTime()) : c;
}

std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha) { return playerCamera(scene, 0, alpha); }

namespace {

/// A model-space box placed by `m`: the world box around it (centre + |matrix| * extent).
void worldBox(const BoundingBox& b, const Matrix& m, Vector3& center, Vector3& extent) {
    const Vector3 c = Vector3Scale(Vector3Add(b.min, b.max), 0.5f), e = Vector3Scale(Vector3Subtract(b.max, b.min), 0.5f);
    center = Vector3Transform(c, m);
    extent = {std::abs(m.m0) * e.x + std::abs(m.m4) * e.y + std::abs(m.m8) * e.z, std::abs(m.m1) * e.x + std::abs(m.m5) * e.y + std::abs(m.m9) * e.z,
              std::abs(m.m2) * e.x + std::abs(m.m6) * e.y + std::abs(m.m10) * e.z};
}

using Frustum = std::array<std::array<float, 4>, 6>;

/// The six planes of a view-projection (clip = vp * p: inside when -w <= x, y, z <= w).
Frustum frustumOf(const Matrix& vp) {
    const std::array<float, 4> r0{vp.m0, vp.m4, vp.m8, vp.m12}, r1{vp.m1, vp.m5, vp.m9, vp.m13}, r2{vp.m2, vp.m6, vp.m10, vp.m14},
        r3{vp.m3, vp.m7, vp.m11, vp.m15};
    Frustum planes{};
    for (size_t i = 0; i < 4; ++i) {
        planes[0][i] = r3[i] + r0[i], planes[1][i] = r3[i] - r0[i];
        planes[2][i] = r3[i] + r1[i], planes[3][i] = r3[i] - r1[i];
        planes[4][i] = r3[i] + r2[i], planes[5][i] = r3[i] - r2[i];
    }
    return planes;
}

/// Is the box (centre, half extent) at least partly inside?
bool inside(const Frustum& planes, Vector3 c, Vector3 e) {
    for (const auto& p : planes)
        if (p[0] * c.x + p[1] * c.y + p[2] * c.z + p[3] + std::abs(p[0]) * e.x + std::abs(p[1]) * e.y + std::abs(p[2]) * e.z < 0) return false;
    return true;
}

/// Planes within a few cm and a fraction of a degree are one reflection.
int64_t planeKey(const Plane& p) {
    const auto q = [](float v, float k) { return static_cast<int64_t>(std::lround(v * k)) & 0xFFFF; };
    return q(p.n.x, 500) | q(p.n.y, 500) << 16 | q(p.n.z, 500) << 32 | q(p.d, 20) << 48;
}

constexpr int kReflectionHdr = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, kReflectionLdr = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;

} // namespace

SceneRenderer::~SceneRenderer() {
    for (RenderTexture2D& t : reflectionTargets_) freeTarget(t);
    if (depthShader_.id) gfx::unloadProgram(depthShader_);
    if (depthMaterial_.maps) MemFree(depthMaterial_.maps);
    if (depthInstancedShader_.id) gfx::unloadProgram(depthInstancedShader_);
    if (depthInstancedMaterial_.maps) MemFree(depthInstancedMaterial_.maps);
    if (depthPiecesShader_.id) gfx::unloadProgram(depthPiecesShader_);
    if (depthPiecesMaterial_.maps) MemFree(depthPiecesMaterial_.maps);
}

void SceneRenderer::drawDepth() {
    if (!depthTried_) {
        ENG_PROFILE("Depth Shader Compile");
        depthTried_ = true;
        const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
        const auto vs = shader::preprocess("engine:shaders/depth.vs", read, shader::native());
        const auto fs = shader::preprocess("engine:shaders/depth.fs", read, shader::native());
        // The variants differ in their vertex side only (include/instancing.glsl): define = "" is the plain one.
        const auto load = [&](const char* define) {
            if (!vs.problems.empty() || !fs.problems.empty()) return Shader{};
            const Shader s = *define ? gfx::loadProgram(withDefine(vs.code, define).c_str(), withDefine(fs.code, define).c_str(), shader::bindings(vs, fs))
                                     : gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
            if (!s.id || gfx::isDefault(s)) return Shader{};
            // Drivers finish compiling at the first draw (Intel's Windows GL hung there once): do that
            // draw now, into the G-buffer it will draw to, inside a zone that names the variant.
            ENG_PROFILE_DYNAMIC(*define ? TextFormat("Depth Shader First Draw (%s)", define) : "Depth Shader First Draw");
            warmUp(s);
            return s;
        };
        depthShader_ = load("");
        if (!depthShader_.id) TraceLog(LOG_WARNING, "RENDER: no depth prepass shader (content/shaders/depth.vs/.fs): drawing without one");
        else depthInstancedShader_ = load("INSTANCED"), depthPiecesShader_ = load("PIECES");
        using Slot = std::pair<Material*, Shader>;
        for (const auto& [m, s] : {Slot{&depthMaterial_, depthShader_}, Slot{&depthInstancedMaterial_, depthInstancedShader_}, Slot{&depthPiecesMaterial_, depthPiecesShader_}})
            *m = LoadMaterialDefault(), m->shader = s;
    }
    if (!depthShader_.id) return;
    ENG_PROFILE("Depth Draws"); // the first draw is where a driver really compiles the shader
    drawBatches(true, nullptr);
    gfx::flush();
}

void SceneRenderer::buildBatches() {
    ENG_PROFILE("Build Batches");
    batches_.clear();
    instances_.clear();
    const bool on = instancing_.enabled;
    const uint32_t minBatch = static_cast<uint32_t>(std::max(instancing_.minBatch, 2));
    // Draws are sorted by material, then model: identical (LOD mesh, material) pairs are neighbours
    // (invisible ones in between are skipped). A planar reflector's mesh draws alone (its own mirror).
    const auto joins = [&](const Draw& a, const Draw& b) {
        return a.model == b.model && a.reflector < 0 && b.reflector < 0 && !a.particles && !b.particles && a.pieces.empty() && b.pieces.empty() &&
               a.renderer->material == b.renderer->material;
    };
    for (uint32_t i = 0; i < draws_.size();) {
        if (!draws_[i].visible) {
            ++i;
            continue;
        }
        if (const Draw& d = draws_[i]; d.particles) { // its own instances, always one instanced draw
            if (materials_.instanceable(d.renderer->material)) {
                const auto& cards = *d.particles;
                batches_.push_back({i, instances_.size(), static_cast<uint32_t>(cards.size()), true});
                if (materials_.blend(d.renderer->material) == shader::Blend::Alpha) { // see-through: farthest first
                    run_.resize(cards.size());
                    std::iota(run_.begin(), run_.end(), 0u);
                    const auto dist = [&](uint32_t k) {
                        const float* m = cards[k].model;
                        return Vector3DistanceSqr(eye_, {m[12], m[13], m[14]});
                    };
                    std::ranges::sort(run_, std::greater<>{}, dist);
                    for (const uint32_t k : run_) instances_.add(cards[k]);
                } else {
                    for (const Instance& c : cards) instances_.add(c);
                }
            }
            ++i;
            continue;
        }
        run_.assign(1, i);
        uint32_t j = i + 1;
        for (; on && j < draws_.size(); ++j) {
            if (!draws_[j].visible) continue;
            if (!joins(draws_[i], draws_[j])) break;
            run_.push_back(j);
        }
        if (!on) j = i + 1;
        // Every mesh whose material has an instanced variant goes in the instance buffer, so a draw costs
        // one call and no uniforms. A group of at least Minimum Group is one call; smaller ones are a call each.
        if (on && draws_[i].pieces.empty() && materials_.instanceable(draws_[i].renderer->material)) { // (a pieces draw is its own)
            const bool group = run_.size() >= minBatch;
            if (group) batches_.push_back({i, instances_.size(), static_cast<uint32_t>(run_.size()), true});
            for (const uint32_t k : run_) {
                const Draw& d = draws_[k];
                if (!group) batches_.push_back({k, instances_.size(), 1, true});
                instances_.add(Instance::make(d.transform, d.renderer->tint, d.lodFade, d.lod));
            }
        } else {
            for (const uint32_t k : run_) batches_.push_back({k});
        }
        i = j;
    }
    // Blended materials draw after every solid mesh (they don't write depth: a solid mesh drawn later
    // would cover them even where it's behind).
    const std::string* last = nullptr;
    shader::Blend blend = shader::Blend::Opaque;
    for (Batch& b : batches_) {
        const std::string& m = draws_[b.draw].renderer->material;
        if (!last || *last != m) last = &m, blend = materials_.blend(m);
        b.blend = blend;
    }
    std::ranges::stable_partition(batches_, [](const Batch& b) { return b.blend == shader::Blend::Opaque; });
    instances_.upload();
}

void SceneRenderer::drawBatches(bool depthOnly, RenderStats* stats) {
    const std::string* last = nullptr;
    bool opaque = true;
    shader::Blend blend = shader::Blend::Opaque;
    const auto setBlend = [&](shader::Blend want) {
        if (want == blend) return;
        gfx::flush();
        gfx::setBlend(want == shader::Blend::Additive ? gfx::Blend::Additive : gfx::Blend::Alpha);
        if (want == shader::Blend::Opaque) gfx::setDepthWrite(true);
        else gfx::setDepthWrite(false);
        blend = want;
    };
    // Two-sided materials (MasterLit's Two Sided): back faces too, in both passes.
    const std::string* sidedFor = nullptr;
    bool culling = true;
    const auto setSides = [&](const std::string& material) {
        if (sidedFor && *sidedFor == material) return;
        sidedFor = &material;
        if (const bool want = !materials_.twoSided(material); want != culling) {
            gfx::flush();
            want ? gfx::setCulling(true) : gfx::setCulling(false);
            culling = want;
        }
    };
    int fadeLoc = -1;
    float fade = 0.0f;
    if (depthOnly && (fadeLoc = gfx::uniformLocation(depthShader_, "lodFade")) >= 0) gfx::setUniform(depthShader_, fadeLoc, &fade, gfx::Uniform::Float);
    // The G-buffer keeps each material's roughness / metal (screen-space reflections read them).
    const std::array<std::pair<Shader, int>, 2> surfaceLocs{std::pair{depthShader_, depthOnly ? gfx::uniformLocation(depthShader_, "surface") : -1},
                                                            std::pair{depthInstancedShader_, depthOnly && depthInstancedShader_.id ? gfx::uniformLocation(depthInstancedShader_, "surface") : -1}};
    // Packed batches (from the instance buffer) of one material are a run: the material is bound once, then
    // each batch is a single call. Anything that changes state (blend, sides, uniforms) ends the run first.
    const std::string* runMaterial = nullptr;
    const ReflectionFrame* runMirror = nullptr;
    const auto endRun = [&] {
        if (instances_.inRun()) instances_.endRun();
        runMaterial = nullptr;
    };
    for (const Batch& b : batches_) {
        const Draw& d = draws_[b.draw];
        const Model& m = *d.model;
        if (depthOnly) { // opaque materials only (discarding ones would punch holes the lit pass can't fill)
            if (!last || *last != d.renderer->material) {
                endRun();
                last = &d.renderer->material, opaque = materials_.opaque(*last);
                if (opaque) {
                    const Vector2 surface = materials_.reflectivity(*last);
                    for (const auto& [shader, loc] : surfaceLocs)
                        if (loc >= 0) gfx::setUniform(shader, loc, &surface, gfx::Uniform::Vec2);
                }
            }
            if (!opaque) continue;
            if (b.instanced && depthInstancedShader_.id) {
                if (!instances_.inRun()) setSides(d.renderer->material), instances_.beginRun(depthInstancedMaterial_);
                for (int i = 0; i < m.meshCount; ++i) instances_.drawRange(m.meshes[i], b.first, b.count);
                continue;
            }
            endRun();
            setSides(d.renderer->material);
            if (!d.pieces.empty()) {
                if (depthPiecesShader_.id) drawPieces(m, depthPiecesMaterial_, d.transform, d.pieceBase);
                continue;
            }
            const auto one = [&](const Matrix& transform, float f) {
                if (fadeLoc >= 0 && f != fade) { // the same pixels the lit pass will keep
                    fade = f;
                    gfx::flush();
                    gfx::setUniform(depthShader_, fadeLoc, &fade, gfx::Uniform::Float);
                }
                for (int i = 0; i < m.meshCount; ++i) gfx::drawMesh(m.meshes[i], depthMaterial_, transform);
            };
            if (!b.instanced) one(d.transform, d.lodFade);
            else // no instanced depth shader: one by one, the same pixels
                for (const Instance& in : instances_.items().subspan(b.first, b.count)) one(in.matrix(), in.data[0]);
            continue;
        }
        const ReflectionFrame* mirror = d.reflector >= 0 && reflections_[static_cast<size_t>(d.reflector)].frame.active()
                                            ? &reflections_[static_cast<size_t>(d.reflector)].frame
                                            : nullptr;
        if (b.instanced) {
            if (!runMaterial || *runMaterial != d.renderer->material || runMirror != mirror) {
                endRun();
                setBlend(b.blend);
                setSides(d.renderer->material);
                materials_.setReflection(mirror);
                materials_.setLodFade(0.0f); // instances carry their own (and their LOD level)
                instances_.beginRun(materials_.bind(d.renderer->material, d.renderer->tint, true));
                runMaterial = &d.renderer->material, runMirror = mirror;
            }
            for (int i = 0; i < m.meshCount; ++i) instances_.drawRange(m.meshes[i], b.first, b.count);
        } else {
            endRun();
            setBlend(b.blend);
            setSides(d.renderer->material);
            materials_.setReflection(mirror);
            materials_.setLodFade(d.lodFade);
            if (view_.mode == ViewMode::LodColoration) materials_.setLodLevel(static_cast<float>(d.lod));
            if (!d.pieces.empty()) drawPieces(m, materials_.bindPieces(d.renderer->material, d.renderer->tint), d.transform, d.pieceBase);
            else {
                const Material& material = materials_.bind(d.renderer->material, d.renderer->tint, false);
                for (int i = 0; i < m.meshCount; ++i) gfx::drawMesh(m.meshes[i], material, d.transform);
            }
        }
        stats->drawCalls += static_cast<uint32_t>(m.meshCount);
        if (b.instanced && (b.count > 1 || d.particles))
            stats->instancedDrawCalls += static_cast<uint32_t>(m.meshCount), stats->instances += b.count * static_cast<uint32_t>(m.meshCount);
    }
    endRun();
    if (!depthOnly) materials_.setLodFade(0.0f), setBlend(shader::Blend::Opaque);
    if (!culling) gfx::flush(), gfx::setCulling(true);
}

void SceneRenderer::depthOnlyPrepass() { // depth only, into the target draw() is drawing to
    ENG_PROFILE_GPU("Depth Prepass");
    materials_.uploadFrame(); // depth.vs reads it (Retro Precision's snapping, as lit.vs)
    pieces_.bind();
    gfx::setColorWrite(false, false, false, false);
    drawDepth();
    gfx::setColorWrite(true, true, true, true);
}

void SceneRenderer::drawPrepass(const Camera3D& view) {
    (void)view;
    prepassView_ = gfx::viewMatrix(); // what BeginMode3D(view) set: positions rebuilt from depth must match exactly
    prepassProjection_ = gfx::projectionMatrix();
    gfx::setBlending(false); // the G-buffer holds data (normal, depth in alpha): raylib's default alpha blending would mix it
    materials_.uploadFrame(); // depth.vs reads it (Retro Precision's snapping, as lit.vs)
    drawDepth();
    gfx::setBlending(true);
    prepassDone_ = true;
}

void SceneRenderer::setLighting(const LightingSettings& lighting) {
    lighting_ = lighting;
    if (lighting_.method != Illumination::CascadedShadows) shadows_.release(); // give the atlas back
    gi_.configure(lighting_.gi);
}

void SceneRenderer::prepare(const Scene& scene, float alpha, const Camera3D& view, float aspect, int height) {
    const auto& reg = scene.registry();
    const auto& assets = scene.assets();
    // Lighting first: when the sky drives the light, materials (and shadows) follow its sun/moon.
    const WorldSettings& world = scene.world();
    env_ = world.environment;
    skyState_.reset();
    if (world.sky.enabled) {
        skyState_ = evaluateSky(world.sky, scene.skyClock());
        skyState_->overcast = cloudOvercast(world.clouds);
        if (world.sky.drivesLight) env_ = skyEnvironment(env_, *skyState_, world.sky);
    }
    // An overcast (the volumetric clouds', or the sky's painted Cloud Cover when they're off) dims the sun itself: direct
    // light on everything (the tops of buildings too), its shadows, specular and the light it bounces; the lower the sun
    // the more cloud it crosses: no red sunset on the walls under a full deck. The cloud shadow map adds the local breaks.
    const float overcast = world.clouds.enabled ? cloudOvercast(world.clouds) : world.sky.enabled ? paintedOvercast(world.sky.cloudCover) : 0.0f;
    sunThrough_ = sunThroughOvercast(overcast, Vector3Normalize(Vector3Negate(env_.lightDir)).y);
    env_.lightIntensity *= sunThrough_;
    if (!view_.fog) env_.fogDensity = 0.0f;

    ENG_PROFILE("Collect Draws");
    if (assets.modelRevision() != boundsRevision_) bounds_.clear(), boundsRevision_ = assets.modelRevision(); // a mesh was edited
    // Load what particles draw with before taking any Model pointers: loading can move the others.
    if (!quad_) quad_ = materials_.assets().model("builtin:quad");
    draws_.clear();
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive, Hidden>).each())
        if (const Model* src = assets.get(mr.model);
            src && (mr.isStatic ? view_.staticMeshes : view_.movableMeshes) && (mr.visibleTo != Visibility::Debug || view_.debugMeshes)) { // Show flags
            Draw& d = draws_.emplace_back(Draw{&mr, src, meshMatrix(*src, mr, hierarchy::worldMatrix(reg, e, alpha)), true, e});
            d.base = src;
            if (const SkinPose* pose = reg.try_get<SkinPose>(e); pose && !pose->palette.empty() && src->meshCount > 0 && src->meshes[0].boneIds) {
                d.pieces = pose->palette, d.skinned = true; // skinned on the GPU (the PIECES variants), one draw a mesh
                auto [it, fresh] = bounds_.try_emplace(src);
                if (fresh) it->second = meshBounds(*src);
                BoundingBox b{Vector3Min(it->second.min, pose->min), Vector3Max(it->second.max, pose->max)}; // rest mesh and posed joints...
                const float pad = 0.15f * Vector3Distance(b.min, b.max);                                        // ...plus flesh around them
                b = {Vector3SubtractValue(b.min, pad), Vector3AddValue(b.max, pad)};
                worldBox(b, d.transform, d.center, d.extent);
                d.ownBounds = true;
            }
        }
    // Plugins' draws that aren't entities (terrain tiles): as this view needs them.
    extraDraws_.clear();
    DrawRequest request{view.position, view_.staticMeshes, view_.movableMeshes, alpha};
    if (height > 0 && view.projection == CAMERA_PERSPECTIVE) request.pixelAngle = view.fovy * DEG2RAD / static_cast<float>(height);
    for (const auto& sub : scene.subsystems()) sub->collectDraws(request, extraDraws_);
    if (engineDraws_) extraDraws_.insert(extraDraws_.end(), engineDraws_->begin(), engineDraws_->end());
    const Model* quadModel = assets.get(quad_);
    for (const SubsystemDraw& x : extraDraws_) {
        if (x.particles ? !view_.movableMeshes || !quadModel || x.particles->empty() : !x.pieces.empty() ? !view_.movableMeshes : !view_.staticMeshes)
            continue; // Show flags
        Draw& d = draws_.emplace_back(Draw{x.renderer, x.particles ? quadModel : x.model, x.particles ? MatrixIdentity() : x.transform});
        d.particles = x.particles;
        d.pieces = x.pieces;
        d.shadowOnly = x.shadowOnly, d.noShadow = x.noShadow, d.shadowCascades = x.shadowCascades;
        d.base = d.model;
        d.center = x.center, d.extent = x.extent;
        d.ownBounds = true;
        d.revision = x.revision;
    }
    // Particle emitters: one draw each, with their own bounds (Particles.hpp built their cards).
    if (const Model* quad = assets.get(quad_); quad && view_.movableMeshes)
        for (auto [e, ps] : reg.view<const ParticleState>(entt::exclude<Inactive, Hidden>).each())
            if (!ps.instances.empty()) {
                Draw& d = draws_.emplace_back(Draw{&ps.renderer, quad, MatrixIdentity(), true, e});
                d.base = quad;
                d.center = Vector3Scale(Vector3Add(ps.boundsMin, ps.boundsMax), 0.5f);
                d.extent = Vector3Scale(Vector3Subtract(ps.boundsMax, ps.boundsMin), 0.5f);
                d.ownBounds = true;
                d.particles = &ps.instances;
            }
    eye_ = view.position;
    // Frustum culling: a mesh whose world box is outside any plane of the view isn't drawn (or prepassed).
    {
        const Frustum planes = frustumOf(MatrixMultiply(MatrixLookAt(view.position, view.target, view.up),
                                                        MatrixPerspective(view.fovy * DEG2RAD, aspect, gfx::clipNear(), gfx::clipFar())));
        culled_ = 0;
        for (Draw& d : draws_) {
            if (d.ownBounds) {
                d.visible = !d.shadowOnly && inside(planes, d.center, d.extent);
                culled_ += d.visible || d.shadowOnly ? 0 : 1;
                continue;
            }
            auto [it, fresh] = bounds_.try_emplace(d.base);
            if (fresh) it->second = meshBounds(*d.base);
            worldBox(it->second, d.transform, d.center, d.extent);
            d.visible = inside(planes, d.center, d.extent);
            culled_ += d.visible ? 0 : 1;
        }
    }
    // Occlusion culling: in the view but behind what was drawn a frame or two ago (Occlusion.hpp). Still a caster.
    occluded_ = 0;
    if (occlusion_ && occlusion_->ready())
        for (Draw& d : draws_)
            if (d.visible && occlusion_->hidden(d.center, d.extent)) d.visible = false, ++occluded_;
    // Per-player visibility (split screen): hidden like culled meshes, so they still cast shadows.
    // Mirrors show the viewer's world: their own "others only" body too, nobody else's "owner only" things.
    if (viewer_ != kAnyPlayer)
        for (Draw& d : draws_) {
            if (d.renderer->visibleTo == Visibility::Everyone || d.renderer->visibleTo == Visibility::Debug) continue;
            if (d.entity == entt::null) continue;
            const bool mine = hierarchy::ownerOf(reg, d.entity) == viewer_;
            d.inMirrors = d.renderer->visibleTo == Visibility::Others || mine;
            if (d.visible) d.visible = d.renderer->visibleTo == Visibility::Owner ? mine : !mine;
        }
    selectLods(scene, view);
    // Grouped by material so each instance's parameters are uploaded once per frame.
    // Then by mesh: identical ones side by side, for instancing (buildBatches).
    std::ranges::sort(draws_, [](const Draw& a, const Draw& b) {
        if (const int c = a.renderer->material.compare(b.renderer->material)) return c < 0;
        return std::less<>{}(a.model, b.model);
    });
    collectReflectors(scene, view);
    buildBatches();

    // Global illumination: takes the probes re-lit during the last frame, starts the next round on the workers.
    static const std::vector<PointLight> kNone;
    const std::vector<PointLight>& glow = lighting_.emitters.enabled ? emitters_.collect(scene, lighting_.emitters.range) : kNone;
    if (!borrowedGI_) // a view borrowing another's GI reads what that view updated this frame
        gi_.update(scene, env_, skyState_ ? &*skyState_ : nullptr, world.sky, giFocus_.value_or(view.position), glow, lighting_.emitters.range);
    pickPointLights(glow, view.position, pointLights_);

    // Every pieces draw's matrices, in one texture for every pass (shadows, prepass, the view, reflections).
    pieces_.clear();
    for (Draw& d : draws_)
        if (!d.pieces.empty()) d.pieceBase = pieces_.add(d.pieces) | (d.skinned ? kSkinnedBase : 0);
    pieces_.upload();
    pieces_.bind();

    shadowed_ = false;
    blobs_.count = 0;
    switch (lighting_.method) {
    case Illumination::None: break;
    case Illumination::BlobShadows:
        if (env_.lightIntensity > 0.0f) gatherBlobs(view);
        break;
    case Illumination::CascadedShadows: {
        if (env_.lightIntensity <= 0.0f) break; // nothing to block
        ENG_PROFILE_GPU("Shadow Maps");
        casters_.clear();
        for (const Draw& d : draws_) // a level coarser than the view's (shadows are softer than surfaces); the far map: the coarsest
            if (d.renderer->castShadow && !d.noShadow && !d.fadingOut && d.renderer->visibleTo != Visibility::Debug) {
                ShadowRenderer::Caster& c = casters_.emplace_back(ShadowRenderer::Caster{d.coarse(), d.transform, d.renderer->isStatic, d.coarse(true)});
                c.pieceBase = d.pieceBase, c.cascades = d.shadowCascades;
                if (d.ownBounds) { // its sphere in model space (Shadows places it with the transform, radius times its largest scale)
                    const Matrix& t = d.transform;
                    const float smallest = std::sqrt(std::min({t.m0 * t.m0 + t.m1 * t.m1 + t.m2 * t.m2, t.m4 * t.m4 + t.m5 * t.m5 + t.m6 * t.m6,
                                                               t.m8 * t.m8 + t.m9 * t.m9 + t.m10 * t.m10}));
                    const Vector3 mid = Vector3Transform(d.center, MatrixInvert(t));
                    c.sphere = {mid.x, mid.y, mid.z, Vector3Length(d.extent) / std::max(smallest, 1e-4f)};
                    c.revision = d.revision;
                }
                if (materials_.movesVertices(d.renderer->material)) c.material = d.renderer->material;
            }
        if (weather_.active()) materials_.setWeather(weather_); // this frame's maps (the snow's tracks) for vertex sections in the shadow pass
        const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
        const ShadowRenderer::DepthMaterials depth = [this](std::string_view key) { return materials_.bindDepth(key); };
        shadowed_ = shadows_.render(casters_, view, aspect, env_.lightDir, lighting_.shadows, read, depth).count > 0;
        break;
    }
    }
}

void SceneRenderer::selectLods(const Scene& scene, const Camera3D& view) {
    lodFading_ = 0;
    lodLevels_.fill(0);
    if (!lod_.enabled) {
        for (const Draw& d : draws_) lodLevels_[0] += d.visible ? 1 : 0;
        return;
    }
    ENG_PROFILE("Select LODs");
    // Wall clock, not GetTime(): that needs a window, and fades must also run in tools and tests.
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float dt = lodClock_ < 0.0 ? 0.0f : static_cast<float>(std::clamp(now - lodClock_, 0.0, 0.1));
    lodClock_ = now;
    ++lodFrame_;
    const auto& assets = scene.assets();
    const size_t count = draws_.size();
    for (size_t i = 0; i < count; ++i) {
        Draw& d = draws_[i];
        if (d.particles || !d.pieces.empty()) { // no LOD levels
            lodLevels_[0] += d.visible ? 1 : 0;
            continue;
        }
        const LodChain& chain = assets.lods(d.renderer->model);
        d.chain = &chain;
        if (chain.count() <= 1) {
            lodLevels_[0] += d.visible ? 1 : 0;
            continue;
        }
        // Errors are in model units: through the object's scale, then onto the screen at its distance.
        const Matrix& m = d.transform;
        const float scale = std::sqrt(std::max({m.m0 * m.m0 + m.m1 * m.m1 + m.m2 * m.m2, m.m4 * m.m4 + m.m5 * m.m5 + m.m6 * m.m6,
                                                m.m8 * m.m8 + m.m9 * m.m9 + m.m10 * m.m10}));
        const float radius = Vector3Length(d.extent);
        const float dist = std::max(Vector3Distance(view.position, d.center) - radius, 0.0f); // nearest point of its bounds
        const float ppu = pixelsPerUnit(dist, view.fovy, static_cast<float>(viewHeight_)) * scale;
        // Its own fade state: entities by id; plugins' draws (terrain tiles: no entity) by their mesh, not all sharing one
        // (which kept them cross-fading for ever as each wanted another level).
        const uint64_t key = d.entity != entt::null ? static_cast<uint64_t>(entt::to_integral(d.entity)) : (1ull << 63) | reinterpret_cast<uintptr_t>(d.base);
        LodState& st = lodState_[key];
        st.seen = lodFrame_;
        const int want = pickLod(chain.errors, ppu, lod_.pixelError, st.level);
        if (st.level < 0) {
            st.level = want, st.t = 1.0f; // first sight: no fade
        } else if (want != st.level) {
            st.from = st.level, st.level = want;
            st.t = lod_.fade > 0.0f && d.visible ? 0.0f : 1.0f; // off screen: just switch
        }
        if (st.t < 1.0f) st.t = std::min(1.0f, st.t + dt / std::max(lod_.fade, 1e-3f));
        d.lod = st.level;
        d.model = &chain.level(st.level);
        lodLevels_[static_cast<size_t>(std::min(st.level, 7))] += d.visible ? 1 : 0;
        if (st.t < 1.0f && d.visible) { // both levels, each keeping its half of the dither
            d.lodFade = lodFadeIn(st.t);
            Draw out = d;
            out.model = &chain.level(st.from);
            out.lod = st.from;
            out.lodFade = lodFadeOut(st.t);
            out.fadingOut = true;
            draws_.push_back(out); // d is a reference into draws_: not used past here
            ++lodFading_;
        }
    }
    if (lodFrame_ % 256 == 0) std::erase_if(lodState_, [&](const auto& kv) { return lodFrame_ - kv.second.seen > 256; }); // gone entities
}

void SceneRenderer::gatherBlobs(const Camera3D& view) {
    const BlobShadowSettings& bs = lighting_.blobs;
    const float fade = blobSunFade(env_.lightDir);
    if (fade <= 0.0f || bs.opacity <= 0.0f) return;
    // One blob per mesh with Cast Shadow on, moving or Static, nearest first. Overlapping blobs don't
    // stack in the shader (the darkest wins), so an object made of several meshes isn't extra dark.
    std::vector<std::pair<float, BoundingBox>> near;
    for (const Draw& d : draws_) {
        if (!d.renderer->castShadow || d.noShadow || d.shadowOnly || d.fadingOut || d.renderer->visibleTo == Visibility::Debug || std::max(d.extent.x, d.extent.z) * 2.0f > bs.maxSize || d.extent.y <= 0.0f) continue;
        const BoundingBox box{Vector3Subtract(d.center, d.extent), Vector3Add(d.center, d.extent)};
        const float dist = Vector3Distance(view.position, Vector3Clamp(view.position, box.min, box.max));
        if (dist <= bs.distance) near.emplace_back(dist, box);
    }
    const int n = std::min({static_cast<int>(near.size()), std::max(bs.maxCasters, 0), kMaxBlobs});
    std::ranges::partial_sort(near, near.begin() + n, {}, &std::pair<float, BoundingBox>::first);
    const float footprint = std::max(bs.size, 0.1f);
    for (int i = 0; i < n; ++i) {
        const BoundingBox& b = near[static_cast<size_t>(i)].second;
        const Vector3 c = Vector3Scale(Vector3Add(b.min, b.max), 0.5f), half = Vector3Scale(Vector3Subtract(b.max, b.min), 0.5f);
        blobs_.centers[static_cast<size_t>(i)] = {c.x, c.y, c.z, 0.0f};
        blobs_.sizes[static_cast<size_t>(i)] = {std::max(half.x * footprint, 0.05f), std::max(half.y, 0.05f), std::max(half.z * footprint, 0.05f), b.min.y};
    }
    blobs_.count = n;
    blobs_.params = {Clamp(bs.opacity, 0.0f, 1.0f) * fade, Clamp(bs.softness, 0.01f, 1.0f), Clamp(bs.ambient, 0.0f, 1.0f), 0.0f};
    blobs_.dir = blobDirection(env_.lightDir, Clamp(bs.direction, 0.0f, 0.95f));
}

void SceneRenderer::collectReflectors(const Scene& scene, const Camera3D& view) {
    reflections_.clear();
    if (!lighting_.reflections.enabled) return;
    const auto& reg = scene.registry();
    for (Draw& d : draws_) {
        const auto* pr = d.fadingOut ? nullptr : (d.entity == entt::null ? nullptr : reg.try_get<PlanarReflection>(d.entity));
        if (!pr) continue;
        // The mesh's top (local +Y at the top of its bounds), and +Y through the world matrix: y = z x x.
        const BoundingBox& b = bounds_[d.base];
        const Matrix& m = d.transform;
        const Vector3 top = Vector3Transform({(b.min.x + b.max.x) * 0.5f, b.max.y, (b.min.z + b.max.z) * 0.5f}, m);
        const Vector3 n = Vector3Normalize(Vector3CrossProduct({m.m8, m.m9, m.m10}, {m.m0, m.m1, m.m2}));
        const Plane plane{n, -Vector3DotProduct(n, top)};
        const BoundingBox box{Vector3Subtract(d.center, d.extent), Vector3Add(d.center, d.extent)};
        auto it = std::ranges::find_if(reflections_, [&](const Reflection& r) { return r.plane.same(plane); });
        if (it == reflections_.end()) {
            Reflection& r = reflections_.emplace_back();
            r.plane = plane, r.box = box, r.strength = pr->strength, r.distortion = pr->distortion;
            it = reflections_.end() - 1;
        } else {
            it->box = {Vector3Min(it->box.min, box.min), Vector3Max(it->box.max, box.max)};
        }
        it->onScreen |= d.visible;
        d.reflector = static_cast<int>(it - reflections_.begin());
    }
    for (Reflection& r : reflections_)
        r.distance = Vector3Distance(view.position, Vector3Clamp(view.position, r.box.min, r.box.max));
}

void SceneRenderer::renderReflections(const Scene& scene, const Camera3D& view, int w, int h) {
    reflectionDraws_ = reflectionCount_ = 0;
    pieces_.bind();
    const ReflectionSettings& rs = lighting_.reflections;
    if (!rs.enabled || reflections_.empty()) {
        if (!rs.enabled)
            for (RenderTexture2D& t : reflectionTargets_) freeTarget(t);
        if (!rs.enabled) reflectionTargets_.clear(), reflectionLevels_.clear();
        return;
    }
    ENG_PROFILE_GPU("Planar Reflections");
    std::vector<size_t> order(reflections_.size()); // nearest first
    std::iota(order.begin(), order.end(), size_t{0});
    std::ranges::sort(order, {}, [&](size_t i) { return reflections_[i].distance; });
    std::unordered_map<int64_t, int> levels;
    size_t used = 0;
    for (const size_t i : order) {
        Reflection& r = reflections_[i];
        if (used >= static_cast<size_t>(std::max(rs.maxPlanes, 0))) break;
        if (r.distance > rs.distance || !r.onScreen || r.plane.distance(view.position) < 0.01f) continue; // far, unseen, or we're under it
        const int64_t key = planeKey(r.plane);
        const auto prev = reflectionLevels_.find(key);
        const int level = reflectionLevel(r.distance, rs.fullDistance, prev == reflectionLevels_.end() ? -1 : prev->second);
        levels[key] = level;
        const float scale = std::clamp(rs.resolution, 0.05f, 2.0f) / static_cast<float>(1 << level);
        const int tw = std::max(16, static_cast<int>(static_cast<float>(w) * scale)), th = std::max(16, static_cast<int>(static_cast<float>(h) * scale));
        if (reflectionTargets_.size() <= used) reflectionTargets_.emplace_back();
        RenderTexture2D& t = reflectionTargets_[used];
        if (t.texture.width != tw || t.texture.height != th) {
            freeTarget(t);
            t = makeTarget(tw, th, kReflectionHdr, true);
            if (!t.id) t = makeTarget(tw, th, kReflectionLdr, true); // no float targets: clamped, but still a reflection
            if (!t.id) break;
            gfx::setMinFilterMipmapped(t.texture.id); // blur = a higher mip
        }
        drawReflection(scene, view, i, t);
        const int mips = gfx::generateMipmaps(t.texture.id, tw, th, t.texture.format); // every frame: quietly
        t.texture.mipmaps = mips;
        r.frame.texture = t.texture.id;
        r.frame.maxLod = static_cast<float>(std::max(mips - 1, 0));
        r.frame.blurDistance = rs.blur > 0.0f ? rs.fullDistance / rs.blur : 0.0f;
        r.frame.fadeEnd = rs.distance;
        r.width = tw, r.height = th;
        ++used;
        ++reflectionCount_;
    }
    reflectionLevels_ = std::move(levels);
    while (reflectionTargets_.size() > static_cast<size_t>(std::max(rs.maxPlanes, 0))) { // the budget went down
        freeTarget(reflectionTargets_.back());
        reflectionTargets_.pop_back();
    }
}

void SceneRenderer::drawReflection(const Scene& scene, const Camera3D& view, size_t index, RenderTexture2D& target) {
    Reflection& r = reflections_[index];
    const Camera3D mirror = mirrorCamera(view, r.plane);
    const float aspect = static_cast<float>(target.texture.width) / static_cast<float>(target.texture.height);
    const Matrix v = MatrixLookAt(mirror.position, mirror.target, mirror.up);
    const Matrix p = MatrixPerspective(view.fovy * DEG2RAD, aspect, gfx::clipNear(), gfx::clipFar());
    // Cut everything under the surface (a hair below it, so what stands on it keeps its feet).
    const Matrix oblique = obliqueProjection(p, planeInView({r.plane.n, r.plane.d + 0.02f}, v));
    const Frustum planes = frustumOf(MatrixMultiply(v, p));

    releaseEngineTextureUnits();
    BeginTextureMode(target);
    const Color bg = scene.world().background; // linear, like the HDR scene target's clear
    const auto lin = [](unsigned char c) { return static_cast<unsigned char>(material::toLinear(c / 255.0f) * 255.0f + 0.5f); };
    ClearBackground({lin(bg.r), lin(bg.g), lin(bg.b), 255});
    BeginMode3D(mirror);
    const float now = static_cast<float>(GetTime());
    if (skyState_) sky_.draw(mirror, scene.world().sky, *skyState_, env_.exposure, now, true);
    gfx::flush();
    gfx::setProjectionMatrix(oblique);

    materials_.setEnvironment(env_);
    materials_.beginFrame(mirror.position, Vector3Subtract(mirror.target, mirror.position), now);
    materials_.setHdrOutput(true); // linear: the lit shader adds it to its light
    // No shadows in reflections (cascades or blobs): cheaper, and hard to spot in a mirror image.
    if (gi().frame().active()) materials_.setGI(gi().frame()); // per pixel: there's no prepass here
    materials_.setPointLights(pointLights_);
    for (const Draw& d : draws_) {
        if (d.particles || d.shadowOnly || d.reflector == static_cast<int>(index) || d.fadingOut || !d.inMirrors || d.renderer->visibleTo == Visibility::Debug || !inside(planes, d.center, d.extent)) continue;
        if (r.plane.distance(d.center) + std::max({d.extent.x, d.extent.y, d.extent.z}) * 1.8f < 0.0f) continue; // wholly under it
        const Model& m = *d.coarse(); // reflections are blurred and smaller: a level coarser
        if (!d.pieces.empty()) drawPieces(m, materials_.bindPieces(d.renderer->material, d.renderer->tint), d.transform, d.pieceBase);
        else {
            const Material& material = materials_.bind(d.renderer->material, d.renderer->tint);
            for (int i = 0; i < m.meshCount; ++i) gfx::drawMesh(m.meshes[i], material, d.transform);
        }
        reflectionDraws_ += static_cast<uint32_t>(m.meshCount);
    }
    gfx::flush();
    EndMode3D();
    EndTextureMode();
    r.frame = {};
    r.frame.viewProjection = MatrixMultiply(v, p); // x, y and w match the oblique one: where things land is the same
    r.frame.normal = r.plane.n;
    r.frame.strength = r.strength;
    r.frame.distortion = r.distortion;
}

std::vector<ReflectionInfo> SceneRenderer::reflections() const {
    std::vector<ReflectionInfo> out;
    for (const Reflection& r : reflections_) out.push_back({r.plane, r.distance, r.frame.active() ? r.width : 0, r.frame.active() ? r.height : 0});
    std::ranges::sort(out, {}, &ReflectionInfo::distance);
    return out;
}

RenderStats SceneRenderer::draw(const Scene& scene, const Camera3D& view) {
    ENG_PROFILE("Draw Scene");
    RenderStats stats;
    pieces_.bind();
    const bool wire = view_.mode == ViewMode::Wireframe;
    if (skyState_ && view_.sky && !wire) { // behind everything; volumetric clouds replace the sky's painted ones
        SkySettings sky = scene.world().sky;
        if (scene.world().clouds.enabled) sky.cloudCover = 0.0f;
        const auto lin = [](unsigned char c) { return material::toLinear(static_cast<float>(c) / 255.0f); };
        const SkyFog fog{{lin(env_.fogColor.r), lin(env_.fogColor.g), lin(env_.fogColor.b)}, env_.fogDensity, env_.fogHeight}; // as the scene's fog
        sky_.draw(view, sky, *skyState_, env_.exposure, static_cast<float>(GetTime()), hdr_, true, fog);
    }
    materials_.setEnvironment(env_);
    materials_.beginFrame(view.position, Vector3Subtract(view.target, view.position), static_cast<float>(GetTime()));
    materials_.setHdrOutput(hdr_);
    if (shadowed_) materials_.setShadows(shadows_.frame());
    if (blobs_.count > 0) materials_.setBlobShadows(blobs_);
    if (gi().frame().active()) materials_.setGI(gi().frame());
    materials_.setPointLights(pointLights_);
    if (giBuffer_.active() && gi().frame().active()) materials_.setGIBuffer(giBuffer_);
    giBuffer_ = {};
    if (ao_.active()) materials_.setContactShadows(ao_);
    ao_ = {};
    if (cloudShadow_.active()) materials_.setCloudShadow(cloudShadow_);
    cloudShadow_ = {};
    if (weather_.active()) materials_.setWeather(weather_);
    weather_ = {};
    if (sceneDepth_) materials_.setSceneDepth(sceneDepth_);
    sceneDepth_ = 0;
    materials_.setViewMode(static_cast<int>(view_.mode));
    if (prepass_ && !prepassDone_ && !wire) depthOnlyPrepass(); // wireframe shows hidden edges too
    prepassDone_ = false;

    if (wire) gfx::flush(), gfx::setWireframe(true);
    drawBatches(false, &stats);
    if (wire) gfx::flush(), gfx::setWireframe(false);
    materials_.setViewMode(0);
    stats.shadowDrawCalls = shadowed_ ? shadows_.drawCalls() : 0;
    stats.shadowInstancedDrawCalls = shadowed_ ? shadows_.instancedDrawCalls() : 0;
    stats.culled = culled_;
    stats.occluded = occluded_;
    stats.reflections = reflectionCount_;
    stats.blobs = static_cast<uint32_t>(blobs_.count);
    stats.lodFading = lodFading_;
    stats.lodLevels = lodLevels_;
    stats.farShadowRedraws = shadows_.farRedraws();
    stats.reflectionDrawCalls = reflectionDraws_;
    return stats;
}

} // namespace eng
