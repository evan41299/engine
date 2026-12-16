#pragma once
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <raylib.h>

#include "engine/core/Players.hpp"
#include "engine/project/Project.hpp"
#include "engine/render/RenderPipeline.hpp"

namespace eng {

class Scene;

/// Where each of `views` views goes in a w x h screen (pixels, top-left origin): 1 = the whole
/// screen; 2 and 3 follow `layout`; 4 = a 2x2 grid. Odd pixels go to the first views.
[[nodiscard]] std::array<Rectangle, kMaxPlayers> splitViews(int views, int w, int h, SplitLayout layout);

/// One view of the game: whose it is, where it is on screen, and the camera it was drawn with.
struct GameViewport {
    PlayerId player = 0; ///< kAnyPlayer: a view everyone shares
    Rectangle rect{};
    Camera3D camera{};
};

/// The game's picture: with several local players and split screen on, a view per player (each
/// through its own camera and RenderPipeline); otherwise one view. Split views share one GI: player
/// one's view updates it once a frame, centred between the players, and the others read it, so GI
/// costs about what it does for one player (players far apart get the coarser levels). Each
/// player's HUD is drawn inside their view, the shared HUD over everything.
class GameView {
public:
    /// A HUD pass: draw the commands of `only` (nullopt: all of them) in a width x height area whose
    /// top-left is (0, 0). kAnyPlayer: the shared HUD, over the whole picture.
    using HudFn = std::function<void(std::optional<PlayerId> only, int width, int height)>;

    /// `single`: the pipeline to use while there's one view (the editor passes its own, so GI stays
    /// warm when Play starts). Split views always use the GameView's own pipelines.
    explicit GameView(MaterialLibrary& materials, RenderPipeline* single = nullptr);
    ~GameView();
    GameView(const GameView&) = delete;
    GameView& operator=(const GameView&) = delete;

    void configure(const ProjectSettings& settings);

    /// Renders `players` local players' views into one w x h image and returns it (a render
    /// texture: draw it with a negative source height). Valid until the next render().
    /// `world`: drawn in 3D into a single view (editor gizmos); split views don't get it.
    const Texture2D& render(const Scene& scene, float alpha, int w, int h, int players, const HudFn& hud = {},
                            const std::function<void()>& world = {});

    [[nodiscard]] std::span<const GameViewport> views() const noexcept { return {views_.data(), count_}; }
    /// The GI the split views shared in the last render (stats, tests); nullptr with one view or none shared.
    [[nodiscard]] const GlobalIllumination* sharedGI() const noexcept { return shared_; }

private:
    RenderPipeline& pipeline(size_t view, bool split);

    MaterialLibrary& materials_;
    RenderPipeline* single_;
    ProjectSettings settings_;
    std::vector<std::unique_ptr<RenderPipeline>> owned_;
    std::vector<int> ownedMode_; // how each owned pipeline is configured: 0 not yet, 1 full, 2 split (no GI)
    std::array<GameViewport, kMaxPlayers> views_{};
    size_t count_ = 0;
    const GlobalIllumination* shared_ = nullptr;
    RenderTexture2D composite_{};
};

} // namespace eng
