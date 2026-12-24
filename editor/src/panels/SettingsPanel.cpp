#include "../ui/NumberFields.hpp"
#include "panels/SettingsPanel.hpp"

#include "../GpuChoice.hpp"
#include <engine/core/Platform.hpp>

#include <cstring>

#include <imgui_stdlib.h>
#include <raylib.h>

#include "Workspace.hpp"

namespace {

void hint(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    ImGui::SetItemTooltip("%s", text);
}

struct EditorPreset {
    const char* name;
    const char* command;
};
// {file} and {line} are filled in; empty = whatever your desktop opens the file type with.
constexpr EditorPreset kPresets[] = {
    {"System default", ""},
    {"Rider", "rider --line {line} {file}"},
    {"VS Code", "code -g {file}:{line}"},
    {"Kate", "kate -l {line} {file}"},
    {"Zed", "zed {file}:{line}"},
};

constexpr EditorPreset kCppPresets[] = {
    {"Rider", "rider --line {line} {file}"},
    {"CLion", "clion --line {line} {file}"},
    {"Visual Studio", "devenv /edit {file} /command \"Edit.GoTo {line}\""},
    {"VS Code", "code -g {file}:{line}"},
};

} // namespace

void SettingsPanel::init(const std::filesystem::path& configDir) {
    styleFile_ = configDir / "style.ini";
    if (!editor_style::load(styleFile_, meta_)) editor_style::applyTheme(editor_style::Theme::Engine);
    lastSaved_ = reference_ = ImGui::GetStyle();
    lastMeta_ = meta_;
}

void SettingsPanel::autosave() {
    // Saved a second after the last change, so dragging a slider doesn't write the file every frame.
    if (ImGui::GetTime() - lastCheck_ < 1.0 || ImGui::IsAnyItemActive()) return;
    lastCheck_ = ImGui::GetTime();
    const auto same4 = [](ImVec4 a, ImVec4 b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; };
    const auto& p = meta_.palette;
    const auto& q = lastMeta_.palette;
    const bool metaSame = meta_.theme == lastMeta_.theme && same4(meta_.accent, lastMeta_.accent) && p.enabled == q.enabled &&
                          same4(p.background, q.background) && same4(p.surface, q.surface) && same4(p.text, q.text) && same4(p.accent, q.accent);
    if (metaSame && std::memcmp(&lastSaved_, &ImGui::GetStyle(), sizeof(ImGuiStyle)) == 0) return;
    editor_style::save(styleFile_, meta_);
    lastSaved_ = ImGui::GetStyle();
    lastMeta_ = meta_;
}

void SettingsPanel::draw(Workspace& ws, bool* open) {
    autosave(); // also catches changes made while the window is closed (none today, but cheap)
    if (!*open) return;
    ImGui::SetNextWindowSize({720, 520}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(Workspace::kWindow[Workspace::Settings], open)) return ImGui::End();

    ImGui::BeginChild("##sections", {160, 0}, ImGuiChildFlags_Borders);
    constexpr const char* kNames[] = {"General", "Scripts & Code", "Style"};
    for (int i = 0; i < 3; ++i)
        if (ImGui::Selectable(kNames[i], static_cast<int>(section_) == i)) section_ = static_cast<Section>(i);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##page");
    switch (section_) {
    case Section::General: general(ws); break;
    case Section::Code: code(ws); break;
    case Section::Style: style(); break;
    }
    ImGui::EndChild();
    ImGui::End();
}

void SettingsPanel::general(Workspace& ws) {
    Workspace::Prefs& p = ws.prefs();
    ImGui::SeparatorText("Window");
    ImGui::Checkbox("Custom title bar", &p.customTitleBar);
    hint("The menu bar doubles as the title bar (drag, double-click, edges resize).\n"
         "Turn off if your desktop won't let the window move (some Wayland sessions).");

    ImGui::SeparatorText("Viewport");
    ImGui::Checkbox("Show gizmos (G)", &p.showGizmos);
    ImGui::Checkbox("Look through the game camera in Play", &p.gameCamera);
    ImGui::Checkbox("Gizmo in world space", &p.gizmoWorld);
    ImGui::Checkbox("Snap", &p.snap);
    hint("Hold Ctrl while dragging to flip this.");
    ui::DragFloat("Move step", &p.snapMove, 0.05f, 0.05f, 100.0f, "%.2f m");
    ui::DragFloat("Rotate step", &p.snapRotate, 1.0f, 1.0f, 90.0f, "%.0f deg");
    ui::DragFloat("Scale step", &p.snapScale, 0.01f, 0.01f, 10.0f, "%.2f");

    ImGui::SeparatorText("Performance");
    {
        int fps = static_cast<int>(p.maxFps);
        ImGui::SetNextItemWidth(220);
        if (ImGui::SliderInt("Max FPS", &fps, 0, 240, fps == 0 ? "unlimited" : "%d")) p.maxFps = static_cast<float>(fps);
        hint("The editor's frame cap (Ctrl+click to type). 60 keeps a laptop's GPU from running flat out.\n"
             "The shipped game's is in Project Settings > Game Window.");
        static constexpr const char* kRates[]{"Every frame", "30 times a second", "20 times a second", "10 times a second"};
        static constexpr float kHz[]{0, 30, 20, 10};
        int r = 0;
        for (int i = 0; i < 4; ++i)
            if (p.uiIdleRate == kHz[i]) r = i;
        ImGui::SetNextItemWidth(220);
        if (ImGui::Combo("Rebuild the UI when idle", &r, kRates, 4)) p.uiIdleRate = kHz[r];
        hint("While nothing's being touched (no mouse, keys or pads) the panels are rebuilt this often and the last\n"
             "one is drawn in between. The viewport stays live; anything you do goes back to every frame at once.\n"
             "Never during Play, co-op or Sequencer playback.");
        static int gpu = -1;
        static std::string running;
        if (gpu < 0) gpu = static_cast<int>(editor::gpu::load()), running = editor::gpu::renderer();
        static constexpr const char* kGpus[]{"Let the system decide", "Integrated (power saving)", "Discrete (high performance)"};
        ImGui::SetNextItemWidth(220);
        if (ImGui::Combo("GPU", &gpu, kGpus, 3)) editor::gpu::save(static_cast<editor::gpu::Choice>(gpu));
        hint("For machines with two GPUs. Takes effect when the editor restarts.");
        ImGui::TextDisabled("Running on: %s", running.empty() ? "?" : running.c_str());
    }

    ImGui::SeparatorText("Files");
    ImGui::TextDisabled("Settings, layouts and style live in %s", eng::utf8(ws.configDir()).c_str());
    if (ImGui::Button("Open Settings Folder")) OpenURL(("file://" + ws.configDir().string()).c_str());
}

void SettingsPanel::code(Workspace& ws) {
    Workspace::Prefs& p = ws.prefs();
    ImGui::SeparatorText("Open scripts and shaders in");
    int which = p.builtInCodeEditor ? 0 : 1;
    ImGui::RadioButton("The built-in code editor", &which, 0);
    ImGui::SameLine();
    ImGui::RadioButton("An external editor", &which, 1);
    p.builtInCodeEditor = which == 0;

    ImGui::BeginDisabled(p.builtInCodeEditor);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##cmd", "empty = your desktop's default app for the file", &p.externalEditor);
    ImGui::TextDisabled("{file} and {line} are filled in. Presets:");
    for (const auto& preset : kPresets) {
        ImGui::SameLine();
        if (ImGui::SmallButton(preset.name)) p.externalEditor = preset.command;
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText("Open C++ in");
    ImGui::TextDisabled("The engine's code behind a built-in: Ctrl+click a \"C++\" line in its Swag header (content/swag/api)");
    int cpp = p.cppBuiltIn ? 0 : 1;
    ImGui::RadioButton("The built-in code editor##cpp", &cpp, 0);
    ImGui::SameLine();
    ImGui::RadioButton("My IDE##cpp", &cpp, 1);
    p.cppBuiltIn = cpp == 0;
    ImGui::BeginDisabled(p.cppBuiltIn);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##cppcmd", "empty = your desktop's default app for the file", &p.cppEditor);
    ImGui::TextDisabled("{file} and {line} are filled in. Presets:");
    for (const auto& preset : kCppPresets) {
        ImGui::SameLine();
        if (ImGui::SmallButton((std::string(preset.name) + "##cpp").c_str())) p.cppEditor = preset.command;
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText("Built-in editor");
    ui::SliderFloat("Font size", &p.codeFontSize, 0.0f, 32.0f, p.codeFontSize <= 0.0f ? "same as UI" : "%.0f px");
    ui::SliderFloat("Tab size", &p.codeTabSize, 1.0f, 8.0f, "%.0f");
    ImGui::Checkbox("Show whitespace", &p.codeWhitespace);
    ImGui::Checkbox("Minimap in scrollbar", &p.codeMiniMap);
    ImGui::Checkbox("Light colors", &p.codeLight);
    ImGui::TextDisabled("Ctrl+S save, Ctrl+F find/replace, Ctrl+W close tab. Swag errors are marked as you type.");
    ImGui::TextDisabled("Swag: the line above the text says what's at the caret; hovering a name explains it; inside a call the");
    ImGui::TextDisabled("parameters show above the line; typing (or a dot, or Ctrl+Space) completes.");
}

void SettingsPanel::style() {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::SeparatorText("Palette");
    editor_style::Palette& pal = meta_.palette;
    if (ImGui::Checkbox("Use palette", &pal.enabled) && pal.enabled) editor_style::applyPalette(pal);
    hint("Four colors set every color in the editor. Turn it off to fine-tune single colors (they start from the palette).");
    ImGui::BeginDisabled(!pal.enabled);
    bool repaint = false;
    if (ImGui::BeginCombo("Preset", "Pick a starting point...")) {
        for (const auto& preset : editor_style::palettePresets())
            if (ImGui::Selectable(preset.name)) pal = preset.palette, repaint = true;
        ImGui::EndCombo();
    }
    constexpr ImGuiColorEditFlags kSwatch = ImGuiColorEditFlags_NoInputs;
    repaint |= ImGui::ColorEdit3("Background", &pal.background.x, kSwatch);
    ImGui::SameLine();
    repaint |= ImGui::ColorEdit3("Surface", &pal.surface.x, kSwatch);
    ImGui::SameLine();
    repaint |= ImGui::ColorEdit3("Text", &pal.text.x, kSwatch);
    ImGui::SameLine();
    repaint |= ImGui::ColorEdit3("Accent##palette", &pal.accent.x, kSwatch);
    ImGui::EndDisabled();
    if (repaint && pal.enabled) editor_style::applyPalette(pal);

    ImGui::SeparatorText("Theme");
    ImGui::BeginDisabled(pal.enabled);
    int theme = static_cast<int>(meta_.theme);
    if (ImGui::Combo("Theme", &theme, editor_style::kThemeNames.data(), static_cast<int>(editor_style::kThemeNames.size()))) {
        meta_.theme = static_cast<editor_style::Theme>(theme);
        editor_style::applyTheme(meta_.theme, meta_.accent);
    }
    if (ImGui::ColorEdit3("Accent", &meta_.accent.x, ImGuiColorEditFlags_NoInputs)) editor_style::setAccent(meta_.accent);
    hint("Selection, active tabs, checkmarks, sliders, drop targets.");
    ImGui::SameLine();
    if (ImGui::Button("Reset to Theme")) editor_style::applyTheme(meta_.theme, meta_.accent);
    ImGui::EndDisabled();
    if (pal.enabled) hint("The palette is on: turn it off to use a theme instead.");

    ImGui::SeparatorText("Size and shape");
    ui::SliderFloat("Text size", &s.FontScaleMain, 0.75f, 2.0f, "%.2fx");
    float rounding = s.FrameRounding;
    if (ui::SliderFloat("Corner rounding", &rounding, 0.0f, 12.0f, "%.0f")) {
        s.FrameRounding = s.ChildRounding = s.PopupRounding = s.GrabRounding = s.TabRounding = rounding;
        s.WindowRounding = s.ScrollbarRounding = rounding * 1.5f;
    }
    ui::SliderFloat2("Control padding", &s.FramePadding.x, 0.0f, 16.0f, "%.0f");
    ui::SliderFloat2("Item spacing", &s.ItemSpacing.x, 0.0f, 16.0f, "%.0f");
    ui::SliderFloat2("Window padding", &s.WindowPadding.x, 0.0f, 20.0f, "%.0f");
    bool borders = s.WindowBorderSize > 0.0f;
    if (ImGui::Checkbox("Window borders", &borders)) s.WindowBorderSize = s.PopupBorderSize = borders ? 1.0f : 0.0f;
    ImGui::SameLine();
    bool frames = s.FrameBorderSize > 0.0f;
    if (ImGui::Checkbox("Control borders", &frames)) s.FrameBorderSize = frames ? 1.0f : 0.0f;

    if (ImGui::CollapsingHeader("All colors")) {
        if (pal.enabled) ImGui::TextDisabled("Editing a color here turns the palette off (so your change sticks).");
        colorFilter_.Draw("Filter##colors", 200.0f);
        for (int i = 0; i < ImGuiCol_COUNT; ++i) {
            const char* name = ImGui::GetStyleColorName(i);
            if (!colorFilter_.PassFilter(name)) continue;
            ImGui::PushID(i);
            if (ImGui::ColorEdit4(name, &s.Colors[i].x, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) pal.enabled = false;
            ImGui::PopID();
        }
    }
    if (ImGui::CollapsingHeader("Everything else (ImGui style editor)")) ImGui::ShowStyleEditor(&reference_);
    ImGui::Spacing();
    ImGui::TextDisabled("Changes save automatically to %s", eng::utf8(styleFile_).c_str());
}
