#include "DockTabs.hpp"

#include <imgui.h>
#include <imgui_internal.h>

namespace editor {

bool cycleDockTabs(bool forward) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (!g.NavWindow) return false;
    ImGuiWindow* w = g.NavWindow->RootWindow; // a child (a panel's inner area) counts as its window
    ImGuiDockNode* node = w ? w->DockNode : nullptr;
    if (!node || !node->TabBar || node->TabBar->Tabs.Size < 2) return false;
    ImGuiTabBar* bar = node->TabBar;
    int at = 0;
    for (int i = 0; i < bar->Tabs.Size; ++i)
        if (bar->Tabs[i].Window == w) at = i;
    const int n = bar->Tabs.Size, to = (at + (forward ? 1 : n - 1)) % n;
    ImGuiWindow* target = bar->Tabs[to].Window;
    if (!target) return false;
    bar->NextSelectedTabId = bar->Tabs[to].ID;
    ImGui::FocusWindow(target);
    return true;
}

void dockTabKeys() {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    g.ConfigNavWindowingKeyNext = g.ConfigNavWindowingKeyPrev = 0;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Tab, ImGuiInputFlags_RouteAlways)) cycleDockTabs(true);
    else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Tab, ImGuiInputFlags_RouteAlways)) cycleDockTabs(false);
}

} // namespace editor
