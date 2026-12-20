#include "EditorExtensions.hpp"

#include <algorithm>

namespace editor::extensions {

namespace {
std::vector<Panel>& panelList() {
    static std::vector<Panel> list;
    return list;
}
std::vector<WorldSettingsSection>& sectionList() {
    static std::vector<WorldSettingsSection> list;
    return list;
}
} // namespace

void addPanel(Panel panel) {
    removePanel(panel.name);
    panelList().push_back(std::move(panel));
}
void removePanel(std::string_view name) { std::erase_if(panelList(), [&](const Panel& p) { return p.name == name; }); }
const std::vector<Panel>& panels() { return panelList(); }

void addWorldSettingsSection(WorldSettingsSection section) {
    removeWorldSettingsSection(section.name);
    sectionList().push_back(std::move(section));
}
void removeWorldSettingsSection(std::string_view name) {
    std::erase_if(sectionList(), [&](const WorldSettingsSection& s) { return s.name == name; });
}
const std::vector<WorldSettingsSection>& worldSettingsSections() { return sectionList(); }

} // namespace editor::extensions
