#pragma once
#include <filesystem>

#include <imgui.h>

#include "EditorStyle.hpp"

class Workspace;

/// Settings window (top menu > Settings): General, Scripts & Code, Style.
/// Preferences live in imgui.ini via Workspace; the style in style.ini, saved automatically.
class SettingsPanel {
public:
    /// Loads style.ini from the config folder (or applies the Engine theme). Call once, before the first frame.
    void init(const std::filesystem::path& configDir);
    void draw(Workspace& workspace, bool* open);

private:
    enum class Section : int { General, Code, Style };

    void general(Workspace& ws);
    void code(Workspace& ws);
    void style();
    void autosave();

    Section section_ = Section::General;
    std::filesystem::path styleFile_;
    editor_style::Saved meta_, lastMeta_; // lastMeta_: what's in style.ini
    ImGuiStyle lastSaved_{}; // what's in style.ini (autosave compares against it)
    ImGuiStyle reference_{}; // ImGui style editor's own "Save Ref / Revert Ref" slot
    double lastCheck_ = 0.0;
    ImGuiTextFilter colorFilter_;
};
