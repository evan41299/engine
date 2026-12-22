#include "panels/CodeEditor.hpp"
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <imgui_internal.h>
#include <TextEditor.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "AssetPicker.hpp"
#include "code/Languages.hpp"
#include "code/SwagAssist.hpp"
#include "panels/Panels.hpp"

namespace fs = std::filesystem;

namespace {

constexpr double kDiagnoseDelay = 0.35; // seconds of quiet typing before the file is re-checked
constexpr double kDiskPoll = 1.0;
constexpr ImU32 kErrorNumber = IM_COL32(255, 90, 80, 255), kErrorLine = IM_COL32(255, 60, 50, 45);
constexpr ImU32 kWarnNumber = IM_COL32(255, 200, 70, 255), kWarnLine = IM_COL32(255, 190, 50, 35);

std::string readText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

fs::file_time_type stampOf(const fs::path& p) {
    std::error_code ec;
    return fs::last_write_time(p, ec);
}

bool ctrl() { return ImGui::GetIO().KeyCtrl; }

/// A glyph index in a line (the text editor's columns) as a byte offset.
size_t byteColumn(const std::string& line, size_t glyph) {
    size_t at = 0;
    for (size_t g = 0; at < line.size() && g < glyph; ++g) {
        const auto c = static_cast<unsigned char>(line[at]);
        at += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    }
    return std::min(at, line.size());
}

/// The engine's generated Swag headers for its C++ API (read-only here).
bool isApiHeader(const fs::path& file) {
    std::error_code ec;
    const fs::path rel = fs::relative(file, eng::engineContentDir() / "swag" / "api", ec);
    return !ec && !rel.empty() && *rel.begin() != "..";
}

enum class Lang : uint8_t { Text, Swag, Shader };

Lang langOf(const fs::path& file) {
    const std::string ext = file.extension().string();
    if (ext == ".swag") return Lang::Swag;
    if (ext == ".glsl" || ext == ".vs" || ext == ".fs" || ext == ".vert" || ext == ".frag") return Lang::Shader;
    return Lang::Text;
}

} // namespace

struct CodeEditor::Doc {
    fs::path file;
    TextEditor editor;
    size_t savedUndo = 0;  // undo index at last save: dirty = it moved
    fs::file_time_type stamp{};
    bool changedOnDisk = false;
    Lang lang = Lang::Text;
    size_t checkedUndo = ~size_t{0}; // undo index the diagnostics belong to
    double lastEdit = 0.0;
    std::vector<Problem> problems;
    bool compiledLive = false; // the material library runs this buffer's unsaved text
    std::string hint;          // shown in the status line for a moment (e.g. what Ctrl+click found)
    double hintUntil = 0.0;
    // Swag assistance (code/SwagAssist.hpp)
    code::SwagAssist swag;
    eng::ScriptSystem* scripts = nullptr;
    std::string gamePath;
    size_t swagUndo = ~size_t{0}; // undo index swag was updated at
    TextEditor::AutoCompleteConfig completion;
    TextEditor::DocPos hoverAt{~size_t{0}, 0};
    double hoverSince = 0.0;

    void refreshSwag() {
        if (!scripts || editor.GetUndoIndex() == swagUndo) return;
        swagUndo = editor.GetUndoIndex();
        swag.update(*scripts, gamePath, editor.GetText());
    }
    [[nodiscard]] size_t column(TextEditor::DocPos p) const { return byteColumn(editor.GetLineText(p.line), p.index); }

    [[nodiscard]] bool dirty() const { return editor.GetUndoIndex() != savedUndo; }

    void load() {
        editor.SetText(readText(file));
        savedUndo = editor.GetUndoIndex();
        stamp = stampOf(file);
        changedOnDisk = false;
        checkedUndo = ~size_t{0};
    }
};

CodeEditor::CodeEditor() = default;
CodeEditor::~CodeEditor() = default;

void CodeEditor::open(const fs::path& file, int line) {
    auto it = std::ranges::find_if(docs_, [&](const auto& d) { return d->file == file; });
    if (it == docs_.end()) {
        auto doc = std::make_unique<Doc>();
        doc->file = file;
        doc->lang = langOf(file);
        doc->editor.SetLanguage(code::languageFor(file));
        doc->editor.SetAutoIndentEnabled(true);
        doc->editor.SetCompletePairedGlyphs(true);
        doc->editor.SetReadOnlyEnabled(isApiHeader(file));
        doc->load();
        it = docs_.insert(docs_.end(), std::move(doc));
    }
    Doc& doc = **it;
    if (line > 0) {
        const TextEditor::DocPos pos(static_cast<size_t>(line - 1), 0);
        doc.editor.SetCursor(pos);
        doc.editor.ScrollToLine(pos.line);
    }
    doc.editor.SetFocus();
    select_ = &doc;
}

bool CodeEditor::hasUnsaved() const {
    return std::ranges::any_of(docs_, [](const auto& d) { return d->dirty(); });
}

void CodeEditor::saveAll() {
    for (auto& d : docs_)
        if (d->dirty()) save(*d);
}

void CodeEditor::closeAll() {
    docs_.clear();
    select_ = closing_ = nullptr;
}

void CodeEditor::save(Doc& doc) {
    // Temp file + rename: a crash mid-write never leaves a half script on disk.
    const fs::path tmp = doc.file.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << doc.editor.GetText();
        if (!out) return;
    }
    std::error_code ec;
    fs::rename(tmp, doc.file, ec);
    if (ec) return;
    doc.savedUndo = doc.editor.GetUndoIndex();
    doc.stamp = stampOf(doc.file);
    doc.changedOnDisk = false;
}

void CodeEditor::watchDisk(Doc& doc) {
    const auto stamp = stampOf(doc.file);
    if (stamp == doc.stamp) return;
    if (!doc.dirty()) { // nothing to lose: follow the file
        const auto cursor = doc.editor.GetMainCursorPosition();
        doc.load();
        doc.editor.SetCursor(cursor);
    } else {
        doc.changedOnDisk = true; // ask (bar above the text)
        doc.stamp = stamp;
    }
}

void CodeEditor::diagnose(EditorContext& ctx, Doc& doc) {
    const size_t undo = doc.editor.GetUndoIndex();
    if (doc.lang == Lang::Text || undo == doc.checkedUndo) return;
    if (ImGui::GetTime() - doc.lastEdit < kDiagnoseDelay) return;

    doc.problems = doc.lang == Lang::Swag ? checkScript(ctx, doc) : compileShader(ctx, doc);
    doc.editor.ClearMarkers();
    for (const auto& p : doc.problems) {
        if (p.line <= 0) continue;
        doc.editor.AddMarker(static_cast<size_t>(p.line - 1), p.error ? kErrorNumber : kWarnNumber, p.error ? kErrorLine : kWarnLine,
                             p.text, p.text);
    }
    doc.checkedUndo = undo;
}

std::vector<CodeEditor::Problem> CodeEditor::checkScript(EditorContext& ctx, Doc& doc) {
    std::error_code ec;
    const fs::path rel = fs::relative(doc.file, ctx.scripts.scriptRoot(), ec);
    if (rel.empty() || rel.string().starts_with("..")) return {};
    std::vector<Problem> out;
    for (auto& m : ctx.scripts.diagnose(eng::utf8Generic(rel), doc.editor.GetText()))
        out.push_back({m.line, m.kind == eng::ScriptMessage::Kind::Error, m.text});
    return out;
}

// Shaders compile for real as you type (debounced): a material recompiles from this buffer, an
// include recompiles every loaded material using it. Success hot-swaps the shader in the
// viewport; failure keeps the last working one drawing and marks the lines.
std::vector<CodeEditor::Problem> CodeEditor::compileShader(EditorContext& ctx, Doc& doc) {
    if (!ctx.materials) return {};
    const std::string key = ctx.materials->assets().keyOf(doc.file);
    if (key.empty()) return {{0, false, "Not in the project or engine content: nothing to compile it with"}};
    const std::string text = doc.editor.GetText();
    std::vector<eng::shader::Diagnostic> diags;
    if (eng::material::isMaterial(key) || eng::material::isPost(key)) {
        diags = ctx.materials->compile(key, text);
    } else {
        diags = ctx.materials->compileDependents(key, text);
        if (diags.empty()) diags = eng::shader::lint(key, text);
    }
    doc.compiledLive = doc.dirty();
    std::vector<Problem> out;
    for (auto& d : diags) {
        if (d.file == key) out.push_back({d.line, d.error, d.message});
        else out.push_back({0, d.error, (d.file.empty() ? "" : d.file + ":" + std::to_string(d.line) + ": ") + d.message});
    }
    return out;
}

std::string CodeEditor::gamePathOf(EditorContext& ctx, const Doc& doc) {
    // The script's in-game path: under the project's scripts, or one of the engine's libraries.
    std::error_code ec;
    fs::path rel = fs::relative(doc.file, ctx.scripts.scriptRoot(), ec);
    if (rel.empty() || *rel.begin() == "..") rel = fs::relative(doc.file, eng::engineContentDir() / "swag", ec);
    return eng::utf8Generic(rel);
}

void CodeEditor::goToDefinition(EditorContext& ctx, Doc& doc, TextEditor::DocPos at) {
    doc.hintUntil = ImGui::GetTime() + 6.0;
    const std::string lineText = doc.editor.GetLineText(at.line);
    // A header's "// C++ file:line": the code behind it (the built-in editor or your IDE, Editor Settings).
    if (const auto link = code::SwagAssist::cppLink(lineText, ctx.scripts.api().sourceRoot)) {
        std::error_code ec;
        if (!fs::exists(link->first, ec)) {
            doc.hint = "The engine's C++ isn't here: " + eng::utf8(link->first) + " (a build from source has it)";
            return;
        }
        doc.hint = "C++ " + eng::utf8(link->first.filename()) + ":" + std::to_string(link->second);
        jump_ = *link, jumpOut_ = true;
        return;
    }
    if (doc.lang != Lang::Swag) return;
    doc.refreshSwag();
    if (const auto info = doc.swag.describe(at.line, doc.column(at))) {
        doc.hint = info->title;
        if (!info->file.empty()) return void(jump_ = std::pair{info->file, info->line});
        if (const auto h = code::SwagAssist::header(info->reference)) return void(jump_ = *h); // a built-in: its Swag header
    }
    const std::string word = doc.editor.GetWord(at);
    if (word.empty()) return;
    const auto found = ctx.scripts.findDefinition(gamePathOf(ctx, doc), doc.editor.GetText(), word);
    if (!found) doc.hint = "No definition found for '" + word + "'";
    else if (found->file.empty()) doc.hint = found->what;
    else doc.hint = found->what, jump_ = std::pair{found->file, found->line};
}

void CodeEditor::assist(EditorContext& ctx, Doc& doc) {
    (void)ctx;
    doc.refreshSwag();
    TextEditor& ed = doc.editor;
    const float lineH = ed.GetLineHeight();
    const auto docText = [](const std::string& text) { // wrapped at a readable width
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 34.0f);
        ImGui::TextDisabled("%s", text.c_str());
        ImGui::PopTextWrapPos();
    };
    const auto box = [](const char* id, ImVec2 pos, ImVec2 pivot, auto&& body) {
        ImGui::SetNextWindowPos(pos, ImGuiCond_Always, pivot);
        ImGui::SetNextWindowBgAlpha(0.96f);
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_Tooltip;
        if (ImGui::Begin(id, nullptr, flags)) body();
        ImGui::End();
    };
    // Parameter hint above the line while the caret is inside a call: the one being typed stands out.
    const TextEditor::DocPos caret = ed.GetMainCursorPosition();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ed.AnyCursorHasSelection())
        if (const auto call = doc.swag.callAt(caret.line, doc.column(caret))) {
            const ImVec2 at = ed.DocPos2ScreenPos(caret);
            box("##swagParams", {at.x, at.y - 2.0f}, {0.0f, 1.0f}, [&] {
                ImGui::TextUnformatted(((call->returns.empty() ? std::string("void") : call->returns) + " " + call->name + "(").c_str());
                for (size_t i = 0; i < call->params.size(); ++i) {
                    ImGui::SameLine(0, 0);
                    const std::string p = call->params[i].second + " " + call->params[i].first + (i + 1 < call->params.size() ? ", " : "");
                    if (static_cast<int>(i) == call->arg) ImGui::TextColored({1.0f, 0.82f, 0.35f, 1}, "%s", p.c_str());
                    else ImGui::TextDisabled("%s", p.c_str());
                }
                ImGui::SameLine(0, 0);
                ImGui::TextUnformatted(")");
                if (!call->doc.empty()) docText(call->doc);
            });
        }
    // Hover: a moment on a name shows what it is.
    const ImVec2 mouse = ImGui::GetMousePos();
    if (ImGui::IsItemHovered() && ed.IsMousePosOverGlyph(mouse) && !ctrl()) {
        const TextEditor::DocPos at = ed.GetDocPosAtMousePos(mouse);
        if (at != doc.hoverAt) doc.hoverAt = at, doc.hoverSince = ImGui::GetTime();
        if (ImGui::GetTime() - doc.hoverSince > 0.45)
            if (const auto info = doc.swag.describe(at.line, doc.column(at))) {
                box("##swagHover", {mouse.x + 12.0f, mouse.y + lineH}, {0.0f, 0.0f}, [&] {
                    ImGui::TextColored({0.6f, 0.85f, 1.0f, 1}, "%s", info->title.c_str());
                    if (!info->doc.empty()) docText(info->doc);
                    if (!info->file.empty() || !info->reference.empty()) ImGui::TextDisabled("Ctrl+click: go there");
                });
            }
    } else {
        doc.hoverAt = {~size_t{0}, 0};
    }
}

void CodeEditor::revert(EditorContext& ctx, const Doc& doc) {
    // Closed without saving: put the materials back on the text that's on disk.
    if (!doc.compiledLive || !ctx.materials) return;
    const std::string key = ctx.materials->assets().keyOf(doc.file);
    if (eng::material::isMaterial(key) || eng::material::isPost(key)) ctx.materials->compile(key);
    else if (!key.empty()) ctx.materials->compileDependents(key);
}

void CodeEditor::closePrompt(EditorContext& ctx) {
    if (askClose_) {
        ImGui::OpenPopup("Unsaved Script");
        askClose_ = false;
    }
    if (!ImGui::BeginPopupModal("Unsaved Script", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const auto it = std::ranges::find_if(docs_, [&](const auto& d) { return d.get() == closing_; });
    if (it == docs_.end()) {
        ImGui::CloseCurrentPopup();
        return ImGui::EndPopup();
    }
    ImGui::Text("Save changes to %s?", eng::utf8((*it)->file.filename()).c_str());
    ImGui::Spacing();
    bool close = false;
    if (ImGui::Button("Save")) {
        save(**it);
        close = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Don't Save")) {
        revert(ctx, **it);
        close = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        closing_ = nullptr;
        ImGui::CloseCurrentPopup();
    }
    if (close) {
        docs_.erase(it);
        closing_ = nullptr;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void CodeEditor::draw(EditorContext& ctx, bool* visible, const CodeEditorStyle& style) {
    focused_ = false;
    if (!*visible) return;
    if (select_) ImGui::SetNextWindowFocus();
    if (!ImGui::Begin("Code", visible)) return ImGui::End();
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    if (docs_.empty()) {
        ImGui::TextDisabled("Open a script or shader from the Content Browser (double-click),");
        ImGui::TextDisabled("the inspector's Script > Edit button, or a Console error.");
        return ImGui::End();
    }

    static double lastPoll = 0.0;
    const bool poll = ImGui::GetTime() - lastPoll > kDiskPoll;
    if (poll) lastPoll = ImGui::GetTime();

    const TextEditor::Palette& palette = style.lightPalette ? TextEditor::GetLightPalette() : TextEditor::GetDarkPalette();
    Doc* active = nullptr;
    Doc* toClose = nullptr;

    if (ImGui::BeginTabBar("##docs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (auto& ptr : docs_) {
            Doc& doc = *ptr;
            if (poll) watchDisk(doc);

            ImGuiTabItemFlags flags = doc.dirty() ? ImGuiTabItemFlags_UnsavedDocument : 0;
            if (select_ == &doc) flags |= ImGuiTabItemFlags_SetSelected;
            bool keep = true;
            const std::string label = doc.file.filename().string() + "###" + doc.file.string();
            if (ImGui::BeginTabItem(label.c_str(), &keep, flags)) {
                active = &doc;
                // Status line: path, problems, disk conflicts.
                const std::string shown = ctx.materials ? ctx.materials->assets().keyOf(doc.file) : std::string{};
                editor::browseButton(eng::utf8(doc.file), "##browseDoc");
                if (focused_ && editor::browseKeyPressed(true)) editor::browseTo(eng::utf8(doc.file));
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", (shown.empty() ? eng::utf8(doc.file) : shown).c_str());
                if (doc.lang != Lang::Text) {
                    const auto errors = std::ranges::count_if(doc.problems, &Problem::error);
                    ImGui::SameLine();
                    if (doc.problems.empty()) {
                        ImGui::TextColored({0.45f, 0.8f, 0.5f, 1}, doc.lang == Lang::Shader ? "  compiled" : "  no problems");
                    } else {
                        const auto& first = *std::ranges::max_element(doc.problems, {}, &Problem::error); // errors first
                        ImGui::TextColored(errors ? ImVec4{1, 0.45f, 0.4f, 1} : ImVec4{1, 0.8f, 0.35f, 1}, "  %s%s%s",
                                           first.line > 0 ? ("line " + std::to_string(first.line) + ": ").c_str() : "",
                                           first.text.c_str(), doc.problems.size() > 1 ? "  (+ more)" : "");
                        if (first.line > 0 && ImGui::IsItemClicked()) open(doc.file, first.line);
                        ImGui::SetItemTooltip("Click to jump there. Every problem line is marked; hover a marker to read it.");
                    }
                }
                if (!doc.hint.empty() && ImGui::GetTime() < doc.hintUntil) ImGui::TextColored({0.6f, 0.8f, 1.0f, 1}, "%s", doc.hint.c_str());
                if (doc.changedOnDisk) {
                    ImGui::TextColored({1, 0.8f, 0.35f, 1}, "This file changed on disk.");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Reload (lose my edits)")) doc.load();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Keep mine")) doc.changedOnDisk = false;
                }

                // Swag: what the name at the caret is, on its own line above the text (Rider's quick info).
                if (doc.lang == Lang::Swag) {
                    if (!doc.scripts) { // first time: hook up completion
                        doc.scripts = &ctx.scripts;
                        doc.gamePath = gamePathOf(ctx, doc);
                        doc.completion.triggerCodePoints = ".";
                        doc.completion.suggestionWidth = 56;
                        doc.completion.triggerDelay = std::chrono::milliseconds(120);
                        doc.completion.callback = [d = &doc](TextEditor::AutoCompleteState& st) {
                            d->refreshSwag();
                            const std::string line = d->editor.GetLineText(st.searchTermStart.line);
                            st.suggestions.clear(), st.labels.clear();
                            for (auto& c : d->swag.complete(st.searchTermStart.line, byteColumn(line, st.searchTermStart.index), st.searchTerm))
                                st.suggestions.push_back(std::move(c.insert)), st.labels.push_back(std::move(c.label));
                        };
                        if (!doc.editor.IsReadOnlyEnabled()) doc.editor.SetAutoCompleteConfig(&doc.completion);
                    }
                    doc.refreshSwag();
                    const TextEditor::DocPos caret = doc.editor.GetMainCursorPosition();
                    const auto info = doc.swag.describe(caret.line, doc.column(caret));
                    if (info) {
                        ImGui::TextColored({0.6f, 0.85f, 1.0f, 1}, "%s", info->title.c_str());
                        if (!info->doc.empty()) {
                            const std::string first = info->doc.substr(0, info->doc.find('\n'));
                            ImGui::SameLine();
                            ImGui::TextDisabled("  %s", first.c_str());
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", info->doc.c_str());
                        }
                    } else {
                        ImGui::TextDisabled("Ctrl+Space completes, Ctrl+click goes to a definition (built-ins: their Swag header, then its C++)");
                    }
                }

                // The text itself.
                doc.editor.SetPalette(palette);
                doc.editor.SetTabSize(static_cast<size_t>(std::clamp(style.tabSize, 1, 8)));
                doc.editor.SetShowWhitespacesEnabled(style.showWhitespace);
                doc.editor.SetShowScrollbarMiniMapEnabled(style.miniMap);
                if (style.fontSize > 0.0f) ImGui::PushFont(nullptr, style.fontSize);
                const size_t before = doc.editor.GetUndoIndex();
                doc.editor.Render("##text");
                if (doc.editor.GetUndoIndex() != before) doc.lastEdit = ImGui::GetTime();
                // Ctrl+click a name: where it's defined (this file, a library, a built-in's Swag header); on a
                // header's "// C++ file:line": that code.
                if (ImGui::IsItemHovered() && ctrl() && (doc.lang == Lang::Swag || isApiHeader(doc.file))) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) goToDefinition(ctx, doc, doc.editor.GetDocPosAtMousePos(ImGui::GetMousePos()));
                }
                if (doc.lang == Lang::Swag) assist(ctx, doc);
                if (style.fontSize > 0.0f) ImGui::PopFont();
                diagnose(ctx, doc);
                ImGui::EndTabItem();
            }
            if (!keep) toClose = &doc;
        }
        ImGui::EndTabBar();
    }
    select_ = nullptr;
    if (jump_) {
        const auto [file, line] = *std::exchange(jump_, std::nullopt);
        if (std::exchange(jumpOut_, false) && ctx.openCode) ctx.openCode(file, line); // C++: the editor's choice of IDE
        else open(file, line);
    }

    // Keys for the tab that's in front.
    if (active && focused_ && ctrl()) {
        if (ImGui::IsKeyPressed(ImGuiKey_S, false)) save(*active);
        if (ImGui::IsKeyPressed(ImGuiKey_W, false)) toClose = active;
    }
    if (toClose) {
        if (toClose->dirty()) {
            closing_ = toClose;
            askClose_ = true;
        } else {
            std::erase_if(docs_, [&](const auto& d) { return d.get() == toClose; });
        }
    }
    closePrompt(ctx);
    ImGui::End();
}
