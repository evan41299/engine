// Skeletal animation with no GPU: skeletons and clips from glTF, the mannequin's names, sampling, crossfades,
// retargeting by name, the Animator in a Scene (play, end events, Sequencer holds, bone sockets).
#include <cmath>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <raylib.h>
#include <raymath.h>

#include <engine/anim/AnimAsset.hpp>
#include <engine/anim/Bake.hpp>
#include <engine/anim/Animator.hpp>
#include <engine/anim/Mannequin.hpp>
#include <engine/assets/AssetManager.hpp>
#include <engine/assets/ModelImport.hpp>
#include <engine/audio/AudioEngine.hpp>
#include <engine/core/Input.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/project/Project.hpp>
#include <engine/script/Hud.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/game/Registry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/ComponentJson.hpp>
#include <nlohmann/json.hpp>
#include <engine/scene/Sequence.hpp>

using namespace eng;
using namespace eng::anim;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

const std::string kModels = std::string(ENGINE_DEMO_ASSETS) + "/models/";

Vector3 at(const Matrix& m) { return {m.m12, m.m13, m.m14}; }

bool nearIdentity(const Matrix& m) {
    const float* a = &m.m0;
    const Matrix id = MatrixIdentity();
    const float* b = &id.m0;
    for (int i = 0; i < 16; ++i)
        if (std::abs(a[i] - b[i]) > 1e-4f) return false;
    return true;
}

std::vector<Matrix> posed(const Skeleton& s, const Clip* clip, float t, Retarget r = Retarget::Animation) {
    Pose pose = s.bind;
    if (clip) sample(*clip, bind(*clip, s, r), t, pose);
    std::vector<Matrix> m(s.size());
    modelSpace(s, pose, m);
    return m;
}

void loading() {
    const Asset dummy = load(kModels + "Dummy.glb");
    check(dummy.skeleton && dummy.skeleton->size() == 89 && mannequinBones().size() == 89, "a rigged glTF's skeleton loads: the mannequin's 89 bones");
    const Skeleton& s = *dummy.skeleton;
    const Compatibility c = checkMannequin(s);
    check(c.compatible() && c.optional.empty() && c.extra.empty(), "...named and parented like the Unreal mannequin's");
    const Clip *idle = dummy.clip("idle"), *walk = dummy.clip("Walk"), *wave = dummy.clip("Wave");
    check(idle && walk && wave && std::abs(idle->duration - 2) < 1e-3f && std::abs(walk->duration - 1) < 1e-3f, "its clips load (by name, case ignored)");

    std::vector<Matrix> rest = posed(s, nullptr, 0), pal(s.size());
    palette(s, rest, pal);
    bool identity = true;
    for (const Matrix& m : pal) identity &= nearIdentity(m);
    check(identity, "at rest every bone's skinning matrix is the identity (the mesh as modelled)");

    const int footL = s.find("foot_l"), footR = s.find("foot_r"), thigh = s.find("thigh_l"), calf = s.find("calf_l");
    const std::vector<Matrix> stride = posed(s, walk, 0.25f);
    std::printf("     walk at 0.25 s: left foot z %.2f, right foot z %.2f\n", at(stride[static_cast<size_t>(footL)]).z, at(stride[static_cast<size_t>(footR)]).z);
    check(at(stride[static_cast<size_t>(footL)]).z > 0.15f && at(stride[static_cast<size_t>(footR)]).z < -0.15f, "Walk swings one leg forward and the other back");
    const float len = Vector3Distance(at(stride[static_cast<size_t>(thigh)]), at(stride[static_cast<size_t>(calf)]));
    check(std::abs(len - 0.42f) < 1e-3f, "...bones keep their length");

    // Retargeting: a taller skeleton's clip, matched by name.
    const Asset moves = load(kModels + "DummyMoves.glb");
    const Clip* jump = moves.clip("Jump");
    check(moves.skeleton && !moves.skeleton->inverseBind.empty() && jump && std::abs(jump->pelvisHeight - 0.95f * 1.2f) < 1e-3f,
          "a clips-only file (animation pack) loads, with its skeleton's hip height");
    const int pelvis = s.find("pelvis");
    const std::vector<Matrix> asRecorded = posed(s, jump, 0.45f, Retarget::Animation), kept = posed(s, jump, 0.45f, Retarget::Skeleton);
    const float peak = at(kept[static_cast<size_t>(pelvis)]).y, raw = at(asRecorded[static_cast<size_t>(pelvis)]).y;
    std::printf("     jump peak: hips at %.3f m retargeted, %.3f as recorded\n", peak, raw);
    check(std::abs(peak - (0.95f + 0.5f / 1.2f)) < 0.01f && raw > peak + 0.2f, "retargeted, the hips' moves scale to this mesh's height");
    const float keptLen = Vector3Distance(at(kept[static_cast<size_t>(thigh)]), at(kept[static_cast<size_t>(calf)]));
    check(std::abs(keptLen - 0.42f) < 1e-3f, "...and bones keep this mesh's lengths");

    // Import turns (<file>.import.json): the skeleton is compared in the turned space.
    const auto dir = std::filesystem::temp_directory_path() / "eng_anim_import";
    std::filesystem::create_directories(dir);
    std::filesystem::copy_file(kModels + "DummyMoves.glb", dir / "Turned.glb", std::filesystem::copy_options::overwrite_existing);
    ModelImport turn;
    turn.turn = 180, turn.zUp = true, turn.scale = 0.01f;
    check(turn.write(dir / "Turned.glb") && ModelImport::read(dir / "Turned.glb").turn == 180 && ModelImport::read(dir / "Turned.glb").zUp, "import settings round-trip in a sidecar");
    const Asset turned = load(dir / "Turned.glb");
    const Vector3 up = Vector3RotateByQuaternion({0, 0, 1}, turned.skeleton->facing), side = Vector3RotateByQuaternion({1, 0, 0}, turned.skeleton->facing);
    check(up.y > 0.99f && side.x < -0.99f, "...turning its skeleton too (Z-up: its +z becomes up; then 180 about up)");
    std::filesystem::remove_all(dir);
}

void interpolation() {
    Skeleton s;
    s.names = {"a"}, s.parents = {-1}, s.bind = {Xform{}}, s.inverseBind = {MatrixIdentity()};
    s.sortBones();
    Clip c;
    c.duration = 1;
    Channel step{"a", Path::Translation, Interp::Step, {0, 1}, {{0, 0, 0, 0}, {10, 0, 0, 0}}};
    Channel cubic{"a", Path::Scale, Interp::Cubic, {0, 1}, {{0, 0, 0, 0}, {1, 1, 1, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {3, 3, 3, 0}, {0, 0, 0, 0}}};
    c.channels = {step, cubic};
    Pose p = s.bind;
    sample(c, bind(c, s, Retarget::Animation), 0.5f, p);
    check(p[0].t.x == 0.0f, "step keys hold until the next");
    check(std::abs(p[0].s.x - 2.0f) < 1e-4f, "cubic keys ease between values (flat tangents: halfway at the middle)");
    sample(c, bind(c, s, Retarget::Animation), 5.0f, p);
    check(p[0].t.x == 10.0f && std::abs(p[0].s.x - 3.0f) < 1e-4f, "past the end: the last key");
}

/// Bone axes that differ (an Unreal rig's bones point along x, a Blender rig's along y): retargeting goes through
/// world turns, so a clip made on one poses the other the same.
void boneAxes() {
    const auto chain = [](Quaternion thighRest, Vector3 calfOffset) {
        Skeleton s;
        s.names = {"root", "thigh", "calf"}, s.parents = {-1, 0, 1};
        s.bind = {Xform{}, Xform{{0, 1, 0}, thighRest}, Xform{calfOffset}};
        s.inverseBind.assign(3, MatrixIdentity());
        s.sortBones();
        return s;
    };
    const Quaternion alongX = QuaternionFromAxisAngle({0, 0, 1}, -PI / 2); // local +x points down
    auto unreal = std::make_shared<Skeleton>(chain(alongX, {0.5f, 0, 0}));
    const Skeleton blender = chain(QuaternionIdentity(), {0, -0.5f, 0});
    const Quaternion swing = QuaternionMultiply(QuaternionFromAxisAngle({1, 0, 0}, -PI / 6), alongX); // forward 30 degrees, on Unreal's axes
    Clip c;
    c.name = "Swing", c.duration = 1, c.source = unreal;
    c.channels = {Channel{"thigh", Path::Rotation, Interp::Linear, {0}, {{swing.x, swing.y, swing.z, swing.w}}}};
    const auto calf = [&](Retarget r) {
        Pose p = blender.bind;
        sample(c, bind(c, blender, r), 0, p);
        std::vector<Matrix> m(3);
        modelSpace(blender, p, m);
        return at(m[2]);
    };
    const Vector3 world = calf(Retarget::Skeleton), raw = calf(Retarget::Animation);
    std::printf("     Blender rig's knee: retargeted (%.2f, %.2f, %.2f), raw (%.2f, %.2f, %.2f)\n", world.x, world.y, world.z, raw.x, raw.y, raw.z);
    check(Vector3Distance(world, {0, 1 - 0.5f * std::cos(PI / 6), 0.5f * std::sin(PI / 6)}) < 1e-3f, "a clip made on bones along x swings a rig with bones along y the same way");
    check(std::abs(raw.x) > 0.3f, "...which raw rotations get wrong (the leg goes sideways)");
}

void animator() {
    AssetManager assets{ENGINE_DEMO_ASSETS};
    Model empty{};
    empty.transform = MatrixIdentity();
    const ModelHandle model = assets.addModel("models/Dummy.glb", empty); // the key is what matters here (no GPU)
    Scene scene(assets);
    const entt::entity e = scene.create("Hero");
    scene.registry().emplace<MeshRenderer>(e).model = model;
    Animator& a = scene.registry().emplace<Animator>(e);
    a.clip = "Walk";
    a.animations = "models/DummyMoves.glb";
    check(game::registry().component("Animator") != nullptr, "Animator is a component (saved, in the Inspector) like game code's");

    struct Ends {
        std::vector<std::string> clips;
    } ends;
    const auto tick = [&](float dt) {
        anim::update(scene, dt, [](void* u, entt::entity, const std::string& clip) { static_cast<Ends*>(u)->clips.push_back(clip); }, &ends);
    };
    tick(0.0f);
    const SkinPose* p = scene.registry().try_get<SkinPose>(e);
    check(p && p->palette.size() == 89 && p->now.clip && p->now.clip->name == "Walk", "playOnStart plays its clip: a palette for the GPU");
    const std::vector<std::string> names = anim::clips(scene, e);
    check(names == std::vector<std::string>{"Idle", "Walk", "Wave", "Jump"}, "its clips: the model's, then its animations file's");
    tick(1.25f);
    check(std::abs(p->now.time - 0.25f) < 1e-4f, "a loop starts over");

    check(anim::play(scene, e, "Wave", 0.5f) && !anim::play(scene, e, "Nope"), "play() a clip it has (false for one it hasn't)");
    tick(0.25f);
    check(p->now.clip->name == "Wave" && p->before.clip && std::abs(p->fade - 0.5f) < 1e-4f, "...crossfading from the last");
    a.loop = false;
    tick(0.5f);
    check(!p->before.clip, "the fade ends");
    tick(2.0f);
    check(ends.clips == std::vector<std::string>{"Wave"} && std::abs(p->now.time - 1.5f) < 1e-4f, "a clip that doesn't loop holds its end and says so (me.animationEnd)");

    anim::evaluateClip(scene, e, "Jump", 0.45f);
    const int pelvis = p->model->skeleton->find("pelvis");
    check(std::abs(p->bones[static_cast<size_t>(pelvis)].m13 - (0.95f + 0.5f / 1.2f)) < 0.01f, "a Sequencer clip section poses it at once (retargeted from the pack)");
    tick(0.1f);
    check(p->now.clip->name == "Jump" && std::abs(p->now.time - 0.45f) < 1e-4f, "...and holds it for the frame");

    // Far from every viewer: posed every 2nd / 4th update, the clip's time still moving every update.
    check(anim::poseInterval(25, 10) == 1 && anim::poseInterval(25, 40) == 2 && anim::poseInterval(25, 80) == 4 && anim::poseInterval(0, 900) == 1,
          "animation LOD: every frame near, every 2nd out to twice Lod Distance, every 4th past (0: always)");
    a.loop = true;
    (void)anim::play(scene, e, "Walk", 0.0f);
    tick(0.0f);
    const Vector3 far[] = {{0, 0, 100}};
    int posed = 0;
    for (int i = 0; i < 8; ++i) {
        const std::vector<Matrix> before = p->palette;
        anim::update(scene, 0.05f, nullptr, nullptr, far);
        posed += std::memcmp(before.data(), p->palette.data(), before.size() * sizeof(Matrix)) != 0 ? 1 : 0;
    }
    const float walked = p->now.time;
    const unsigned farInterval = p->interval;
    const Vector3 near[] = {{0, 0, 3}};
    int nearPosed = 0;
    for (int i = 0; i < 4; ++i) {
        const std::vector<Matrix> before = p->palette;
        anim::update(scene, 0.05f, nullptr, nullptr, near);
        nearPosed += std::memcmp(before.data(), p->palette.data(), before.size() * sizeof(Matrix)) != 0 ? 1 : 0;
    }
    std::printf("     100 m off: posed %d of 8 updates (interval %u); 3 m off: %d of 4\n", posed, farInterval, nearPosed);
    check(posed == 2 && farInterval == 4 && std::abs(walked - 0.4f) < 1e-3f && nearPosed == 4, "...its clip keeping time, posed every update again up close");

    scene.registry().get<TransformComponent>(e).position = {10, 0, 0};
    Matrix hand;
    check(anim::boneWorld(scene, e, "hand_r", hand) && hand.m12 < 10.0f && hand.m12 > 9.0f && !anim::boneWorld(scene, e, "tail", hand),
          "bone sockets: where a bone is in the world (its right hand, at -x: facing +z)");
}

/// Posing by hand (BonePose: the pose tools' and the Sequencer's) and baking a sequence into a clip.
void poseAndBake() {
    AssetManager assets{ENGINE_DEMO_ASSETS};
    Model empty{};
    empty.transform = MatrixIdentity();
    const ModelHandle model = assets.addModel("models/Dummy.glb", empty);
    Scene scene(assets);
    const entt::entity e = scene.create("Hero");
    scene.registry().emplace<MeshRenderer>(e).model = model;
    BonePose& hand = scene.registry().emplace<BonePose>(e);
    const Quaternion raised = QuaternionFromAxisAngle({0, 0, 1}, -PI / 2); // right arm out and up
    hand.bones["upperarm_r"].rotation = raised;
    anim::refresh(scene);
    const SkinPose* p = scene.registry().try_get<SkinPose>(e);
    const int arm = p ? p->model->skeleton->find("upperarm_r") : -1;
    check(p && arm >= 0 && std::abs(QuaternionEquals(p->local[static_cast<size_t>(arm)].r, raised)) == 1, "a BonePose turns its bones (no Animator needed; the editor poses it outside Play)");
    const auto j = scene_io::componentJson(scene, e, "BonePose");
    check(j && (*j)["bones"]["upperarm_r"]["rotation"].size() == 4 && seq::kindOf("BonePose", "bones.upperarm_r.rotation", (*j)["bones"]["upperarm_r"]["rotation"]) == seq::Kind::Quat,
          "...saved as JSON the Sequencer keys (bone rotations are rotation tracks)");
    hand.weight = 0.5f;
    anim::refresh(scene);
    check(std::abs(QuaternionEquals(p->local[static_cast<size_t>(arm)].r, QuaternionSlerp(QuaternionIdentity(), raised, 0.5f))) == 1, "...by Weight over the clip");
    hand.weight = 1.0f;

    // A sequence that raises the arm over a second and walks the entity 2 m: baked with root motion.
    seq::Sequence s;
    s.length = 1.0f, s.fps = 30.0f;
    seq::Track t;
    t.target = {scene.idOf(e), {}, "Hero"}, t.component = "BonePose", t.property = "bones.upperarm_r.rotation", t.kind = seq::Kind::Quat;
    seq::setKey(t, 0.0f, {{0, 0, 0, 1}}, 1.0f / 30.0f, seq::Interp::Linear);
    seq::setKey(t, 1.0f, {{raised.x, raised.y, raised.z, raised.w}}, 1.0f / 30.0f, seq::Interp::Linear);
    seq::Track move;
    move.target = t.target, move.component = "Transform", move.property = "position", move.kind = seq::Kind::Vec3;
    seq::setKey(move, 0.0f, {{0, 0, 0}}, 1.0f / 30.0f, seq::Interp::Linear);
    seq::setKey(move, 1.0f, {{0, 0, 2}}, 1.0f / 30.0f, seq::Interp::Linear);
    s.tracks = {t, move};
    seq::bind(s, t.target);
    anim::BakeOptions o;
    o.name = "Raise", o.rootMotion = true;
    const anim::Clip clip = anim::bake(scene, e, s, o);
    const auto has = [&](const char* bone, anim::Path path) {
        return std::ranges::find_if(clip.channels, [&](const anim::Channel& c) { return c.bone == bone && c.path == path; }) != clip.channels.end();
    };
    std::printf("     baked %zu channels over %.2f s\n", clip.channels.size(), clip.duration);
    check(std::abs(clip.duration - 1.0f) < 1e-4f && has("upperarm_r", anim::Path::Rotation) && has("root", anim::Path::Translation) && !has("calf_l", anim::Path::Rotation),
          "bake() records what moves (the keyed arm, root motion) and leaves out what rests");
    const auto arc = std::ranges::find_if(clip.channels, [](const anim::Channel& c) { return c.bone == "upperarm_r"; });
    check(arc->times.size() < 31 && arc->times.size() >= 2, "...with keys its neighbours give back dropped");
    const auto skel = scene.registry().get<SkinPose>(e).model->skeleton;
    anim::Pose half = skel->bind;
    anim::sample(clip, anim::bind(clip, *skel, anim::Retarget::Animation), 0.5f, half);
    const int root = skel->find("root");
    const Quaternion want = QuaternionSlerp(QuaternionIdentity(), raised, 0.5f), got = half[static_cast<size_t>(arm)].r;
    check(std::abs(got.x * want.x + got.y * want.y + got.z * want.z + got.w * want.w) > 0.9999f &&
              std::abs(half[static_cast<size_t>(root)].t.z - 1.0f) < 0.01f,
          "...and plays back as keyed (halfway: the arm halfway up, the root 1 m along)");

    const auto dir = std::filesystem::temp_directory_path() / "eng_bake_test";
    std::filesystem::remove_all(dir);
    check(anim::addToPack(dir / "Moves.glb", skel, clip), "baked clips go into an animation pack");
    anim::Clip other = clip;
    other.name = "Raise Again";
    check(anim::addToPack(dir / "Moves.glb", skel, other) && anim::addToPack(dir / "Moves.glb", skel, clip), "...beside the others (the same name replaced)");
    const anim::Asset pack = anim::load(dir / "Moves.glb");
    check(pack.clips.size() == 2 && pack.clip("Raise") && pack.skeleton && pack.skeleton->size() == 89, "...which loads back with its skeleton");
    check(!anim::addToPack(kModels + "Dummy.glb", skel, clip), "a model file isn't overwritten as a pack (its meshes would be lost)");
    std::filesystem::remove_all(dir);
}

void scripts() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "eng_anim_scripts";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "hero.swag") << R"(said is ""
on begin
    me.animationLoop = false
    if not me.playAnimation("Nope")
        said = "no such clip"
    me.blendToAnimation("Wave", 0)

when me.animationEnd(clip)
    said = "{said}; {clip} ended at {me.animationTime}"

when tick
    hud.text("{me.animation} {said}", 0, 0, 10, white)
)";
    AssetManager assets{ENGINE_DEMO_ASSETS};
    Model empty{};
    empty.transform = MatrixIdentity();
    const ModelHandle model = assets.addModel("models/Dummy.glb", empty);
    Scene scene(assets);
    const entt::entity e = scene.create("Hero");
    scene.registry().emplace<MeshRenderer>(e).model = model;
    scene.registry().emplace<Animator>(e).clip = "Idle";
    scene.registry().emplace<Script>(e, Script{"hero.swag", {}});
    Input players;
    AudioEngine audio(AudioEngine::Output::Offline);
    ScriptSystem scripts(dir, players, audio);
    GameSession session(scene, scripts, players);
    scene.setSimulating(true);
    session.start(ProjectSettings{});
    for (int i = 0; i < 120; ++i) session.fixedUpdate(1.0f / 60.0f), session.frame(1.0f / 60.0f); // 2 s: Wave is 1.5 s
    std::string report;
    for (const HudCommand& c : scripts.hud()) report = c.text;
    std::printf("     \"%s\"; errors %u\n", report.c_str(), scripts.errorCount());
    check(scripts.errorCount() == 0 && report == "Wave no such clip; Wave ended at 1.5", "scripts: me.playAnimation / blendToAnimation, me.animation, when me.animationEnd(clip)");
    session.stop();
    check(!scene.registry().all_of<SkinPose>(e), "stopping Play puts it back at rest");
    std::filesystem::remove_all(dir);
}

} // namespace

int main() {
    loading();
    interpolation();
    boneAxes();
    animator();
    poseAndBake();
    scripts();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
