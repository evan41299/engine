#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Assets.hpp"

struct EditorContext;

/// The project's assets/ folder (plus the engine's content/, as "engine") as a dockable panel:
/// folder tree, file tiles, search, drag-and-drop out (into the viewport or inspector),
/// create/rename/delete, and import of files dropped onto the window from the OS. Deleted files
/// go to the project's .engine/trash.
class ContentBrowser {
public:
    void setRoot(std::filesystem::path assets, std::filesystem::path trash);
    [[nodiscard]] float zoom() const noexcept { return tile_; }
    void setZoom(float tile) noexcept { tile_ = tile; }
    void draw(EditorContext& ctx, bool* open);

    /// Copies files dropped from the OS into the folder being browsed.
    void importFiles(const std::vector<std::string>& paths);

    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return current_; }
    /// Browse to an asset (Ctrl+B, Unreal's): opens its folder, selects and scrolls to it. Keys are
    /// relative to assets/ or "engine:..."; false (and a note in the bar) when it isn't a file.
    bool reveal(std::string_view key);
    [[nodiscard]] const std::filesystem::path& selected() const noexcept { return selected_; }
    /// Has keyboard focus: its keys (F2, Delete, Enter) are for files, not the scene.
    [[nodiscard]] bool focused() const noexcept { return focused_; }

private:
    struct Item {
        std::filesystem::path path;
        std::string name;
        AssetKind kind;
    };
    enum class Ask { None, NewFolder, NewScript, NewScene, Rename, Delete, NewMaterial, NewInstance, NewPostEffect, NewSequence, NewEffect };

    void scan();
    void drawTree(const std::filesystem::path& dir);
    /// The folders in `dir`, as last read from disk (drawing never reads the same folder twice a second).
    const std::vector<std::filesystem::path>& folders(const std::filesystem::path& dir);
    void drawBar();
    void drawTiles(EditorContext& ctx);
    void open(EditorContext& ctx, const Item& item);
    void itemMenu(EditorContext& ctx, const Item& item);
    void ask(Ask what, std::filesystem::path target = {});
    void apply(EditorContext& ctx, const std::string& name);
    void drawPopups(EditorContext& ctx);
    [[nodiscard]] bool inEngine(const std::filesystem::path& p) const;
    [[nodiscard]] const std::filesystem::path& baseOf(const std::filesystem::path& p) const;
    [[nodiscard]] std::string relative(const std::filesystem::path& p) const;
    void navigate(std::filesystem::path dir);

    std::filesystem::path root_, trash_, current_, engine_;
    std::vector<Item> items_;
    bool dirty_ = true;
    double lastScan_ = 0.0, scanTook_ = 0.0; // seconds
    struct Folder {
        std::vector<std::filesystem::path> children;
        double read = -1.0;
    };
    std::unordered_map<std::string, Folder> folders_;
    bool readOne_ = false; // this frame re-read a folder that was due: the others wait their turn
    std::array<char, 128> filter_{};
    float tile_ = 76.0f; // tile size in pixels (zoom slider)

    Ask ask_ = Ask::None;
    bool openAsk_ = false;
    std::filesystem::path target_;
    std::array<char, 128> name_{};
    std::string status_; // last result, shown in the bar
    std::filesystem::path selected_; // clicked tile: F2 renames, Delete deletes, Enter opens
    bool focused_ = false;
    bool scrollTo_ = false; // reveal(): bring the selected tile into view
};
