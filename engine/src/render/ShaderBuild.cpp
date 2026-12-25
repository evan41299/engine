#include "engine/render/ShaderBuild.hpp"

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>
#include <unordered_set>

namespace eng::shader {

namespace {

constexpr std::string_view kEngine = "engine:";
constexpr int kMaxDepth = 32;

std::string_view trimLeft(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    return s;
}

/// `#include "x"` -> x
std::optional<std::string> includeOf(std::string_view line) {
    line = trimLeft(line);
    if (!line.starts_with("#include")) return std::nullopt;
    const size_t a = line.find('"'), b = a == std::string_view::npos ? a : line.find('"', a + 1);
    if (b == std::string_view::npos) return std::nullopt;
    return std::string(line.substr(a + 1, b - a - 1));
}

std::string lowered(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool isPragmaMaterial(std::string_view line) {
    line = trimLeft(line);
    return line.starts_with("#pragma") && line.find("material") != std::string_view::npos;
}

/// `uniform T name = expr;` -> `uniform T name;` (same line, so numbering is unchanged)
std::string stripUniformInit(const std::string& line) {
    const std::string_view t = trimLeft(line);
    if (!t.starts_with("uniform")) return line;
    const size_t eq = line.find('='), semi = line.find(';');
    if (eq == std::string::npos || semi == std::string::npos || eq > semi) return line;
    size_t end = eq;
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
    return line.substr(0, end) + line.substr(semi);
}

/// A material's vertex section: `#pragma vertex` ... `#pragma endvertex` (camera facing, wind...).
bool isPragma(std::string_view line, std::string_view word) {
    line = trimLeft(line);
    if (!line.starts_with("#pragma")) return false;
    line = trimLeft(line.substr(7));
    return line.starts_with(word) && (line.size() == word.size() || line[word.size()] == ' ' || line[word.size()] == '\t' || line[word.size()] == '/');
}

bool isGl(Dialect d) { return d == Dialect::Glsl330 || d == Dialect::Es300; } // the downlevelled ones

void replaceWord(std::string& line, std::string_view from, std::string_view to) {
    const auto ident = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    for (size_t at = line.find(from); at != std::string::npos; at = line.find(from, at + 1)) {
        const size_t end = at + from.size();
        if ((at > 0 && ident(line[at - 1])) || (end < line.size() && ident(line[end]))) continue;
        line.replace(at, from.size(), to);
    }
}

/// GLSL 4.50 -> GL 3.3 / ES 3.00 for one line (the GL dialects), recording bindings it removes.
std::string downlevel(std::string line, bool vertexStage, std::vector<Binding>& bindings) {
    replaceWord(line, "gl_VertexIndex", "gl_VertexID");
    replaceWord(line, "gl_InstanceIndex", "gl_InstanceID");
    const std::string_view t = trimLeft(line);
    if (!t.starts_with("layout")) return line;
    const size_t open = line.find('('), close = open == std::string::npos ? open : line.find(')', open);
    if (close == std::string::npos) return line;
    const std::string rest = line.substr(close + 1);
    // in/out after the qualifiers: a varying (vertex out, fragment in) can't have a location in GL 3.3
    static const std::regex io(R"(^\s*(flat\s+|smooth\s+|noperspective\s+)?(in|out)\b)");
    std::smatch m;
    const bool varying = std::regex_search(rest, m, io) && (m[2] == "out") == vertexStage;
    std::vector<std::string> keep;
    int slot = -1;
    std::istringstream parts(line.substr(open + 1, close - open - 1));
    for (std::string q; std::getline(parts, q, ',');) {
        const std::string_view w = trimLeft(q);
        const std::string word{w.substr(0, w.find_first_of(" \t="))};
        if (word == "binding") slot = std::stoi(std::string(w.substr(w.find('=') + 1)));
        if (word == "binding" || word == "set" || (word == "location" && varying)) continue;
        keep.emplace_back(w);
    }
    if (slot >= 0) {
        static const std::regex block(R"(\buniform\s+(\w+)\s*(\{|$))"), sampler(R"(\buniform\s+\w+\s+(\w+))");
        if (std::regex_search(rest, m, block)) bindings.push_back({m[1], slot, true});
        else if (std::regex_search(rest, m, sampler)) bindings.push_back({m[1], slot, false});
    }
    std::string q;
    for (size_t i = 0; i < keep.size(); ++i) q += (i ? ", " : "") + keep[i];
    return line.substr(0, line.size() - t.size()) + (q.empty() ? std::string(trimLeft(rest)) : "layout(" + q + ")" + rest);
}

struct Expander {
    const Reader& read;
    Dialect dialect;
    std::string materialKey;
    bool vertexStage = false;
    Build out;
    std::unordered_set<std::string> seen;
    // How the material file is being expanded: whole minus its vertex section (the fragment template),
    // or only its vertex section (the vertex template's #pragma vertexhook).
    enum class Part { All, FragmentOnly, VertexOnly } part = Part::All;

    // The version line is always emitted first (comments may precede the author's); every file
    // starts with a #line, and an author's #version becomes a blank line so numbering holds.
    void file(const std::string& key, const std::string& text, int depth, bool root, Part filePart = Part::All) {
        const int id = static_cast<int>(out.files.size());
        bool inVertex = false;
        out.files.push_back(key);
        seen.insert(key);
        std::istringstream in(text);
        std::string line;
        int n = 0;
        bool needLine = true;
        while (std::getline(in, line)) {
            ++n;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::string_view t = trimLeft(line);
            if (t.starts_with("#version")) {
                if (needLine) out.code += "#line " + std::to_string(n) + " " + std::to_string(id) + "\n";
                needLine = false;
                out.code += "\n";
                continue;
            }
            if (needLine) {
                out.code += "#line " + std::to_string(n) + " " + std::to_string(id) + "\n";
                needLine = false;
            }
            if (filePart != Part::All) { // the material: keep its vertex section for one template, the rest for the other
                if (isPragma(line, "vertex")) {
                    inVertex = true;
                    out.code += "\n";
                    continue;
                }
                if (isPragma(line, "endvertex")) {
                    inVertex = false;
                    out.code += "\n";
                    continue;
                }
                if (inVertex != (filePart == Part::VertexOnly)) {
                    out.code += "\n"; // blank: line numbers stay the file's
                    continue;
                }
            }
            if (auto inc = includeOf(line)) {
                child(resolveInclude(key, *inc), key, n, depth);
                needLine = true;
                continue;
            }
            if (root && isPragmaMaterial(line)) {
                if (materialKey.empty()) out.problems.push_back({key, n, true, "#pragma material, but no material to put here"});
                else child(materialKey, key, n, depth, Part::FragmentOnly);
                needLine = true;
                continue;
            }
            if (root && isPragma(line, "vertexhook")) {
                if (const auto source = materialKey.empty() ? std::nullopt : read(materialKey); source && hasVertexSection(*source)) {
                    out.code += "#define MATERIAL_VERTEX 1\n";
                    child(materialKey, key, n, depth, Part::VertexOnly);
                }
                needLine = true;
                continue;
            }
            if (isGl(dialect)) out.code += downlevel(stripUniformInit(line), vertexStage, out.bindings);
            else {
                std::string l = stripUniformInit(line);
                replaceWord(l, "gl_VertexID", "gl_VertexIndex"); // 330 files: the Vulkan built-ins
                replaceWord(l, "gl_InstanceID", "gl_InstanceIndex");
                out.code += l;
            }
            out.code += '\n';
        }
    }

    void child(const std::string& key, const std::string& from, int line, int depth, Part filePart = Part::All) {
        if (seen.contains(key)) return; // like #pragma once
        if (depth >= kMaxDepth) {
            out.problems.push_back({from, line, true, "#include nested too deeply (a file including itself?)"});
            return;
        }
        auto text = read(key);
        if (!text) {
            out.problems.push_back({from, line, true, "Can't find " + key});
            return;
        }
        file(key, *text, depth + 1, false, filePart);
    }

    void emitVersion() {
        if (dialect == Dialect::Es300) out.code += "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
        else if (dialect == Dialect::Vulkan450) out.code += "#version 450\n";
        else if (dialect == Dialect::Compute) {
#if defined(PLATFORM_WEB) || defined(GRAPHICS_API_OPENGL_ES3)
            out.code += "#version 310 es\nprecision highp float;\nprecision highp int;\n";
#else
            out.code += "#version 430\n";
#endif
        }
        else out.code += "#version 330\n";
    }
};

} // namespace

bool hasVertexSection(std::string_view source) {
    std::istringstream in{std::string(source)};
    for (std::string line; std::getline(in, line);)
        if (isPragma(line, "vertex")) return true;
    return false;
}

Blend blendOf(std::string_view source) {
    std::istringstream in{std::string(source)};
    for (std::string line; std::getline(in, line);)
        if (isPragma(line, "blend")) {
            const std::string_view l = line, arg = trimLeft(l.substr(l.find("blend") + 5));
            return arg.starts_with("additive") ? Blend::Additive : arg.starts_with("alpha") ? Blend::Alpha : Blend::Opaque;
        }
    return Blend::Opaque;
}

std::string resolveInclude(const std::string& fromKey, const std::string& include) {
    if (const size_t colon = include.find(':'); colon != std::string::npos && colon < include.find('/')) return include; // a key: "engine:...", "swaggi:..."
    const bool engine = fromKey.starts_with(kEngine);
    std::string dir = engine ? fromKey.substr(kEngine.size()) : fromKey;
    const size_t slash = dir.find_last_of('/');
    dir = slash == std::string::npos ? std::string{} : dir.substr(0, slash + 1);
    // normalize ../ and ./
    std::vector<std::string> parts;
    std::istringstream in(dir + include);
    for (std::string part; std::getline(in, part, '/');) {
        if (part.empty() || part == ".") continue;
        if (part == ".." && !parts.empty()) parts.pop_back();
        else if (part != "..") parts.push_back(part);
    }
    std::string key = engine ? std::string(kEngine) : std::string{};
    for (size_t i = 0; i < parts.size(); ++i) key += (i ? "/" : "") + parts[i];
    return key;
}

Build preprocess(const std::string& rootKey, const Reader& read, Dialect dialect, const std::string& materialKey) {
    Expander x{read, dialect, materialKey, rootKey.ends_with(".vs"), {}, {}};
    auto text = read(rootKey);
    if (!text) {
        x.out.problems.push_back({rootKey, 0, true, "Can't find " + rootKey});
        return x.out;
    }
    x.emitVersion();
    x.file(rootKey, *text, 0, true);
    return x.out;
}

std::vector<Diagnostic> parseLog(std::string_view log, const std::vector<std::string>& files) {
    // Mesa:      0:12(5): error: `foo' undeclared
    // NVIDIA:    0(12) : error C1008: undefined variable "foo"
    // AMD/Intel/ANGLE/Apple:  ERROR: 0:12: 'foo' : undeclared identifier
    static const std::regex mesa(R"(^\s*(\d+):(\d+)\(\d+\):\s*(error|warning)[^:]*: ?(.*)$)", std::regex::icase);
    static const std::regex nvidia(R"(^\s*(\d+)\((\d+)\)\s*:\s*(error|warning)[^:]*:\s*(.*)$)", std::regex::icase);
    static const std::regex other(R"(^\s*(error|warning):\s*(\d+):(\d+):\s*(.*)$)", std::regex::icase);

    auto fileOf = [&](const std::string& n) {
        const size_t i = static_cast<size_t>(std::stoul(n));
        return i < files.size() ? files[i] : std::string{};
    };
    std::vector<Diagnostic> out;
    std::istringstream in{std::string(log)};
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch m;
        if (std::regex_match(line, m, mesa) || std::regex_match(line, m, nvidia)) {
            Diagnostic d{fileOf(m[1]), std::stoi(m[2]), lowered(m[3]) == "error", m[4]};
            // Mesa continues a message on more "error:" lines, indented (e.g. overload candidates).
            if (!out.empty() && d.message.starts_with("  ") && out.back().file == d.file && out.back().line == d.line) {
                out.back().message += "\n" + std::string(trimLeft(d.message));
                continue;
            }
            out.push_back(std::move(d));
        } else if (std::regex_match(line, m, other)) {
            out.push_back({fileOf(m[2]), std::stoi(m[3]), lowered(m[1]) == "error", m[4]});
        } else if (const std::string_view t = trimLeft(line); !t.empty()) {
            out.push_back({{}, 0, true, std::string(t)});
        }
    }
    return out;
}

std::vector<Diagnostic> lint(const std::string& key, std::string_view source) {
    // `float x = 1;` compiles on desktop but WebGL2 has no implicit int -> float conversion.
    static const std::regex intToFloat(R"(\bfloat\s+\w+\s*=\s*-?\d+\s*;)");
    std::vector<Diagnostic> out;
    std::istringstream in{std::string(source)};
    int n = 0;
    for (std::string line; std::getline(in, line);) {
        ++n;
        if (trimLeft(line).starts_with("//") || trimLeft(line).starts_with("uniform")) continue;
        if (std::regex_search(line, intToFloat))
            out.push_back({key, n, false, "Write 1.0, not 1: WebGL2 doesn't convert int to float on its own"});
    }
    return out;
}

} // namespace eng::shader
