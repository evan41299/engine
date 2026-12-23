#include "engine/core/Console.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace eng {

namespace {
std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}
constexpr size_t kMaxLines = 500, kMaxHistory = 100;
} // namespace

Console& console() {
    static Console c;
    return c;
}

Console::Console() {
    add({"help", "[command]", "What the commands do (help <command>: that one)", [this](Args a) {
             for (const Command& c : commands_)
                 if (a.empty() || lower(c.name) == lower(a[0])) print(c.name + (c.usage.empty() ? "" : " " + c.usage) + "  -  " + c.help);
         }});
    add({"clear", "", "Empty the console", [this](Args) { clear(); }});
    add({"echo", "<text>", "Print the text", [this](Args a) {
             std::string s;
             for (const std::string& w : a) s += (s.empty() ? "" : " ") + w;
             print(s);
         }});
}

void Console::add(Command command) {
    remove(command.name);
    commands_.push_back(std::move(command));
    std::ranges::sort(commands_, {}, [](const Command& c) { return lower(c.name); });
}

void Console::remove(std::string_view name) {
    std::erase_if(commands_, [&](const Command& c) { return lower(c.name) == lower(name); });
}

void Console::var(std::string name, float& value, std::string help) {
    add({name, "[value]", std::move(help), [this, name, &value](Args a) {
             if (!a.empty()) {
                 float v = 0.0f;
                 if (std::from_chars(a[0].data(), a[0].data() + a[0].size(), v).ec != std::errc{}) return error(name + " takes a number");
                 value = v;
             }
             print(name + " = " + std::to_string(value));
         }});
}

void Console::var(std::string name, int& value, std::string help) {
    add({name, "[value]", std::move(help), [this, name, &value](Args a) {
             if (!a.empty()) {
                 int v = 0;
                 if (std::from_chars(a[0].data(), a[0].data() + a[0].size(), v).ec != std::errc{}) return error(name + " takes a whole number");
                 value = v;
             }
             print(name + " = " + std::to_string(value));
         }});
}

void Console::var(std::string name, bool& value, std::string help) {
    add({name, "[0/1]", std::move(help), [this, name, &value](Args a) {
             if (!a.empty()) value = a[0] == "1" || lower(a[0]) == "true" || lower(a[0]) == "on";
             print(name + " = " + (value ? "1" : "0"));
         }});
}

std::vector<std::string> Console::split(std::string_view line) {
    std::vector<std::string> out;
    std::string word;
    bool quoted = false, any = false;
    for (const char c : line) {
        if (c == '"') quoted = !quoted, any = true;
        else if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
            if (any) out.push_back(std::move(word)), word.clear(), any = false;
        } else {
            word += c, any = true;
        }
    }
    if (any) out.push_back(std::move(word));
    return out;
}

void Console::run(std::string_view line) {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.remove_prefix(1);
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
    if (line.empty()) return;
    print("> " + std::string(line), Line::Kind::Input);
    if (history_.empty() || history_.back() != line) history_.emplace_back(line);
    if (history_.size() > kMaxHistory) history_.erase(history_.begin());
    const std::vector<std::string> words = split(line);
    for (const Command& c : commands_)
        if (lower(c.name) == lower(words[0])) {
            const std::vector<std::string> args(words.begin() + 1, words.end());
            const Command copy = c; // a command may add or remove commands
            copy.run(args);
            return;
        }
    if (!fallback_ || !fallback_(line)) error("Unknown command '" + words[0] + "' (help lists them)");
}

void Console::print(std::string text, Line::Kind kind) {
    lines_.push_back({std::move(text), kind});
    while (lines_.size() > kMaxLines) lines_.pop_front();
}

std::vector<std::string> Console::complete(std::string_view prefix) const {
    std::vector<std::string> out;
    const std::string p = lower(prefix);
    for (const Command& c : commands_)
        if (lower(c.name).starts_with(p)) out.push_back(c.name);
    return out;
}

} // namespace eng
