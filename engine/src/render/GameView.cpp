#include "engine/render/GameView.hpp"

#include <rlgl.h>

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

GameView::GameView(MaterialLibrary& materials, RenderPipeline* single) : materials_(materials), single_(single) {}

GameView::~GameView() { freeTarget(composite_); }

void GameView::configure(const ProjectSettings& settings) {
    settings_ = settings;
    std::ranges::fill(ownedMode_, 0); // reconfigure on next use
}

RenderPipeline& GameView::pipeline(size_t view, bool split) {
    if (!split && single_) return *single_;
    while (owned_.size() <= view) {
        owned_.push_back(std::make_unique<RenderPipeline>(materials_));
        ownedMode_.push_back(0);
    }
    const int mode = split ? 2 : 1;
    if (ownedMode_[view] != mode) {
        ProjectSettings s = settings_;
        if (split) s.lighting.gi.enabled = false; // four GI volumes is too much for now: split views use the sky/sun ambient
        owned_[view]->configure(s);
        ownedMode_[view] = mode;
    }
    return *owned_[view];
}

const Texture2D& GameView::render(const Scene& scene, float alpha, int w, int h, int players, const HudFn& hud,
                                  const std::function<void()>& world) {
    ENG_PROFILE("Game View");
    players = std::clamp(players, 1, kMaxPlayers);
    const bool split = settings_.splitScreen && players > 1;
    count_ = split ? static_cast<size_t>(players) : 1;
    const auto rects = splitViews(static_cast<int>(count_), w, h, settings_.splitLayout);
    static constexpr Camera3D kFallback{{0, 8, 14}, {0, 0, 0}, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE};

    std::array<const Texture2D*, kMaxPlayers> images{};
    for (size_t i = 0; i < count_; ++i) {
        GameViewport& v = views_[i];
        v.player = split ? static_cast<PlayerId>(i) : players > 1 ? kAnyPlayer : PlayerId{0};
        v.rect = rects[i];
        v.camera = playerCamera(scene, v.player, alpha).value_or(kFallback);
        RenderPipeline::Overlays overlays;
        if (!split) overlays.world = world;
        images[i] = &pipeline(i, split).render(scene, alpha, v.camera, static_cast<int>(v.rect.width), static_cast<int>(v.rect.height), overlays);
    }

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
        if (!hud) continue;
        BeginScissorMode(static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width), static_cast<int>(r.height));
        rlPushMatrix();
        rlTranslatef(r.x, r.y, 0.0f); // HUD pixels count from the view's own top-left
        hud(split ? std::optional<PlayerId>(views_[i].player) : std::nullopt, static_cast<int>(r.width), static_cast<int>(r.height));
        rlPopMatrix();
        EndScissorMode();
    }
    if (split) {
        for (size_t i = 0; i < count_; ++i) { // a thin frame keeps the views apart
            const Rectangle r = views_[i].rect;
            DrawRectangleLinesEx(r, 1.0f, Color{0, 0, 0, 255});
        }
        if (hud) hud(kAnyPlayer, w, h); // shared HUD: score, timers, "press Start to join"
    }
    EndTextureMode();
    return composite_.texture;
}

} // namespace eng
