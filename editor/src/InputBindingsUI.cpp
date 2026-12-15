#include "InputBindingsUI.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

#include <imgui.h>
#include <imgui_stdlib.h>
#include <raylib.h>

namespace editor {

namespace {

using eng::Control;

struct State {
    std::string listening; // action waiting for "press something"
    int listenFrames = 0;  // the click that started listening mustn't be what it hears
    std::string newAction;
    std::string filter;
};

/// The first control pressed this frame: keys, gamepad 0's buttons, or a stick/trigger pushed most of the way.
std::optional<Control> heard() {
    for (int k = GetKeyPressed(); k != 0; k = GetKeyPressed())
        if (k != KEY_ESCAPE) return Control{Control::Kind::Key, static_cast<uint16_t>(k)};
    for (int b = 0; b < 5; ++b)
        if (IsMouseButtonPressed(b) && !ImGui::GetIO().WantCaptureMouse) return Control{Control::Kind::Mouse, static_cast<uint16_t>(b)};
    if (!IsGamepadAvailable(0)) return std::nullopt;
    if (const int b = GetGamepadButtonPressed(); b > 0) return Control{Control::Kind::PadButton, static_cast<uint16_t>(b)};
    for (int a = 0; a < 6; ++a) {
        const float v = GetGamepadAxisMovement(0, a);
        const bool trigger = a >= GAMEPAD_AXIS_LEFT_TRIGGER;
        if (trigger ? v > 0.2f : std::abs(v) > 0.6f) // triggers rest at -1
            return Control{trigger || v > 0 ? Control::Kind::PadAxisPos : Control::Kind::PadAxisNeg, static_cast<uint16_t>(a)};
    }
    return std::nullopt;
}

bool validName(const std::string& name) {
    return !name.empty() && std::ranges::all_of(name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

} // namespace

bool inputBindings(eng::InputMap& map) {
    static State st;
    bool changed = false;
    ImGui::TextDisabled("Scripts: input.down(\"jump\"), input.pressed, input.value, input.axis(\"left\", \"right\")");

    std::optional<size_t> removeAction;
    for (size_t i = 0; i < map.actions.size(); ++i) {
        eng::InputAction& action = map.actions[i];
        ImGui::PushID(action.name.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(action.name.c_str());
        ImGui::SameLine(140);

        std::optional<size_t> removeControl;
        for (size_t c = 0; c < action.controls.size(); ++c) {
            ImGui::PushID(static_cast<int>(c));
            if (ImGui::SmallButton((eng::controlName(action.controls[c]) + "  x").c_str())) removeControl = c;
            ImGui::SetItemTooltip("Remove this binding");
            ImGui::SameLine();
            ImGui::PopID();
        }
        if (removeControl) action.controls.erase(action.controls.begin() + static_cast<std::ptrdiff_t>(*removeControl)), changed = true;

        if (st.listening == action.name) {
            ImGui::TextColored({1, 0.85f, 0.4f, 1}, "press a key, button or stick... (Esc cancels)");
            if (IsKeyPressed(KEY_ESCAPE)) st.listening.clear();
            else if (++st.listenFrames > 1)
                if (const auto c = heard()) {
                    changed |= map.bind(action.name, *c);
                    st.listening.clear();
                }
        } else {
            if (ImGui::SmallButton("Listen")) st.listening = action.name, st.listenFrames = 0;
            ImGui::SetItemTooltip("Bind the next key, mouse button, gamepad button or stick you press");
            ImGui::SameLine();
            if (ImGui::SmallButton("+")) ImGui::OpenPopup("add");
            ImGui::SetItemTooltip("Pick a control from the list");
            ImGui::SameLine();
            if (ImGui::SmallButton("Delete")) removeAction = i;
        }
        if (ImGui::BeginPopup("add")) {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(), st.filter.clear();
            ImGui::InputTextWithHint("##filter", "filter", &st.filter);
            ImGui::BeginChild("names", {180, 240});
            for (const std::string_view name : eng::controlNames()) {
                if (!st.filter.empty() && name.find(eng::actionName(st.filter)) == std::string_view::npos) continue;
                if (ImGui::Selectable(std::string(name).c_str())) {
                    changed |= map.bind(action.name, *eng::parseControl(name));
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (removeAction) map.actions.erase(map.actions.begin() + static_cast<std::ptrdiff_t>(*removeAction)), changed = true;

    ImGui::SetNextItemWidth(160);
    const bool enter = ImGui::InputTextWithHint("##new", "new action", &st.newAction, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    const bool ok = validName(st.newAction) && !map.find(st.newAction);
    ImGui::BeginDisabled(!ok);
    if ((ImGui::Button("Add Action") || enter) && ok) {
        const std::string name = eng::actionName(st.newAction);
        if (!map.find(name)) {
            const auto at = std::ranges::lower_bound(map.actions, name, {}, &eng::InputAction::name);
            map.actions.insert(at, {name, {}});
            changed = true;
        }
        st.newAction.clear();
    }
    ImGui::EndDisabled();
    if (!st.newAction.empty() && !validName(st.newAction)) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "letters, digits and _ only");
    return changed;
}

} // namespace editor
