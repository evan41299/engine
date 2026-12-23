// Hands (game/Hands.hpp): picking up, holding, using, throwing, and Skyrim-style pulling.
#include <algorithm>
#include <cmath>

#include "engine/scene/Scene.hpp"
#include "engine/script/ScriptSystem.hpp"
#include "InteractionDetail.hpp"

namespace eng {

using namespace interaction_detail;

namespace {
constexpr float kHoldToDrag = 0.25f;  // interact down this long on something grabbable: drag instead of pick up
constexpr float kHoldToThrow = 0.3f;  // a drop button down this long: throw on letting go
constexpr float kFullThrow = 1.0f;    // ...this long: full throw speed
constexpr float kBothHands = 1.5f;    // pulling with both hands free

Vector3 velocityOf(Scene& scene, entt::entity e) {
    const auto* body = scene.registry().try_get<PhysicsBody>(e);
    if (!body) return {};
    const Vec3f v = scene.physics().velocity(body->id);
    return {v.x, v.y, v.z};
}

Vec3f phys(Vector3 v) { return {v.x, v.y, v.z}; }

/// Where a held item sits, under the eye.
Vector3 holdPoint(const Hands& hands, const Pickup& pick, Hand hand) {
    const Vector3 at = pick.twoHanded ? Vector3Lerp(hands.leftHold, hands.rightHold, 0.5f) : hand == Hand::Left ? hands.leftHold : hands.rightHold;
    return Vector3Add(at, pick.holdOffset);
}
} // namespace

void Pickup::fields(Fields& f) {
    f("name", name, {.tip = "What prompts call it. Empty: the entity's name"});
    f("twoHanded", twoHanded, {.tip = "Takes both hands"});
    f("holdOffset", holdOffset, {.speed = 0.01f, .tip = "Nudge from the hand's hold point, meters (x right, y up, z toward you)"});
    f("holdRotation", holdRotation, {.min = -180.0f, .max = 180.0f, .tip = "Turned in the hand, degrees"});
}

void Hands::fields(Fields& f) {
    f("strength", strength, {.min = 0.0f, .max = 1000.0f, .tip = "kg: the heaviest thing it can pull (x 1.5 with both hands free)"});
    f("carryFraction", carryFraction, {.min = 0.0f, .max = 1.0f,
                                       .tip = "Things up to strength x this float to the middle of the view; heavier ones drag along the ground"});
    f("throwSpeed", throwSpeed, {.min = 0.0f, .max = 60.0f, .tip = "m/s for a full-length throw (hold the drop button about a second)"});
    f("dragBreak", dragBreak, {.min = 0.5f, .max = 10.0f, .tip = "m: a dragged thing this far from where it's pulled to is let go"});
    f("leftHold", leftHold, {.speed = 0.01f, .tip = "Where the left hand holds things, from the eye (camera): x right, y up, z toward you"});
    f("rightHold", rightHold, {.speed = 0.01f, .tip = "The same for the right hand"});
}

float Interactions::pullStrength(const Scene& scene, entt::entity by) const {
    const auto* hands = scene.registry().try_get<Hands>(by);
    const InteractorState* st = state(by);
    if (!hands) return 0.0f;
    const int free = st ? (st->hand[0] == entt::null) + (st->hand[1] == entt::null) : 2;
    return free == 0 ? 0.0f : hands->strength * (free == 2 ? kBothHands : 1.0f);
}

bool Interactions::pickUp(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity item, int preferHand) {
    auto& reg = scene.registry();
    const auto* hands = reg.try_get<Hands>(by);
    const auto* pick = reg.valid(item) ? reg.try_get<Pickup>(item) : nullptr;
    if (!hands || !pick || reg.any_of<HeldBy, Inactive>(item)) return false;
    InteractorState& st = states_[by];
    Hand hand = Hand::Right;
    if (pick->twoHanded) {
        if (st.hand[0] != entt::null || st.hand[1] != entt::null) return false;
    } else if (preferHand == 0 && st.hand[0] == entt::null) {
        hand = Hand::Left; // the hand whose trigger picked it up
    } else if (st.hand[1] != entt::null) {
        if (st.hand[0] != entt::null) return false;
        hand = Hand::Left;
    }
    if (st.dragged == item) st.dragged = entt::null;
    // No physics while in a hand: it rides along under the eye.
    reg.remove<PhysicsBody>(item);
    reg.emplace_or_replace<PhysicsOff>(item);
    reg.emplace_or_replace<HeldBy>(item, by, hand);
    const entt::entity eye = eyeOf(reg, by);
    hierarchy::attach(reg, item, eye);
    auto& t = reg.get<TransformComponent>(item);
    t.position = holdPoint(*hands, *pick, hand);
    t.rotation = QuaternionFromEuler(pick->holdRotation.x * DEG2RAD, pick->holdRotation.y * DEG2RAD, pick->holdRotation.z * DEG2RAD);
    reg.emplace_or_replace<PreviousPose>(item, t.position, t.rotation); // no smear from where it was
    if (pick->twoHanded) st.hand[0] = st.hand[1] = item;
    else st.hand[static_cast<size_t>(hand)] = item;
    const ScriptValue toItem[]{EntityRef{scene.idOf(by)}, std::string(pick->twoHanded ? "both" : handName(hand))};
    scripts.entityEvent(item, "pickedUp", toItem); // when me.pickedUp(by, hand)
    return true;
}

bool Interactions::release(Scene& scene, ScriptSystem& scripts, entt::entity by, Hand hand, float speed) {
    auto& reg = scene.registry();
    const auto it = states_.find(by);
    if (it == states_.end()) return false;
    InteractorState& st = it->second;
    const entt::entity item = st.hand[static_cast<size_t>(hand)];
    if (item == entt::null) return false;
    for (entt::entity& h : st.hand)
        if (h == item) h = entt::null; // a two-handed one leaves both
    if (!reg.valid(item)) return true;
    hierarchy::attach(reg, item, entt::null); // where it is now, in the world
    reg.remove<HeldBy, PhysicsOff>(item);
    const Vector3 carried = velocityOf(scene, rootOf(reg, by));
    Vector3 v = carried;
    if (speed > 0.0f) {
        const auto* who = reg.try_get<Interactor>(by);
        Vector3 dir = aimOf(reg, by, who ? *who : Interactor{}).direction;
        dir = Vector3Normalize(Vector3Add(dir, {0, 0.12f, 0})); // a little up: throws arc
        v = Vector3Add(v, Vector3Scale(dir, speed));
    }
    if (const PhysicsBody* body = scene.ensureBody(item)) scene.physics().setVelocity(body->id, phys(v));
    const ScriptValue toItem[]{EntityRef{scene.idOf(by)}, speed > 0.0f};
    scripts.entityEvent(item, "dropped", toItem); // when me.dropped(by, thrown)
    return true;
}

bool Interactions::startDrag(Scene& scene, entt::entity by, entt::entity body) {
    auto& reg = scene.registry();
    const auto* pb = reg.valid(body) ? reg.try_get<PhysicsBody>(body) : nullptr;
    const auto* rb = pb ? reg.try_get<RigidBody>(body) : nullptr;
    if (!rb || rb->type != BodyType::Dynamic || reg.any_of<HeldBy, Inactive>(body)) return false;
    const float mass = scene.physics().mass(pb->id);
    if (mass <= 0.0f || mass > pullStrength(scene, by)) return false;
    InteractorState& st = states_[by];
    const auto* who = reg.try_get<Interactor>(by);
    const Ray aim = aimOf(reg, by, who ? *who : Interactor{});
    st.dragged = body;
    st.dragDistance = std::clamp(Vector3Distance(aim.position, hierarchy::worldPose(reg, body).position), 1.0f, who ? who->reach : 3.0f);
    return true;
}

void Interactions::stopDrag(entt::entity by) {
    if (const auto it = states_.find(by); it != states_.end()) it->second.dragged = entt::null;
}

void Interactions::dragTick(Scene& scene, entt::entity by, InteractorState& st) {
    auto& reg = scene.registry();
    const entt::entity e = st.dragged;
    const auto* body = reg.valid(e) && !reg.any_of<HeldBy, Inactive>(e) ? reg.try_get<PhysicsBody>(e) : nullptr;
    const auto* hands = reg.try_get<Hands>(by);
    if (!body || !hands) return void(st.dragged = entt::null);
    const float mass = scene.physics().mass(body->id), strength = pullStrength(scene, by);
    if (mass > strength || strength <= 0.0f) return void(st.dragged = entt::null); // took something in a hand meanwhile
    const auto* who = reg.try_get<Interactor>(by);
    const Ray aim = aimOf(reg, by, who ? *who : Interactor{});
    const Vector3 at = hierarchy::worldPose(reg, e).position;
    const Vec3f now = scene.physics().velocity(body->id);
    if (mass <= hands->strength * hands->carryFraction) {
        // Light: floats to the middle of the view, at the distance it was grabbed from (not too close).
        const Vector3 target = Vector3Add(aim.position, Vector3Scale(aim.direction, std::max(st.dragDistance, 1.2f)));
        const Vector3 to = Vector3Subtract(target, at);
        if (Vector3Length(to) > hands->dragBreak) return void(st.dragged = entt::null); // snagged behind something
        Vector3 v = Vector3Scale(to, 12.0f);
        if (const float l = Vector3Length(v); l > 15.0f) v = Vector3Scale(v, 15.0f / l);
        scene.physics().setVelocity(body->id, phys(v));
        return;
    }
    // Heavy: dragged along the ground toward the point ahead, slower the heavier; gravity keeps it down.
    Vector3 flat{aim.direction.x, 0.0f, aim.direction.z};
    flat = Vector3Length(flat) > 1e-4f ? Vector3Normalize(flat) : Vector3{0, 0, -1};
    const Vector3 target = Vector3Add(aim.position, Vector3Scale(flat, st.dragDistance));
    Vector3 to{target.x - at.x, 0.0f, target.z - at.z};
    if (Vector3Length(to) > hands->dragBreak) return void(st.dragged = entt::null); // out of range: let go
    const float top = std::clamp(3.0f * strength / mass, 0.4f, 3.0f); // m/s
    Vector3 v = Vector3Scale(to, 4.0f);
    if (const float l = Vector3Length(v); l > top) v = Vector3Scale(v, top / l);
    scene.physics().setVelocity(body->id, {v.x, now.y, v.z});
}

void Interactions::runHeld(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity item, Hand hand) {
    const auto* it = scene.registry().try_get<Interactable>(item);
    if (!it || !it->enabled) return;
    for (int i = 0; i < static_cast<int>(it->options.size()); ++i) {
        if (it->options[static_cast<size_t>(i)].button != InteractButton::Held) continue;
        if (evaluate(scene, scripts, by, item, i).allowed) return run(scene, scripts, by, item, i, handName(hand));
    }
}

void Interactions::handsTick(Scene& scene, Input& input, ScriptSystem& scripts, entt::entity by, InteractorState& st, float dt) {
    auto& reg = scene.registry();
    for (entt::entity& h : st.hand) // destroyed or taken away meanwhile
        if (h != entt::null && (!reg.valid(h) || !reg.all_of<HeldBy>(h) || reg.get<HeldBy>(h).by != by)) h = entt::null;
    const auto* who = reg.try_get<Interactor>(by);
    if (!who || !who->playerInput) {
        if (st.dragged != entt::null) dragTick(scene, by, st);
        return;
    }
    const PlayerId p = hierarchy::ownerOf(reg, by);

    // interact (E, or an empty hand's trigger): tap picks up (into that hand), hold drags; letting go ends a drag.
    int trigger = -1;
    const bool down = handsInteractDown(input, st, p, &trigger);
    if (down && !st.wasDown[0] && st.pressing < 0.0f) st.pressHand = trigger;
    if (st.dragged != entt::null) {
        if (!down) st.dragged = entt::null, st.pressing = -1.0f;
    } else if (down && st.pressing < 0.0f && !st.wasDown[0] && st.grabbable) {
        st.pressing = 0.0f; // a new press on something grabbable
    } else if (st.pressing >= 0.0f) {
        if (down) {
            st.pressing += dt;
            if (st.pressing >= kHoldToDrag && st.focus != entt::null) {
                if (!startDrag(scene, by, st.focus)) st.pressing = -1.0f; // too heavy: nothing
            }
        } else {
            if (st.pressing < kHoldToDrag && st.focus != entt::null) pickUp(scene, scripts, by, st.focus, st.pressHand);
            st.pressing = -1.0f;
        }
        if (st.dragged != entt::null) st.pressing = -1.0f;
    }
    if (st.dragged != entt::null) dragTick(scene, by, st);

    // Per hand: use (the held item's Held options), drop (tap) or throw (hold, then let go).
    for (const Hand hand : {Hand::Left, Hand::Right}) {
        const auto i = static_cast<size_t>(hand);
        const bool use = hand == Hand::Left ? controlDown(input, "useLeft", {"mouse2", "pad_lt"}, p) : controlDown(input, "useRight", {"mouse1", "pad_rt"}, p);
        if (use && !st.wasUse[i] && st.hand[i] != entt::null) runHeld(scene, scripts, by, st.hand[i], hand);
        st.wasUse[i] = use;
        const bool drop = hand == Hand::Left ? controlDown(input, "dropLeft", {"z", "pad_lb"}, p) : controlDown(input, "dropRight", {"c", "pad_rb"}, p);
        if (drop && st.dropping[i] < 0.0f && !st.wasDrop[i]) st.dropping[i] = 0.0f;
        else if (drop && st.dropping[i] >= 0.0f) st.dropping[i] += dt;
        // Winding up a throw: the item pulls back (and up, out to its side) the longer it's held, shaking more near full.
        const float charge = st.dropping[i] >= 0.0f ? std::clamp((st.dropping[i] - kHoldToThrow) / (kFullThrow - kHoldToThrow), 0.0f, 1.0f) : 0.0f;
        if (const entt::entity item = st.hand[i]; item != entt::null && (charge > 0.0f || st.charge[i] > 0.0f)) {
            const auto* hands = reg.try_get<Hands>(by);
            const auto* pick = reg.try_get<Pickup>(item);
            if (hands && pick) {
                const float side = hand == Hand::Left ? -1.0f : 1.0f, shake = 0.014f * charge * charge, t = static_cast<float>(time_);
                const Vector3 back{0.06f * side * charge + shake * std::sin(t * 53.0f), 0.07f * charge + shake * std::sin(t * 61.0f + 1.3f), 0.32f * charge};
                reg.get<TransformComponent>(item).position = Vector3Add(holdPoint(*hands, *pick, pick->twoHanded ? Hand::Right : hand), back);
            }
        }
        st.charge[i] = charge;
        if (!drop && st.dropping[i] >= 0.0f) {
            const float t = st.dropping[i];
            st.dropping[i] = -1.0f;
            const auto* hands = reg.try_get<Hands>(by);
            const float k = std::clamp((t - kHoldToThrow) / (kFullThrow - kHoldToThrow), 0.35f, 1.0f);
            release(scene, scripts, by, hand, t < kHoldToThrow || !hands ? 0.0f : hands->throwSpeed * k);
        }
        st.wasDrop[i] = drop;
    }
}

} // namespace eng
