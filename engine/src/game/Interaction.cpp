#include "engine/game/Interaction.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <raymath.h>

#include "engine/core/Input.hpp"
#include "engine/game/Registry.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/script/ScriptSystem.hpp"

namespace eng {

namespace {

constexpr const char* kButtons[]{"use", "alt"};
constexpr const char* kModes[]{"press", "hold"};
constexpr const char* kWho[]{"anyone", "players", "nonPlayers"};

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

uint64_t optionKey(const Scene& scene, entt::entity what, int option) { return scene.idOf(what).value * 31u + static_cast<uint64_t>(option); }

bool truthy(const ScriptValue& v) {
    if (const bool* b = std::get_if<bool>(&v)) return *b;
    if (const auto* i = std::get_if<int64_t>(&v)) return *i != 0;
    if (const auto* r = std::get_if<EntityRef>(&v)) return static_cast<bool>(*r);
    return true;
}

/// Where `e` looks from and which way: its camera (first person), else its eye height and facing.
Ray aimOf(const entt::registry& reg, entt::entity e, const Interactor& who) {
    for (const entt::entity x : hierarchy::subtree(reg, e))
        if (reg.all_of<CameraComponent>(x) && !reg.all_of<Inactive>(x)) {
            const auto pose = hierarchy::worldPose(reg, x);
            return {pose.position, Vector3RotateByQuaternion({0, 0, -1}, pose.rotation)};
        }
    const auto pose = hierarchy::worldPose(reg, e);
    return {Vector3Add(pose.position, {0, who.eyeHeight, 0}), Vector3RotateByQuaternion({0, 0, -1}, pose.rotation)};
}

/// The interactable `e` is part of (itself or the nearest above it), or null.
entt::entity interactableOf(const entt::registry& reg, entt::entity e) {
    for (; e != entt::null; e = hierarchy::parentOf(reg, e))
        if (const auto* it = reg.try_get<Interactable>(e); it && it->enabled && !reg.all_of<Inactive>(e)) return e;
    return entt::null;
}

entt::entity rootOf(const entt::registry& reg, entt::entity e) {
    for (entt::entity p = hierarchy::parentOf(reg, e); p != entt::null; p = hierarchy::parentOf(reg, p)) e = p;
    return e;
}

/// Whether `a` and `b` are parts of the same thing (one under the other, or the same).
bool related(const entt::registry& reg, entt::entity a, entt::entity b) {
    return a == b || hierarchy::isAncestor(reg, a, b) || hierarchy::isAncestor(reg, b, a);
}

bool buttonDown(const Input& input, InteractButton b, PlayerId p) {
    const char* action = b == InteractButton::Use ? "interact" : "interact2";
    if (input.map().find(action)) return input.down(action, p);
    // Unbound: E / F, pad X / Y.
    const Control key{Control::Kind::Key, static_cast<uint16_t>(b == InteractButton::Use ? KEY_E : KEY_F)};
    const Control pad{Control::Kind::PadButton, static_cast<uint16_t>(b == InteractButton::Use ? GAMEPAD_BUTTON_RIGHT_FACE_LEFT : GAMEPAD_BUTTON_RIGHT_FACE_UP)};
    return input.down(key, p) || input.down(pad, p);
}

struct SwitchedOff { // runtime: a light an action switched off, and how bright it was
    float intensity = 0.0f;
};

std::vector<Interactions::Action>& actionList() {
    static std::vector<Interactions::Action> list;
    return list;
}

} // namespace

void InteractOption::fields(Fields& f) {
    f("label", label, {.tip = "What the prompt says: Open, Pick up, Talk"});
    f("button", button, {.tip = "Which button: Use (interact: E, pad X) or Alt (interact2: F, pad Y)", .names = kButtons});
    f("mode", mode, {.tip = "Press, or Hold for Hold Time seconds", .names = kModes});
    f("holdTime", holdTime, {.min = 0.1f, .max = 5.0f, .tip = "Seconds a Hold option is held down"});
    f("target", target, {.tip = "Whose function runs (a lever's door). None: this entity"});
    f("call", call, {.tip = "A function of the target's script (it can take who and the label: open(by, label)) or a component action. "
                            "Empty: only the events (when me.interacted(by, label))",
                     .hint = "call:target"});
    f("needs", needs, {.tip = "What the interactor must have: its script's hasItem(\"Key\") says yes, else something named Key attached under it"});
    f("condition", condition, {.tip = "A function of the target's script asked first: canOpen(by) returns true / false, or text saying why not",
                               .hint = "call:target"});
    f("cooldown", cooldown, {.min = 0.0f, .max = 30.0f, .tip = "Seconds before it can be used again"});
    f("once", once, {.tip = "Only once per Play"});
}

void Interactable::fields(Fields& f) {
    f("enabled", enabled, {.tip = "Off: nothing can interact with it (scripts: me.writeField(\"Interactable\", \"enabled\", false))"});
    f("name", name, {.tip = "What prompts call it (Door). Empty: the entity's name"});
    f("range", range, {.min = 0.2f, .max = 20.0f, .tip = "How near the interactor's eye must be, meters"});
    f("who", who, {.tip = "Who may use it: anyone, player-controlled interactors, or the others (NPCs)", .names = kWho});
    f("options", options, {.tip = "What can be done with it: each option has its own button, requirements and function"});
}

void Interactor::fields(Fields& f) {
    f("reach", reach, {.min = 0.5f, .max = 20.0f, .tip = "How far it can interact, meters"});
    f("aimAssist", aimAssist, {.min = 0.0f, .max = 30.0f, .tip = "Degrees: an interactable this near the aim counts even when the aim misses it"});
    f("eyeHeight", eyeHeight, {.min = 0.0f, .max = 3.0f, .tip = "Without a camera under it: where it looks from, above its origin"});
    f("playerInput", playerInput, {.tip = "Its player's interact buttons use it (interact / interact2). Off: only scripts, me.interact() (NPCs)"});
}

// ---- registration and actions ----

void Interactions::registerTypes() {
    static const bool once = [] {
        game::registry().addComponent<Interactable>();
        game::registry().addComponent<Interactor>();
        // A light switched off keeps its intensity aside (SwitchedOff) for switching it back on.
        const auto light = [](int to) { // 0 off, 1 on, -1 toggle
            return [to](Scene& s, entt::entity t, entt::entity) {
                auto& reg = s.registry();
                auto* l = reg.try_get<Light>(t);
                if (!l) return;
                const bool on = !reg.all_of<SwitchedOff>(t) && l->intensity > 0.0f;
                const bool want = to < 0 ? !on : to == 1;
                if (want == on) return;
                if (want) {
                    const auto* off = reg.try_get<SwitchedOff>(t);
                    l->intensity = off ? off->intensity : (l->intensity > 0.0f ? l->intensity : 6.0f);
                    reg.remove<SwitchedOff>(t);
                } else {
                    reg.emplace_or_replace<SwitchedOff>(t, l->intensity);
                    l->intensity = 0.0f;
                }
            };
        };
        addAction({"Light.toggle", Light::kName, light(-1)});
        addAction({"Light.on", Light::kName, light(1)});
        addAction({"Light.off", Light::kName, light(0)});
        addAction({"SequencePlayer.play", SequencePlayer::kName, [](Scene& s, entt::entity t, entt::entity) {
                       if (auto* p = s.registry().try_get<SequencePlayer>(t)) p->playing = true, p->started = false, p->time = 0.0f;
                   }});
        addAction({"SequencePlayer.stop", SequencePlayer::kName, [](Scene& s, entt::entity t, entt::entity) {
                       if (auto* p = s.registry().try_get<SequencePlayer>(t)) p->playing = false;
                   }});
        addAction({"Entity.destroy", "", [](Scene& s, entt::entity t, entt::entity) { s.destroy(t); }});
        addAction({"Entity.hide", "", [](Scene& s, entt::entity t, entt::entity) { s.registry().emplace_or_replace<Inactive>(t); }});
        addAction({"Interactable.disable", Interactable::kName, [](Scene& s, entt::entity t, entt::entity) {
                       if (auto* i = s.registry().try_get<Interactable>(t)) i->enabled = false;
                   }});
        return true;
    }();
    (void)once;
}

void Interactions::addAction(Action action) {
    auto& list = actionList();
    std::erase_if(list, [&](const Action& a) { return a.name == action.name; }); // a later one replaces it
    list.push_back(std::move(action));
}

const std::vector<Interactions::Action>& Interactions::actions() { return actionList(); }

std::vector<std::string> Interactions::actionsFor(const Scene& scene, entt::entity target) {
    std::vector<std::string> out;
    auto& reg = const_cast<entt::registry&>(scene.registry()); // ComponentType::get takes it mutable; nothing changes
    const auto has = [&](const std::string& component) {
        if (component.empty()) return true;
        if (component == Light::kName) return reg.all_of<Light>(target);
        if (component == SequencePlayer::kName) return reg.all_of<SequencePlayer>(target);
        const auto* type = game::registry().component(component);
        return type && type->get(reg, target);
    };
    for (const Action& a : actions())
        if (has(a.component)) out.push_back(a.name);
    return out;
}

// ---- the tick ----

void Interactions::reset() {
    states_.clear();
    lastUsed_.clear();
    used_.clear();
    warned_.clear();
    time_ = 0.0;
}

entt::entity Interactions::findFocus(Scene& scene, entt::entity by, const Interactor& who) const {
    const auto& reg = scene.registry();
    const Ray aim = aimOf(reg, by, who);
    const entt::entity self = rootOf(reg, by);
    const auto inRange = [&](entt::entity what) {
        const auto& it = reg.get<Interactable>(what);
        const float d = Vector3Distance(aim.position, hierarchy::worldPose(reg, what).position);
        return d <= std::min(who.reach, it.range) + 0.5f; // + a little: range is to its middle, the ray hits its surface
    };
    // What the aim hits (skipping our own body).
    const auto hit = scene.physics().raycast({aim.position.x, aim.position.y, aim.position.z},
                                             {aim.direction.x * who.reach, aim.direction.y * who.reach, aim.direction.z * who.reach},
                                             static_cast<uint32_t>(entt::to_integral(self)));
    float wall = who.reach;
    if (hit) {
        const auto e = static_cast<entt::entity>(hit->userData);
        wall = hit->fraction * who.reach;
        if (reg.valid(e))
            if (const entt::entity what = interactableOf(reg, e); what != entt::null && !related(reg, what, self) && inRange(what)) return what;
    }
    // Else the interactable nearest the aim, within aim assist and not behind what the aim hit.
    entt::entity best = entt::null;
    float bestAngle = who.aimAssist * DEG2RAD;
    for (auto [e, it] : reg.view<const Interactable>(entt::exclude<Inactive>).each()) {
        if (!it.enabled || related(reg, e, self)) continue;
        const Vector3 to = Vector3Subtract(hierarchy::worldPose(reg, e).position, aim.position);
        const float d = Vector3Length(to);
        if (d < 1e-4f || d > std::min(who.reach, it.range) || d > wall + 0.5f) continue;
        const float angle = Vector3Angle(aim.direction, to);
        if (angle < bestAngle) bestAngle = angle, best = e;
    }
    return best;
}

InteractOffer Interactions::evaluate(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity what, int option) {
    auto& reg = scene.registry();
    const auto& it = reg.get<Interactable>(what);
    const InteractOption& o = it.options[static_cast<size_t>(option)];
    InteractOffer offer{option, o.button, o.mode, o.label, false, {}};
    const auto no = [&](std::string why) {
        offer.reason = std::move(why);
        return offer;
    };
    const auto* who = reg.try_get<Interactor>(by);
    const bool player = who && who->playerInput;
    if (!it.enabled) return no("Off");
    if (it.who == InteractWho::Players && !player) return no("Players only");
    if (it.who == InteractWho::NonPlayers && player) return no("Not for players");
    const uint64_t key = optionKey(scene, what, option);
    if (o.once && used_.contains(key)) return no("Used");
    if (const auto last = lastUsed_.find(key); o.cooldown > 0.0f && last != lastUsed_.end() && time_ - last->second < o.cooldown)
        return no("Wait");
    if (!o.needs.empty()) {
        const ScriptValue item = o.needs;
        const ScriptCallResult r = scripts.call(by, "hasItem", {&item, 1});
        bool have = r.found ? r.ok && truthy(r.value) : false;
        if (!r.found) { // no hasItem(): something with that name attached under it
            const std::string want = lower(o.needs);
            for (const entt::entity x : hierarchy::subtree(reg, by))
                if (const auto* tag = reg.try_get<Tag>(x); x != by && tag && lower(tag->name) == want) have = true;
        }
        if (!have) return no("Needs " + o.needs);
    }
    if (!o.condition.empty()) {
        const entt::entity target = o.target ? scene.find(o.target.id) : what;
        const ScriptValue args[]{EntityRef{scene.idOf(by)}, o.label};
        const ScriptCallResult r = target == entt::null ? ScriptCallResult{} : scripts.call(target, o.condition, args);
        if (!r.found) {
            if (warned_.insert("cond:" + o.condition).second)
                TraceLog(LOG_WARNING, "INTERACT: condition '%s' isn't a function of the target's script; ignored", o.condition.c_str());
        } else if (!r.ok) {
            return no("Error");
        } else if (const auto* text = std::get_if<std::string>(&r.value)) {
            if (!text->empty()) return no(*text);
        } else if (!truthy(r.value)) {
            return no("Can't");
        }
    }
    offer.allowed = true;
    return offer;
}

void Interactions::run(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity what, int option) {
    auto& reg = scene.registry();
    const InteractOption o = reg.get<Interactable>(what).options[static_cast<size_t>(option)]; // a copy: the call may change the component
    const uint64_t key = optionKey(scene, what, option);
    lastUsed_[key] = time_;
    if (o.once) used_.insert(key);
    const EntityRef byRef{scene.idOf(by)}, whatRef{scene.idOf(what)};
    if (!o.call.empty()) {
        const entt::entity target = o.target ? scene.find(o.target.id) : what;
        if (target == entt::null) {
            TraceLog(LOG_WARNING, "INTERACT: '%s' points at an entity that isn't there", o.label.c_str());
        } else if (const auto a = std::ranges::find(actions(), o.call, &Action::name); a != actions().end()) {
            a->run(scene, target, by);
        } else {
            const ScriptValue args[]{byRef, o.label};
            if (!scripts.call(target, o.call, args).found && warned_.insert("call:" + o.call).second)
                TraceLog(LOG_WARNING, "INTERACT: '%s' isn't a function of the target's script or an action", o.call.c_str());
        }
    }
    const ScriptValue toThing[]{byRef, o.label}, toWho[]{whatRef, o.label};
    if (reg.valid(what)) scripts.entityEvent(what, "interacted", toThing); // when me.interacted(by, label)
    if (reg.valid(by)) scripts.entityEvent(by, "interactedWith", toWho);   // when me.interactedWith(what, label)
}

bool Interactions::interact(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity what, std::string_view label, std::string* why) {
    auto& reg = scene.registry();
    const auto* it = reg.valid(what) ? reg.try_get<Interactable>(what) : nullptr;
    if (!it || !reg.valid(by)) {
        if (why) *why = "Nothing to interact with";
        return false;
    }
    std::string reason = "No such option";
    for (int i = 0; i < static_cast<int>(it->options.size()); ++i) {
        const InteractOption& o = it->options[static_cast<size_t>(i)];
        if (label.empty() ? o.button != InteractButton::Use : lower(o.label) != lower(label)) continue;
        const InteractOffer offer = evaluate(scene, scripts, by, what, i);
        if (offer.allowed) return run(scene, scripts, by, what, i), true;
        reason = offer.reason;
    }
    if (why) *why = reason;
    return false;
}

void Interactions::tick(Scene& scene, Input& input, ScriptSystem& scripts, float dt) {
    time_ += dt;
    auto& reg = scene.registry();
    std::erase_if(states_, [&](const auto& kv) { return !reg.valid(kv.first) || !reg.all_of<Interactor>(kv.first); });
    std::vector<entt::entity> interactors;
    for (auto [e, who] : reg.view<const Interactor>(entt::exclude<Inactive>).each()) interactors.push_back(e);
    for (const entt::entity e : interactors) { // a call may add or remove interactors: walk a copy
        if (!reg.valid(e) || !reg.all_of<Interactor>(e)) continue;
        const Interactor who = reg.get<Interactor>(e);
        InteractorState& st = states_[e];
        const entt::entity focus = findFocus(scene, e, who);
        if (focus != st.focus) st.holding = -1, st.held = 0.0f;
        st.focus = focus;
        st.offers.clear();
        if (focus != entt::null)
            for (int i = 0; i < static_cast<int>(reg.get<Interactable>(focus).options.size()); ++i) st.offers.push_back(evaluate(scene, scripts, e, focus, i));
        if (!who.playerInput) continue;
        const PlayerId p = hierarchy::ownerOf(reg, e);
        for (const InteractButton b : {InteractButton::Use, InteractButton::Alt}) {
            const auto bi = static_cast<size_t>(b);
            const bool down = buttonDown(input, b, p), pressed = down && !st.wasDown[bi];
            st.wasDown[bi] = down;
            const auto offer = std::ranges::find_if(st.offers, [&](const InteractOffer& o) { return o.button == b && o.allowed; });
            if (offer == st.offers.end() || focus == entt::null) {
                if (st.holding >= 0 && !down) st.holding = -1, st.held = 0.0f;
                continue;
            }
            if (offer->mode == InteractMode::Press) {
                if (pressed) run(scene, scripts, e, focus, offer->option);
                continue;
            }
            // Hold: fills while down; done at holdTime, then it needs a new press.
            if (pressed) st.holding = offer->option, st.held = 0.0f;
            if (st.holding != offer->option) continue;
            if (!down) {
                st.holding = -1, st.held = 0.0f;
                continue;
            }
            st.held += dt;
            if (st.held >= reg.get<Interactable>(focus).options[static_cast<size_t>(offer->option)].holdTime) {
                st.holding = -1, st.held = 0.0f;
                run(scene, scripts, e, focus, offer->option);
            }
        }
    }
}

const InteractorState* Interactions::state(entt::entity interactor) const {
    const auto it = states_.find(interactor);
    return it == states_.end() ? nullptr : &it->second;
}

std::string Interactions::prompt(const Scene& scene, entt::entity interactor, InteractButton button) const {
    const InteractorState* st = state(interactor);
    if (!st || st->focus == entt::null || !scene.registry().valid(st->focus)) return {};
    const auto offer = std::ranges::find_if(st->offers, [&](const InteractOffer& o) { return o.button == button && o.allowed; });
    const auto any = std::ranges::find_if(st->offers, [&](const InteractOffer& o) { return o.button == button; });
    const InteractOffer* shown = offer != st->offers.end() ? &*offer : any != st->offers.end() ? &*any : nullptr;
    if (!shown) return {};
    const auto& it = scene.registry().get<Interactable>(st->focus);
    const auto* tag = scene.registry().try_get<Tag>(st->focus);
    const std::string name = !it.name.empty() ? it.name : tag ? tag->name : "";
    return (name.empty() ? "" : name + ": ") + shown->label + (shown->allowed ? "" : " (" + shown->reason + ")");
}

} // namespace eng
