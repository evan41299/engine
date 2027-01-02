#include "engine/game/GameSession.hpp"

#include "engine/scene/SceneSubsystem.hpp"
#include "engine/scene/Sequence.hpp"

#include <algorithm>

#include "engine/anim/Animator.hpp"
#include "engine/audio/AudioEngine.hpp"
#include "engine/core/Input.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/project/Project.hpp"
#include "engine/render/GameView.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Effect.hpp"
#include "engine/scene/Particles.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/SceneSerializer.hpp"
#include "engine/script/ScriptSystem.hpp"

namespace eng {

ProjectSettings playSettings(ProjectSettings s, const Scene& scene) {
    const PlayerSettings& p = scene.world().players;
    if (!p.override) return s;
    s.localPlayers = p.localPlayers, s.maxPlayers = std::max(p.maxPlayers, p.localPlayers);
    s.splitScreen = p.splitScreen, s.allowLeaving = p.allowLeaving;
    return s;
}

GameSession::GameSession(Scene& scene, ScriptSystem& scripts, Input& input) : scene_(scene), scripts_(scripts), input_(input), partition_(scene) {
    Interactions::registerTypes();
    scripts_.setInteractions(&interactions_);
}

GameSession::~GameSession() { scripts_.setInteractions(nullptr); }

void GameSession::run(game::Phase phase, float dt, PlayerId player) {
    game::Context ctx{scene_, input_, dt, player};
    game::run(phase, ctx);
}

void GameSession::start(const ProjectSettings& project, const StartOptions& how) {
    ProjectSettings settings = playSettings(project, scene_);
    how_ = how;
    if (how.players >= 0) settings.localPlayers = how.players, settings.maxPlayers = std::max(how.players, 1);
    running_ = true;
    tickDt_ = 1.0f / static_cast<float>(std::max(1, settings.scriptRate));
    clock_ = 0.0f;
    characters_ = {};
    joined_ = {};
    usedStarts_.clear();
    startOf_ = {};
    input_.setPlayers(std::max(settings.localPlayers, 1));
    input_.autoDevices();
    input_.setJoining(how.players == 0 ? 0 : settings.maxPlayers); // simulating: nobody joins
    input_.setLeaving(settings.allowLeaving);
    (void)input_.takeJoins(), (void)input_.takeLeaves(); // nothing from before Play
    pending_.clear();
    for (int p = 0; p < settings.localPlayers; ++p) pending_.push_back(static_cast<PlayerId>(p));
    partition_.start();
    for (const auto& sub : scene_.subsystems()) sub->configure(settings);
    interactions_.reset();
    run(game::Phase::Start, 0.0f);
    scripts_.start(scene_);
}

std::vector<Vector3> GameSession::streamingSources() const {
    std::vector<Vector3> out;
    const auto& reg = scene_.registry();
    for (const EntityId id : characters_)
        if (const entt::entity e = scene_.find(id); e != entt::null) out.push_back(hierarchy::worldPose(reg, e).position);
    if (out.empty())
        for (auto [e, cam] : reg.view<const CameraComponent>(entt::exclude<Inactive>).each()) out.push_back(hierarchy::worldPose(reg, e).position);
    return out;
}

void GameSession::stop() {
    if (!running_) return;
    run(game::Phase::Stop, 0.0f);
    scripts_.stop();
    scene_.registry().clear<SkinPose>(); // back to the rest pose
    partition_.stop(); // the level whole again
    input_.setJoining(0);
    input_.setLeaving(false);
    running_ = false;
}

void GameSession::fixedUpdate(float dt) {
    scene_.fixedUpdate(dt); // physics step + transform sync
    if (!running_) return;
    run(game::Phase::PhysicsStep, dt);
    scripts_.collectPhysicsEvents(); // physics events wait for the next game tick
    clock_ += dt;
    for (int i = 0; i < 8 && clock_ >= tickDt_; ++i) {
        input_.beginStep(); // this tick's InputFrames: C++ systems and scripts read the same ones
        scene_.debug().beginStep(tickDt_); // last tick's one-tick debug shapes go
        for (const PlayerId p : input_.takeLeaves()) leave(p);
        for (const PlayerId p : input_.takeJoins()) pending_.push_back(p);
        if (!pending_.empty()) {
            join(pending_.front());
            pending_.pop_front();
        }
        partition_.update(streamingSources(), tickDt_); // before anything this tick looks at the world
        run(game::Phase::Tick, tickDt_); // C++ systems first...
        scripts_.fixedUpdate(tickDt_);   // ...then physics events -> scripts, and scripts tick
        interactions_.tick(scene_, input_, scripts_, tickDt_); // then who looks at what, and interact buttons (scripts have run their top level)
        clock_ -= tickDt_;
    }
    clock_ = std::min(clock_, tickDt_); // never build up a backlog
}

void GameSession::frame(float dt) {
    if (running_) {
        run(game::Phase::Frame, dt);
        seq::update(scene_, dt, [&](entt::entity e) { scripts_.entityEvent(e, "sequenceEnd"); }); // when me.sequenceEnd
        const std::vector<Vector3> viewers = streamingSources(); // far skeletons pose less often
        anim::update( // after the Sequencer: its clip sections hold poses this frame
            scene_, dt,
            [](void* self, entt::entity e, const std::string& clip) {
                const ScriptValue name{clip};
                static_cast<GameSession*>(self)->scripts_.entityEvent(e, "animationEnd", {&name, 1}); // when me.animationEnd(clip)
            },
            this, viewers);
    }
    particles::update(scene_.registry(), dt); // visual only: per frame, after systems moved things
    effects::update(scene_, dt);              // particle systems start their emitters at their delays
}

int GameSession::addPlayer(PlayerDevices devices, std::optional<std::pair<Vector3, Quaternion>> at) {
    if (!running_) return -1;
    for (int q = 0; q < input_.slots(); ++q) { // a player slot with nobody on it (simulating: player one has no devices)
        const auto p = static_cast<PlayerId>(q);
        if (input_.playing(p) && !joined_[p] && !std::ranges::contains(pending_, p)) {
            input_.setDevices(p, devices);
            how_.at[p] = at;
            pending_.push_back(p);
            return q;
        }
    }
    const int p = input_.addPlayerNow(devices); // its join comes through takeJoins next tick
    if (p >= 0) how_.at[static_cast<size_t>(p)] = at;
    return p;
}

void GameSession::dropPlayer(PlayerId p) {
    if (!running_ || p >= kMaxPlayers) return;
    std::erase(pending_, p);
    if (input_.removePlayer(p)) return; // the next tick takes them out
    input_.setDevices(p, {}); // the last one: the slot stays, empty
    leave(p);
}

void GameSession::join(PlayerId p) {
    ENG_PROFILE("Player Joined");
    if (p < kMaxPlayers) joined_[p] = true;
    if (const std::string& prefab = scene_.world().playerPrefab; !prefab.empty()) {
        const entt::entity e = scene_io::spawn(scene_, prefab);
        if (e != entt::null) {
            scene_.registry().emplace_or_replace<Owner>(e, p);
            if (const auto& at = p < kMaxPlayers ? how_.at[p] : std::nullopt) { // where they asked to appear
                auto& t = scene_.registry().get<TransformComponent>(e);
                t.position = at->first, t.rotation = at->second;
            } else {
                placeAtStart(e, p);
            }
            characters_[p] = scene_.idOf(e);
        }
    }
    run(game::Phase::Join, 0.0f, p);
    scripts_.playerJoined(p);
}

void GameSession::leave(PlayerId p) {
    ENG_PROFILE("Player Left");
    std::erase(pending_, p); // left before their turn to join came
    auto& reg = scene_.registry();
    // Their character and anything else they own (top-level: children go with their parents).
    std::vector<entt::entity> theirs;
    for (auto [e, o] : reg.view<const Owner>().each())
        if (o.player == p && hierarchy::ownerOf(reg, hierarchy::parentOf(reg, e)) != p) theirs.push_back(e);
    run(game::Phase::Leave, 0.0f, p);
    scripts_.playerLeft(p);
    for (const entt::entity e : theirs)
        if (reg.valid(e)) scene_.destroy(e);
    characters_[p] = {};
    if (p < kMaxPlayers) joined_[p] = false;
    std::erase(usedStarts_, startOf_[p]), startOf_[p] = {};
}

bool GameSession::placeAtStart(entt::entity character, PlayerId p) {
    auto& reg = scene_.registry();
    entt::entity exact = entt::null, anyone = entt::null, fallback = entt::null;
    for (auto [e, start] : reg.view<const PlayerStart>().each()) {
        const EntityId id = scene_.idOf(e);
        if (start.player == p && exact == entt::null) exact = e;
        if (start.player == kAnyPlayer && anyone == entt::null && !std::ranges::contains(usedStarts_, id)) anyone = e;
        if (fallback == entt::null || entt::to_integral(e) < entt::to_integral(fallback)) fallback = e;
    }
    const entt::entity start = exact != entt::null ? exact : anyone != entt::null ? anyone : fallback;
    if (start == entt::null) return false;
    usedStarts_.push_back(scene_.idOf(start));
    if (p < kMaxPlayers) startOf_[p] = scene_.idOf(start);
    const auto pose = hierarchy::worldPose(reg, start);
    auto& t = reg.get<TransformComponent>(character); // a spawned root: local = world
    t.position = pose.position;
    t.rotation = pose.rotation;
    return true;
}

void GameSession::viewsDrawn(const GameView& view, int width, int height, AudioEngine* audio) {
    scripts_.setScreenSize(width, height);
    std::array<Camera3D, kMaxPlayers> cameras{};
    size_t n = 0;
    for (const GameViewport& v : view.views()) {
        if (v.player < kMaxPlayers && view.views().size() > 1) scripts_.setViewSize(v.player, static_cast<int>(v.rect.width), static_cast<int>(v.rect.height));
        cameras[n++] = v.camera;
    }
    if (audio) audio->setListeners({cameras.data(), n});
}

entt::entity GameSession::character(PlayerId p) const { return p < kMaxPlayers ? scene_.find(characters_[p]) : entt::entity{entt::null}; }

} // namespace eng
