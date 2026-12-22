#pragma once
#include <filesystem>

#include <TextEditor.h>
#include <memory>
#include <optional>
#include <utility>
#include <string>
#include <vector>

struct EditorContext;

/// What the user can tune about the code editor (Settings > Scripts & Code).
struct CodeEditorStyle {
    float fontSize = 0.0f; // 0 = same as the UI
    int tabSize = 4;
    bool showWhitespace = false;
    bool miniMap = true;
    bool lightPalette = false;
};

/// Tabbed editor for scripts, shaders and other text in the project. Swag files show compile
/// errors as you type (red line markers; hover for the message); shaders compile for real as you
/// type and hot-swap in the viewport when they succeed. Ctrl+click a name in a script to jump to
/// its definition (libraries included) or read a built-in's description. Ctrl+S saves the current tab,
/// Ctrl+F finds/replaces, Ctrl+W closes. Files changed on disk reload, or ask if you have edits.
class CodeEditor {
public:
    CodeEditor();
    ~CodeEditor();
    CodeEditor(const CodeEditor&) = delete;
    CodeEditor& operator=(const CodeEditor&) = delete;

    /// Opens (or switches to) a file; `line` is 1-based, 0 keeps the cursor where it was.
    void open(const std::filesystem::path& file, int line = 0);
    void draw(EditorContext& ctx, bool* visible, const CodeEditorStyle& style);

    [[nodiscard]] bool focused() const noexcept { return focused_; }
    [[nodiscard]] bool hasUnsaved() const;
    void saveAll();
    /// Drops every tab without asking (call after the user chose what to do with unsaved ones).
    void closeAll();

private:
    struct Problem {
        int line = 0; // 1-based in this file; 0 = elsewhere/unknown (status line only)
        bool error = true;
        std::string text;
    };
    struct Doc;
    void save(Doc& doc);
    void watchDisk(Doc& doc);
    void diagnose(EditorContext& ctx, Doc& doc);
    static std::vector<Problem> checkScript(EditorContext& ctx, Doc& doc);
    static std::vector<Problem> compileShader(EditorContext& ctx, Doc& doc);
    static void revert(EditorContext& ctx, const Doc& doc);
    void goToDefinition(EditorContext& ctx, Doc& doc, TextEditor::DocPos at);
    void assist(EditorContext& ctx, Doc& doc); // Swag: info line, hover, parameter hints (after Render)
    static std::string gamePathOf(EditorContext& ctx, const Doc& doc);
    void closePrompt(EditorContext& ctx);

    std::vector<std::unique_ptr<Doc>> docs_;
    Doc* select_ = nullptr;  // tab to bring to front next frame
    Doc* closing_ = nullptr; // tab waiting on "save changes?"
    bool askClose_ = false;
    bool focused_ = false;
    std::optional<std::pair<std::filesystem::path, int>> jump_; // Ctrl+click target
    bool jumpOut_ = false; // ...through ctx.openCode (C++: maybe an external IDE)
};
