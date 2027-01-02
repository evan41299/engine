#pragma once
// Structures: a building that holds itself up, and comes down under its own weight. Put a Structure on a parent and
// every Destructible under it becomes one structure at Play start: parts that touch are linked, parts standing on the
// ground (anything not breakable) are its anchors, and every part is held where it is (a static body) while it
// connects to an anchor, so a balcony on one wall or a beam between two stays up. A wall or column must stand on
// something that's held (it doesn't hang off the side of another), and a floor (a flat part) must be held near enough
// all round: its middle no more than Overhang past what holds it (a slab held along one edge only drops; a short
// balcony stays). When a part breaks:
//  - whatever no longer connects to an anchor lets go: some of it crumbles as it goes, the rest falls whole and breaks
//    where it lands (Crumble: how much of each);
//  - the weight above is worked out again: each part carries its own and what rests on it, handed down towards the
//    anchors (more to what's below than to what's beside), and a part carrying more than its footprint can hold
//    (Carries, kN a square metre: a thin column less than a wall) gives way, the worst first, one at a time (Delay
//    apart), so a collapse spreads.
// Nothing is worked out between breaks: a structure costs nothing until something in it breaks.
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

#include <entt/entity/registry.hpp>
#include <raylib.h>

#include <engine/game/Fields.hpp>

namespace eng {

class DestructionSubsystem;
class Scene;

struct Structure {
    static constexpr const char* kName = "Structure";
    float carries = 3000.0f; ///< kN each square metre of a part's footprint holds before it gives way (a 40 cm column: 480 kN)
    float crumble = 0.5f; ///< what loses its support: 0 falls whole (and breaks where it lands), 1 crumbles as it lets go
    float delay = 0.3f;   ///< s between one part giving way and the next (a collapse spreads, not all at once)
    float overhang = 1.6f; ///< m a floor may reach past what holds it up (a balcony); farther, it lets go
    float debrisDamage = 0.25f; ///< 0..1: how hard its own falling debris hits its parts (1: full impact energy; low: rubble doesn't knock out what's left)
    void fields(Fields& f);
};

/// The structures of a scene in Play (DestructionSubsystem's): built at Play start, worked out again after a break.
class Structures {
public:
    explicit Structures(DestructionSubsystem& owner, Scene& scene) : owner_(owner), scene_(scene) {}
    /// Play starts, before bodies are made: every Structure's parts, held (static: they stay its children).
    void collect();
    /// The first step (bodies made): linked, anchored (what stands on the ground), the weight worked out.
    void build();
    /// Each step: what broke since, what lets go, what gives way under the weight.
    void update(float dt);
    void clear();
    /// The Structure settings `e` is a part of, or null.
    [[nodiscard]] const Structure* settingsOf(entt::entity e) const;
    /// Part of a structure (it holds it: not left to rest on what's under it).
    [[nodiscard]] bool holds(entt::entity e) const { return partOf_.contains(e); }

    /// What a part carries now, its own weight and what it can carry (N), by entity (tests, the debug view); zeros if not a part.
    struct Load {
        float carried = 0.0f, own = 0.0f, capacity = 0.0f;
    };
    [[nodiscard]] Load load(entt::entity e) const;
    [[nodiscard]] size_t count() const noexcept { return built_.size(); }

private:
    struct Part {
        entt::entity e = entt::null;
        Vector3 lo{}, hi{};
        float weight = 0.0f; // N
        float capacity = 0.0f; // N: its footprint times Carries
        float carried = 0.0f;
        bool anchored = false, gone = false;
        std::vector<uint32_t> links;
    };
    enum class Act : uint8_t { GiveWay, Crumble, Fall };
    struct Event {
        float at;
        uint32_t part;
        Act act;
    };
    struct Built {
        entt::entity root = entt::null;
        Structure settings;
        std::vector<Part> parts;
        std::deque<Event> queue; // in time order
        bool dirty = false;
        uint32_t seed = 1;
    };
    void solve(Built& s);
    void act(Built& s, const Event& ev);
    [[nodiscard]] bool gone(entt::entity e) const;

    DestructionSubsystem& owner_;
    Scene& scene_;
    std::vector<Built> built_;
    std::unordered_map<entt::entity, std::pair<uint32_t, uint32_t>> partOf_; // entity -> (structure, part)
    float clock_ = 0.0f;
};

} // namespace eng
