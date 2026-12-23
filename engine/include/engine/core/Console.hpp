#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace eng {

/// The ` console (Unreal's ~): a line typed as a command and its words ("timescale 0.5", "restart",
/// "help play"), or a setting ("stat.fps 1"). Anything else goes to the fallback (the editor runs it as
/// a line of Swag: editor.setGrid(0.25)). One per run: console(). The editor and the player app draw it
/// and add their own commands; game C++ and plugins can too.
class Console {
public:
    using Args = std::span<const std::string>; ///< the words after the command
    struct Command {
        std::string name;  ///< "timescale"
        std::string usage; ///< "<scale>"
        std::string help;  ///< one line
        std::function<void(Args)> run;
    };
    struct Line {
        enum class Kind : uint8_t { Input, Output, Error };
        std::string text;
        Kind kind = Kind::Output;
    };

    Console();
    void add(Command command); ///< replaces one of the same name
    void remove(std::string_view name);
    /// A setting as a command: `name` says its value, `name <value>` sets it.
    void var(std::string name, float& value, std::string help);
    void var(std::string name, bool& value, std::string help);
    void var(std::string name, int& value, std::string help);
    /// Lines that aren't a command; return false for "Unknown command".
    void setFallback(std::function<bool(std::string_view line)> fallback) { fallback_ = std::move(fallback); }

    void run(std::string_view line);
    void print(std::string text, Line::Kind kind = Line::Kind::Output);
    void error(std::string text) { print(std::move(text), Line::Kind::Error); }
    void clear() { lines_.clear(); }

    [[nodiscard]] const std::deque<Line>& lines() const noexcept { return lines_; }
    [[nodiscard]] const std::vector<std::string>& history() const noexcept { return history_; }
    [[nodiscard]] const std::vector<Command>& commands() const noexcept { return commands_; }
    /// Command names starting with `prefix` (case ignored), sorted.
    [[nodiscard]] std::vector<std::string> complete(std::string_view prefix) const;
    /// The words of a line; "quoted words" stay together.
    [[nodiscard]] static std::vector<std::string> split(std::string_view line);

private:
    std::vector<Command> commands_;
    std::deque<Line> lines_;
    std::vector<std::string> history_;
    std::function<bool(std::string_view)> fallback_;
};

Console& console();

} // namespace eng
