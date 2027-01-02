#pragma once
// Destructible things. Until it breaks, a Destructible is the ordinary entity it was (one mesh, one collider, one
// draw: it costs nothing but having Box3D report its hard hits). Hit harder than its Strength, it's swapped for its
// fracture asset's pieces right there: the ones near the impact fly loose, the rest stay glued in chunks (one
// compound body each) that can break again, and what was anchored to the ground (a wall's bottom row) stays put.
#include <chrono>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <string>
#include <vector>

#include <engine/game/Fields.hpp>
#include <engine/scene/Cloud.hpp>
#include <engine/scene/SceneSubsystem.hpp>
#include <optional>

#include "destruction/FractureAsset.hpp"
#include "destruction/Structure.hpp"

namespace eng {

struct Destructible {
    static constexpr const char* kName = "Destructible";
    enum class Anchor : uint8_t { None, Ground };
    std::string asset;       ///< its fracture asset (.fracture.json)
    float strength = 150.0f; ///< joules of impact it takes to break (a 1 kg ball at 17 m/s; a 5 kg crate dropped 3 m)
    float spread = 0.35f;    ///< how much comes loose at once: of its size, at just enough impact (more past that)
    Anchor anchor = Anchor::None; ///< Ground: the bottom row holds on to the ground (walls; static and not on the ground, e.g. on another one: it rests there); None: it all falls (props)
    std::string effect;      ///< played where it breaks; empty: the asset's
    void fields(Fields& f);
};

/// A chunk of something broken (runtime only): which pieces, still glued, and when it came off.
struct DebrisChunk {
    std::shared_ptr<const BuiltFracture> fracture;
    std::vector<uint16_t> pieces;
    float strength = 0.0f, spread = 0.0f;
    bool anchored = false;
    float born = 0.0f;
    float fading = -1.0f; // seconds into its fade (-1: not fading)
    Vector3 scale{1, 1, 1};
    std::string effect;
    MeshRenderer look;                   // how its pieces are drawn (the whole's material, tint, pivot)
    float density = 1.0f, friction = 0.6f, restitution = 0.0f;
    float fellFrom = 0.0f; // height it broke at: 200 m below that it's fallen off the world (removed)
    float sink = 0.0f;     // fading, a big piece: how far it sinks into the ground
    uint32_t wreck = 0;    // the broken thing it's part of, drawn in one go (DestructionSubsystem::collectDraws); 0: its own Piece entities
    Matrix offset{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // its pieces' place from the entity (a bit turns about its middle)
    float asleep = 0.0f;   // s its body has been asleep (or the bit at rest)
    bool still = false;    // settled: a static body (or a bit at rest), drawn with the wreck's still pieces (cached shadows)
};

/// A Destructible that broke (runtime only): switched off (Inactive) while its pieces are out, and back as it was
/// when the simulation stops; the pieces are Transient (never saved, removed at Stop).
struct Broken {
    bool wasInactive = false;
};
/// Part of the level when Play started (runtime only): broken, it's kept switched off to come back at Stop.
/// Destructibles spawned during Play are removed outright when they break (nothing to come back to).
struct LevelOriginal {};

/// A small loose piece (runtime only): no body, it flies, spins and bounces on the ground found under it, then rests.
struct DebrisBit {
    Vector3 velocity{}, spin{};
    float ground = 0.0f, radius = 0.05f;
    float recheck = 0.0f; // s until the ground under it is looked up again (what it landed on may be gone: fading rubble)
    float owed = 0.0f;    // far: time not yet moved (far bits move every other step)
    bool resting = false;
    bool far = false;     // broken past Far Distance: moved at half rate
};

/// Project Settings > Destruction (project.json settings.plugins.Destruction).
struct DebrisSettings {
    enum class Keep : uint8_t { Stay, Fade };
    Keep keep = Keep::Fade;
    float lifetime = 8.0f;  ///< s before loose debris fades (Fade)
    float fadeTime = 1.0f;  ///< s it takes to shrink away
    int maxPieces = 400;    ///< loose pieces at most: past this the oldest fade now (0: no limit) (stage 2)
    int maxBodies = 5000;   ///< loose pieces with collision at most: past this the oldest become bits (no collision or shadow;
                            ///< they keep falling and bounce on the ground under them) (stage 1; 0: no limit)
    float pulverize = 0.25f;     ///< 0..1: of the loose pieces near the impact, this share turns to dust (smallest first); a fracture asset can set its own
    float pulverizeReach = 0.6f; ///< 0..1: how near: of the way from the impact to the farthest piece knocked loose
    float passThrough = 0.4f;    ///< m: loose pieces smaller than this don't collide with each other (they still land on everything
                                 ///< else): far fewer contacts in a pile; bigger ones stack (0: all collide)
    float farDistance = 60.0f;   ///< m from the nearest camera: breaks past this are simplified (0: off)
    float farKeep = 0.5f;        ///< 0.1..1: of the loose pieces of a far break, this share is kept (the rest dust), grown so the
                                 ///< rubble looks as much; all fly without collision (bits), moved every other step
    float physicsBudget = 10.0f; ///< ms: the physics wrangler lowers destruction quality while a physics step (with breaking) takes longer (0: off)
    float smallSize = 0.2f;  ///< m: loose pieces smaller than this fly without collision (no body: cheap, they land on the ground below)
    float tinySize = 0.06f;  ///< m: loose pieces smaller than this are gone with the dust (never spawned)
    float hideUnder = 2.0f;  ///< pixels: pieces that would draw smaller than this on screen are left out (0: always drawn)
    int shadowCascades = 2;   ///< moving debris casts into only the nearest this many shadow cascades (0: none; settled debris: all, cached)
    float breakBudget = 3.0f; ///< ms of breaking a physics step: more breaks than fit wait for the next steps (a collapse spreads over frames; the first always goes)
    bool drawInAreas = false; ///< a broken thing over kArea (16 m) draws in 16 m parts, each culled on its own: only pays for huge ones (more draw calls)
    /// What of broken static things light still bounces off and is blocked by (global illumination): nothing, what still
    /// stands, or settled rubble at least giRubbleSize across too. Loose, moving pieces never.
    enum class GI : uint8_t { Off, Standing, Rubble };
    GI gi = GI::Standing;
    float giRubbleSize = 1.0f; ///< m
    float stillAfter = 2.0f; ///< s asleep before a loose piece is set still: a static body, cached in the shadows (0: never); a blast or a break under it wakes it
    // How breaking throws pieces about.
    float kick = 1.0f;       ///< times how hard an impact throws the loose pieces (0: they just drop)
    float bounce = 0.05f;    ///< 0..1: how much pieces bounce off the ground and each other
    float settle = 0.4f;     ///< 1/s: air drag on pieces' motion and spin (higher: they roll less and come to rest sooner)
    // Dust (Cloud effects): what a break puffs.
    std::string dust;        ///< a cloud effect (.cloud.json); empty: the engine's (engine:effects/Dust.cloud.json)
    float dustAmount = 1.0f; ///< times as many puffs
    float dustSize = 1.0f;   ///< times as big
    float crumbleTime = 2.0f; ///< s a break keeps crumbling dust after its burst
    bool dustTint = true;    ///< off: no dust takes the cut faces' colour, whatever its fracture asset says
    [[nodiscard]] static DebrisSettings fromJson(const std::string& text);
    [[nodiscard]] std::string toJson() const;
};

class DestructionSubsystem final : public SceneSubsystem {
public:
    explicit DestructionSubsystem(Scene& scene);
    ~DestructionSubsystem() override;

    /// Breaks `e` (a Destructible or a chunk of one) as if hit at `point` (world) with `energy` joules, pushing
    /// the loose pieces away from it. False: not breakable, or not hard enough.
    bool damage(entt::entity e, Vector3 point, float energy, Vector3 push = {});
    [[nodiscard]] FractureLibrary& library() noexcept { return library_; }
    [[nodiscard]] const DebrisSettings& debris() const noexcept { return debris_; }
    void setDebris(const DebrisSettings& s) noexcept { debris_ = s; }
    /// Breaks puff this cloud effect instead of the asset's or the project's (the Fracture Editor previews unsaved
    /// edits with it); nullopt: back to normal.
    void setDustOverride(std::optional<CloudEffect> effect) { dustOverride_ = std::move(effect); }
    /// Loose debris chunks right now, and their pieces.
    [[nodiscard]] size_t chunks() const;
    [[nodiscard]] size_t loosePieces() const;
    [[nodiscard]] uint64_t breaks() const noexcept { return breaks_; }

    const char* settingsKey() const override { return "destruction"; }
    void readSettings(const nlohmann::json&) override {}
    void writeSettings(nlohmann::json&) const override {}
    void resetSettings() override {}
    void configure(const ProjectSettings& settings) override;
    void beforePhysicsStep(float dt) override;
    void afterPhysicsStep(float dt) override;
    void stoppedSimulating() override;
    void visitStaticParts(MaterialLibrary& materials, const StaticPartVisitor& visit) const override;
    void startedSimulating() override;
    void explosion(Vector3 at, float radius, float energy) override;
    /// Every broken thing's pieces, one draw each (the PIECES shader variants; a matrix per piece).
    void collectDraws(const DrawRequest& view, std::vector<SubsystemDraw>& out) override;
    /// Each Destructible's material in the PIECES variant (what its broken pieces draw with).
    void materialsUsed(std::vector<MaterialUse>& out) const override;
    /// Broken things being drawn (one draw each).
    [[nodiscard]] size_t wrecks() const noexcept { return wrecks_.size(); }
    /// Puts broken Destructibles back whole and removes every piece (Stop does this; a level restart can too).
    void restoreAll();
    /// What the last physics step's breaking cost (CPU), and the last view's draws (tests, the profiler).
    struct Timing {
        double breakMs = 0.0, structureMs = 0.0, drawsMs = 0.0;
        uint32_t breaks = 0, bodies = 0, bits = 0;
        uint32_t pulverized = 0, demoted = 0, farDropped = 0; // farDropped: pieces of far breaks left out (Far Keep) // this step: pieces turned to dust on breaking; bodies made bits (over Max Bodies)
        double stepMs = 0.0;                  // a physics step with its breaking, smoothed (what the wrangler watches)
    };
    /// The physics wrangler's destruction quality: 1 as set, down to kMinQuality while steps run over Physics Budget
    /// (fewer bodies and pieces, more pulverized and flying without collision); it recovers slowly when there's room.
    [[nodiscard]] float quality() const noexcept { return quality_; }
    static constexpr float kMinQuality = 0.15f;
    /// The settings as the wrangler has them now.
    struct Limits {
        size_t bodies, pieces; // 0: no limit
        float pulverize, smallSize;
    };
    [[nodiscard]] Limits limits() const noexcept;
    [[nodiscard]] const Timing& timing() const noexcept { return timing_; }
    /// Breaks waiting for a later step (Break Budget).
    [[nodiscard]] size_t breaksWaiting() const noexcept { return waiting_.size(); }
    /// The scene's Structures (built at Play start).
    [[nodiscard]] const Structures& structures() const noexcept { return structures_; }

private:
    friend class Structures;
    struct Source; // what's breaking: a whole or a chunk
    [[nodiscard]] bool breakable(entt::entity e) const;
    /// Anchor: Ground holds only what stands on the ground (anything that isn't Destructible): at Play start, a static
    /// one that stands on another breakable (or on nothing) turns dynamic and rests there, so it comes down with it.
    void holdOnlyOnTheGround();
    [[nodiscard]] bool onTheGround(entt::entity e);
    bool shatter(entt::entity e, Vector3 point, float energy, Vector3 push, entt::entity hitter, Vector3 into, float speed);
    void spawnEffect(const std::string& name, Vector3 at);
    entt::entity spawnBit(const DebrisChunk& src, uint16_t piece, Vector3 at, Quaternion rot, Vector3 scale, Vector3 v0, Vector3 w0, Vector3 com0,
                  Vector3 from, Vector3 into, float kick, Vector3 push);
    void moveBits(float dt);
    [[nodiscard]] static Color dustColor(const BuiltFracture& f);
    /// Puffs dust for something of `f` breaking at `at`, `across` m big: `share` of the effect's rate, for `duration`
    /// s (0: the effect's own).
    void puffDust(const BuiltFracture& f, const std::string& effect, Vector3 at, float across, float share, float duration, Vector3 velocity = {});
    void fade(float dt);
    /// Stage 1: a chunk's pieces become bits (no body), each carrying on as it moved.
    void demote(entt::entity e);
    void wrangle(float dt);

    FractureLibrary library_;
    float quality_ = 1.0f;
    uint64_t steps_ = 0;
    std::vector<Vector3> viewers_, viewersNext_; // the cameras drawn last frame (Far Distance is from the nearest)
    [[nodiscard]] float viewerDistance(Vector3 at) const;
    std::chrono::steady_clock::time_point stepStart_{};
    DebrisSettings debris_;
    Structures structures_;
    Timing timing_;
    /// Breaks waiting for the next steps (this one's Break Budget spent), oldest first; one per thing (the hardest).
    struct Waiting {
        entt::entity e;
        Vector3 point;
        float energy;
        Vector3 push;
        entt::entity hitter;
        Vector3 into;
        float speed;
    };
    std::vector<Waiting> waiting_;
    /// Breaks it now if this step's budget allows (or it's the first), else after the breaks already waiting.
    bool requestBreak(const Waiting& w);
    void breakWaiting();
    float clock_ = 0.0f;
    bool started_ = false;
    bool crumbling_ = false;
    std::optional<CloudEffect> dustOverride_; // shatter() is crumbling a settled chunk: all its pieces, gently, a little dust // the level's own Destructibles are marked LevelOriginal
    uint64_t breaks_ = 0;
    /// A broken thing: all its chunks and bits draw as one (its fracture asset's pieces model, a matrix per piece).
    struct Wreck {
        std::shared_ptr<const BuiltFracture> fracture;
        MeshRenderer look;           // the whole's, drawing the pieces model
        MeshRenderer stillLook;      // the same, static: the settled pieces (in the cached shadow map)
        uint64_t stillRevision = 0;  // changes whenever its still pieces do (re-caches their shadows)
        Matrix rest{};               // the pieces model where the whole stood when it broke: the draw's transform (patterns stay put on the pieces)
        /// This frame's draws of it: per area (a big wreck splits into kArea cells, so culling can leave out the parts not
        /// seen), moving and still apart; each a matrix per piece from `rest` (zero: not in this draw).
        std::vector<std::vector<Matrix>> areas;
    };
    static constexpr float kArea = 16.0f; // m: a wreck bigger than this draws in cells this big (big buildings: culled a part at a time)
    std::unordered_map<uint32_t, Wreck> wrecks_;
    uint32_t nextWreck_ = 0;
    void dropUnusedWrecks();
    /// Loose pieces asleep long enough go still (static); still ones near a blast or a break wake (what held them may be gone).
    void settle(float dt);
    void wake(Vector3 at, float radius);
};

namespace destruction {
/// Registers Destructible with the game registry (saved, the inspector, scripts). Once.
void registerTypes();
} // namespace destruction

} // namespace eng
