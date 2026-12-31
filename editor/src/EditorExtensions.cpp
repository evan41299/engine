#include "EditorExtensions.hpp"

#include <algorithm>

namespace editor::extensions {

namespace {
std::vector<Panel>& panelList() {
    static std::vector<Panel> list;
    return list;
}
std::vector<Mode>& modeList() {
    static std::vector<Mode> list;
    return list;
}
std::vector<WorldSettingsSection>& sectionList() {
    static std::vector<WorldSettingsSection> list;
    return list;
}
std::vector<Ticker>& tickerList() {
    static std::vector<Ticker> list;
    return list;
}
std::vector<ProjectSettingsPage>& pageList() {
    static std::vector<ProjectSettingsPage> list;
    return list;
}
uint64_t pageGeneration = 0;
} // namespace

namespace {
std::vector<AssetOpener>& openerList() {
    static std::vector<AssetOpener> list;
    return list;
}
} // namespace

void addAssetOpener(AssetOpener opener) {
    removeAssetOpener(opener.suffix);
    openerList().push_back(std::move(opener));
}
void removeAssetOpener(std::string_view suffix) {
    std::erase_if(openerList(), [&](const AssetOpener& o) { return o.suffix == suffix; });
}
const AssetOpener* assetOpener(std::string_view key) {
    for (const AssetOpener& o : openerList())
        if (key.ends_with(o.suffix)) return &o;
    return nullptr;
}

void addProjectSettingsPage(ProjectSettingsPage page) {
    removeProjectSettingsPage(page.name);
    pageList().push_back(std::move(page));
    ++pageGeneration;
}
void removeProjectSettingsPage(std::string_view name) {
    std::erase_if(pageList(), [&](const ProjectSettingsPage& p) { return p.name == name; });
    ++pageGeneration;
}
const std::vector<ProjectSettingsPage>& projectSettingsPages() { return pageList(); }
uint64_t projectSettingsGeneration() { return pageGeneration; }

void addTicker(Ticker ticker) {
    removeTicker(ticker.name);
    tickerList().push_back(std::move(ticker));
}
void removeTicker(std::string_view name) { std::erase_if(tickerList(), [&](const Ticker& t) { return t.name == name; }); }
const std::vector<Ticker>& tickers() { return tickerList(); }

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

void addMode(Mode mode) {
    std::erase_if(modeList(), [&](const Mode& m) { return m.name == mode.name || m.slot == mode.slot; });
    modeList().push_back(std::move(mode));
    std::ranges::sort(modeList(), {}, &Mode::slot);
}
void removeMode(std::string_view name) { std::erase_if(modeList(), [&](const Mode& m) { return m.name == name; }); }
const std::vector<Mode>& modes() { return modeList(); }

} // namespace editor::extensions
