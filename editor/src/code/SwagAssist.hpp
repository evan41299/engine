#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <engine/script/ScriptApi.hpp>

namespace eng {
class ScriptSystem;
}

namespace code {

/// What a name in a script is: for the info line, hover tips and Ctrl+click.
struct SwagInfo {
    std::string title;           ///< "hud  void text(string text, float x, float y, float size, color tint)"
    std::string doc;             ///< what it does
    std::filesystem::path file;  ///< where it's declared (a script or library)...
    int line = 0;
    std::string reference;       ///< ...or its key in the API reference ("hud.text", "hud", "builtin.print")
};

/// A call the caret is inside of: for the parameter hint above the line.
struct SwagCall {
    std::string name;  ///< "hud.text"
    std::vector<std::pair<std::string, std::string>> params; ///< (name, type)
    std::string returns;
    std::string doc;
    int arg = 0;       ///< which parameter the caret is on
};

/// One completion.
struct SwagCompletion {
    std::string insert; ///< "text(" for a function with parameters, "x" for a property
    std::string label;  ///< what the list shows: "text   void text(string text, ...)"
};

/// Swag knowledge for the code editor, per document: what the text declares (and the libraries it
/// uses), the types of its variables as far as the text says (Entity door, arg Entity target,
/// handler and function parameters, `x is hud`, `b is world.player(1)`), and the engine's API.
/// Positions are (line, byte column), both 0-based.
class SwagAssist {
public:
    /// Re-reads the document (call after edits, not every frame).
    void update(eng::ScriptSystem& scripts, const std::string& gamePath, const std::string& text);

    [[nodiscard]] std::optional<SwagInfo> describe(size_t line, size_t column) const;
    [[nodiscard]] std::optional<SwagCall> callAt(size_t line, size_t column) const;
    /// For `prefix` typed at (line, column of the prefix's start): members after a dot, else everything in scope.
    [[nodiscard]] std::vector<SwagCompletion> complete(size_t line, size_t column, std::string_view prefix) const;

    /// Writes the Swag headers for the C++ API: one file per device, type and component, with docs and a
    /// "C++ file:line" link above each name. The engine's go in `engineDir` (content/swag/api); components
    /// from the game's own C++ in `projectDir` (assets/api). Both show in the Content Browser. Only files
    /// whose text changed are rewritten, and ones for things that are gone are removed. Call again when the
    /// API grows (a plugin loads).
    static void writeHeaders(const eng::ScriptApi& api, const std::filesystem::path& engineDir, const std::filesystem::path& projectDir);
    /// Where a name is in those headers: "hud", "hud.text", "builtin.print", "hands.strength".
    [[nodiscard]] static std::optional<std::pair<std::filesystem::path, int>> header(const std::string& key);
    /// The C++ a header line links to ("// C++ engine/src/x.cpp:12"), made absolute with `sourceRoot`.
    [[nodiscard]] static std::optional<std::pair<std::filesystem::path, int>> cppLink(std::string_view line, const std::filesystem::path& sourceRoot);

private:
    struct Word {
        std::string text, receiver; ///< "text" and "hud" in hud.text
        size_t start = 0, end = 0;
    };
    [[nodiscard]] std::optional<Word> wordAt(size_t line, size_t column) const;
    /// The type of a name: an API class ("Entity", "hud"), a script type ("Door"), "lib:<alias>", or "" unknown.
    [[nodiscard]] std::string typeOf(const std::string& name, int depth = 0) const;
    [[nodiscard]] std::optional<SwagInfo> member(const std::string& type, const std::string& name, const std::string& shownAs) const;
    [[nodiscard]] const std::vector<eng::ScriptSymbol>& scriptType(const std::string& type) const;

    eng::ScriptSystem* scripts_ = nullptr;
    std::vector<std::string> lines_;
    std::vector<eng::ScriptSymbol> symbols_;
    std::unordered_map<std::string, std::string> vars_; ///< lower(name) -> type, or "=expr" to resolve
    mutable std::unordered_map<std::string, std::vector<eng::ScriptSymbol>> types_;
};

} // namespace code
