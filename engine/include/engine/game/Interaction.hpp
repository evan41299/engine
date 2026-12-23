#pragma once
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <entt/entity/entity.hpp>

#include "engine/game/Fields.hpp"
#include "engine/game/Hands.hpp"

namespace eng {

class Input;
class Scene;
class ScriptSystem;

/// Interaction: an Interactor (a player's character, an NPC) looks at an Interactable and uses one of
/// its options. Each option says which button, how (press or hold), what it needs, and what it runs:
/// a function of a script (the door's `open(by)`) or a component action (`Light.toggle`), on the
/// interactable or on any entity it points at (a lever's target). Either way the interactable hears
/// `when me.interacted(by, label)` and the interactor `when me.interactedWith(what, label)`.
///
///     Interactable (on the thing)     options: label, button, mode, target, call, needs, condition...
///     Interactor (on who uses it)     reach, aim assist; its player's "interact" / "interact2" use it
///
/// Requirements, checked in order: enabled, who (players / not), range, once, cooldown, needs (the
/// interactor's script `hasItem("Key")` says yes, else it has a child named Key), condition (a function
/// of the target's script: `canOpen(by)` returning true/false, or text saying why not). An option that
/// fails stays offered, greyed out with the reason, so the prompt can say "Locked" instead of nothing.
/// Scripts: me.focus, me.interactPrompt / interactPromptAlt / interactAllowed / interactProgress,
/// me.interact(), me.interactWith(thing, "label"). Other players are interactables like anything else.

/// Use / Alt: the "interact" / "interact2" actions (E / F, pad X / Y by default). Held: while it's in a
/// hand (Hands), that hand's use button (useLeft / useRight: LT / RT); the function also gets the hand.
enum class InteractButton : uint8_t { Use, Alt, Held };
enum class InteractMode : uint8_t { Press, Hold };  ///< Hold: down for holdTime seconds
enum class InteractWho : uint8_t { Anyone, Players, NonPlayers };

struct InteractOption {
    std::string label = "Use";
    InteractButton button = InteractButton::Use;
    InteractMode mode = InteractMode::Press;
    float holdTime = 0.6f;
    EntityRef target;      ///< whose function runs: none = this entity
    std::string call;      ///< a function of the target's script (open / open(by) / open(by, label)), or an action (Light.toggle); "" = just the event
    std::string needs;     ///< what the interactor must have
    std::string condition; ///< a function of the target's script asked first: canOpen(by)
    float cooldown = 0.0f; ///< seconds before it can be used again
    bool once = false;     ///< then never again (this Play)
    void fields(Fields& f);
};

struct Interactable {
    static constexpr const char* kName = "Interactable";
    bool enabled = true;
    std::string name;  ///< what prompts call it; "" = the entity's name
    float range = 2.5f; ///< how near the interactor's eye must be
    InteractWho who = InteractWho::Anyone;
    std::vector<InteractOption> options{InteractOption{}};
    void fields(Fields& f);
};

struct Interactor {
    static constexpr const char* kName = "Interactor";
    float reach = 3.0f;       ///< how far it can interact (each interactable's range applies too)
    float aimAssist = 8.0f;   ///< degrees: an interactable this near the aim counts without being hit (gamepads, small things)
    float eyeHeight = 1.6f;   ///< with no camera under it: where it looks from, above its origin
    bool playerInput = true;  ///< its player's interact buttons use it; off: only scripts (me.interact()), an NPC
    void fields(Fields& f);
};

/// An option of the focused interactable, as the interactor sees it now.
struct InteractOffer {
    int option = -1;
    InteractButton button = InteractButton::Use;
    InteractMode mode = InteractMode::Press;
    std::string label;
    bool allowed = false;
    std::string reason; ///< why not (allowed = false)
};

/// What an interactor sees right now (runtime only).
struct InteractorState {
    entt::entity focus = entt::null;
    std::vector<InteractOffer> offers;
    int holding = -1; ///< the option being held down
    float held = 0.0f;
    bool wasDown[2]{};
    // Hands (when it has them)
    bool grabbable = false;       ///< the focus is a Pickup or a physics body it could pull
    bool grabAllowed = false;     ///< ...and it can pick it up or pull it now
    float focusMass = 0.0f;       ///< kg (grabbable)
    entt::entity hand[2]{entt::null, entt::null}; ///< held items, Left / Right (a two-handed one in both)
    entt::entity dragged = entt::null;
    float dragDistance = 0.0f;
    float pressing = -1.0f;       ///< seconds interact has been down on something grabbable (-1: not)
    float dropping[2]{-1.0f, -1.0f};
    float charge[2]{};            ///< 0..1: how far a throw is wound up (the item pulls back and shakes)
    int pressHand = -1;           ///< the empty hand whose trigger started this interact press (-1: interact itself)
    bool wasUse[2]{}, wasDrop[2]{};
};

class Interactions {
public:
    /// Registers Interactable / Interactor with game::registry() and the built-in actions. Idempotent.
    static void registerTypes();

    /// A component action a `call` can name ("Light.toggle"). `component`: offered (in the inspector) on
    /// entities with that component; "" = every entity. Plugins and game code add their own.
    struct Action {
        std::string name;
        std::string component;
        std::function<void(Scene&, entt::entity target, entt::entity by)> run;
    };
    static void addAction(Action action);
    [[nodiscard]] static const std::vector<Action>& actions();
    /// The actions offered for `target` (by its components).
    [[nodiscard]] static std::vector<std::string> actionsFor(const Scene& scene, entt::entity target);

    void reset(); ///< Play starts / stops: no focus, cooldowns or used-once options carried over
    /// One game tick, after scripts: every interactor's focus and offers, then players' buttons.
    void tick(Scene& scene, Input& input, ScriptSystem& scripts, float dt);
    /// `by` uses `what`'s option named `label` ("" = its first allowed Use option). False (and `why`) if not allowed.
    bool interact(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity what, std::string_view label, std::string* why = nullptr);
    [[nodiscard]] const InteractorState* state(entt::entity interactor) const;
    /// "Door: Open" (or "Door: Open (Locked)") for the focus's first option on `button`; "" = nothing.
    [[nodiscard]] std::string prompt(const Scene& scene, entt::entity interactor, InteractButton button) const;

    // ---- Hands (game/Hands.hpp) ----
    /// Into a free hand (right first; both for a two-handed one). False: not a Pickup, held, or no hand free.
    bool pickUp(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity item, int preferHand = -1); // 0 left, 1 right
    /// Lets go of what's in that hand: speed 0 drops it, more throws it along the aim.
    bool release(Scene& scene, ScriptSystem& scripts, entt::entity by, Hand hand, float speed);
    /// Starts pulling a physics body (it must be light enough). False if it can't.
    bool startDrag(Scene& scene, entt::entity by, entt::entity body);
    void stopDrag(entt::entity by);
    /// The heaviest thing `by` could pull now (strength, x 1.5 with both hands free; 0 with none free).
    [[nodiscard]] float pullStrength(const Scene& scene, entt::entity by) const;

private:
    [[nodiscard]] InteractOffer evaluate(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity what, int option);
    void run(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity what, int option, const char* hand = nullptr);
    [[nodiscard]] entt::entity findFocus(Scene& scene, entt::entity by, const Interactor& who) const;
    void handsTick(Scene& scene, Input& input, ScriptSystem& scripts, entt::entity by, InteractorState& st, float dt);
    void dragTick(Scene& scene, entt::entity by, InteractorState& st);
    void runHeld(Scene& scene, ScriptSystem& scripts, entt::entity by, entt::entity item, Hand hand);

    std::unordered_map<entt::entity, InteractorState> states_;
    std::unordered_map<uint64_t, double> lastUsed_; // (interactable id, option) -> when
    std::unordered_set<uint64_t> used_;              // once options already used
    std::unordered_set<std::string> warned_;         // missing functions, said once
    double time_ = 0.0;
};

} // namespace eng
