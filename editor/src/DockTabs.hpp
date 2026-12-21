#pragma once
// Ctrl+Tab in the editor: the next (or previous) tab of the focused window's dock area.
namespace editor {
/// Brings the next / previous tab of the focused window's dock area forward. False when the focused
/// window isn't docked with others.
bool cycleDockTabs(bool forward);
/// Ctrl+Tab / Ctrl+Shift+Tab this frame cycle tabs (ImGui's own Ctrl+Tab window list is switched off).
void dockTabKeys();
} // namespace editor
