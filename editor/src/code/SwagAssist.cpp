#include "code/SwagAssist.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include <engine/script/ScriptSystem.hpp>

namespace code {

namespace {

using eng::ScriptApi;
using eng::ScriptApiClass;
using eng::ScriptApiMember;
using eng::ScriptSymbol;

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

bool wordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool isKeyword(const ScriptApi& api, std::string_view w) {
    const std::string l = lower(w);
    return std::ranges::any_of(api.keywords, [&](const std::string& k) { return k == l; }) ||
           l == "void" || l == "fn" || l == "function" || l == "else" || l == "print" || l == "wait";
}

bool isType(const ScriptApi& api, std::string_view w) {
    const std::string l = lower(w);
    return std::ranges::any_of(api.types, [&](const std::string& t) { return lower(t) == l; }) || l == "text" || l == "device";
}

std::string swagTypeName(const ScriptApi& api, const std::string& t) {
    const std::string l = lower(t);
    if (l == "device") return "Entity";
    if (l == "text") return "string";
    for (const std::string& known : api.types)
        if (lower(known) == l) return known;
    return t;
}

const ScriptApiMember* findMember(const ScriptApiClass& c, std::string_view name) {
    const std::string l = lower(name);
    for (const ScriptApiMember& m : c.members)
        if (lower(m.name) == l) return &m;
    return nullptr;
}

const ScriptApiMember* findBuiltin(const ScriptApi& api, std::string_view name) {
    const std::string l = lower(name);
    for (const ScriptApiMember& m : api.builtins)
        if (lower(m.name) == l) return &m;
    return nullptr;
}

/// "Entity open(Entity by)" -> "Entity"; "void x()" -> ""; a variable's label -> "".
std::string returnOfLabel(const std::string& label) {
    const size_t paren = label.find('(');
    if (paren == std::string::npos) return {};
    const std::string head = label.substr(0, paren);
    const size_t sp = head.find(' ');
    if (sp == std::string::npos) return {};
    const std::string t = head.substr(0, sp);
    return lower(t) == "void" ? std::string() : t;
}

std::vector<std::string> wrap(const std::string& text, size_t width) {
    std::vector<std::string> out;
    std::stringstream paragraphs(text);
    for (std::string para; std::getline(paragraphs, para);) {
        std::string line;
        std::stringstream words(para);
        for (std::string w; words >> w;) {
            if (!line.empty() && line.size() + 1 + w.size() > width) out.push_back(line), line.clear();
            line += (line.empty() ? "" : " ") + w;
        }
        out.push_back(line);
    }
    return out;
}

} // namespace

// ---- the document ----

void SwagAssist::update(eng::ScriptSystem& scripts, const std::string& gamePath, const std::string& text) {
    scripts_ = &scripts;
    const ScriptApi& api = scripts.api();
    lines_.clear();
    std::stringstream ss(text);
    for (std::string l; std::getline(ss, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines_.push_back(std::move(l));
    }
    symbols_ = scripts.symbols(gamePath, text);
    vars_.clear();
    types_.clear();

    // What the text says about its variables' types.
    static const std::regex typed(R"(^\s*(?:arg\s+)?([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*(?:=|\bis\b|//|$))");
    static const std::regex alias(R"(^\s*([A-Za-z_]\w*)\s+is\s+(.+?)\s*(?://.*)?$)");
    static const std::regex function(R"(^\s*([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*\((.*)\)\s*(?://.*)?$)");
    static const std::regex handler(R"(^\s*when\s+([A-Za-z_]\w*)\.([A-Za-z_]\w*)\s*\(([^)]*)\))");
    static const std::regex single(R"(^([A-Za-z_]\w*)$)"), dotted(R"(^([A-Za-z_]\w*)\.([A-Za-z_]\w*)\s*(?:\(.*)?$)"), call(R"(^([A-Za-z_]\w*)\s*\(.*$)");
    const auto typeWord = [&](const std::string& t) {
        return !isKeyword(api, t) && (isType(api, t) || std::isupper(static_cast<unsigned char>(t[0])));
    };
    const auto params = [&](const std::string& list) {
        std::stringstream ps(list);
        for (std::string p; std::getline(ps, p, ',');) {
            std::stringstream words(p);
            std::string a, b;
            words >> a >> b;
            if (!b.empty() && typeWord(a)) vars_.try_emplace(lower(b), swagTypeName(api, a));
        }
    };
    std::smatch m;
    for (const std::string& l : lines_) {
        if (std::regex_search(l, m, function) && (typeWord(m[1]) || lower(m[1].str()) == "void")) params(m[3]);
        else if (std::regex_search(l, m, typed) && typeWord(m[1])) vars_.try_emplace(lower(m[2].str()), swagTypeName(api, m[1]));
    }
    for (const std::string& l : lines_) { // untyped: `x is <something>`, its type found when asked
        if (!std::regex_search(l, m, alias) || vars_.contains(lower(m[1].str())) || isKeyword(api, m[1].str())) continue;
        const std::string rhs = m[2];
        std::smatch r;
        if (std::regex_match(rhs, r, single)) vars_[lower(m[1].str())] = "=" + r[1].str();
        else if (std::regex_match(rhs, r, dotted)) vars_[lower(m[1].str())] = "=" + r[1].str() + "." + r[2].str();
        else if (std::regex_match(rhs, r, call)) vars_[lower(m[1].str())] = "=" + r[1].str() + "(";
    }
    for (const std::string& l : lines_) { // handler parameters: the event says their types
        if (!std::regex_search(l, m, handler)) continue;
        const std::string type = typeOf(m[1]);
        const ScriptApiClass* cls = api.find(type.empty() ? "Entity" : type);
        const ScriptApiMember* ev = cls ? findMember(*cls, m[2].str()) : nullptr;
        std::stringstream ps(m[3].str());
        size_t i = 0;
        for (std::string p; std::getline(ps, p, ','); ++i) {
            p.erase(0, p.find_first_not_of(' '));
            p.erase(p.find_last_not_of(' ') + 1);
            if (!p.empty() && ev && i < ev->params.size()) vars_.try_emplace(lower(p), ev->params[i].second);
        }
    }
}

const std::vector<ScriptSymbol>& SwagAssist::scriptType(const std::string& type) const {
    auto [it, fresh] = types_.try_emplace(lower(type));
    if (fresh && scripts_) it->second = scripts_->typeMembers(type);
    return it->second;
}

std::string SwagAssist::typeOf(const std::string& name, int depth) const {
    if (!scripts_ || depth > 4 || name.empty()) return {};
    const ScriptApi& api = scripts_->api();
    const std::string l = lower(name);
    if (l == "me") return "Entity";
    if (const auto v = vars_.find(l); v != vars_.end()) {
        const std::string& t = v->second;
        if (!t.starts_with("=")) return t;
        const std::string expr = t.substr(1);
        if (expr.ends_with("(")) { // a call: what it returns
            const std::string fn = expr.substr(0, expr.size() - 1);
            if (const ScriptApiMember* b = findBuiltin(api, fn)) return b->returns == "auto" ? "" : b->returns;
            for (const ScriptSymbol& s : symbols_)
                if (s.alias.empty() && lower(s.name) == lower(fn)) return returnOfLabel(s.label);
            return {};
        }
        if (const size_t dot = expr.find('.'); dot != std::string::npos) {
            const std::string recv = typeOf(expr.substr(0, dot), depth + 1);
            const ScriptApiClass* cls = api.find(recv.empty() ? "Entity" : recv);
            const ScriptApiMember* mem = cls ? findMember(*cls, expr.substr(dot + 1)) : nullptr;
            if (mem) return mem->returns == "auto" ? "" : mem->returns;
            for (const ScriptSymbol& s : scriptType(recv))
                if (lower(s.name) == lower(expr.substr(dot + 1))) return returnOfLabel(s.label);
            return {};
        }
        return typeOf(expr, depth + 1);
    }
    if (const ScriptApiClass* c = api.find(name); c && c->kind == eng::ScriptApiClass::Kind::Device) return c->name; // a global device
    for (const ScriptSymbol& s : symbols_)
        if (!s.alias.empty() && lower(s.alias) == l) return "lib:" + s.alias;
    return {};
}

std::optional<SwagAssist::Word> SwagAssist::wordAt(size_t line, size_t column) const {
    if (line >= lines_.size()) return std::nullopt;
    const std::string& l = lines_[line];
    size_t start = std::min(column, l.size()), end = start;
    while (start > 0 && wordChar(l[start - 1])) --start;
    while (end < l.size() && wordChar(l[end])) ++end;
    if (start == end || std::isdigit(static_cast<unsigned char>(l[start]))) return std::nullopt;
    Word w{l.substr(start, end - start), {}, start, end};
    if (start >= 2 && l[start - 1] == '.') {
        size_t r = start - 1;
        while (r > 0 && wordChar(l[r - 1])) --r;
        w.receiver = l.substr(r, start - 1 - r);
    }
    return w;
}

std::optional<SwagInfo> SwagAssist::member(const std::string& type, const std::string& name, const std::string& shownAs) const {
    const ScriptApi& api = scripts_->api();
    if (type.starts_with("lib:")) {
        const std::string a = lower(type.substr(4));
        for (const ScriptSymbol& s : symbols_)
            if (lower(s.alias) == a && lower(s.name) == lower(name)) return SwagInfo{shownAs + "  " + s.label, s.doc, s.file, s.line, {}};
        return std::nullopt;
    }
    if (const ScriptApiClass* cls = api.find(type.empty() ? "Entity" : type)) {
        if (const ScriptApiMember* m = findMember(*cls, name))
            return SwagInfo{shownAs + "  " + m->declaration(), m->doc, {}, 0, lower(cls->name + "." + m->name)};
    }
    for (const ScriptSymbol& s : scriptType(type))
        if (lower(s.name) == lower(name)) return SwagInfo{shownAs + "  " + s.label, s.doc, s.file, s.line, {}};
    return std::nullopt;
}

std::optional<SwagInfo> SwagAssist::describe(size_t line, size_t column) const {
    if (!scripts_) return std::nullopt;
    const auto w = wordAt(line, column);
    if (!w) return std::nullopt;
    const ScriptApi& api = scripts_->api();
    if (!w->receiver.empty()) {
        const std::string type = typeOf(w->receiver);
        const std::string shown = type.empty() || type.starts_with("lib:") || lower(type) == lower(w->receiver) ? w->receiver : w->receiver + " (" + type + ")";
        return member(type, w->text, shown);
    }
    const std::string l = lower(w->text);
    if (l == "me")
        return SwagInfo{"me  (Entity)", "The entity running this script. " + api.classes.front().doc, {}, 0, "entity"};
    if (isKeyword(api, l)) return std::nullopt;
    if (const ScriptApiClass* c = api.find(w->text); c && c->kind != eng::ScriptApiClass::Kind::Reference)
        return SwagInfo{c->name + (c->kind == eng::ScriptApiClass::Kind::Type ? "  (type)" : c->kind == eng::ScriptApiClass::Kind::Device ? "  (device)" : "  (component)"),
                        c->doc, {}, 0, lower(c->name)};
    for (const ScriptSymbol& s : symbols_) {
        if (!s.alias.empty() || s.kind == ScriptSymbol::Kind::Handler || lower(s.name) != l) continue;
        if (s.kind == ScriptSymbol::Kind::Variable || s.kind == ScriptSymbol::Kind::Arg) { // with the type the text gives it
            const std::string t = typeOf(w->text);
            const std::string shown = t.empty() ? "auto" : t.starts_with("lib:") ? t.substr(4) : t;
            return SwagInfo{(s.kind == ScriptSymbol::Kind::Arg ? "arg " : "") + shown + " " + s.name, s.doc, s.file, s.line, {}};
        }
        return SwagInfo{s.label, s.doc, s.file, s.line, {}};
    }
    for (const ScriptSymbol& s : symbols_)
        if (!s.alias.empty() && lower(s.alias) == l) return SwagInfo{"import " + s.alias, "A library: its names are " + s.alias + ".name", s.file, 1, {}};
    if (const ScriptApiMember* b = findBuiltin(api, l)) return SwagInfo{b->declaration() + "  (builtin)", b->doc, {}, 0, "builtin." + lower(b->name)};
    if (const auto v = vars_.find(l); v != vars_.end()) {
        const std::string t = typeOf(w->text);
        return SwagInfo{(t.empty() ? std::string("auto") : t.starts_with("lib:") ? t.substr(4) : t) + " " + w->text + "  (variable)", {}, {}, 0, {}};
    }
    if (const auto st = scriptType(w->text); !st.empty())
        return SwagInfo{w->text + "  (script type)", "A script: " + lower(w->text) + ".swag. Its functions: " + std::to_string(st.size()), st.front().file, 1, {}};
    return std::nullopt;
}

std::optional<SwagCall> SwagAssist::callAt(size_t line, size_t column) const {
    if (!scripts_ || line >= lines_.size()) return std::nullopt;
    const ScriptApi& api = scripts_->api();
    const std::string& l = lines_[line];
    const size_t end = std::min(column, l.size());
    // Forward: open parentheses (outside strings) and the commas in each.
    struct Open {
        size_t at;
        int commas;
    };
    std::vector<Open> opens;
    bool str = false;
    for (size_t i = 0; i < end; ++i) {
        const char c = l[i];
        if (str) {
            if (c == '\\') ++i;
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"') str = true;
        else if (c == '/' && i + 1 < end && l[i + 1] == '/') return std::nullopt; // in a comment
        else if (c == '(') opens.push_back({i, 0});
        else if (c == ')' && !opens.empty()) opens.pop_back();
        else if (c == ',' && !opens.empty()) ++opens.back().commas;
    }
    if (str) return std::nullopt;
    std::string callee, receiver;
    int arg = 0;
    const auto calleeBefore = [&](size_t at) {
        size_t e = at;
        while (e > 0 && l[e - 1] == ' ') --e;
        size_t s = e;
        while (s > 0 && wordChar(l[s - 1])) --s;
        callee = l.substr(s, e - s);
        if (s >= 2 && l[s - 1] == '.') {
            size_t r = s - 1;
            while (r > 0 && wordChar(l[r - 1])) --r;
            receiver = l.substr(r, s - 1 - r);
        }
    };
    if (!opens.empty()) {
        calleeBefore(opens.back().at);
        arg = opens.back().commas;
    } else { // command style: hud.text "hi", 10, 20  /  wait 2s
        static const std::regex command(R"(^\s*(?:[A-Za-z_]\w*\s+is\s+)?([A-Za-z_]\w*)(?:\.([A-Za-z_]\w*))?\s+([^=].*)?$)");
        std::smatch m;
        const std::string head = l.substr(0, end);
        if (!std::regex_match(head, m, command)) return std::nullopt;
        if (m[2].matched) receiver = m[1], callee = m[2];
        else callee = m[1];
        if (isKeyword(api, callee) && lower(callee) != "print" && lower(callee) != "wait") return std::nullopt;
        for (const char c : m[3].str()) arg += c == ',';
    }
    if (callee.empty() || std::isdigit(static_cast<unsigned char>(callee[0]))) return std::nullopt;
    SwagCall call;
    call.arg = arg;
    const auto fromMember = [&](const ScriptApiMember& m, const std::string& shown) {
        if (m.kind == ScriptApiMember::Kind::Property) return false;
        call.name = shown, call.params = m.params, call.returns = m.returns, call.doc = m.doc;
        return true;
    };
    const auto fromSymbol = [&](const ScriptSymbol& s, const std::string& shown) {
        if (s.kind != ScriptSymbol::Kind::Function) return false;
        call.name = shown, call.params = s.params, call.returns = returnOfLabel(s.label), call.doc = s.doc;
        return true;
    };
    if (!receiver.empty()) {
        const std::string type = typeOf(receiver);
        if (type.starts_with("lib:")) {
            for (const ScriptSymbol& s : symbols_)
                if (lower(s.alias) == lower(type.substr(4)) && lower(s.name) == lower(callee) && fromSymbol(s, receiver + "." + s.name)) return call;
            return std::nullopt;
        }
        if (const ScriptApiClass* cls = api.find(type.empty() ? "Entity" : type))
            if (const ScriptApiMember* m = findMember(*cls, callee); m && fromMember(*m, receiver + "." + m->name)) return call;
        for (const ScriptSymbol& s : scriptType(type))
            if (lower(s.name) == lower(callee) && fromSymbol(s, receiver + "." + s.name)) return call;
        return std::nullopt;
    }
    for (const ScriptSymbol& s : symbols_)
        if (s.alias.empty() && lower(s.name) == lower(callee) && fromSymbol(s, s.name)) return call;
    if (const ScriptApiMember* b = findBuiltin(api, callee); b && fromMember(*b, b->name)) return call;
    return std::nullopt;
}

std::vector<SwagCompletion> SwagAssist::complete(size_t line, size_t column, std::string_view prefix) const {
    std::vector<SwagCompletion> all;
    if (!scripts_ || line >= lines_.size()) return all;
    const ScriptApi& api = scripts_->api();
    const std::string& l = lines_[line];
    const bool inWhen = l.find_first_not_of(" \t") != std::string::npos && lower(l.substr(l.find_first_not_of(" \t"))).starts_with("when");
    std::set<std::string> seen;
    const auto add = [&](const std::string& name, std::string insert, std::string detail) {
        if (name.empty() || !seen.insert(lower(name)).second) return;
        all.push_back({std::move(insert), detail.empty() ? name : name + "   " + detail});
    };
    const auto addMember = [&](const ScriptApiMember& m) {
        if (inWhen != (m.kind == ScriptApiMember::Kind::Event) && inWhen) return; // `when x.`: its events
        const bool fn = m.kind == ScriptApiMember::Kind::Function;
        add(m.name, fn ? m.name + (m.params.empty() ? "()" : "(") : m.name, m.declaration());
    };
    const auto addSymbol = [&](const ScriptSymbol& s) {
        if (s.kind == ScriptSymbol::Kind::Handler) return;
        const bool fn = s.kind == ScriptSymbol::Kind::Function;
        add(s.name, fn ? s.name + (s.params.empty() ? "()" : "(") : s.name, s.label);
    };
    if (column >= 2 && column <= l.size() && l[column - 1] == '.') { // after a dot: that thing's members
        size_t r = column - 1;
        while (r > 0 && wordChar(l[r - 1])) --r;
        const std::string recv = l.substr(r, column - 1 - r);
        const std::string type = typeOf(recv);
        if (type.starts_with("lib:")) {
            for (const ScriptSymbol& s : symbols_)
                if (lower(s.alias) == lower(type.substr(4))) addSymbol(s);
        } else {
            for (const ScriptSymbol& s : scriptType(type)) addSymbol(s);
            if (const ScriptApiClass* cls = api.find(type.empty() ? "Entity" : type))
                for (const ScriptApiMember& m : cls->members) addMember(m);
        }
    } else {
        for (const ScriptSymbol& s : symbols_)
            if (s.alias.empty()) addSymbol(s);
            else add(s.alias, s.alias, "library");
        for (const auto& [name, type] : vars_) {
            // vars_ keys are lower case: find the spelling in the text
            for (const std::string& text : lines_)
                if (const size_t at = lower(text).find(name); at != std::string::npos && (at == 0 || !wordChar(text[at - 1]))) {
                    add(text.substr(at, name.size()), text.substr(at, name.size()), type.starts_with("=") ? "variable" : type);
                    break;
                }
        }
        add("me", "me", "this entity");
        for (const ScriptApiClass& c : api.classes)
            if (c.kind == eng::ScriptApiClass::Kind::Device) add(c.name, c.name, "device");
        for (const ScriptApiMember& b : api.builtins) add(b.name, b.name + (b.params.empty() ? "()" : "("), b.declaration());
        for (const std::string& k : api.keywords) add(k, k, "keyword");
        for (const std::string& t : api.types) add(t, t, "type");
    }
    // Typed so far: names starting with it first, then ones containing it.
    const std::string p = lower(prefix);
    std::vector<SwagCompletion> starts, contains;
    for (SwagCompletion& c : all) {
        const std::string name = lower(c.label.substr(0, c.label.find("   ")));
        if (p.empty() || name.starts_with(p)) starts.push_back(std::move(c));
        else if (name.find(p) != std::string::npos) contains.push_back(std::move(c));
    }
    const auto byName = [](const SwagCompletion& a, const SwagCompletion& b) { return lower(a.label) < lower(b.label); };
    std::ranges::sort(starts, byName);
    std::ranges::sort(contains, byName);
    starts.insert(starts.end(), contains.begin(), contains.end());
    if (starts.size() > 60) starts.resize(60);
    return starts;
}

// ---- the Swag headers for the C++ API ----

namespace {
std::unordered_map<std::string, std::pair<std::filesystem::path, int>>& headerIndex() {
    static std::unordered_map<std::string, std::pair<std::filesystem::path, int>> index;
    return index;
}
} // namespace

void SwagAssist::writeHeaders(const eng::ScriptApi& api, const std::filesystem::path& engineDir, const std::filesystem::path& projectDir) {
    auto& index = headerIndex();
    index.clear();
    std::set<std::filesystem::path> written;
    const auto write = [&](const std::string& fileName, const std::vector<std::string>& out, bool project = false) {
        const auto& dir = project ? projectDir : engineDir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto path = dir / fileName;
        written.insert(path);
        std::string text;
        for (const std::string& l : out) text += l + '\n';
        std::ifstream in(path, std::ios::binary);
        const std::string old{std::istreambuf_iterator<char>(in), {}};
        if (old != text) std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
        return path;
    };
    const auto comment = [](std::vector<std::string>& out, const std::string& text, const char* indent) {
        for (const std::string& l : wrap(text, 100)) out.push_back(std::string(indent) + "// " + l);
    };
    const auto cpp = [](std::vector<std::string>& out, const std::string& file, int line, const char* indent) {
        if (!file.empty() && line > 0) out.push_back(std::string(indent) + "// C++ " + file + ":" + std::to_string(line));
    };
    const std::vector<std::string> banner{
        "//",
        "// Generated from the engine's C++ (ScriptSystem::api) each time the editor starts: don't edit, it's rewritten.",
        "// Ctrl+click a built-in in a script to land here; Ctrl+click a \"C++\" line to open the code that implements it",
        "// (Editor Settings > Scripts & Code chooses the built-in editor or your IDE). Properties read and write like",
        "// variables (me.x = 3), functions are called (hud.text(\"hi\", 10, 10, 20, white)), events are listened to (when me.hit(other))."};
    std::vector<std::pair<std::string, std::vector<std::string>>> files;
    { // builtins
        std::vector<std::string> out{"// builtins: Swag's own functions. Any of them can also be called with a dot on its first value: lights.count"};
        out.insert(out.end(), banner.begin(), banner.end());
        std::string kw, ty;
        for (const std::string& k : api.keywords) kw += (kw.empty() ? "" : " ") + k;
        for (const std::string& t : api.types) ty += (ty.empty() ? "" : " ") + t;
        out.push_back("//");
        comment(out, "Keywords: " + kw, "");
        comment(out, "Types: " + ty, "");
        std::vector<std::pair<std::string, int>> keys;
        for (const ScriptApiMember& b : api.builtins) {
            out.emplace_back();
            comment(out, b.doc, "");
            keys.emplace_back("builtin." + lower(b.name), static_cast<int>(out.size()) + 1);
            out.push_back(b.declaration());
        }
        const auto path = write("builtins.swag", out);
        for (auto& [k, line] : keys) index[k] = {path, line};
        index["builtins"] = {path, 1};
    }
    for (const ScriptApiClass& c : api.classes) {
        const char* what = c.kind == eng::ScriptApiClass::Kind::Type ? "type" : c.kind == eng::ScriptApiClass::Kind::Device ? "device"
                         : c.kind == eng::ScriptApiClass::Kind::Component                                    ? "component" : "reference";
        std::vector<std::string> out;
        comment(out, c.name + " (" + what + "): " + c.doc, "");
        out.insert(out.end(), banner.begin(), banner.end());
        cpp(out, c.cppFile, c.cppLine, "");
        std::vector<std::pair<std::string, int>> keys{{lower(c.name), static_cast<int>(out.size()) + 1}};
        out.push_back(std::string(what) + " " + c.name);
        for (const auto kind : {ScriptApiMember::Kind::Property, ScriptApiMember::Kind::Function, ScriptApiMember::Kind::Event}) {
            bool first = true;
            for (const ScriptApiMember& m : c.members) {
                if (m.kind != kind) continue;
                if (first) {
                    out.emplace_back();
                    out.push_back(kind == ScriptApiMember::Kind::Property ? "    // ---- properties ----"
                                  : kind == ScriptApiMember::Kind::Function ? "    // ---- functions ----"
                                                                             : "    // ---- events ----");
                    first = false;
                }
                out.emplace_back();
                if (!m.doc.empty()) comment(out, m.doc, "    ");
                if (c.kind != eng::ScriptApiClass::Kind::Component) cpp(out, m.cppFile, m.cppLine, "    "); // fields: the component's link
                keys.emplace_back(lower(c.name + "." + m.name), static_cast<int>(out.size()) + 1);
                out.push_back("    " + (c.kind == eng::ScriptApiClass::Kind::Reference ? m.name : m.declaration()));
            }
        }
        const bool game = c.kind == eng::ScriptApiClass::Kind::Component && !c.cppFile.starts_with("engine/"); // the game's own C++
        const auto path = write(c.name + ".swag", out, game && !projectDir.empty());
        for (auto& [k, line] : keys) index[k] = {path, line};
    }
    for (const auto& dir : {engineDir, projectDir}) { // headers for things that are gone
        std::error_code ec;
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
            if (entry.path().extension() == ".swag" && !written.contains(entry.path())) std::filesystem::remove(entry.path(), ec);
    }
}

std::optional<std::pair<std::filesystem::path, int>> SwagAssist::header(const std::string& key) {
    const auto& index = headerIndex();
    const auto it = index.find(lower(key));
    if (it == index.end()) return std::nullopt;
    return it->second;
}

std::optional<std::pair<std::filesystem::path, int>> SwagAssist::cppLink(std::string_view line, const std::filesystem::path& sourceRoot) {
    const size_t at = line.find("// C++ ");
    if (at == std::string_view::npos) return std::nullopt;
    std::string link(line.substr(at + 7));
    while (!link.empty() && (link.back() == ' ' || link.back() == '\r')) link.pop_back();
    const size_t colon = link.rfind(':');
    if (colon == std::string::npos || colon + 1 >= link.size()) return std::nullopt;
    int n = 0;
    for (const char c : link.substr(colon + 1)) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        n = n * 10 + (c - '0');
    }
    std::filesystem::path file = std::filesystem::path(link.substr(0, colon));
    if (file.is_relative() && !sourceRoot.empty()) file = sourceRoot / file;
    return std::pair{file, n};
}

} // namespace code
