#include "Workspace.hpp"
#include "EditorExtensions.hpp"

#include <engine/core/Platform.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <imgui_internal.h>

namespace fs = std::filesystem;

namespace {

constexpr const char* kPanelsSection = "EditorPanels"; // travels with saved layouts
constexpr const char* kPrefsSection = "EditorPrefs";   // stays in imgui.ini only
constexpr const char* kRecentSection = "EditorRecent"; // stays in imgui.ini only

fs::path defaultConfigDir() {
    return eng::platform::configDir() / "engine-editor";
}

std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// Drops every "[Type][...]" block of one settings type from .ini text.
std::string withoutSection(std::string_view ini, std::string_view type) {
    const std::string header = "[" + std::string(type) + "]";
    std::istringstream in{std::string(ini)};
    std::string out, line;
    bool skip = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line[0] == '[') skip = line.starts_with(header);
        if (!skip) out += line + '\n';
    }
    return out;
}

std::string fileSafe(std::string_view name) {
    std::string r;
    for (const char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_') r += c;
    return r;
}

/// Preferences as key -> field (exactly one of the three set), so reading and writing share one table.
struct PrefField {
    const char* key;
    bool Workspace::Prefs::* flag = nullptr;
    float Workspace::Prefs::* value = nullptr;
    std::string Workspace::Prefs::* text = nullptr;
};
using P = Workspace::Prefs;
const PrefField kPrefFields[] = {
    {"CustomTitleBar", &P::customTitleBar},
    {"GameCamera", &P::gameCamera},
    {"GizmoWorld", &P::gizmoWorld},
    {"ShowGizmos", &P::showGizmos},
    {"ViewMode", nullptr, nullptr, &P::viewMode},
    {"ShowStaticMeshes", &P::showStaticMeshes},
    {"ShowMovableMeshes", &P::showMovableMeshes},
    {"ShowSky", &P::showSky},
    {"ShowFog", &P::showFog},
    {"ShowShadows", &P::showShadows},
    {"ShowGI", &P::showGI},
    {"ShowContactShadows", &P::showContactShadows},
    {"ShowReflections", &P::showReflections},
    {"ShowPostProcessing", &P::showPostProcessing},
    {"ShowWeather", &P::showWeather},
    {"ShowSnowCaps", &P::showSnowCaps},
    {"ShowGrid", &P::showGrid},
    {"ShowHelpers", &P::showHelpers},
    {"ShowCameraArms", &P::showCameraArms},
    {"ShowSelection", &P::showSelection},
    {"ShowCollision", &P::showCollision},
    {"ShowBounds", &P::showBounds},
    {"ShowPartition", &P::showPartition},
    {"DebugOverlay", &P::debugOverlay},
    {"HiddenDebugChannels", nullptr, nullptr, &P::hiddenDebugChannels},
    {"PackageCMake", nullptr, nullptr, &P::packageCMake},
    {"PackageGenerator", nullptr, nullptr, &P::packageGenerator},
    {"PackageCompiler", nullptr, nullptr, &P::packageCompiler},
    {"PackageOutput", nullptr, nullptr, &P::packageOutput},
    {"PackageEngineSource", nullptr, nullptr, &P::packageEngineSource},
    {"PackageShipping", &P::packageShipping},
    {"Snap", &P::snap},
    {"PadSnap", &P::padSnap},
    {"SnapMove", nullptr, &P::snapMove},
    {"SnapRotate", nullptr, &P::snapRotate},
    {"SnapScale", nullptr, &P::snapScale},
    {"BuiltInCodeEditor", &P::builtInCodeEditor},
    {"ExternalEditor", nullptr, nullptr, &P::externalEditor},
    {"CppBuiltIn", &P::cppBuiltIn},
    {"CppEditor", nullptr, nullptr, &P::cppEditor},
    {"CodeFontSize", nullptr, &P::codeFontSize},
    {"CodeTabSize", nullptr, &P::codeTabSize},
    {"BrowserZoom", nullptr, &P::browserZoom},
    {"CaptureMouse", &P::captureMouse},
    {"CodeWhitespace", &P::codeWhitespace},
    {"CodeMiniMap", &P::codeMiniMap},
    {"CodeLight", &P::codeLight},
    {"PickerEngineContent", &P::pickerEngineContent},
    {"SettingsPage", nullptr, nullptr, &P::settingsPage},
    {"SequencerNewKeys", nullptr, &P::sequencerNewKeys},
    {"UiIdleRate", nullptr, &P::uiIdleRate},
    {"MaxFps", nullptr, &P::maxFps},
};

} // namespace

Workspace::Workspace() : dir_(defaultConfigDir()) {
    std::error_code ec;
    fs::create_directories(dir_ / "layouts", ec);
    iniPath_ = (dir_ / "imgui.ini").string();
    needDefaultLayout_ = !fs::exists(iniPath_, ec);

    ImGui::GetIO().IniFilename = iniPath_.c_str();
    registerSettings();
    // Load now (not lazily on the first frame) so our handlers are guaranteed to see the file.
    if (!needDefaultLayout_) ImGui::LoadIniSettingsFromDisk(iniPath_.c_str());
    savedOpen_ = open_;
    savedPrefs_ = prefs_;
}

Workspace::~Workspace() {
    ImGui::SaveIniSettingsToDisk(iniPath_.c_str());
    ImGui::GetIO().IniFilename = nullptr; // the string dies with us; ImGui must not save on shutdown
    ImGui::RemoveSettingsHandler(kPanelsSection);
    ImGui::RemoveSettingsHandler(kPrefsSection);
    ImGui::RemoveSettingsHandler(kRecentSection);
}

void Workspace::registerSettings() {
    // Lambdas here are captureless (they become function pointers) but still inside a member
    // function, so they may touch private state through h->UserData.
    ImGuiSettingsHandler panels;
    panels.TypeName = kPanelsSection;
    panels.TypeHash = ImHashStr(kPanelsSection);
    panels.UserData = this;
    panels.ClearAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h) { static_cast<Workspace*>(h->UserData)->open_ = kDefaultOpen; };
    panels.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char*) -> void* { return h->UserData; };
    panels.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler* h, void*, const char* line) {
        auto* ws = static_cast<Workspace*>(h->UserData);
        char name[64];
        int v = 0;
        if (std::sscanf(line, "%63[^=]=%d", name, &v) != 2) return;
        for (int i = 0; i < PanelCount; ++i)
            if (std::strcmp(name, kLabel[i]) == 0) return void(ws->open_[i] = v != 0);
        ws->extraOpen_[name] = v != 0; // a plugin's panel (maybe not loaded yet)
    };
    panels.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buf) {
        auto* ws = static_cast<Workspace*>(h->UserData);
        buf->appendf("[%s][Visible]\n", kPanelsSection);
        for (int i = 0; i < PanelCount; ++i) buf->appendf("%s=%d\n", kLabel[i], ws->open_[i] ? 1 : 0);
        for (const auto& [name, on] : ws->extraOpen_) buf->appendf("%s=%d\n", name.c_str(), on ? 1 : 0);
        buf->append("\n");
    };
    ImGui::AddSettingsHandler(&panels);

    ImGuiSettingsHandler prefs; // no ClearAllFn: switching layouts never resets preferences
    prefs.TypeName = kPrefsSection;
    prefs.TypeHash = ImHashStr(kPrefsSection);
    prefs.UserData = this;
    prefs.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char*) -> void* { return h->UserData; };
    prefs.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler* h, void*, const char* line) {
        auto& p = static_cast<Workspace*>(h->UserData)->prefs_;
        const std::string_view l = line;
        const size_t eq = l.find('=');
        if (eq == std::string_view::npos) return;
        const std::string_view key = l.substr(0, eq), value = l.substr(eq + 1);
        for (const PrefField& f : kPrefFields) {
            if (key != f.key) continue;
            if (f.text) p.*f.text = std::string(value);
            else if (f.flag) p.*f.flag = std::atof(std::string(value).c_str()) != 0;
            else p.*f.value = static_cast<float>(std::atof(std::string(value).c_str()));
        }
    };
    prefs.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buf) {
        const auto& p = static_cast<Workspace*>(h->UserData)->prefs_;
        buf->appendf("[%s][Prefs]\n", kPrefsSection);
        for (const PrefField& f : kPrefFields) {
            if (f.text) buf->appendf("%s=%s\n", f.key, (p.*f.text).c_str());
            else if (f.flag) buf->appendf("%s=%d\n", f.key, p.*f.flag ? 1 : 0);
            else buf->appendf("%s=%g\n", f.key, static_cast<double>(p.*f.value));
        }
        buf->append("\n");
    };
    ImGui::AddSettingsHandler(&prefs);

    ImGuiSettingsHandler recent; // no ClearAllFn: switching layouts never forgets projects
    recent.TypeName = kRecentSection;
    recent.TypeHash = ImHashStr(kRecentSection);
    recent.UserData = this;
    recent.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char*) -> void* {
        static_cast<Workspace*>(h->UserData)->recent_.clear();
        return h->UserData;
    };
    recent.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler* h, void*, const char* line) {
        constexpr std::string_view key = "Project=";
        if (const std::string_view l = line; l.starts_with(key) && l.size() > key.size())
            static_cast<Workspace*>(h->UserData)->recent_.emplace_back(l.substr(key.size()));
    };
    recent.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buf) {
        buf->appendf("[%s][Projects]\n", kRecentSection);
        for (const std::string& p : static_cast<Workspace*>(h->UserData)->recent_) buf->appendf("Project=%s\n", p.c_str());
        buf->append("\n");
    };
    ImGui::AddSettingsHandler(&recent);
}

void Workspace::addRecentProject(const std::string& folder) {
    std::erase(recent_, folder);
    recent_.insert(recent_.begin(), folder);
    if (recent_.size() > kMaxRecent) recent_.resize(kMaxRecent);
    ImGui::MarkIniSettingsDirty();
}

void Workspace::removeRecentProject(const std::string& folder) {
    std::erase(recent_, folder);
    ImGui::MarkIniSettingsDirty();
}

void Workspace::beforeFrame() {
    if (!pendingLayout_.empty()) {
        // Undock everything, forget window/dock settings, then apply the saved layout to the
        // windows that already exist. Preferences are untouched (no ClearAllFn).
        ImGui::DockContextClearNodes(ImGui::GetCurrentContext(), 0, true);
        ImGui::ClearIniSettings();
        ImGui::LoadIniSettingsFromMemory(pendingLayout_.data(), pendingLayout_.size());
        pendingLayout_.clear();
        ImGui::MarkIniSettingsDirty();
    }
    // Our state isn't ImGui's, so tell it when to rewrite imgui.ini.
    if (open_ != savedOpen_ || extraOpen_ != savedExtraOpen_ || !(prefs_ == savedPrefs_)) {
        savedOpen_ = open_;
        savedExtraOpen_ = extraOpen_;
        savedPrefs_ = prefs_;
        ImGui::MarkIniSettingsDirty();
    }
}

void Workspace::dockSpace(bool keepAliveOnly) {
    const ImGuiID id = ImGui::GetID("MainDockSpace");
    if (needDefaultLayout_) {
        buildDefaultLayout(id);
        needDefaultLayout_ = false;
    }
    ImGui::DockSpaceOverViewport(id, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode | (keepAliveOnly ? ImGuiDockNodeFlags_KeepAliveOnly : 0));
}

void Workspace::buildDefaultLayout(unsigned int id) {
    // Hierarchy | Viewport | Inspector, Console under the viewport, Stats under the inspector.
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(id, ImGui::GetMainViewport()->WorkSize);

    ImGuiID center = id;
    const ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.18f, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.26f, nullptr, &center);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28f, nullptr, &center);
    const ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.3f, nullptr, &right);

    ImGui::DockBuilderDockWindow(kWindow[Viewport], center);
    ImGui::DockBuilderDockWindow(kWindow[Code], center); // tabbed with the viewport
    ImGui::DockBuilderDockWindow(kWindow[Prefab], center);
    ImGui::DockBuilderDockWindow(kWindow[ProjectSettings], center); // a big tab beside the viewport, like Unreal's
    ImGui::DockBuilderDockWindow(kWindow[Hierarchy], left);
    ImGui::DockBuilderDockWindow(kWindow[Material], right); // tabbed with the inspector
    ImGui::DockBuilderDockWindow(kWindow[WorldSettings], right);
    ImGui::DockBuilderDockWindow(kWindow[Plugins], center);
    ImGui::DockBuilderDockWindow(kWindow[Inspector], right); // docked last: the tab in front
    ImGui::DockBuilderDockWindow(kWindow[Console], bottom);
    ImGui::DockBuilderDockWindow(kWindow[ContentBrowser], bottom); // tabbed with the console
    ImGui::DockBuilderDockWindow(kWindow[Stats], rightBottom);
    ImGui::DockBuilderFinish(id);
}

void Workspace::resetLayout() {
    open_ = kDefaultOpen;
    needDefaultLayout_ = true;
}

void Workspace::windowMenu() {
    for (int i = 0; i < PanelCount; ++i) ImGui::MenuItem(kLabel[i], nullptr, &open_[i]);
    if (!editor::extensions::panels().empty()) ImGui::SeparatorText("Plugins");
    for (const auto& p : editor::extensions::panels()) ImGui::MenuItem(p.name.c_str(), nullptr, open(p.name, p.openByDefault));
    ImGui::Separator();
    if (ImGui::MenuItem("Reset Layout")) resetLayout();
}

void Workspace::layoutMenu() {
    const auto saved = layouts();
    if (ImGui::MenuItem("Save Layout As...")) openSavePopup_ = true;
    ImGui::Separator();
    if (saved.empty()) ImGui::TextDisabled("No saved layouts");
    for (const std::string& name : saved)
        if (ImGui::MenuItem(name.c_str())) loadLayout(name);
    ImGui::Separator();
    if (ImGui::BeginMenu("Delete", !saved.empty())) {
        for (const std::string& name : saved)
            if (ImGui::MenuItem(name.c_str())) deleteLayout(name);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Reset to Default")) resetLayout();
}

void Workspace::popups() {
    if (openSavePopup_) {
        ImGui::OpenPopup("Save Layout");
        nameBuf_.fill('\0');
        openSavePopup_ = false;
    }
    if (!ImGui::BeginPopupModal("Save Layout", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enter = ImGui::InputText("Name", nameBuf_.data(), nameBuf_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string name = fileSafe(nameBuf_.data());
    if (!name.empty() && fs::exists(layoutFile(name))) ImGui::TextDisabled("Replaces the saved layout '%s'", name.c_str());

    ImGui::BeginDisabled(name.empty());
    const bool save = ImGui::Button("Save") || (enter && !name.empty());
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (save) {
        saveLayout(name);
        ImGui::CloseCurrentPopup();
    } else if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

fs::path Workspace::layoutFile(const std::string& name) const { return dir_ / "layouts" / (fileSafe(name) + ".ini"); }

std::vector<std::string> Workspace::layouts() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir_ / "layouts", ec))
        if (e.path().extension() == ".ini") out.push_back(e.path().stem().string());
    std::ranges::sort(out);
    return out;
}

bool Workspace::saveLayout(const std::string& name) {
    const std::string ini = withoutSection(withoutSection(ImGui::SaveIniSettingsToMemory(), kPrefsSection), kRecentSection);
    std::ofstream out(layoutFile(name), std::ios::binary | std::ios::trunc);
    out << ini;
    return static_cast<bool>(out);
}

void Workspace::loadLayout(const std::string& name) { pendingLayout_ = readFile(layoutFile(name)); }

void Workspace::deleteLayout(const std::string& name) {
    std::error_code ec;
    fs::remove(layoutFile(name), ec);
}
