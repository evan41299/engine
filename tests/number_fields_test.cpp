// Editor number fields (editor/src/ui/NumberFields): drives Dear ImGui with simulated mouse and
// keyboard input, no window or GPU.
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

#include "ui/NumberFields.hpp"

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

/// One ImGui context with a fixed window; frame(draw) runs a frame drawing `draw` in it.
struct Harness {
    ImRect rect; // the last drawn field's frame
    Harness() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = {800, 600};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        unsigned char* px;
        int w, h;
        io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
        ui::configureNumberFields();
    }
    ~Harness() { ImGui::DestroyContext(); }
    void frame(const std::function<void()>& draw) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({600, 400});
        ImGui::Begin("Test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        ImGui::SetNextItemWidth(300);
        draw();
        rect = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        ImGui::End();
        ImGui::Render();
    }
    void mouse(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); }
    void button(bool down) { ImGui::GetIO().AddMouseButtonEvent(0, down); }
    void key(ImGuiKey k) {
        ImGui::GetIO().AddKeyEvent(k, true);
        ImGui::GetIO().AddKeyEvent(k, false);
    }
    void type(const char* text) { ImGui::GetIO().AddInputCharactersUTF8(text); }
    void selectAllAndType(const char* text) { type(text); }
    [[nodiscard]] static bool typing() {
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        return g.ActiveId != 0 && g.TempInputId == g.ActiveId;
    }
};

} // namespace

int main() {
    Harness h;
    float v = 0.5f;
    const auto slider = [&] { ui::SliderFloat("Value", &v, 0.0f, 1.0f, "%.3f"); };
    h.frame(slider);
    const float x0 = h.rect.Min.x, y = (h.rect.Min.y + h.rect.Max.y) * 0.5f, w = 300.0f; // the frame (the label's past it)

    // Dragging: pressing doesn't jump to the mouse; moving changes it by distance (a field width = the range).
    h.mouse(x0 + 280, y);
    h.frame(slider);
    h.button(true);
    h.frame(slider);
    check(v == 0.5f, "pressing a slider doesn't jump the value to the mouse");
    for (int i = 1; i <= 6; ++i) {
        h.mouse(x0 + 280 - 10.0f * static_cast<float>(i), y);
        h.frame(slider);
    }
    h.button(false);
    h.frame(slider);
    std::printf("     dragged 60 px left: %.3f (expected about %.3f)\n", v, 0.5 - 60.0 / w);
    check(std::fabs(v - (0.5f - 60.0f / w)) < 0.02f, "dragging moves it by the distance dragged");
    check(!Harness::typing(), "...and doesn't start typing");
    for (int i = 0; i < 40; ++i) { // drag far past the end: stays in range
        if (i == 0) h.button(true);
        h.mouse(x0 + 100 - 30.0f * static_cast<float>(i), y);
        h.frame(slider);
    }
    h.button(false);
    h.frame(slider);
    check(v == 0.0f, "dragging stops at the slider's range");

    // Click without moving: type a value; Enter applies and keeps typing with the text selected.
    h.mouse(x0 + 150, y);
    h.frame(slider);
    h.button(true);
    h.frame(slider);
    h.button(false);
    h.frame(slider);
    h.frame(slider);
    check(Harness::typing(), "a click without dragging starts typing");
    h.type("0.75");
    h.frame(slider);
    h.key(ImGuiKey_Enter);
    h.frame(slider);
    check(std::fabs(v - 0.75f) < 1e-6f, "Enter applies the typed value");
    h.frame(slider);
    check(Harness::typing(), "...and the field is still being typed in");
    h.type("0.25"); // replaces: the text is selected
    h.frame(slider);
    h.key(ImGuiKey_Enter);
    h.frame(slider);
    h.frame(slider);
    check(std::fabs(v - 0.25f) < 1e-6f, "typing again replaces the value (the text was selected)");
    h.type("99");
    h.frame(slider);
    h.key(ImGuiKey_Enter);
    h.frame(slider);
    check(v == 1.0f, "a typed value past the range is clamped to it");
    h.frame(slider);
    h.type("0.6");
    h.frame(slider);
    h.key(ImGuiKey_Escape);
    h.frame(slider);
    h.frame(slider);
    check(v == 1.0f && !Harness::typing(), "Esc cancels typing and leaves the field");

    // A field that disappears doesn't grab the keyboard when it comes back.
    h.mouse(x0 + 150, y);
    h.button(true);
    h.frame(slider);
    h.button(false);
    h.frame(slider);
    h.frame(slider);
    h.type("0.4");
    h.frame(slider);
    h.key(ImGuiKey_Enter);
    h.frame(slider);
    h.frame([] {}); // gone for a frame
    h.frame([] {});
    h.frame(slider);
    check(std::fabs(v - 0.4f) < 1e-6f && !Harness::typing(), "a field that went away doesn't resume typing later");

    // Ints and multi-component drags.
    int n = 3;
    const auto ints = [&] { ui::SliderInt("Count", &n, 1, 8); };
    h.mouse(x0 + 150, y);
    h.frame(ints);
    h.button(true);
    h.frame(ints);
    h.button(false);
    h.frame(ints);
    h.frame(ints);
    h.type("6");
    h.frame(ints);
    h.key(ImGuiKey_Enter);
    h.frame(ints);
    h.frame(ints);
    check(n == 6 && Harness::typing(), "int sliders type and keep typing too");
    h.key(ImGuiKey_Escape);
    h.frame(ints);

    float pos[3] = {1, 2, 3};
    const auto vec = [&] { ui::DragFloat3("Position", pos, 0.05f); };
    h.frame(vec);
    const float third = (300.0f - ImGui::GetStyle().ItemInnerSpacing.x * 2) / 3;
    h.mouse(x0 + third * 1.5f, y); // the middle component
    h.frame(vec);
    h.button(true);
    h.frame(vec);
    h.button(false);
    h.frame(vec);
    h.frame(vec);
    h.type("7");
    h.frame(vec);
    h.key(ImGuiKey_Enter);
    h.frame(vec);
    h.frame(vec);
    check(pos[0] == 1 && pos[1] == 7 && pos[2] == 3 && Harness::typing(), "Float3: click a component, type, Enter; still typing in it");
    h.type("8");
    h.frame(vec);
    h.key(ImGuiKey_Enter);
    h.frame(vec);
    check(pos[1] == 8, "...and typing again replaces it");
    h.frame(vec);
    const ImGuiID before = ImGui::GetCurrentContext()->ActiveId;
    h.key(ImGuiKey_Tab);
    h.frame(vec);
    h.frame(vec);
    h.type("9");
    h.frame(vec);
    h.key(ImGuiKey_Enter);
    h.frame(vec);
    std::printf("     after Tab: %.0f %.0f %.0f\n", pos[0], pos[1], pos[2]);
    check(before != 0 && pos[2] == 9 && pos[1] == 8, "Tab moves to the next field, ready to type");

    std::printf(failures ? "FAILED (%d failed)\n" : "ALL PASSED\n", failures);
    return failures ? 1 : 0;
}
