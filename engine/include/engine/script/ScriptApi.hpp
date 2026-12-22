#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eng {

/// The scripting API as data, for editors (hover docs, parameter hints, completion, the API reference):
/// what ScriptSystem registers, read back with the same names, types and descriptions scripts see.
struct ScriptApiMember {
    enum class Kind : uint8_t { Function, Property, Event };
    Kind kind = Kind::Function;
    std::string name;                                        ///< "text"; a property's plain name ("x": getX / setX)
    std::vector<std::pair<std::string, std::string>> params; ///< (name, Swag type)
    std::string returns;                                     ///< Swag type; "" = nothing (a property: its type)
    std::string doc;
    bool settable = false; ///< a property with a setter
    int minArgs = -1;      ///< builtins: fewest arguments (-1: all params)
    std::string cppFile;   ///< the C++ that implements it, relative to the engine source ("engine/src/script/ScriptSystem.cpp")
    int cppLine = 0;

    /// As it would be declared in Swag: "void text(string text, float x)", "float x", "event hit(Entity other)".
    [[nodiscard]] std::string declaration() const {
        if (kind == Kind::Property) return returns + " " + name + (settable ? "" : "  // read-only");
        std::string s = (kind == Kind::Event ? std::string("event") : returns.empty() ? std::string("void") : returns) + " " + name + "(";
        for (size_t i = 0; i < params.size(); ++i) s += (i ? ", " : "") + params[i].second + " " + params[i].first;
        return s + ")";
    }
};

struct ScriptApiClass {
    /// Type: Entity (me, variables). Device: a global (hud.text). Component: a C++ game component's fields
    /// (me.readField("Hands", "strength")). Reference: documentation only (interaction actions).
    enum class Kind : uint8_t { Type, Device, Component, Reference };
    Kind kind = Kind::Device;
    std::string name; ///< "Entity", "hud", "input": a device's name, or a type
    std::string doc;
    std::string cppFile; ///< where it's registered, relative to the engine source
    int cppLine = 0;
    std::vector<ScriptApiMember> members;
};

struct ScriptApi {
    std::vector<ScriptApiClass> classes; ///< Entity first, then the global devices
    std::vector<ScriptApiMember> builtins;
    std::vector<std::string> keywords, types;
    std::filesystem::path sourceRoot; ///< the engine source this build came from ("" in release builds)

    [[nodiscard]] const ScriptApiClass* find(std::string_view name) const;
};

/// A declaration in a script or a library it uses (for hover docs and completion).
struct ScriptSymbol {
    enum class Kind : uint8_t { Variable, Arg, Function, Handler, Enum, Struct, Event };
    Kind kind = Kind::Variable;
    std::string name;  ///< "blink"
    std::string label; ///< "void blink(int times)"
    std::string doc;   ///< the // comment lines just above it
    std::string alias; ///< imported under this name ("" = this file or included)
    std::vector<std::pair<std::string, std::string>> params; ///< (name, type) of a function or event
    std::filesystem::path file;
    int line = 0;
};

} // namespace eng
