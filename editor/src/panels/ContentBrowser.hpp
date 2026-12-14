#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include "Assets.hpp"

struct EditorContext;

/// The project's assets/ folder as a dockable panel: folder tree, file tiles, search,
/// drag-and-drop out (into the viewport or inspector), create/rename/delete, and import of files
/// dropped onto the window from the OS. Deleted files go to the project's .engine/trash.
class ContentBrowser {
public:
    void setRoot(std::filesystem::path assets, std::filesystem::path trash);
    void draw(EditorContext& ctx, bool* open);

    /// Copies files dropped from the OS into the folder being browsed.
    void importFiles(const std::vector<std::string>& paths);

    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return current_; }

private:
    struct Item {
        std::filesystem::path path;
        std::string name;
        AssetKind kind;
    };
    enum class Ask { None, NewFolder, NewScript, NewScene, Rename, Delete };

    void scan();
    void drawTree(const std::filesystem::path& dir);
    void drawBar();
    void drawTiles(EditorContext& ctx);
    void open(EditorContext& ctx, const Item& item);
    void itemMenu(EditorContext& ctx, const Item& item);
    void ask(Ask what, std::filesystem::path target = {});
    void drawPopups();
    void apply(const std::string& name);
    [[nodiscard]] std::string relative(const std::filesystem::path& p) const;
    void navigate(std::filesystem::path dir);

    std::filesystem::path root_, trash_, current_;
    std::vector<Item> items_;
    bool dirty_ = true;
    double lastScan_ = 0.0;
    std::array<char, 128> filter_{};

    Ask ask_ = Ask::None;
    bool openAsk_ = false;
    std::filesystem::path target_;
    std::array<char, 128> name_{};
    std::string status_; // last result, shown in the bar
};
