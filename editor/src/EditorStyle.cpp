#include "EditorStyle.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace editor_style {

namespace {

ImVec4 mix(ImVec4 a, ImVec4 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}
ImVec4 alpha(ImVec4 c, float a) { return {c.x, c.y, c.z, a}; }

/// Sizes worth saving (what the Settings window and ImGui's style editor change).
struct Field {
    const char* name;
    float ImGuiStyle::* f = nullptr;
    ImVec2 ImGuiStyle::* v = nullptr;
};
const Field kFields[] = {
    {"FontScaleMain", &ImGuiStyle::FontScaleMain}, {"Alpha", &ImGuiStyle::Alpha},
    {"DisabledAlpha", &ImGuiStyle::DisabledAlpha}, {"WindowPadding", nullptr, &ImGuiStyle::WindowPadding},
    {"WindowRounding", &ImGuiStyle::WindowRounding}, {"WindowBorderSize", &ImGuiStyle::WindowBorderSize},
    {"WindowTitleAlign", nullptr, &ImGuiStyle::WindowTitleAlign}, {"ChildRounding", &ImGuiStyle::ChildRounding},
    {"ChildBorderSize", &ImGuiStyle::ChildBorderSize}, {"PopupRounding", &ImGuiStyle::PopupRounding},
    {"PopupBorderSize", &ImGuiStyle::PopupBorderSize}, {"FramePadding", nullptr, &ImGuiStyle::FramePadding},
    {"FrameRounding", &ImGuiStyle::FrameRounding}, {"FrameBorderSize", &ImGuiStyle::FrameBorderSize},
    {"ItemSpacing", nullptr, &ImGuiStyle::ItemSpacing}, {"ItemInnerSpacing", nullptr, &ImGuiStyle::ItemInnerSpacing},
    {"CellPadding", nullptr, &ImGuiStyle::CellPadding}, {"IndentSpacing", &ImGuiStyle::IndentSpacing},
    {"ScrollbarSize", &ImGuiStyle::ScrollbarSize}, {"ScrollbarRounding", &ImGuiStyle::ScrollbarRounding},
    {"GrabMinSize", &ImGuiStyle::GrabMinSize}, {"GrabRounding", &ImGuiStyle::GrabRounding},
    {"TabRounding", &ImGuiStyle::TabRounding}, {"TabBorderSize", &ImGuiStyle::TabBorderSize},
    {"TabBarBorderSize", &ImGuiStyle::TabBarBorderSize}, {"TabBarOverlineSize", &ImGuiStyle::TabBarOverlineSize},
    {"SeparatorTextBorderSize", &ImGuiStyle::SeparatorTextBorderSize},
    {"DockingSeparatorSize", &ImGuiStyle::DockingSeparatorSize}, {"ImageBorderSize", &ImGuiStyle::ImageBorderSize},
};

/// Charcoal greys with one accent: calmer than ImGui's default and easier on long sessions.
void engineTheme(ImGuiStyle& s) {
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 6.0f;
    s.ChildRounding = s.FrameRounding = s.PopupRounding = s.GrabRounding = s.TabRounding = 4.0f;
    s.ScrollbarRounding = 6.0f;
    s.WindowPadding = {8, 8};
    s.FramePadding = {8, 4};
    s.ItemSpacing = {8, 5};
    s.ItemInnerSpacing = {5, 4};
    s.WindowBorderSize = s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = s.TabBorderSize = 0.0f;
    s.DockingSeparatorSize = 2.0f;

    ImVec4* c = s.Colors;
    const ImVec4 bg{0.110f, 0.115f, 0.130f, 1}, panel{0.135f, 0.140f, 0.160f, 1}, frame{0.180f, 0.185f, 0.210f, 1};
    c[ImGuiCol_Text] = {0.88f, 0.89f, 0.92f, 1};
    c[ImGuiCol_TextDisabled] = {0.50f, 0.52f, 0.56f, 1};
    c[ImGuiCol_WindowBg] = panel;
    c[ImGuiCol_ChildBg] = {0, 0, 0, 0};
    c[ImGuiCol_PopupBg] = {0.125f, 0.130f, 0.150f, 0.98f};
    c[ImGuiCol_Border] = {0.22f, 0.23f, 0.26f, 1};
    c[ImGuiCol_FrameBg] = frame;
    c[ImGuiCol_FrameBgHovered] = {0.22f, 0.23f, 0.26f, 1};
    c[ImGuiCol_FrameBgActive] = {0.25f, 0.26f, 0.30f, 1};
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = bg;
    c[ImGuiCol_TitleBgActive] = {0.130f, 0.135f, 0.155f, 1};
    c[ImGuiCol_MenuBarBg] = {0.100f, 0.105f, 0.120f, 1};
    c[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    c[ImGuiCol_ScrollbarGrab] = {0.26f, 0.27f, 0.30f, 1};
    c[ImGuiCol_ScrollbarGrabHovered] = {0.32f, 0.33f, 0.37f, 1};
    c[ImGuiCol_ScrollbarGrabActive] = {0.38f, 0.39f, 0.44f, 1};
    c[ImGuiCol_Button] = {0.20f, 0.21f, 0.24f, 1};
    c[ImGuiCol_Separator] = c[ImGuiCol_Border];
    c[ImGuiCol_Tab] = bg;
    c[ImGuiCol_TabDimmed] = bg;
    c[ImGuiCol_TabDimmedSelected] = panel;
    c[ImGuiCol_DockingEmptyBg] = bg;
    c[ImGuiCol_TableHeaderBg] = frame;
    c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_Border];
    c[ImGuiCol_TableBorderLight] = {0.18f, 0.19f, 0.21f, 1};
    c[ImGuiCol_ModalWindowDimBg] = {0, 0, 0, 0.55f};
}

bool parseFloats(const char* text, float* out, int n) {
    for (int i = 0; i < n; ++i) {
        char* end = nullptr;
        out[i] = std::strtof(text, &end);
        if (end == text) return false;
        text = (*end == ',') ? end + 1 : end;
    }
    return true;
}

} // namespace

void setAccent(ImVec4 a) {
    ImVec4* c = ImGui::GetStyle().Colors;
    const ImVec4 light = mix(a, {1, 1, 1, 1}, 0.25f);
    c[ImGuiCol_CheckMark] = light;
    c[ImGuiCol_SliderGrab] = alpha(a, 0.85f);
    c[ImGuiCol_SliderGrabActive] = light;
    c[ImGuiCol_ButtonHovered] = alpha(a, 0.55f);
    c[ImGuiCol_ButtonActive] = alpha(a, 0.85f);
    c[ImGuiCol_Header] = alpha(a, 0.30f);
    c[ImGuiCol_HeaderHovered] = alpha(a, 0.45f);
    c[ImGuiCol_HeaderActive] = alpha(a, 0.65f);
    c[ImGuiCol_SeparatorHovered] = alpha(a, 0.70f);
    c[ImGuiCol_SeparatorActive] = a;
    c[ImGuiCol_ResizeGrip] = alpha(a, 0.20f);
    c[ImGuiCol_ResizeGripHovered] = alpha(a, 0.60f);
    c[ImGuiCol_ResizeGripActive] = alpha(a, 0.90f);
    c[ImGuiCol_TabHovered] = alpha(a, 0.55f);
    c[ImGuiCol_TabSelected] = mix(c[ImGuiCol_WindowBg], a, 0.25f);
    c[ImGuiCol_TabSelectedOverline] = a;
    c[ImGuiCol_TabDimmedSelectedOverline] = alpha(a, 0.40f);
    c[ImGuiCol_DockingPreview] = alpha(a, 0.55f);
    c[ImGuiCol_TextSelectedBg] = alpha(a, 0.35f);
    c[ImGuiCol_DragDropTarget] = light;
    c[ImGuiCol_NavCursor] = a;
    c[ImGuiCol_TextLink] = light;
    c[ImGuiCol_PlotHistogram] = a;
}

void applyTheme(Theme theme, ImVec4 accent) {
    ImGuiStyle& style = ImGui::GetStyle();
    const float fontBase = style.FontSizeBase, fontMain = style.FontScaleMain, fontDpi = style.FontScaleDpi;
    ImGuiStyle fresh;
    switch (theme) {
    case Theme::Engine: engineTheme(fresh); break;
    case Theme::Dark: ImGui::StyleColorsDark(&fresh); break;
    case Theme::Light: ImGui::StyleColorsLight(&fresh); break;
    case Theme::Classic: ImGui::StyleColorsClassic(&fresh); break;
    }
    style = fresh;
    style.FontSizeBase = fontBase; // a theme changes how things look, not how big your text is
    style.FontScaleMain = fontMain;
    style.FontScaleDpi = fontDpi;
    if (theme == Theme::Engine) setAccent(accent);
}

bool save(const std::filesystem::path& file, const Saved& meta) {
    const ImGuiStyle& s = ImGui::GetStyle();
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "[Meta]\nTheme=" << static_cast<int>(meta.theme) << "\nAccent=" << meta.accent.x << ',' << meta.accent.y << ','
        << meta.accent.z << "\n\n[Style]\n";
    for (const Field& f : kFields) {
        if (f.f) out << f.name << '=' << s.*f.f << '\n';
        else out << f.name << '=' << (s.*f.v).x << ',' << (s.*f.v).y << '\n';
    }
    out << "\n[Colors]\n";
    for (int i = 0; i < ImGuiCol_COUNT; ++i) {
        const ImVec4& c = s.Colors[i];
        out << ImGui::GetStyleColorName(i) << '=' << c.x << ',' << c.y << ',' << c.z << ',' << c.w << '\n';
    }
    return static_cast<bool>(out);
}

bool load(const std::filesystem::path& file, Saved& meta) {
    std::ifstream in(file);
    if (!in) return false;
    ImGuiStyle& s = ImGui::GetStyle();
    std::string line, section;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line.front() == '[') {
            section = line;
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const char* value = line.c_str() + eq + 1;
        float v[4] = {};
        if (section == "[Meta]") {
            if (key == "Theme" && parseFloats(value, v, 1)) meta.theme = static_cast<Theme>(std::clamp(static_cast<int>(v[0]), 0, 3));
            if (key == "Accent" && parseFloats(value, v, 3)) meta.accent = {v[0], v[1], v[2], 1};
        } else if (section == "[Style]") {
            for (const Field& f : kFields) {
                if (key != f.name) continue;
                if (f.f && parseFloats(value, v, 1)) s.*f.f = v[0];
                if (f.v && parseFloats(value, v, 2)) s.*f.v = {v[0], v[1]};
            }
        } else if (section == "[Colors]" && parseFloats(value, v, 4)) {
            for (int i = 0; i < ImGuiCol_COUNT; ++i)
                if (key == ImGui::GetStyleColorName(i)) s.Colors[i] = {v[0], v[1], v[2], v[3]};
        }
    }
    return true;
}

} // namespace editor_style
