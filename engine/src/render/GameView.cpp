#include "engine/render/GameView.hpp"
#include "engine/gfx/Gfx.hpp"

#include <vector>

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/SceneRenderer.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

std::array<Rectangle, kMaxPlayers> splitViews(int views, int w, int h, SplitLayout layout) {
    std::array<Rectangle, kMaxPlayers> r{};
    const float W = static_cast<float>(w), H = static_cast<float>(h);
    const float hw = static_cast<float>((w + 1) / 2), hh = static_cast<float>((h + 1) / 2); // the first views get the odd pixel
    const bool side = layout == SplitLayout::SideBySide;
    switch (std::clamp(views, 1, kMaxPlayers)) {
    case 1: r[0] = {0, 0, W, H}; break;
    case 2:
        r[0] = side ? Rectangle{0, 0, hw, H} : Rectangle{0, 0, W, hh};
        r[1] = side ? Rectangle{hw, 0, W - hw, H} : Rectangle{0, hh, W, H - hh};
        break;
    case 3:
        r[0] = side ? Rectangle{0, 0, hw, H} : Rectangle{0, 0, W, hh};
        r[1] = side ? Rectangle{hw, 0, W - hw, hh} : Rectangle{0, hh, hw, H - hh};
        r[2] = side ? Rectangle{hw, hh, W - hw, H - hh} : Rectangle{hw, hh, W - hw, H - hh};
        break;
    default:
        r[0] = {0, 0, hw, hh};
        r[1] = {hw, 0, W - hw, hh};
        r[2] = {0, hh, hw, H - hh};
        r[3] = {hw, hh, W - hw, H - hh};
    }
    return r;
}

std::array<int, kMaxPlayers> giGroups(std::span<const Vector3> positions, const std::array<int, kMaxPlayers>& previous, float join,
                                      float leave) {
    const size_t n = std::min<size_t>(positions.size(), kMaxPlayers);
    std::array<int, kMaxPlayers> g{-1, -1, -1, -1};
    const auto middle = [&](int group, int extra = -1) {
        Vector3 sum{};
        int count = 0;
        for (size_t i = 0; i < n; ++i)
            if (g[i] == group || static_cast<int>(i) == extra) sum = Vector3Add(sum, positions[i]), ++count;
        return Vector3Scale(sum, 1.0f / static_cast<float>(std::max(count, 1)));
    };
    const auto fits = [&](int group, int extra, float limit) { // every member (and `extra`) within limit of the middle
        const Vector3 m = middle(group, extra);
        for (size_t i = 0; i < n; ++i)
            if ((g[i] == group || static_cast<int>(i) == extra) && Vector3Distance(positions[i], m) > limit) return false;
        return true;
    };
    for (size_t i = 0; i < n; ++i) g[i] = previous[i] >= 0 ? previous[i] + 1000 : -1; // last frame's, kept apart from new numbers
    for (size_t i = 0; i < n; ++i) // leave: a player who wandered too far from their group
        if (g[i] >= 0 && Vector3Distance(positions[i], middle(g[i])) > leave) g[i] = -1;
    int next = 0;
    for (size_t i = 0; i < n; ++i) { // the rest: join the first group they fit in, else start one
        if (g[i] >= 0) continue;
        for (size_t j = 0; j < n && g[i] < 0; ++j)
            if (j != i && g[j] >= 0 && fits(g[j], static_cast<int>(i), join)) g[i] = g[j];
        if (g[i] < 0) g[i] = next++;
    }
    for (bool merged = true; merged;) { // groups that came together
        merged = false;
        for (size_t a = 0; a < n && !merged; ++a)
            for (size_t b = a + 1; b < n && !merged; ++b) {
                if (g[a] == g[b]) continue;
                const int from = g[b], to = g[a];
                std::array<int, kMaxPlayers> trial = g;
                for (size_t i = 0; i < n; ++i)
                    if (trial[i] == from) trial[i] = to;
                std::swap(g, trial);
                if (fits(to, -1, join)) merged = true;
                else std::swap(g, trial);
            }
    }
    std::array<int, kMaxPlayers> out{-1, -1, -1, -1}; // renumber in order of first view
    std::vector<int> seen;
    for (size_t i = 0; i < n; ++i) {
        if (!std::ranges::contains(seen, g[i])) seen.push_back(g[i]);
        out[i] = static_cast<int>(std::ranges::find(seen, g[i]) - seen.begin());
    }
    return out;
}

GameView::GameView(MaterialLibrary& materials, RenderPipeline* single) : materials_(materials), single_(single) {}

GameView::~GameView() { freeTarget(composite_); }

void GameView::configure(const ProjectSettings& settings) {
    settings_ = settings;
    std::ranges::fill(ownedMode_, 0); // reconfigure on next use
}

RenderPipeline& GameView::pipeline(size_t view, bool split) {
    // Full pipelines (GI on) unless split views go without GI. A view that only borrows another's GI
    // never starts a GI worker of its own (they start on the first update), so that costs nothing.
    const bool full = !split || settings_.splitScreenGI;
    if (full && view == 0 && single_) return *single_; // its view options are its owner's
    while (owned_.size() <= view) {
        owned_.push_back(std::make_unique<RenderPipeline>(materials_));
        ownedMode_.push_back(0);
    }
    const int mode = full ? 1 : 2;
    if (ownedMode_[view] != mode) {
        ProjectSettings s = settings_;
        if (!full) s.lighting.gi.enabled = false;
        owned_[view]->configure(s);
        ownedMode_[view] = mode;
    }
    owned_[view]->setView(view_);
    return *owned_[view];
}

const Texture2D& GameView::render(const Scene& scene, float alpha, int w, int h, PlayingMask playing, const HudFn& hud,
                                  const std::function<void()>& world) {
    ENG_PROFILE("Game View");
    std::array<PlayerId, kMaxPlayers> who{};
    int players = 0;
    for (int p = 0; p < kMaxPlayers; ++p)
        if (playing.bits >> p & 1u) who[static_cast<size_t>(players++)] = static_cast<PlayerId>(p);
    if (players == 0) players = 1; // nobody: player one's view
    const bool split = settings_.splitScreen && players > 1;
    count_ = split ? static_cast<size_t>(players) : 1;
    const auto rects = splitViews(static_cast<int>(count_), w, h, settings_.splitLayout);
    static constexpr Camera3D kFallback{{0, 8, 14}, {0, 0, 0}, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE};

    for (size_t i = 0; i < count_; ++i) {
        GameViewport& v = views_[i];
        v.player = split ? who[i] : players > 1 ? kAnyPlayer : who[0];
        v.rect = rects[i];
        const float aspect = v.rect.height > 0.0f ? v.rect.width / v.rect.height : 0.0f;
        v.camera = playerCamera(scene, v.player, alpha, aspect).value_or(kFallback);
        const entt::entity cam = playerCameraEntity(scene, v.player);
        v.dof = cam != entt::null ? lens::depthOfField(scene.registry().get<CameraComponent>(cam), aspect) : std::nullopt;
    }
    return draw(scene, alpha, w, h, split, hud, split ? std::function<void(size_t)>{} : world ? std::function<void(size_t)>([&world](size_t) { world(); }) : std::function<void(size_t)>{});
}

const Texture2D& GameView::renderCameras(const Scene& scene, float alpha, int w, int h, std::span<const Camera3D> cameras,
                                         const std::function<void(size_t)>& world, std::span<const ViewOptions> options,
                                         std::span<const PlayerId> players, const HudFn& hud) {
    ENG_PROFILE("Game View (cameras)");
    count_ = std::clamp<size_t>(cameras.size(), 1, kMaxPlayers);
    const auto rects = splitViews(static_cast<int>(count_), w, h, settings_.splitLayout);
    for (size_t i = 0; i < count_; ++i) {
        GameViewport& v = views_[i];
        v.player = i < players.size() ? players[i] : kAnyPlayer, v.rect = rects[i], v.dof = std::nullopt; // a player's view: their HUD, what only they see
        v.camera = i < cameras.size() ? cameras[i] : cameras.empty() ? Camera3D{{0, 8, 14}, {0, 0, 0}, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE} : cameras[0];
    }
    viewFor_ = options, cameraViews_ = true;
    const Texture2D& out = draw(scene, alpha, w, h, count_ > 1, hud, world);
    viewFor_ = {}, cameraViews_ = false;
    return out;
}

const Texture2D& GameView::draw(const Scene& scene, float alpha, int w, int h, bool split, const HudFn& hud,
                                const std::function<void(size_t)>& world) {
    // Split-screen GI: players close together share one GI centred between them, players apart get
    // one each. A group's first view updates it (views render in order, so before the rest of its
    // group reads it); the groups split the probe budget.
    const bool share = split && settings_.splitScreenGI;
    viewGI_ = {};
    groupCount_ = 0;
    std::array<size_t, kMaxPlayers> driverOf{};
    std::array<Vector3, kMaxPlayers> groupMiddle{};
    if (share) {
        const SwagGI::GIConfig& cfg = settings_.lighting.gi.probes.gi;
        const float fine = static_cast<float>(std::min(cfg.probeCountX, cfg.probeCountZ)) * cfg.probeSpacing; // the finest window's width
        std::array<Vector3, kMaxPlayers> at{};
        for (size_t i = 0; i < count_; ++i) at[i] = views_[i].camera.position;
        groups_ = giGroups({at.data(), count_}, groups_, 0.3f * fine, 0.45f * fine);
        std::array<int, kMaxPlayers> members{};
        for (size_t i = 0; i < count_; ++i) {
            const auto g = static_cast<size_t>(groups_[i]);
            if (members[g]++ == 0) driverOf[g] = i;
            groupMiddle[g] = Vector3Add(groupMiddle[g], at[i]);
            groupCount_ = std::max(groupCount_, groups_[i] + 1);
        }
        for (size_t g = 0; g < static_cast<size_t>(groupCount_); ++g) groupMiddle[g] = Vector3Scale(groupMiddle[g], 1.0f / static_cast<float>(members[g]));
    } else {
        groups_ = {-1, -1, -1, -1};
    }
    std::array<const Texture2D*, kMaxPlayers> images{};
    for (size_t i = 0; i < count_; ++i) {
        const GameViewport& v = views_[i];
        RenderPipeline& p = pipeline(i, split);
        if (share) {
            const auto g = static_cast<size_t>(groups_[i]);
            const bool drives = driverOf[g] == i;
            SceneRenderer& r = p.scene();
            r.borrowGI(drives ? nullptr : &pipeline(driverOf[g], split).scene().gi());
            r.setGIFocus(drives ? std::optional<Vector3>(groupMiddle[g]) : std::nullopt);
            if (drives) r.setGIBudgetShare(groupCount_);
            viewGI_[i] = r.gi().enabled() ? &r.gi() : nullptr;
        } else if (i > 0) {
            p.scene().borrowGI(nullptr);
        }
        p.scene().setViewer(v.player);
        RenderPipeline::Overlays overlays;
        if (world) overlays.world = [&world, i] { world(i); };
        p.setDepthOfField(v.dof);
        const ViewOptions was = p.view(); // the editor's own pipeline (view 0) goes back to its options after
        if (i < viewFor_.size()) p.setView(viewFor_[i]);
        images[i] = &p.render(scene, alpha, v.camera, static_cast<int>(v.rect.width), static_cast<int>(v.rect.height), overlays);
        if (i < viewFor_.size()) p.setView(was);
    }
    // The editor's own view uses view 0's pipeline too: back to following its camera, with the full
    // GI budget, showing everything.
    SceneRenderer& first = pipeline(0, split).scene();
    first.setGIFocus(std::nullopt);
    first.setGIBudgetShare(1);
    first.setViewer(kAnyPlayer);
    pipeline(0, split).setDepthOfField(std::nullopt);

    if (composite_.texture.width != w || composite_.texture.height != h) {
        freeTarget(composite_);
        composite_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, false);
    }
    BeginTextureMode(composite_);
    ClearBackground(BLACK);
    for (size_t i = 0; i < count_; ++i) {
        const Texture2D& img = *images[i];
        const Rectangle r = views_[i].rect;
        DrawTexturePro(img, {0, 0, static_cast<float>(img.width), -static_cast<float>(img.height)}, r, {0, 0}, 0.0f, WHITE);
        if (!hud || (cameraViews_ && views_[i].player == kAnyPlayer)) continue;
        BeginScissorMode(static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width), static_cast<int>(r.height));
        gfx::pushMatrix();
        gfx::translate(r.x, r.y, 0.0f); // HUD pixels count from the view's own top-left
        hud(split ? std::optional<PlayerId>(views_[i].player) : std::nullopt, static_cast<int>(r.width), static_cast<int>(r.height));
        gfx::popMatrix();
        EndScissorMode();
    }
    if (split) {
        for (size_t i = 0; i < count_; ++i) { // a thin frame keeps the views apart
            const Rectangle r = views_[i].rect;
            DrawRectangleLinesEx(r, 1.0f, Color{0, 0, 0, 255});
        }
        if (hud && !cameraViews_) hud(kAnyPlayer, w, h); // shared HUD: score, timers, "press Start to join"
    }
    EndTextureMode();
    return composite_.texture;
}

} // namespace eng
