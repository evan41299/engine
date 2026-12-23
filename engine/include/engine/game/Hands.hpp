#pragma once
#include <raylib.h>

#include <entt/entity/entity.hpp>

#include "engine/game/Fields.hpp"

namespace eng {

/// Hands (with an Interactor): two hands that pick things up, use them and throw them, and pull
/// physics objects Skyrim-style. All C++ (game/Interaction.cpp drives it); what a held item *does*
/// is its own Interactable options with button Held, i.e. its script.
///
///     useLeft / useRight         LT / RT, RMB / LMB: with something in that hand, its Held options (its
///                                script); empty, it interacts: tap picks up into that hand, hold drags,
///                                else the focus's Use option. Both hands full: no interacting
///     interact (E)               the same with either hand (right first); pad X isn't used with Hands
///     dropLeft / dropRight       LB / RB, Z / C: tap drops, hold and let go throws (the longer, the farther:
///                                the item winds back and shakes as it charges)
///
/// Dragging: up to strength x carryFraction kg floats to the middle of the view; up to strength (x 1.5
/// with both hands free) drags along the ground, slower the heavier, and is let go past dragBreak.
/// Heavier: too heavy. A held item has no physics (PhysicsOff) and rides along under the camera, so it
/// counts for an option's Needs; a dragged one doesn't.
enum class Hand : uint8_t { Left, Right };

struct Pickup {
    static constexpr const char* kName = "Pickup";
    std::string name;      ///< what prompts call it; "" = the entity's name
    bool twoHanded = false; ///< takes both hands
    Vector3 holdOffset{};   ///< nudge from the hand's hold point (x right, y up, z toward you)
    Vector3 holdRotation{}; ///< degrees, in the hand
    void fields(Fields& f);
};

struct Hands {
    static constexpr const char* kName = "Hands";
    float strength = 60.0f;      ///< kg: the heaviest thing it can pull (both hands free: x 1.5)
    float carryFraction = 0.25f; ///< up to strength x this floats to the middle of the view; heavier drags on the ground
    float throwSpeed = 14.0f;    ///< m/s for a full-length throw
    float dragBreak = 2.5f;      ///< m: a dragged thing this far from where it's pulled to is let go
    Vector3 leftHold{-0.3f, -0.28f, -0.6f}, rightHold{0.3f, -0.28f, -0.6f}; ///< from the eye (camera)
    void fields(Fields& f);
};

/// Runtime, on an item in a hand.
struct HeldBy {
    entt::entity by = entt::null;
    Hand hand = Hand::Right; ///< two-handed: Right (both hands hold it)
};

} // namespace eng
