#include "code/Languages.hpp"

#include <array>
#include <string>
#include <string_view>

#include <languages/TextEditorC.h> // identifier + punctuation rules shared by C-like languages

namespace code {

namespace {

using It = TextEditor::Iterator;

// --- Swag ------------------------------------------------------------------------------------

// SwagLexer.cpp Keywords(), plus the event names `tick` (when tick) colored like keywords
constexpr std::array<std::string_view, 37> kSwagKeywords{
    "and", "are", "arg", "as", "async", "await", "break", "continue", "do", "else", "emit", "enum", "event", "false",
    "fn", "foreach", "function", "if", "import", "in", "include", "is", "me", "not", "null", "on",
    "or", "repeat", "return", "struct", "then", "this", "true", "until", "when", "while", "tick"};

// Type names (SwagCompiler.cpp)
constexpr std::array<std::string_view, 11> kSwagTypes{"int", "float", "bool", "string", "text", "color", "void", "auto", "device", "map", "Entity"};

// SwagCompiler.cpp builtin table, `begin` (on begin), and the engine's global devices
constexpr std::array<std::string_view, 29> kSwagBuiltins{
    "print", "wait", "assert", "find", "isValid", "add", "remove", "count", "deltaTime", "abs", "min", "max",
    "clamp", "round", "floor", "ceil", "sqrt", "pow", "lerp", "copy", "rgb", "hsv", "has", "keys", "values", "begin", "input", "world", "audio"};

bool digit(It i, It end) { return i < end && *i >= '0' && *i <= '9'; }

/// 12, 3.5, and durations: 500ms, 2s, 1.5s
It swagNumber(It start, It end) {
    It i = start;
    if (!digit(i, end)) return start;
    while (digit(i, end)) ++i;
    if (i < end && *i == '.') {
        It j = i;
        ++j;
        if (digit(j, end)) {
            i = j;
            while (digit(i, end)) ++i;
        }
    }
    if (i < end && *i == 'm') {
        It j = i;
        ++j;
        if (j < end && *j == 's') return ++j;
    } else if (i < end && *i == 's') {
        ++i;
    }
    return i;
}

TextEditor::Language* swagDefinition() {
    static TextEditor::Language language = [] {
        TextEditor::Language l;
        l.name = "Swag";
        l.extensions = {".swag"};
        l.caseSensitive = false; // Swag names are case-insensitive: word lists are lower case
        l.singleLineComment = "//";
        l.commentStart = "/*";
        l.commentEnd = "*/";
        l.hasDoubleQuotedStrings = true;
        l.stringEscape = '\\';
        l.indentationForBlocks = true;
        auto lower = [](std::string_view w) {
            std::string s(w);
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        for (auto w : kSwagKeywords) l.keywords.insert(lower(w));
        for (auto w : kSwagTypes) l.declarations.insert(lower(w));
        for (auto w : kSwagBuiltins) l.identifiers.insert(lower(w));
        l.isPunctuation = TextEditorC::isPunctuation;
        l.getIdentifier = TextEditorC::getIdentifier;
        l.getNumber = swagNumber;
        return l;
    }();
    return &language;
}

void registerOnce() {
    static const bool done = [] {
        TextEditor::RegisterLanguage("Swag", swagDefinition, {".swag"});
        return true;
    }();
    (void)done;
}

std::string extensionOf(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

} // namespace

const TextEditor::Language* languageFor(const std::filesystem::path& file) {
    registerOnce();
    const std::string ext = extensionOf(file);
    // raylib's shader conventions (.vs/.fs) and the usual GLSL stage extensions
    for (const char* glsl : {".glsl", ".vs", ".fs", ".vert", ".frag", ".comp", ".geom", ".tesc", ".tese"})
        if (ext == glsl) return TextEditor::LookupLanguage("GLSL");
    return TextEditor::LookupLanguageByExtension(ext);
}

bool isCodeFile(const std::filesystem::path& file) {
    if (languageFor(file)) return true;
    const std::string ext = extensionOf(file);
    for (const char* text : {".txt", ".ini", ".cfg", ".toml", ".yaml", ".yml", ".csv"})
        if (ext == text) return true;
    return false;
}

} // namespace code
