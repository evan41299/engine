#pragma once
#include <algorithm>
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
#include "engine/render/ViewMode.hpp"

namespace eng {

class Scene;

/// Where each of `views` views goes in a w x h screen (pixels, top-left origin): 1 = the whole
/// screen; 2 and 3 follow `layout`; 4 = a 2x2 grid. Odd pixels go to the first views.
[[nodiscard]] std::array<Rectangle, kMaxPlayers> splitViews(int views, int w, int h, SplitLayout layout);

/// Split-screen GI groups: which views' players are close enough to share one GI. A view joins a
/// group when every member stays within `join` of the group's middle, and leaves it once it's
/// farther than `leave` (> join, so players near the line don't flip every frame). `previous` is
/// last frame's answer (-1: none). Groups are numbered 0.. in the order of their first view.
[[nodiscard]] std::array<int, kMaxPlayers> giGroups(std::span<const Vector3> positions, const std::array<int, kMaxPlayers>& previous,
                                                    float join, float leave);

/// One view of the game: whose it is, where it is on screen, and the camera it was drawn with.
struct GameViewport {
    PlayerId player = 0; ///< kAnyPlayer: a view everyone shares
    Rectangle rect{};
    Camera3D camera{};
    std::optional<lens::DepthOfField> dof; ///< its camera's depth of field
};

/// The game's picture: with several local players and split screen on, a view per player (each
/// through its own camera and RenderPipeline); otherwise one view, exactly as for one player.
/// Split-screen GI: players close together share one GI centred between them; players apart get one
/// each (giGroups). A group's first view updates its GI, the others read it, and the groups split
/// the probe budget, so GI costs about what it does for one player however they spread out. Each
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
    /// Debug view mode and show flags for every view (split ones too).
    void setView(const ViewOptions& view) noexcept { view_ = view; }

    /// Renders `players` local players' views into one w x h image and returns it (a render
    /// texture: draw it with a negative source height). Valid until the next render().
    /// `world`: drawn in 3D into a single view (editor gizmos); split views don't get it.
    const Texture2D& render(const Scene& scene, float alpha, int w, int h, int players, const HudFn& hud = {},
                            const std::function<void()>& world = {}) {
        return render(scene, alpha, w, h, PlayingMask{static_cast<uint8_t>((1u << std::clamp(players, 1, kMaxPlayers)) - 1u)}, hud, world);
    }
    /// Which players are playing (Input::playingMask: after someone leaves there can be gaps):
    /// split views go to those players, in number order.
    struct PlayingMask {
        uint8_t bits = 1;
    };
    const Texture2D& render(const Scene& scene, float alpha, int w, int h, PlayingMask playing, const HudFn& hud = {},
                            const std::function<void()>& world = {});
    /// The given cameras' views split the same way (one each), into one image: the editor's co-op mode.
    /// `world(i)` draws overlays in view i's 3D pass; `options[i]`, when given, is view i's view mode and
    /// show flags (else setView's). views() has their rectangles after.
    const Texture2D& renderCameras(const Scene& scene, float alpha, int w, int h, std::span<const Camera3D> cameras,
                                   const std::function<void(size_t view)>& world = {}, std::span<const ViewOptions> options = {},
                                   std::span<const PlayerId> players = {}, const HudFn& hud = {});

    [[nodiscard]] std::span<const GameViewport> views() const noexcept { return {views_.data(), count_}; }
    /// The GI view `i` drew with in the last split render (stats, tests); nullptr with one view or GI off.
    [[nodiscard]] const GlobalIllumination* viewGI(size_t i) const noexcept { return i < count_ ? viewGI_[i] : nullptr; }
    /// How many GIs the split views used in the last render (players close together share one).
    [[nodiscard]] int giGroupCount() const noexcept { return groupCount_; }

private:
    const Texture2D& draw(const Scene& scene, float alpha, int w, int h, bool split, const HudFn& hud, const std::function<void(size_t)>& world);
    RenderPipeline& pipeline(size_t view, bool split);

    MaterialLibrary& materials_;
    RenderPipeline* single_;
    ProjectSettings settings_;
    ViewOptions view_;
    std::span<const ViewOptions> viewFor_; // per view, during renderCameras
    bool cameraViews_ = false;             // renderCameras: only views with a player get a HUD, no shared one
    std::vector<std::unique_ptr<RenderPipeline>> owned_;
    std::vector<int> ownedMode_; // how each owned pipeline is configured: 0 not yet, 1 full, 2 split (no GI)
    std::array<GameViewport, kMaxPlayers> views_{};
    size_t count_ = 0;
    std::array<const GlobalIllumination*, kMaxPlayers> viewGI_{};
    std::array<int, kMaxPlayers> groups_{-1, -1, -1, -1};
    int groupCount_ = 0;
    RenderTexture2D composite_{};
};

} // namespace eng
