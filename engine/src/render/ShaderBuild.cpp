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

struct Expander {
    const Reader& read;
    Dialect dialect;
    std::string materialKey;
    Build out;
    std::unordered_set<std::string> seen;

    // The version line is always emitted first (comments may precede the author's); every file
    // starts with a #line, and an author's #version becomes a blank line so numbering holds.
    void file(const std::string& key, const std::string& text, int depth, bool root) {
        const int id = static_cast<int>(out.files.size());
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
            if (auto inc = includeOf(line)) {
                child(resolveInclude(key, *inc), key, n, depth);
                needLine = true;
                continue;
            }
            if (root && isPragmaMaterial(line)) {
                if (materialKey.empty()) out.problems.push_back({key, n, true, "#pragma material, but no material to put here"});
                else child(materialKey, key, n, depth);
                needLine = true;
                continue;
            }
            out.code += stripUniformInit(line);
            out.code += '\n';
        }
    }

    void child(const std::string& key, const std::string& from, int line, int depth) {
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
        file(key, *text, depth + 1, false);
    }

    void emitVersion() {
        if (dialect == Dialect::Es300) out.code += "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
        else out.code += "#version 330\n";
    }
};

} // namespace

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
    Expander x{read, dialect, materialKey, {}, {}};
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
