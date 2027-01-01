// Engine headers first: Swag's standalone shim (pulled in by ScriptFileSystem.hpp) defines global
// macros such as check() and TEXT() that must not leak into raylib/EnTT/nlohmann.
#include "engine/core/Profiler.hpp"
#include "engine/core/Platform.hpp"
#include "engine/script/ScriptSystem.hpp"
#include "engine/scene/Sequence.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <functional>
#include <optional>
#include <source_location>
#include <regex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include <entt/core/hashed_string.hpp>
#include <nlohmann/json.hpp>
#include <entt/entity/registry.hpp>
#include <raylib.h>
#include <raymath.h>

#include "engine/anim/Animator.hpp"
#include "engine/audio/AudioEngine.hpp"
#include "engine/core/Input.hpp"
#include "engine/game/Interaction.hpp"
#include "engine/game/Registry.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Effect.hpp"
#include "engine/scene/Particles.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/SceneSerializer.hpp"

#include "script/Noise.hpp"
#include "script/ScriptFileSystem.hpp"
#include <SwagAst.h>
#include <SwagBindings.h>
#include <SwagCompiler.h>
#include <SwagVM.h>

namespace eng {

namespace fs = std::filesystem;
using EType = FSwagValue::EType;
using Args = TConstArrayView<FSwagValue>;

namespace {

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

// ---- script args <-> inspector values ----
ScriptValue fromSwag(const FSwagValue& v) {
    switch (v.Type) {
    case FSwagValue::EType::Bool: return v.B;
    case FSwagValue::EType::Int: return static_cast<int64_t>(v.I);
    case FSwagValue::EType::Float: return v.F;
    case FSwagValue::EType::String: return v.GetString().S;
    case FSwagValue::EType::Color: {
        const auto c = static_cast<uint32_t>(v.I); // 0xRRGGBBAA
        return Color{static_cast<unsigned char>(c >> 24), static_cast<unsigned char>(c >> 16), static_cast<unsigned char>(c >> 8),
                     static_cast<unsigned char>(c)};
    }
    case FSwagValue::EType::Device: return EntityRef{}; // a device arg's default: none
    default: return false;
    }
}

/// An inspector value as the arg's exact type (ints and floats convert); nullopt if it can't be.
std::optional<FSwagValue> toSwag(const ScriptValue& v, FSwagValue::EType type) {
    using T = FSwagValue::EType;
    if (type == T::Bool) if (const bool* b = std::get_if<bool>(&v)) return FSwagValue::MakeBool(*b);
    if (type == T::Int) {
        if (const auto* i = std::get_if<int64_t>(&v)) return FSwagValue::MakeInt(*i);
        if (const auto* d = std::get_if<double>(&v)) return FSwagValue::MakeInt(std::llround(*d));
    }
    if (type == T::Float) {
        if (const auto* d = std::get_if<double>(&v)) return FSwagValue::MakeFloat(*d);
        if (const auto* i = std::get_if<int64_t>(&v)) return FSwagValue::MakeFloat(static_cast<double>(*i));
    }
    if (type == T::String) if (const auto* str = std::get_if<std::string>(&v)) return FSwagValue::MakeString(FString(*str));
    if (type == T::Color) if (const Color* c = std::get_if<Color>(&v)) return FSwagValue::MakeColor(c->r, c->g, c->b, c->a);
    if (type == T::Device)
        if (const EntityRef* r = std::get_if<EntityRef>(&v)) return *r ? FSwagValue::MakeHandle(r->id.value) : FSwagValue();
    return std::nullopt;
}

// ---- save values <-> JSON ----
// Plain values are plain JSON; a color is {"color": [r, g, b, a]}; an array is a JSON array; a map is
// {"map": [[key, value], ...]} so it keeps its order and its key types (1 and "1" are different keys).
constexpr int kSaveDepth = 32; // deeper than any real save; stops an array that contains itself

/// A script value as save JSON, or nullopt (err says why) for what can't outlive the game: devices, structs, enums.
std::optional<nlohmann::json> toSaveJson(const FSwagValue& v, std::string& err, int depth = 0) {
    using T = FSwagValue::EType;
    if (depth > kSaveDepth) { err = "save.set: too deeply nested (does an array contain itself?)"; return std::nullopt; }
    switch (v.Type) {
    case T::Bool: return v.B;
    case T::Int: return static_cast<int64_t>(v.I);
    case T::Float: return v.F;
    case T::String: return v.GetString().S;
    case T::Color: {
        const Color c = std::get<Color>(fromSwag(v));
        return nlohmann::json{{"color", {c.r, c.g, c.b, c.a}}};
    }
    case T::Array: {
        nlohmann::json out = nlohmann::json::array();
        for (const FSwagValue& item : v.Array->Items) {
            auto j = toSaveJson(item, err, depth + 1);
            if (!j) return std::nullopt;
            out.push_back(std::move(*j));
        }
        return out;
    }
    case T::Map: {
        nlohmann::json pairs = nlohmann::json::array();
        for (int32 i = 0; i < SwagMap::Num(*v.Array); ++i) {
            const FSwagValue& key = SwagMap::KeyAt(*v.Array, i);
            if (key.Type != T::String && key.Type != T::Int && key.Type != T::Bool) {
                err = "save.set: map keys must be text, whole numbers or true/false to be saved";
                return std::nullopt;
            }
            auto k = toSaveJson(key, err, depth + 1), val = toSaveJson(SwagMap::ValueAt(*v.Array, i), err, depth + 1);
            if (!k || !val) return std::nullopt;
            pairs.push_back({std::move(*k), std::move(*val)});
        }
        return nlohmann::json{{"map", std::move(pairs)}};
    }
    default:
        err = "save.set can keep true/false, numbers, text, colors, and arrays and maps of those - not " + v.Described().S;
        return std::nullopt;
    }
}

/// Save JSON back as a script value (save.get). Arrays and maps go on the calling script's heap (SwagHeap).
FSwagValue fromSaveJson(const nlohmann::json& j, int depth = 0) {
    if (depth > kSaveDepth) return {};
    if (j.is_boolean()) return FSwagValue::MakeBool(j.get<bool>());
    if (j.is_number_integer()) return FSwagValue::MakeInt(j.get<int64_t>());
    if (j.is_number()) return FSwagValue::MakeFloat(j.get<double>());
    if (j.is_string()) return FSwagValue::MakeString(FString(j.get<std::string>()));
    if (j.is_array()) {
        TArray<FSwagValue> items;
        for (const auto& item : j) items.Add(fromSaveJson(item, depth + 1));
        return SwagHeap::NewArray(std::move(items));
    }
    if (j.is_object() && j.contains("color")) {
        const auto& c = j["color"];
        if (c.is_array() && c.size() == 4) return FSwagValue::MakeColor(c[0].get<uint8_t>(), c[1].get<uint8_t>(), c[2].get<uint8_t>(), c[3].get<uint8_t>());
    }
    if (j.is_object() && j.contains("map") && j["map"].is_array()) {
        TArray<FSwagValue> pairs;
        for (const auto& kv : j["map"])
            if (kv.is_array() && kv.size() == 2) {
                pairs.Add(fromSaveJson(kv[0], depth + 1));
                pairs.Add(fromSaveJson(kv[1], depth + 1));
            }
        return SwagHeap::NewMap(std::move(pairs));
    }
    return {};
}

// ---- Game components' fields, for me.readField / me.writeField ----

/// Reads one named field into a script value.
struct FieldGet final : Fields {
    std::string_view want;
    bool found = false, vector = false;
    FSwagValue value;
    std::optional<EntityRef> ref; // a reference: the caller turns it into a device
    explicit FieldGet(std::string_view w) : want(w) {}
    bool is(const char* n) { return !found && (found = (want == n)); }
    void field(const char* n, bool& v, const FieldInfo&) override { if (is(n)) value = FSwagValue::MakeBool(v); }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        if (!is(n)) return;
        value = v >= 0 && static_cast<size_t>(v) < i.names.size() ? FSwagValue::MakeString(FString(std::string(i.names[static_cast<size_t>(v)])))
                                                                 : FSwagValue::MakeInt(v);
    }
    void field(const char* n, float& v, const FieldInfo&) override { if (is(n)) value = FSwagValue::MakeFloat(v); }
    void field(const char* n, std::string& v, const FieldInfo&) override { if (is(n)) value = FSwagValue::MakeString(FString(v)); }
    void field(const char* n, Vector2&, const FieldInfo&) override { vector |= is(n); }
    void field(const char* n, Vector3&, const FieldInfo&) override { vector |= is(n); }
    void field(const char* n, Color& v, const FieldInfo&) override { if (is(n)) value = FSwagValue::MakeColor(v.r, v.g, v.b, v.a); }
    void field(const char* n, EntityRef& v, const FieldInfo&) override { if (is(n)) ref = v; }
    void list(const char*, void*, const ListAccess&, const FieldInfo&) override {} // lists aren't readable from scripts (yet)
};

/// Writes a script value into one named field (types convert where it's obvious: int <-> float).
struct FieldSet final : Fields {
    std::string_view want;
    const FSwagValue& in;
    std::optional<EntityId> device; // the value as an entity's id, when it's a device (or null)
    bool found = false;
    std::string error;
    FieldSet(std::string_view w, const FSwagValue& v) : want(w), in(v) {}
    bool is(const char* n) { return !found && (found = (want == n)); }
    bool number() const { return in.Type == EType::Int || in.Type == EType::Float; }
    void wrong(const char* type) { error = std::string("'") + std::string(want) + "' takes " + type; }
    void field(const char* n, bool& v, const FieldInfo&) override {
        if (is(n)) in.Type == EType::Bool ? void(v = in.B) : wrong("true/false");
    }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        if (!is(n)) return;
        if (number()) v = static_cast<int32_t>(in.AsDouble());
        else if (in.Type == EType::String && std::ranges::contains(i.names, in.GetString().S, [](const char* s) { return std::string(s); }))
            v = static_cast<int32_t>(std::ranges::find(i.names, in.GetString().S, [](const char* s) { return std::string(s); }) - i.names.begin());
        else wrong(i.names.empty() ? "a whole number" : "one of its names");
    }
    void field(const char* n, float& v, const FieldInfo&) override {
        if (is(n)) number() ? void(v = static_cast<float>(in.AsDouble())) : wrong("a number");
    }
    void field(const char* n, std::string& v, const FieldInfo&) override {
        if (is(n)) in.Type == EType::String ? void(v = in.GetString().S) : wrong("text");
    }
    void field(const char* n, Vector2&, const FieldInfo&) override { if (is(n)) error = "vector fields can't be set from scripts yet"; }
    void field(const char* n, Vector3&, const FieldInfo&) override { if (is(n)) error = "vector fields can't be set from scripts yet"; }
    void field(const char* n, Color& v, const FieldInfo&) override;
    void field(const char* n, EntityRef& v, const FieldInfo&) override {
        if (is(n)) device ? void(v.id = *device) : wrong("a device (or null)");
    }
    void list(const char* n, void*, const ListAccess&, const FieldInfo&) override { if (is(n)) error = "list fields can't be set from scripts"; }
};

Color colorOf(const FSwagValue& v);
void FieldSet::field(const char* n, Color& v, const FieldInfo&) {
    if (is(n)) in.Type == EType::Color ? void(v = colorOf(in)) : wrong("a color");
}

Color colorOf(const FSwagValue& v) {
    if (v.Type != FSwagValue::EType::Color) return WHITE;
    return std::get<Color>(fromSwag(v));
}

/// `arg speed = 6.0  // @range(0,20) @label(Run Speed) How fast` -> slider range, label, tooltip.
void annotateArgs(const std::string& source, std::vector<ScriptArgInfo>& args) {
    static const std::regex argLine(R"(^\s*arg\s+(?:\w+\s+)?(\w+)\s*=)");
    static const std::regex tag(R"(@(\w+)(?:\(([^)]*)\))?)");
    std::istringstream in(source);
    for (std::string line; std::getline(in, line);) {
        std::smatch m;
        if (!std::regex_search(line, m, argLine)) continue;
        const auto it = std::ranges::find(args, m[1].str(), &ScriptArgInfo::name);
        const size_t comment = line.find("//", static_cast<size_t>(m.length(0)));
        if (it == args.end() || comment == std::string::npos) continue;
        std::string text = line.substr(comment + 2);
        for (std::sregex_iterator t(text.begin(), text.end(), tag), end; t != end; ++t) {
            const std::string key = (*t)[1], value = (*t)[2];
            if (key == "label") it->label = value;
            if (const size_t comma = value.find(','); key == "range" && comma != std::string::npos) {
                it->min = std::strtof(value.c_str(), nullptr);
                it->max = std::strtof(value.c_str() + comma + 1, nullptr);
            }
        }
        text = std::regex_replace(text, tag, "");
        const size_t first = text.find_first_not_of(" \t");
        it->tooltip = first == std::string::npos ? std::string{} : text.substr(first);
    }
}

/// "door_heavy" / "Door-Heavy" / "doorheavy" -> "doorheavy": how script type names are compared.
std::string typeKey(std::string_view name) {
    std::string r;
    for (const char c : name)
        if (std::isalnum(static_cast<unsigned char>(c))) r += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

/// FStringView from std::string is ambiguous in the shim (string_view vs FString); be explicit.
FStringView view(const std::string& s) { return FStringView(std::string_view(s)); }

/// x = pitch, y = yaw, z = roll, in degrees. Yaw turns around +Y, pitch tilts the facing (-Z) up.
Vector3 eulerDeg(const TransformComponent& t) { return Vector3Scale(QuaternionToEuler(t.rotation), RAD2DEG); }
void setEulerDeg(TransformComponent& t, Vector3 e) {
    t.rotation = QuaternionFromEuler(e.x * DEG2RAD, e.y * DEG2RAD, e.z * DEG2RAD);
}

} // namespace

// ---------------------------------------------------------------------------------------------
struct ScriptSystem::Impl final : ISwagSchema, ISwagHost {
    struct Call;
    using Fn = bool (*)(Call&);

    struct Method {
        FSwagFunctionInfo info;
        Fn fn;
        std::source_location where; // its C++ (the API reference links there)
    };

    /// The functions one kind of device has. Lookups are by lowercase name.
    struct DeviceClass {
        std::vector<Method> methods;
        std::unordered_map<std::string, size_t> index;

        void add(const char* name, std::initializer_list<FSwagParamInfo> params, const char* returns, const char* tooltip, Fn fn,
                 std::source_location where = std::source_location::current()) {
            FSwagFunctionInfo info;
            info.Name = FName(name);
            for (const auto& p : params) info.Params.Add(p);
            info.ReturnType = FString(returns);
            info.Tooltip = FString(tooltip);
            index[lower(name)] = methods.size();
            methods.push_back({std::move(info), fn, where});
        }
        [[nodiscard]] const Method* find(const std::string& lowerName) const {
            const auto it = index.find(lowerName);
            return it == index.end() ? nullptr : &methods[it->second];
        }
    };

    struct Compiled {
        TSharedPtr<const FSwagProgram> program;
        fs::file_time_type stamp{};
    };

    struct Runner {
        std::string rawPath; // as written in the Script component
        std::string path;    // in-game path
        std::unique_ptr<FSwagRunner> vm;
    };

    Impl(const fs::path& assetRoot, Input& in, AudioEngine& au);

    // ---- ISwagSchema --------------------------------------------------------------------------
    // Named devices are the global ones (world, input...). Entities are handle devices (their EntityId):
    // scripts get them from `me`, entity args, events, queries and find(), never by a name in the code.
    bool HasDevice(FName device) const override { return globalClass(lower(device.S)) != nullptr || commandDevice(lower(device.S)); }

    void DeviceNames(TArray<FName>& out) const override {
        for (const auto& [name, cls] : globals) out.Add(FName(name.c_str()));
        for (const CommandClass& c : commandDevices) out.Add(FName(c.name.c_str()));
    }

    int32 MethodArity(FName device, FName method) const override {
        if (const CommandClass* c = commandDevice(lower(device.S))) {
            const auto* f = c->find(lower(method.S));
            return f ? f->info.Params.Num() : INDEX_NONE;
        }
        const DeviceClass* cls = globalClass(lower(device.S));
        const Method* m = cls ? cls->find(lower(method.S)) : nullptr;
        return m ? m->info.Params.Num() : INDEX_NONE;
    }

    void MethodNames(FName device, TArray<FName>& out) const override {
        if (const CommandClass* c = commandDevice(lower(device.S)))
            for (const auto& f : c->functions) out.Add(f.info.Name);
        if (const DeviceClass* cls = globalClass(lower(device.S)))
            for (const Method& m : cls->methods) out.Add(m.info.Name);
    }

    bool DescribeMethod(FName device, FName method, FSwagFunctionInfo& outInfo) const override {
        if (const CommandClass* c = commandDevice(lower(device.S))) {
            const auto* f = c->find(lower(method.S));
            if (f) outInfo = f->info;
            return f != nullptr;
        }
        const DeviceClass* cls = globalClass(lower(device.S));
        const Method* m = cls ? cls->find(lower(method.S)) : nullptr;
        if (m) outInfo = m->info;
        return m != nullptr;
    }

    /// Entity: what every entity has (built-ins and physics events). World: the world device's events.
    /// Anything else is a script's type, named after its file (door.swag is Door): its functions and
    /// events, plus everything an Entity has.
    bool DescribeType(FName type, FSwagTypeInfo& out) const override {
        const std::string key = typeKey(type.S);
        if (key == "entity") return out = entityInfo(), true;
        if (key == "world") return out = worldInfo(), true;
        const std::string path = scriptOfType(key);
        if (path.empty()) return false;
        out = interfaceOf(path);
        const FSwagTypeInfo base = entityInfo();
        out.Functions.Append(base.Functions); // the script's own come first: they're what a call on it runs
        out.Events.Append(base.Events);
        return true;
    }
    FName DeviceType(FName device) const override { return lower(device.S) == "world" ? FName("World") : NAME_None; }
    FName SelfType() const override { return FName("Entity"); }
    bool HasClosedTypes() const override { return true; }

    // ---- ISwagHost ----------------------------------------------------------------------------
    bool CallMethod(FName device, FName method, Args args, FSwagValue& out, FString& err) override;
    bool CallHandle(uint64 handle, FName method, Args args, FSwagValue& out, FString& err) override;

    bool IsDeviceAlive(FName device) const override { return HasDevice(device); }
    bool IsHandleAlive(uint64 handle) const override { return entityOfHandle(handle) != entt::null; }
    FString DescribeHandle(uint64 handle) const override {
        const entt::entity e = entityOfHandle(handle);
        const Tag* tag = e == entt::null ? nullptr : scene->registry().try_get<Tag>(e);
        return FString(tag ? tag->name : std::string("(gone)"));
    }

    /// find("Camera"): a global device, else the first entity with that name (a search: keep what it gives).
    FSwagValue FindDevice(const FString& name) override {
        if (globalClass(lower(name.S)) || commandDevice(lower(name.S))) return FSwagValue::MakeDevice(FName(name.S.c_str()));
        if (!scene) return {};
        const std::string want = lower(name.S);
        for (auto [e, tag] : scene->registry().view<const Tag>().each())
            if (lower(tag.name) == want) return deviceValue(e);
        return {};
    }

    bool EmitEvent(const FSwagValue& device, FName event, Args args, FString&) override {
        dispatch(device, event, args);
        return true;
    }

    /// `when me.enter(Player p)`: is it an entity running player.swag? (Entity: any entity.)
    bool IsDeviceOfType(const FSwagValue& device, FName type) const override {
        const entt::entity e = entityOfHandle(device.GetHandle());
        if (e == entt::null) return false;
        const std::string want = typeKey(type.S);
        if (want == "entity") return true;
        const Script* script = scene->registry().try_get<Script>(e);
        return script && typeKey(fs::path(script->path).stem().string()) == want;
    }

    void Print(const FString& text) override { report(ScriptMessage::Kind::Print, text.S, 0); }

    void RuntimeError(const FSwagDiagnostic& error) override {
        report(ScriptMessage::Kind::Error, error.Message.S, error.Span.Line);
    }

    // ---- devices ------------------------------------------------------------------------------
    const DeviceClass* globalClass(const std::string& lowerName) const {
        const auto g = globals.find(lowerName);
        return g == globals.end() ? nullptr : g->second;
    }

    /// Built-in methods on a device: argument checks (FSwagNativeDevices' rules), then the method.
    bool callClass(const DeviceClass& cls, entt::entity self, const std::string& shown, FName method, Args args, FSwagValue& out, FString& err);

    [[nodiscard]] static FSwagTypeInfo infoOf(const DeviceClass& cls) {
        FSwagTypeInfo t;
        for (const Method& m : cls.methods) t.Functions.Add(m.info);
        return t;
    }
    /// Where each event was declared (the API reference links there).
    static std::unordered_map<std::string, std::source_location>& eventSources() {
        static std::unordered_map<std::string, std::source_location> where;
        return where;
    }
    [[nodiscard]] static FSwagEventInfo event(const char* name, std::initializer_list<std::pair<const char*, const char*>> params,
                                              std::source_location where = std::source_location::current()) {
        eventSources().insert_or_assign(lower(name), where);
        FSwagEventInfo e;
        e.Name = FName(name);
        for (const auto& [n, type] : params) {
            FSwagParamInfo p;
            p.Name = FName(n);
            p.TypeName = type;
            p.Type = std::string_view(type) == "int" ? EType::Int : EType::Null;
            e.Params.Add(p);
        }
        return e;
    }
    [[nodiscard]] FSwagTypeInfo entityInfo() const {
        FSwagTypeInfo t = infoOf(entityClass);
        t.Events.Add(event("hit", {{"other", "Entity"}}));   // started touching something (RigidBody + Collider)
        t.Events.Add(event("enter", {{"other", "Entity"}})); // something came into its trigger, or it came into one
        t.Events.Add(event("exit", {{"other", "Entity"}}));
        t.Events.Add(event("sequenceEnd", {})); // its SequencePlayer reached the end (not looping)
        t.Events.Add(event("animationEnd", {{"clip", "string"}})); // its Animator's clip reached the end (not looping)
        t.Events.Add(event("interacted", {{"by", "Entity"}, {"label", "string"}}));       // an Interactor used one of its Interactable options
        t.Events.Add(event("interactedWith", {{"what", "Entity"}, {"label", "string"}})); // this Interactor used something's option
        t.Events.Add(event("pickedUp", {{"by", "Entity"}, {"hand", "string"}}));          // a Pickup went into a hand ("left", "right", "both")
        t.Events.Add(event("dropped", {{"by", "Entity"}, {"thrown", "bool"}}));           // ...and out of it
        return t;
    }
    [[nodiscard]] FSwagTypeInfo worldInfo() const {
        FSwagTypeInfo t = infoOf(worldClass);
        t.Events.Add(event("playerJoined", {{"player", "int"}}));
        t.Events.Add(event("playerLeft", {{"player", "int"}}));
        return t;
    }

    // ---- script types: door.swag is Door ----
    struct Interface {
        fs::file_time_type stamp{};
        FSwagTypeInfo info;
    };
    mutable std::unordered_map<std::string, Interface> interfaces; // in-game path -> what it offers
    mutable std::unordered_map<std::string, std::string> typeIndex; // typeKey -> in-game path ("" if two files share it)
    mutable bool typeIndexBuilt = false;

    void forgetTypes() const {
        typeIndexBuilt = false;
        interfaces.clear();
    }

    /// The script that is type `key`. The index is built from the scripts folder (lib/ holds libraries,
    /// not types) and rebuilt once when a name isn't found, so a script made a moment ago counts.
    std::string scriptOfType(const std::string& key) const {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!typeIndexBuilt || attempt == 1) {
                typeIndex.clear();
                std::error_code ec;
                const fs::path& root = files.root();
                for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
                    if (!entry.is_regular_file() || entry.path().extension() != ".swag") continue;
                    const std::string rel = eng::utf8Generic(fs::relative(entry.path(), root));
                    if (rel.starts_with("lib/")) continue;
                    const auto [it, fresh] = typeIndex.try_emplace(typeKey(entry.path().stem().string()), "/" + rel);
                    if (!fresh) it->second.clear(); // two scripts with one name: neither is that type
                }
                typeIndexBuilt = true;
            }
            if (const auto it = typeIndex.find(key); it != typeIndex.end()) return it->second;
        }
        return {};
    }

    /// What a script offers, from its text (parsed, not compiled: two scripts can use each other). Cached.
    const FSwagTypeInfo& interfaceOf(const std::string& path) const {
        fs::path real;
        std::error_code ec;
        const auto stamp = files.resolve(view(path), real) ? fs::last_write_time(real, ec) : fs::file_time_type{};
        Interface& slot = interfaces[path];
        if (slot.stamp == stamp && stamp != fs::file_time_type{}) return slot.info;
        slot = {stamp, {}};
        FString source, err;
        if (files.Read(view(path), source, err)) {
            TArray<FSwagDiagnostic> ignored; // its own errors show when it's compiled
            slot.info = Swag::Interface(Swag::Parse(FStringView(source), FSwagDialect{}, ignored));
        }
        return slot.info;
    }

    // ---- entities as handle devices ----
    [[nodiscard]] FSwagValue deviceValue(entt::entity e) const {
        const EntityId id = e == entt::null ? EntityId{} : scene->idOf(e);
        return id ? FSwagValue::MakeHandle(id.value) : FSwagValue();
    }
    [[nodiscard]] entt::entity entityOfHandle(uint64 handle) const {
        return scene && handle ? scene->find(EntityId{handle}) : entt::entity{entt::null};
    }

    /// Player p's character: the top-most entity they own (lowest id on a tie), or null.
    [[nodiscard]] entt::entity characterOf(PlayerId player) {
        entt::registry& reg = scene->registry();
        entt::entity best = entt::null;
        for (auto [e, o] : reg.view<const Owner>().each()) {
            if (o.player != player) continue;
            const entt::entity p = hierarchy::parentOf(reg, e);
            if (p != entt::null && hierarchy::ownerOf(reg, p) == o.player) continue; // inside another of theirs
            if (best == entt::null || entt::to_integral(e) < entt::to_integral(best)) best = e;
        }
        return best;
    }

    [[nodiscard]] entt::entity entityOf(uint32_t userData) const {
        const auto e = static_cast<entt::entity>(userData);
        return scene && scene->registry().valid(e) ? e : entt::null;
    }

    // ---- who listens to what ----
    // Built from the runners' handlers, so an event goes to the scripts that listen and no others:
    //   onMe:       `when me.hit` - (entity's handle, event)
    //   onVariable: `when door.opened` - by event; the runner checks its variable's value itself
    //   onNamed:    `when world.playerJoined` - "world.playerjoined"
    //   awaiters:   programs with an `await device.event` somewhere
    struct MeKey {
        uint64 handle;
        uint32 event;
        bool operator==(const MeKey&) const = default;
    };
    struct MeKeyHash {
        size_t operator()(const MeKey& k) const noexcept { return std::hash<uint64>{}(k.handle * 0x9e3779b97f4a7c15ULL ^ k.event); }
    };
    std::unordered_map<MeKey, std::vector<entt::entity>, MeKeyHash> onMe;
    std::unordered_map<uint32, std::vector<entt::entity>> onVariable;
    std::unordered_map<std::string, std::vector<entt::entity>> onNamed;
    std::vector<entt::entity> awaiters;
    std::vector<entt::entity> order; // runners in entity order: how they tick (deterministic)
    std::vector<entt::entity> watchesHits; // runners with `when <variable>.hit`: their targets are re-checked each tick
    bool listenersDirty = true;
    bool contactsDirty = true; // listeners changed since bodies were last marked for contact events

    void rebuildListeners() {
        onMe.clear();
        onVariable.clear();
        onNamed.clear();
        awaiters.clear();
        order.clear();
        watchesHits.clear();
        for (const auto& [e, r] : runners) order.push_back(e);
        std::ranges::sort(order, {}, [](entt::entity e) { return entt::to_integral(e); });
        const uint32 hit = SwagNames::Intern(FName("hit"));
        for (const entt::entity e : order) {
            const FSwagProgram& p = runners.at(e).vm->GetProgram();
            const uint64 me = deviceValue(e).GetHandle();
            for (const FSwagHandler& h : p.Handlers) {
                if (h.Device.IsNone()) continue; // begin / tick
                const uint32 ev = SwagNames::Intern(h.Event);
                if (h.Device == SwagEvents::MeDevice) onMe[{me, ev}].push_back(e);
                else if (h.Global != INDEX_NONE) {
                    onVariable[ev].push_back(e);
                    if (ev == hit && (watchesHits.empty() || watchesHits.back() != e)) watchesHits.push_back(e);
                } else onNamed[lower(h.Device.S) + "." + lower(h.Event.S)].push_back(e);
            }
            if (std::ranges::any_of(p.Code, [](const FSwagInstr& i) { return i.Op == ESwagOp::AwaitEvent && i.B >= 0; })) awaiters.push_back(e);
        }
        listenersDirty = false;
        contactsDirty = true; // whoever rebuilt them (a dispatch too), the bodies need marking again
    }

    /// Device announced event, with values: every script listening hears it (each starts its handlers).
    void dispatch(const FSwagValue& device, FName event, Args args) {
        if (listenersDirty) rebuildListeners();
        std::vector<entt::entity> to;
        const auto add = [&](const std::vector<entt::entity>* list) { if (list) to.insert(to.end(), list->begin(), list->end()); };
        const uint32 ev = SwagNames::Intern(event);
        if (device.IsHandle()) {
            if (const auto it = onMe.find({device.Bits, ev}); it != onMe.end()) add(&it->second);
            if (const auto it = onVariable.find(ev); it != onVariable.end()) add(&it->second);
        } else if (const auto it = onNamed.find(lower(device.GetName().S) + "." + lower(event.S)); it != onNamed.end()) {
            add(&it->second);
        }
        add(&awaiters);
        std::ranges::sort(to, {}, [](entt::entity e) { return entt::to_integral(e); });
        to.erase(std::unique(to.begin(), to.end()), to.end());
        for (const entt::entity e : to)
            if (const auto it = runners.find(e); it != runners.end() && !it->second.vm->HasFailed()) it->second.vm->Emit(device, event, args, *this);
    }

    /// Bodies report contacts only when someone listens (`when me.hit`, `when door.hit`): ContactEvents
    /// marks them. Called after runners change, and each tick for scripts watching a variable's hits.
    std::unordered_set<entt::entity> contactListeners;
    void refreshContactEvents(bool force) {
        if (listenersDirty) rebuildListeners();
        if (contactsDirty) force = true, contactsDirty = false; // e.g. a player's character spawned mid-Play
        if (!force && watchesHits.empty()) return;
        auto& reg = scene->registry();
        std::unordered_set<entt::entity> want;
        const uint32 hit = SwagNames::Intern(FName("hit"));
        for (const auto& [key, list] : onMe)
            if (key.event == hit) want.insert(entityOfHandle(key.handle));
        TArray<FSwagValue> watched;
        for (const entt::entity e : watchesHits)
            if (const auto it = runners.find(e); it != runners.end()) it->second.vm->ListenedDevices(FName("hit"), watched);
        for (const FSwagValue& v : watched) want.insert(entityOfHandle(v.GetHandle()));
        want.erase(entt::entity{entt::null});
        if (want == contactListeners) return;
        const auto set = [&](entt::entity e, bool on) {
            if (!reg.valid(e)) return;
            if (on) reg.emplace_or_replace<ContactEvents>(e);
            else reg.remove<ContactEvents>(e);
            if (const auto* body = reg.try_get<PhysicsBody>(e)) scene->physics().setContactEvents(body->id, on);
        };
        for (const entt::entity e : contactListeners)
            if (!want.contains(e)) set(e, false);
        for (const entt::entity e : want)
            if (!contactListeners.contains(e)) set(e, true);
        contactListeners = std::move(want);
    }

    // ---- compiling ------------------------------------------------------------------------------
    std::optional<std::string> gamePath(const std::string& raw) {
        FString normalized, err;
        if (SwagPath::Normalize(view(raw), normalized, &err)) return normalized.S;
        report(ScriptMessage::Kind::Error, "Bad script path '" + raw + "': " + err.S, 0);
        return std::nullopt;
    }

    /// Compiles `path` (cached unless force). On failure while a previous version exists, the
    /// old program is kept, so a typo during hot reload doesn't kill a running game.
    const Compiled& compile(const std::string& path, bool force = false) {
        if (const auto it = programs.find(path); it != programs.end() && !force) return it->second;
        Compiled& slot = programs[path];

        const std::string* prevFile = currentFile;
        currentFile = &path;
        fs::path real;
        std::error_code ec;
        if (files.resolve(view(path), real)) slot.stamp = fs::last_write_time(real, ec);

        FString source, err;
        if (!files.Read(view(path), source, err)) {
            report(ScriptMessage::Kind::Error, err.S, 0);
        } else {
            const FSwagCompileResult r = Swag::Compile(FStringView(source), FSwagDialect{}, *this, &files, FString(path));
            for (const FSwagDiagnostic& d : r.Diagnostics)
                report(d.IsError() ? ScriptMessage::Kind::Error : ScriptMessage::Kind::Warning, d.Message.S, d.Span.Line);
            if (r.Program.IsValid()) slot.program = r.Program;
        }
        currentFile = prevFile;
        return slot;
    }

    /// The value for each of the program's args: the entity's inspector override, else null (= default).
    TArray<FSwagValue> argValues(const FSwagProgram& program, entt::entity e) const {
        TArray<FSwagValue> out;
        const Script* script = scene ? scene->registry().try_get<Script>(e) : nullptr;
        if (!script || script->args.empty()) return out;
        out.SetNum(program.Args.Num());
        for (int32 i = 0; i < program.Args.Num(); ++i) {
            const FSwagArgSpec& spec = program.Args[i];
            if (const auto it = script->args.find(spec.Name.S); it != script->args.end())
                if (auto v = toSwag(it->second, spec.Type)) out[i] = std::move(*v);
        }
        return out;
    }

    std::unique_ptr<FSwagRunner> makeRunner(const Compiled& c, entt::entity e) {
        FSwagRunInputs inputs;
        inputs.Me = deviceValue(e);
        inputs.Args = argValues(*c.program, e);
        return std::make_unique<FSwagRunner>(c.program.ToSharedRef(), FSwagRunnerLimits(), inputs);
    }

    /// One runner per entity with a Script; drops runners whose entity or script went away.
    void syncRunners() {
        auto& reg = scene->registry();
        const size_t before = runners.size();
        std::erase_if(runners, [&](const auto& kv) {
            const Script* s = reg.valid(kv.first) ? reg.try_get<Script>(kv.first) : nullptr;
            return !s || s->path != kv.second.rawPath;
        });
        listenersDirty |= runners.size() != before;
        for (auto [e, script] : reg.view<const Script>(entt::exclude<Inactive>).each()) ensureRunner(e, script);
    }

    /// e's runner, made now if it has a Script but none yet (a call can reach an entity spawned this tick).
    Runner* ensureRunner(entt::entity e, const Script& script) {
        if (const auto it = runners.find(e); it != runners.end()) return &it->second;
        if (script.path.empty()) return nullptr;
        const auto path = gamePath(script.path);
        if (!path) return nullptr;
        const Compiled& c = compile(*path);
        if (!c.program.IsValid()) return nullptr; // errors already reported once (cached)
        Runner& r = runners.emplace(e, Runner{script.path, *path, makeRunner(c, e)}).first->second;
        listenersDirty = true;
        // Scripts move things at the fixed rate too: interpolate them like physics bodies.
        auto& reg = scene->registry();
        if (const auto* t = reg.try_get<TransformComponent>(e)) reg.emplace_or_replace<PreviousPose>(e, t->position, t->rotation);
        return &r;
    }

    // ---- gameplay ----------------------------------------------------------------------------
    void emitPhysics(entt::entity e, entt::entity other, FName event) {
        const FSwagValue value = deviceValue(other);
        dispatch(deviceValue(e), event, Args(&value, 1));
    }

    struct PendingEvent {
        BodyPair pair;
        FName name;
    };
    std::vector<PendingEvent> pendingEvents; // collected each physics step, sent at the next script tick
    uint64_t collectedStep = ~0ull;

    void collectPhysicsEvents() {
        if (!scene || collectedStep == scene->physicsSteps()) return;
        collectedStep = scene->physicsSteps();
        const PhysicsWorld& phys = scene->physics();
        static const FName hit("hit"), enter("enter"), exit("exit");
        for (const BodyPair& p : phys.contactsBegan()) pendingEvents.push_back({p, hit});
        for (const BodyPair& p : phys.sensorsEntered()) pendingEvents.push_back({p, enter});
        for (const BodyPair& p : phys.sensorsExited()) pendingEvents.push_back({p, exit});
    }

    void emitPhysicsEvents() {
        collectPhysicsEvents(); // the step that just ran, if nobody collected it yet
        for (const PendingEvent& ev : pendingEvents) {
            const entt::entity a = entityOf(ev.pair.a), b = entityOf(ev.pair.b);
            if (a == entt::null || b == entt::null) continue;
            lastHit[a] = b; // me.lastHit (from before events carried who): kept working
            lastHit[b] = a;
            emitPhysics(a, b, ev.name); // `when me.hit(other)`: each side hears about the other
            emitPhysics(b, a, ev.name);
        }
        pendingEvents.clear();
    }

    entt::entity spawn(std::string_view prefab, FString& err) {
        const std::string key = lower(prefab);
        auto it = prefabCache.find(key);
        if (it == prefabCache.end()) {
            std::ifstream in(prefabRoot / (std::string(prefab) + ".prefab.json"), std::ios::binary);
            if (!in) {
                err = FString::Printf("There's no prefab called '%.*s' (looked for prefabs/%.*s.prefab.json)",
                                      int(prefab.size()), prefab.data(), int(prefab.size()), prefab.data());
                return entt::null;
            }
            std::ostringstream ss;
            ss << in.rdbuf();
            it = prefabCache.emplace(key, ss.str()).first;
        }
        try {
            return scene_io::instantiate(*scene, it->second);
        } catch (const std::exception& ex) {
            err = FString(ex.what());
            return entt::null;
        }
    }

    void flushDestroyed() {
        auto& reg = scene->registry();
        for (const entt::entity e : toRecycle) {
            if (!reg.valid(e) || reg.all_of<Inactive>(e)) continue;
            const auto* pooled = reg.try_get<Pooled>(e);
            if (!pooled) { // never came from a pool: recycling means destroying
                toDestroy.push_back(e);
                continue;
            }
            for (const entt::entity x : hierarchy::subtree(reg, e)) runners.erase(x), lastHit.erase(x);
            listenersDirty = true;
            setActive(e, false);
            pools[pooled->prefab].push_back(e);
        }
        toRecycle.clear();
        for (const entt::entity e : toDestroy) {
            if (!scene->registry().valid(e)) continue; // already gone with its parent
            for (const entt::entity x : hierarchy::subtree(scene->registry(), e)) { // children go too
                runners.erase(x);
                lastHit.erase(x);
                contactListeners.erase(x);
            }
            listenersDirty = true;
            scene->destroy(e);
        }
        toDestroy.clear();
    }

    // ---- messages ------------------------------------------------------------------------------
    void report(ScriptMessage::Kind kind, std::string text, int line) {
        if (log.size() >= kMaxMessages) log.erase(log.begin(), log.begin() + kMaxMessages / 4);
        if (kind == ScriptMessage::Kind::Error) ++errors;
        log.push_back({kind, std::move(text), currentFile ? *currentFile : std::string{}, line});
        if (capture) capture->push_back(log.back());
    }
    std::vector<ScriptMessage>* capture = nullptr; // a command's messages, while it runs

    // ---- command devices (runCommand: the editor's `editor`) ------------------------------------
    struct CommandClass {
        std::string name; // lowercase
        struct Function {
            FSwagFunctionInfo info;
            const CommandFunction* fn;
        };
        std::vector<Function> functions;
        std::unordered_map<std::string, size_t> index;
        [[nodiscard]] const Function* find(const std::string& lowerName) const {
            const auto it = index.find(lowerName);
            return it == index.end() ? nullptr : &functions[it->second];
        }
    };
    std::vector<CommandClass> commandDevices; // only during runCommand/checkCommand
    std::string commandSignature;             // what they were (part of the command cache key)

    [[nodiscard]] const CommandClass* commandDevice(const std::string& lowerName) const {
        for (const CommandClass& c : commandDevices)
            if (c.name == lowerName) return &c;
        return nullptr;
    }

    static EType commandType(std::string_view t) {
        if (t == "int") return EType::Int;
        if (t == "float") return EType::Float;
        if (t == "bool") return EType::Bool;
        if (t == "color") return EType::Color;
        if (t == "Entity" || t == "entity") return EType::Device;
        return EType::String;
    }
    static const char* commandReturn(std::string_view t) {
        if (t.empty()) return "";
        if (t == "int") return "int";
        if (t == "float") return "float";
        if (t == "bool") return "true/false";
        if (t == "color") return "color";
        if (t == "Entity" || t == "entity") return "device";
        if (t == "entities") return "any";
        return "text";
    }

    void setCommandDevices(std::span<const CommandDevice> devices) {
        commandDevices.clear();
        commandSignature.clear();
        for (const CommandDevice& d : devices) {
            CommandClass& c = commandDevices.emplace_back();
            c.name = lower(d.name);
            commandSignature += d.name + "{";
            for (const CommandFunction& f : d.functions) {
                FSwagFunctionInfo info;
                info.Name = FName(f.name.c_str());
                for (const std::string& p : f.params) {
                    const size_t colon = p.find(':');
                    const std::string pname = p.substr(0, colon), ptype = colon == std::string::npos ? "string" : p.substr(colon + 1);
                    info.Params.Add(SwagBindings::Param(pname.c_str(), commandType(ptype)));
                }
                info.ReturnType = FString(commandReturn(f.returns));
                info.Tooltip = FString(f.tooltip);
                c.index[lower(f.name)] = c.functions.size();
                c.functions.push_back({std::move(info), &f});
                commandSignature += f.name + "(" + std::to_string(f.params.size()) + ")" + f.returns + ",";
            }
            commandSignature += "}";
        }
    }

    bool callCommand(const CommandClass& c, FName method, Args args, FSwagValue& out, FString& err) {
        const std::string name = lower(method.S);
        const auto* f = c.find(name);
        if (!f && args.IsEmpty()) f = c.find("get" + name); // editor.snap -> getSnap()
        if (!f) {
            TArray<FString> known;
            for (const auto& k : c.functions) known.Add(k.info.Name.ToString());
            return err = FString::Printf("'%s' doesn't have a function called '%s'%s", c.name.c_str(), method.S.c_str(),
                                         Swag::Suggest(method.ToString(), known).S.c_str()),
                   false;
        }
        const auto& params = f->info.Params;
        if (args.Num() != params.Num())
            return err = FString::Printf("%s() takes %d argument%s, but got %d", f->info.Name.S.c_str(), params.Num(), params.Num() == 1 ? "" : "s",
                                         args.Num()),
                   false;
        std::vector<ScriptValue> values;
        for (int32 i = 0; i < args.Num(); ++i) {
            const EType want = params[i].Type;
            if (want == EType::Device) {
                if (!args[i].IsHandle() && args[i].Type != EType::Null)
                    return err = FString::Printf("'%s' needs an entity, but got %s", params[i].Name.S.c_str(), args[i].Described().S.c_str()), false;
                values.emplace_back(EntityRef{EntityId{args[i].GetHandle()}});
            } else if (want == EType::Float && args[i].Type == EType::Int) {
                values.emplace_back(args[i].AsDouble());
            } else if (args[i].Type == want) {
                values.push_back(fromSwag(args[i]));
            } else {
                return err = FString::Printf("'%s' needs a %s, but got %s", params[i].Name.S.c_str(), SwagBindings::FriendlyType(want),
                                             args[i].Described().S.c_str()),
                       false;
            }
        }
        std::string error;
        const CommandResult result = f->fn->call(values, error);
        if (!error.empty()) return err = FString(error), false;
        out = FSwagValue();
        if (const auto* v = std::get_if<ScriptValue>(&result)) {
            if (const auto* r = std::get_if<EntityRef>(v)) out = r->id ? FSwagValue::MakeHandle(r->id.value) : FSwagValue();
            else if (const auto* b = std::get_if<bool>(v)) out = FSwagValue::MakeBool(*b);
            else if (const auto* i = std::get_if<int64_t>(v)) out = FSwagValue::MakeInt(*i);
            else if (const auto* d = std::get_if<double>(v)) out = FSwagValue::MakeFloat(*d);
            else if (const auto* str = std::get_if<std::string>(v)) out = FSwagValue::MakeString(FString(*str));
            else if (const auto* col = std::get_if<Color>(v)) out = FSwagValue::MakeColor(col->r, col->g, col->b, col->a);
        } else if (const auto* list = std::get_if<std::vector<EntityRef>>(&result)) {
            TArray<FSwagValue> items;
            for (const EntityRef& r : *list)
                if (r.id) items.Add(FSwagValue::MakeHandle(r.id.value));
            out = SwagHeap::NewArray(std::move(items));
        }
        return true;
    }

    struct CompiledCommand {
        TSharedPtr<const FSwagProgram> program;
        std::vector<FSwagDiagnostic> diagnostics;
    };
    std::unordered_map<std::string, CompiledCommand> commands; // signature + source -> program

    const CompiledCommand& compileCommand(std::string_view source) {
        const std::string key = commandSignature + "\n" + std::string(source);
        if (const auto it = commands.find(key); it != commands.end()) return it->second;
        if (commands.size() > 256) commands.clear();
        CompiledCommand& c = commands[key];
        const FSwagCompileResult r = Swag::Compile(FStringView(source), FSwagDialect{}, *this, &files, FString("/(command)"));
        for (const FSwagDiagnostic& d : r.Diagnostics) c.diagnostics.push_back(d);
        if (r.Program.IsValid()) c.program = r.Program;
        return c;
    }

    static constexpr size_t kMaxMessages = 1000;

    // ---- state ----------------------------------------------------------------------------------
    ScriptFileSystem files;
    fs::path prefabRoot, audioRoot;
    std::unordered_map<std::string, fs::path> soundPaths; // name -> file (extension found once)
    std::vector<std::pair<SoundId, entt::entity>> followers; // audio.playOn/loopOn: moved each tick

    /// A clip by name under assets/audio; with no extension, the first of the formats that exists.
    const fs::path& sound(const std::string& name) {
        if (const auto it = soundPaths.find(name); it != soundPaths.end()) return it->second;
        fs::path p = audioRoot / eng::fromUtf8(name);
        if (!p.has_extension())
            for (const char* ext : {".qoa", ".ogg", ".wav", ".mp3", ".flac"})
                if (fs::path q = fs::path(p) += ext; fs::exists(q)) { p = std::move(q); break; }
        return soundPaths.emplace(name, std::move(p)).first->second;
    }

    void moveFollowers() {
        auto& reg = scene->registry();
        std::erase_if(followers, [&](const auto& f) {
            if (!audio.playing(f.first)) return true;
            if (!reg.valid(f.second)) return audio.stop(f.first, 0.1f), true;
            audio.setPosition(f.first, hierarchy::worldPose(reg, f.second).position);
            return false;
        });
    }
    Input& input;
    AudioEngine& audio;

    Scene* scene = nullptr;
    bool running = false;

    DeviceClass entityClass, inputClass, worldClass, audioClass, mathClass, hudClass, saveClass, timeClass, debugClass;
    float tickDt = 1.0f / 60.0f;  // the current script tick's length (time.delta)
    uint64_t ticks = 0;
    double realStart = 0.0;
    std::unordered_map<std::string, const DeviceClass*> globals;


    std::unordered_map<std::string, Compiled> programs; // in-game path -> program
    std::unordered_map<entt::entity, Runner> runners;
    const std::string* currentFile = nullptr; // attributes prints/errors to a file

    std::unordered_map<entt::entity, entt::entity> lastHit;
    std::vector<entt::entity> toDestroy;
    std::unordered_map<std::string, std::string> prefabCache;
    struct ArgCache {
        fs::file_time_type stamp{};
        std::vector<ScriptArgInfo> args;
        std::vector<std::string> functions; // exported: callable from other scripts
    };
    Interactions* interactions = nullptr;
    mutable std::optional<ScriptApi> apiCache; // api(): built on first use, again when C++ registers more components
    mutable size_t apiComponents = 0;
    ScriptSystem* owner = nullptr; // the public face: what Interactions calls back into
    std::unordered_map<std::string, ArgCache> argCache; // in-game path -> its args (inspector)
    const std::vector<ScriptArgInfo> noArgs;
    struct {
        bool hit = false;
        Vector3 point{}, normal{};
        float distance = 0.0f;
    } lastRay;
    std::vector<entt::entity> lastOverlap;           // world.overlap results (world.overlapAt(i))
    entt::entity current = entt::null;               // entity whose script is running now (casts skip it)

    /// The camera a shake on `e` means: e's own camera, else one attached under it, else the primary.
    entt::entity cameraFor(entt::entity e) const {
        const auto& reg = scene->registry();
        for (const entt::entity x : hierarchy::subtree(reg, e))
            if (reg.all_of<CameraComponent>(x)) return x;
        entt::entity any = entt::null;
        for (auto [c, cam] : reg.view<const CameraComponent>().each()) {
            if (cam.primary) return c;
            if (any == entt::null) any = c;
        }
        return any;
    }

    // Pools: world.take reuses recycled entities of the same prefab instead of spawning.
    std::unordered_map<std::string, std::vector<entt::entity>> pools;
    std::vector<entt::entity> toRecycle;

    std::vector<HudCommand> hudBuild, hudShown;      // drawn this step / last complete step
    PlayerId joined = kAnyPlayer;                    // the last player to join (world.joined)
    std::optional<PlayerId> hudTarget;               // hud.player: set by the running script, cleared at its next tick
    DebugStyle debugStyle;                           // debug.duration / channel / onTop: one script's tick
    std::string debugChannel;                        // what debugStyle.channel points at
    int screenW = 1280, screenH = 720;                             // the whole picture (shared HUD)
    std::array<std::array<int, 2>, kMaxPlayers> viewSize{};         // each player's view; 0 = the whole picture
    [[nodiscard]] std::array<int, 2> hudSize(PlayerId p) const {
        return p < kMaxPlayers && viewSize[p][0] > 0 ? viewSize[p] : std::array<int, 2>{screenW, screenH};
    }

    noise::Pcg32 rng;

    // save: a small key-value store, kept in a JSON file.
    std::map<std::string, nlohmann::json> saveData; // values as toSaveJson writes them
    fs::path savePath;
    bool saveLoaded = false, saveDirty = false;

    void loadSave() {
        if (saveLoaded) return;
        saveLoaded = true;
        std::ifstream in(savePath, std::ios::binary);
        if (!in) return;
        const auto j = nlohmann::json::parse(in, nullptr, false);
        if (!j.is_object()) return;
        for (const auto& [key, v] : j.items())
            if (!v.is_null()) saveData[key] = v;
    }

    bool writeSave() {
        loadSave();
        nlohmann::json j = nlohmann::json::object();
        for (const auto& [key, v] : saveData) j[key] = v;
        std::error_code ec;
        fs::create_directories(savePath.parent_path(), ec);
        const fs::path tmp = savePath.string() + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out << j.dump(2);
            if (!out) return false;
        }
        fs::rename(tmp, savePath, ec);
        saveDirty = ec.operator bool();
        return !ec;
    }

    // ---- active / pools ----
    void setActive(entt::entity e, bool on) {
        auto& reg = scene->registry();
        for (const entt::entity x : hierarchy::subtree(reg, e)) {
            if (on) {
                reg.remove<Inactive>(x);
            } else {
                reg.emplace_or_replace<Inactive>(x);
                reg.remove<PhysicsBody>(x); // recreated (at rest) when it's switched back on
            }
        }
    }

    entt::entity take(const std::string& prefab, Vector3 at, FString& err) {
        const std::string key = lower(prefab);
        auto& reg = scene->registry();
        auto& pool = pools[key];
        while (!pool.empty()) {
            const entt::entity e = pool.back();
            pool.pop_back();
            if (!reg.valid(e)) continue;
            setActive(e, true);
            hierarchy::setWorldPosition(reg, e, at);
            if (auto* t = reg.try_get<TransformComponent>(e)) reg.emplace_or_replace<PreviousPose>(e, t->position, t->rotation); // no streak
            return e; // its script starts fresh next step (syncRunners), like a new spawn
        }
        const entt::entity e = spawn(prefab, err);
        if (e == entt::null) return e;
        hierarchy::setWorldPosition(reg, e, at);
        reg.emplace<Pooled>(e, key);
        return e;
    }

    double time = 0.0;
    uint32_t instructions = 0;
    float pollTimer = 0.0f;
    std::vector<ScriptMessage> log;
    uint32_t errors = 0;
};

/// Everything a device function needs, so each one is a capture-less lambda: `[](Call& c) {...}`.
struct ScriptSystem::Impl::Call {
    ScriptSystem::Impl& sys;
    entt::entity self; // entt::null for global devices
    Args args;
    FSwagValue& out;
    FString& err;

    [[nodiscard]] entt::registry& reg() const { return sys.scene->registry(); }
    [[nodiscard]] TransformComponent& tf() const { return reg().get<TransformComponent>(self); }
    // Positions are world space for scripts (an attached camera's x is where it is in the level);
    // rotations (yaw/pitch/roll/turn) stay relative to the parent.
    [[nodiscard]] Vector3 pos() const { return hierarchy::worldPose(reg(), self).position; }
    void setPos(Vector3 p) const { hierarchy::setWorldPosition(reg(), self, p); }
    /// Made on the spot if it was spawned this tick (a joining player's character moves on its first tick).
    [[nodiscard]] const PhysicsBody* body() const { return sys.scene->ensureBody(self); }
    [[nodiscard]] float num(int i) const { return static_cast<float>(args[i].AsDouble()); }
    [[nodiscard]] Vector3 vec(int i) const { return {num(i), num(i + 1), num(i + 2)}; }
    [[nodiscard]] const std::string& str(int i) const { return args[i].GetString().S; }

    bool ok() const { return true; }
    bool retFloat(float v) const { out = FSwagValue::MakeFloat(v); return true; }
    bool retBool(bool v) const { out = FSwagValue::MakeBool(v); return true; }
    bool retString(std::string v) const { out = FSwagValue::MakeString(FString(std::move(v))); return true; }
    bool retDevice(entt::entity e) const { out = e == entt::null ? FSwagValue() : sys.deviceValue(e); return true; }
    bool fail(std::string message) const { err = FString(std::move(message)); return false; }
    bool retInt(int64_t v) const { out = FSwagValue::MakeInt(v); return true; }
    bool retValue(FSwagValue v) const { out = std::move(v); return true; }
    [[nodiscard]] Color color(int i) const { return colorOf(args[i]); }
    /// A device argument as an entity (null if it isn't one).
    [[nodiscard]] entt::entity entity(int i) const {
        return args[i].IsHandle() ? sys.entityOfHandle(args[i].Bits) : entt::entity{entt::null};
    }
    [[nodiscard]] CameraArm* arm() const { return reg().try_get<CameraArm>(self); }
    [[nodiscard]] ParticleEmitter* emitter() const { return reg().try_get<ParticleEmitter>(self); }
    /// The player the running script belongs to: its entity's owner (Owner, inherited down the tree).
    /// Whose input `input.*` reads and whose view `hud.*` draws in. (Not `self`: calls on global
    /// devices like input and hud have no entity of their own.)
    [[nodiscard]] PlayerId player() const { return hierarchy::ownerOf(reg(), sys.current); }
    /// Where this script's hud calls draw: hud.player if it set one this tick, else its own player.
    [[nodiscard]] PlayerId hudPlayer() const { return sys.hudTarget.value_or(player()); }
    /// After a cast: remember the hit for world.hitX/Y/Z, hitNormalX/Y/Z, hitDistance; return the device.
    bool retHit(const std::optional<RayHit>& hit, float length) const {
        sys.lastRay.hit = hit.has_value();
        if (!hit) return retDevice(entt::null);
        sys.lastRay.point = {hit->point.x, hit->point.y, hit->point.z};
        sys.lastRay.normal = {hit->normal.x, hit->normal.y, hit->normal.z};
        sys.lastRay.distance = hit->fraction * length;
        return retDevice(sys.entityOf(hit->userData));
    }

    /// After a script moves an entity, its physics body jumps along.
    bool moved() const { sys.scene->syncBodyToTransform(self); return true; }

    template <class F>
    bool withBody(F&& f) const {
        const PhysicsBody* b = body();
        if (!b) return fail("This entity has no physics body (add RigidBody + Collider, and press Play)");
        f(sys.scene->physics(), b->id);
        return true;
    }
};

bool ScriptSystem::Impl::callClass(const DeviceClass& cls, entt::entity self, const std::string& shown, FName method, Args args, FSwagValue& out,
                               FString& err) {
    const std::string name = lower(method.S);
    const Method* m = cls.find(name);
    if (!m && args.IsEmpty()) m = cls.find("get" + name); // me.x -> getX()
    if (!m) {
        TArray<FString> known;
        for (const Method& k : cls.methods) known.Add(k.info.Name.ToString());
        err = FString::Printf("'%s' doesn't have a function called '%s'%s", shown.c_str(), method.S.c_str(),
                              Swag::Suggest(method.ToString(), known).S.c_str());
        return false;
    }
    const auto& params = m->info.Params;
    if (args.Num() != params.Num()) {
        err = FString::Printf("%s() takes %d argument%s, but got %d", m->info.Name.S.c_str(), params.Num(),
                              params.Num() == 1 ? "" : "s", args.Num());
        return false;
    }
    std::array<FSwagValue, 8> checked; // no device function takes more than 8 arguments
    for (int32 i = 0; i < args.Num(); ++i) {
        const EType want = params[i].Type;
        if (want == EType::Float && args[i].Type == EType::Int) checked[i] = FSwagValue::MakeFloat(args[i].AsDouble());
        else if (want == EType::Null || args[i].Type == want) checked[i] = args[i];
        else {
            err = FString::Printf("'%s' needs a %s, but got %s", params[i].Name.S.c_str(), SwagBindings::FriendlyType(want),
                                  args[i].Described().S.c_str());
            return false;
        }
    }
    out = FSwagValue();
    Call call{*this, self, Args(checked.data(), args.Num()), out, err};
    return m->fn(call);
}

// ---------------------------------------------------------------------------------------------
ScriptSystem::Impl::Impl(const fs::path& assetRoot, Input& in, AudioEngine& au)
    : files(assetRoot / "scripts"), prefabRoot(assetRoot / "prefabs"), audioRoot(assetRoot / "audio"), input(in), audio(au) {
    savePath = assetRoot.parent_path() / ".engine" / "save.json";
    using SwagBindings::Param;
    const auto F = EType::Float;
    const auto S = EType::String;

    // ---- entities: `me`, or any entity by name ----
    auto& E = entityClass;
    E.add("getX", {}, "float", "Position X (world)", [](Call& c) { return c.retFloat(c.pos().x); });
    E.add("getY", {}, "float", "Position Y (world)", [](Call& c) { return c.retFloat(c.pos().y); });
    E.add("getZ", {}, "float", "Position Z (world)", [](Call& c) { return c.retFloat(c.pos().z); });
    E.add("setX", {Param("x", F)}, "", "Set position X", [](Call& c) { auto p = c.pos(); p.x = c.num(0); c.setPos(p); return c.moved(); });
    E.add("setY", {Param("y", F)}, "", "Set position Y", [](Call& c) { auto p = c.pos(); p.y = c.num(0); c.setPos(p); return c.moved(); });
    E.add("setZ", {Param("z", F)}, "", "Set position Z", [](Call& c) { auto p = c.pos(); p.z = c.num(0); c.setPos(p); return c.moved(); });
    E.add("moveTo", {Param("x", F), Param("y", F), Param("z", F)}, "", "Teleport to a position",
          [](Call& c) { c.setPos(c.vec(0)); return c.moved(); });
    E.add("move", {Param("dx", F), Param("dy", F), Param("dz", F)}, "", "Move by an offset (world axes)",
          [](Call& c) { c.setPos(c.pos() + c.vec(0)); return c.moved(); });

    // Yaw from the heading, not Euler angles: Euler decompositions jump (yaw 100 can come back as
    // 80 with pitch and roll 180), which made characters twitch while turning.
    static constexpr auto headingDeg = [](const TransformComponent& t) {
        const Vector3 r = Vector3RotateByQuaternion({1, 0, 0}, t.rotation);
        return std::atan2(-r.z, r.x) * RAD2DEG;
    };
    E.add("getYaw", {}, "float", "Turn around the up axis, degrees (0 = facing north/-Z)", [](Call& c) { return c.retFloat(headingDeg(c.tf())); });
    E.add("getPitch", {}, "float", "Tilt up/down, degrees", [](Call& c) { return c.retFloat(eulerDeg(c.tf()).x); });
    E.add("getRoll", {}, "float", "Roll, degrees", [](Call& c) { return c.retFloat(eulerDeg(c.tf()).z); });
    E.add("setYaw", {Param("degrees", F)}, "", "Face a heading (turns around the up axis, keeps tilt)",
          [](Call& c) {
              auto& t = c.tf();
              float delta = c.num(0) - headingDeg(t);
              delta -= 360.0f * std::floor((delta + 180.0f) / 360.0f); // the short way round
              t.rotation = QuaternionNormalize(QuaternionMultiply(QuaternionFromAxisAngle({0, 1, 0}, delta * DEG2RAD), t.rotation));
              return c.moved();
          });
    E.add("setPitch", {Param("degrees", F)}, "", "", [](Call& c) { auto e = eulerDeg(c.tf()); e.x = c.num(0); setEulerDeg(c.tf(), e); return c.moved(); });
    E.add("setRoll", {Param("degrees", F)}, "", "", [](Call& c) { auto e = eulerDeg(c.tf()); e.z = c.num(0); setEulerDeg(c.tf(), e); return c.moved(); });
    E.add("turn", {Param("degrees", F)}, "", "Turn around the up axis",
          [](Call& c) {
              auto& t = c.tf();
              // Renormalize: rotations multiplied every tick drift off unit length within a second.
              t.rotation = QuaternionNormalize(QuaternionMultiply(QuaternionFromAxisAngle({0, 1, 0}, c.num(0) * DEG2RAD), t.rotation));
              return c.moved();
          });
    E.add("lookAt", {Param("x", F), Param("y", F), Param("z", F)}, "", "Face a point",
          [](Call& c) {
              const Vector3 d = Vector3Normalize(c.vec(0) - c.pos());
              if (Vector3LengthSqr(d) < 1e-8f) return c.ok();
              const Quaternion q = QuaternionFromEuler(std::asin(std::clamp(d.y, -1.0f, 1.0f)), std::atan2(-d.x, -d.z), 0);
              hierarchy::setWorldRotation(c.reg(), c.self, q); // faces the point even when attached
              return c.moved();
          });
    E.add("getForwardX", {}, "float", "Facing direction X", [](Call& c) { return c.retFloat(forwardOf(hierarchy::worldPose(c.reg(), c.self).rotation).x); });
    E.add("getForwardY", {}, "float", "Facing direction Y", [](Call& c) { return c.retFloat(forwardOf(hierarchy::worldPose(c.reg(), c.self).rotation).y); });
    E.add("getForwardZ", {}, "float", "Facing direction Z", [](Call& c) { return c.retFloat(forwardOf(hierarchy::worldPose(c.reg(), c.self).rotation).z); });

    // World-space axes of the entity (unit vectors): right = +X, up = +Y, forward = -Z.
    static constexpr auto axisOf = [](Call& c, Vector3 local, int i) {
        const Vector3 v = Vector3RotateByQuaternion(local, hierarchy::worldPose(c.reg(), c.self).rotation);
        return c.retFloat(i == 0 ? v.x : i == 1 ? v.y : v.z);
    };
    E.add("getRightX", {}, "float", "Right direction X (world)", [](Call& c) { return axisOf(c, {1, 0, 0}, 0); });
    E.add("getRightY", {}, "float", "Right direction Y (world)", [](Call& c) { return axisOf(c, {1, 0, 0}, 1); });
    E.add("getRightZ", {}, "float", "Right direction Z (world)", [](Call& c) { return axisOf(c, {1, 0, 0}, 2); });
    E.add("getUpX", {}, "float", "Up direction X (world)", [](Call& c) { return axisOf(c, {0, 1, 0}, 0); });
    E.add("getUpY", {}, "float", "Up direction Y (world)", [](Call& c) { return axisOf(c, {0, 1, 0}, 1); });
    E.add("getUpZ", {}, "float", "Up direction Z (world)", [](Call& c) { return axisOf(c, {0, 1, 0}, 2); });
    // Position relative to the parent (same as world for top-level entities).
    E.add("getLocalX", {}, "float", "Position X relative to the parent", [](Call& c) { return c.retFloat(c.tf().position.x); });
    E.add("getLocalY", {}, "float", "Position Y relative to the parent", [](Call& c) { return c.retFloat(c.tf().position.y); });
    E.add("getLocalZ", {}, "float", "Position Z relative to the parent", [](Call& c) { return c.retFloat(c.tf().position.z); });
    E.add("moveLocal", {Param("x", F), Param("y", F), Param("z", F)}, "", "Set the position relative to the parent",
          [](Call& c) { c.tf().position = c.vec(0); return c.moved(); });

    E.add("getScale", {}, "float", "Uniform scale", [](Call& c) { return c.retFloat(c.tf().scale.x); });
    E.add("setScale", {Param("scale", F)}, "", "Uniform scale (rebuilds the physics body)",
          [](Call& c) {
              const float s = c.num(0);
              c.tf().scale = {s, s, s};
              c.sys.scene->invalidateBody(c.self);
              return c.ok();
          });
    E.add("getColor", {}, "color", "Mesh tint",
          [](Call& c) {
              const auto* mr = c.reg().try_get<MeshRenderer>(c.self);
              if (!mr) return c.fail("This entity has no MeshRenderer to color");
              c.out = FSwagValue::MakeColor(mr->tint.r, mr->tint.g, mr->tint.b, mr->tint.a);
              return c.ok();
          });
    E.add("setColor", {Param("color", EType::Color)}, "", "Mesh tint",
          [](Call& c) {
              auto* mr = c.reg().try_get<MeshRenderer>(c.self);
              if (!mr) return c.fail("This entity has no MeshRenderer to color");
              const FSwagValue& v = c.args[0];
              mr->tint = {v.ColorChannel(0), v.ColorChannel(1), v.ColorChannel(2), v.ColorChannel(3)};
              return c.ok();
          });

    E.add("impulse", {Param("x", F), Param("y", F), Param("z", F)}, "", "Instant push (mass-aware)",
          [](Call& c) { return c.withBody([&](PhysicsWorld& p, BodyId b) { const Vector3 v = c.vec(0); p.applyImpulse(b, {v.x, v.y, v.z}); }); });
    // Forces: held on every physics step until this script's next tick (call it every tick you
    // want it), so they act the same at any frame, physics or script rate.
    E.add("push", {Param("x", F), Param("y", F), Param("z", F)}, "", "Force in newtons until the next tick (heavier things move less)",
          [](Call& c) {
              if (!c.body()) return c.fail("This entity has no physics body (add RigidBody + Collider, and press Play)");
              auto& h = c.reg().get_or_emplace<HeldForce>(c.self);
              h.force = Vector3Add(h.force, c.vec(0));
              return c.ok();
          });
    E.add("accelerate", {Param("x", F), Param("y", F), Param("z", F)}, "", "Acceleration in m/s^2 until the next tick (the same for any mass)",
          [](Call& c) {
              if (!c.body()) return c.fail("This entity has no physics body (add RigidBody + Collider, and press Play)");
              auto& h = c.reg().get_or_emplace<HeldForce>(c.self);
              h.acceleration = Vector3Add(h.acceleration, c.vec(0));
              return c.ok();
          });
    E.add("addVelocity", {Param("x", F), Param("y", F), Param("z", F)}, "", "Instant change of speed, m/s (the same for any mass)",
          [](Call& c) {
              return c.withBody([&](PhysicsWorld& p, BodyId b) {
                  const Vec3f v = p.velocity(b);
                  const Vector3 d = c.vec(0);
                  p.setVelocity(b, {v.x + d.x, v.y + d.y, v.z + d.z});
              });
          });
    E.add("jumpTo", {Param("height", F)}, "", "Jump so the peak is `height` meters up, whatever the gravity, mass or update rates",
          [](Call& c) {
              const float g = std::max(1e-3f, -c.sys.scene->world().gravity.y);
              return c.withBody([&](PhysicsWorld& p, BodyId b) {
                  const Vec3f v = p.velocity(b);
                  p.setVelocity(b, {v.x, std::sqrt(2.0f * g * std::max(0.0f, c.num(0))), v.z});
              });
          });
    E.add("getMass", {}, "float", "kilograms", [](Call& c) { float m = 0; c.withBody([&](PhysicsWorld& p, BodyId b) { m = p.mass(b); }); return c.retFloat(m); });
    E.add("setVelocity", {Param("x", F), Param("y", F), Param("z", F)}, "", "",
          [](Call& c) { return c.withBody([&](PhysicsWorld& p, BodyId b) { const Vector3 v = c.vec(0); p.setVelocity(b, {v.x, v.y, v.z}); }); });
    E.add("getVx", {}, "float", "Velocity X", [](Call& c) { float v = 0; c.withBody([&](PhysicsWorld& p, BodyId b) { v = p.velocity(b).x; }); return c.retFloat(v); });
    E.add("getVy", {}, "float", "Velocity Y", [](Call& c) { float v = 0; c.withBody([&](PhysicsWorld& p, BodyId b) { v = p.velocity(b).y; }); return c.retFloat(v); });
    E.add("getVz", {}, "float", "Velocity Z", [](Call& c) { float v = 0; c.withBody([&](PhysicsWorld& p, BodyId b) { v = p.velocity(b).z; }); return c.retFloat(v); });
    E.add("getSpeed", {}, "float", "Velocity length",
          [](Call& c) {
              float v = 0;
              c.withBody([&](PhysicsWorld& p, BodyId b) { const Vec3f u = p.velocity(b); v = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z); });
              return c.retFloat(v);
          });

    E.add("getName", {}, "text", "Its name (as in the Hierarchy)", [](Call& c) {
        const auto* tag = c.reg().try_get<Tag>(c.self);
        return c.retString(tag ? tag->name : std::string());
    });
    E.add("getVisibleTo", {}, "text", "Which views draw its mesh: \"everyone\", \"owner\" (only its player), \"others\" (all but its player) or \"debug\" (debug views only)",
          [](Call& c) {
              const auto* mr = c.reg().try_get<MeshRenderer>(c.self);
              if (!mr) return c.fail("This entity has no MeshRenderer");
              return c.retString(mr->visibleTo == Visibility::Owner    ? "owner"
                                 : mr->visibleTo == Visibility::Others ? "others"
                                 : mr->visibleTo == Visibility::Debug  ? "debug"
                                                                       : "everyone");
          });
    E.add("setVisibleTo", {Param("who", S)}, "", "",
          [](Call& c) {
              auto* mr = c.reg().try_get<MeshRenderer>(c.self);
              if (!mr) return c.fail("This entity has no MeshRenderer");
              const std::string& w = c.str(0);
              if (w != "everyone" && w != "owner" && w != "others" && w != "debug")
                  return c.fail("visibleTo is \"everyone\", \"owner\", \"others\" or \"debug\"");
              mr->visibleTo = w == "owner" ? Visibility::Owner : w == "others" ? Visibility::Others : w == "debug" ? Visibility::Debug : Visibility::Everyone;
              return c.ok();
          });
    E.add("getPlayer", {}, "int", "Which player controls this (1..4): its own Owner or the nearest above it. 0: shared (everyone)",
          [](Call& c) {
              const PlayerId p = hierarchy::ownerOf(c.reg(), c.self); // this entity's (me.player, other.player)
              return c.retInt(p == kAnyPlayer ? 0 : p + 1);
          });
    E.add("setPlayer", {Param("player", F)}, "", "Hand this (and what's attached under it) to player 1..4",
          [](Call& c) {
              const int p = static_cast<int>(c.num(0));
              if (p < 1 || p > kMaxPlayers) return c.fail("Players are numbered 1 to " + std::to_string(kMaxPlayers));
              c.reg().emplace_or_replace<Owner>(c.self, static_cast<PlayerId>(p - 1));
              return c.ok();
          });

    // ---- C++ game components (game/Registry.hpp) ----
    const auto AnyValue = EType::Null;
    E.add("hasComponent", {Param("component", S)}, "true/false", "Does it have this C++ component",
          [](Call& c) {
              const auto* type = game::registry().component(c.str(0));
              return c.retBool(type && type->get(c.reg(), c.self) != nullptr);
          });
    E.add("addComponent", {Param("component", S)}, "", "Add a C++ component with its default values",
          [](Call& c) {
              const auto* type = game::registry().component(c.str(0));
              if (!type) return c.fail("No C++ component called '" + c.str(0) + "' is built into this game");
              if (!type->get(c.reg(), c.self)) type->emplace(c.reg(), c.self);
              return c.ok();
          });
    E.add("removeComponent", {Param("component", S)}, "", "",
          [](Call& c) {
              if (const auto* type = game::registry().component(c.str(0))) type->remove(c.reg(), c.self);
              return c.ok();
          });
    E.add("readField", {Param("component", S), Param("field", S)}, "any", "A C++ component's field: me.readField(\"Health\", \"hp\")",
          [](Call& c) {
              const auto* type = game::registry().component(c.str(0));
              void* comp = type ? type->get(c.reg(), c.self) : nullptr;
              if (!comp) return c.fail("This entity has no '" + c.str(0) + "' component");
              FieldGet get(c.str(1));
              type->fields(comp, get);
              if (!get.found) return c.fail("'" + c.str(0) + "' has no field '" + c.str(1) + "'");
              if (get.vector) return c.fail("vector fields can't be read from scripts yet");
              if (get.ref) return c.retDevice(c.sys.scene->find(get.ref->id));
              return c.retValue(get.value);
          });
    E.add("writeField", {Param("component", S), Param("field", S), Param("value", AnyValue)}, "", "Set a C++ component's field: me.writeField(\"Health\", \"hp\", 50)",
          [](Call& c) {
              const auto* type = game::registry().component(c.str(0));
              void* comp = type ? type->get(c.reg(), c.self) : nullptr;
              if (!comp) return c.fail("This entity has no '" + c.str(0) + "' component");
              FieldSet set(c.str(1), c.args[2]);
              if (c.args[2].Type == EType::Null) set.device = EntityId{};
              else if (const entt::entity e = c.entity(2); e != entt::null) set.device = c.sys.scene->idOf(e);
              type->fields(comp, set);
              if (!set.found) return c.fail("'" + c.str(0) + "' has no field '" + c.str(1) + "'");
              return set.error.empty() ? c.ok() : c.fail(set.error);
          });
    E.add("getId", {}, "text", "Permanent id: the same after saving, reloading, Play and Stop. Keep it in save data, get the device back with world.find",
          [](Call& c) { return c.retString(c.sys.scene->idOf(c.self).str()); });
    E.add("getLastHit", {}, "device", "What this last hit, entered or left (null if nothing yet)",
          [](Call& c) {
              const auto it = c.sys.lastHit.find(c.self);
              return c.retDevice(it != c.sys.lastHit.end() && c.reg().valid(it->second) ? it->second : entt::null);
          });
    E.add("getActive", {}, "true/false", "Switched on (drawn, physics, script running)",
          [](Call& c) { return c.retBool(!c.reg().all_of<Inactive>(c.self)); });
    E.add("setActive", {Param("on", EType::Bool)}, "", "Switch on/off with everything attached to it (its script pauses while off)",
          [](Call& c) { c.sys.setActive(c.self, c.args[0].B); return c.ok(); });
    E.add("recycle", {}, "", "Give it back to its pool (from world.take) at the end of this step; otherwise destroy",
          [](Call& c) { c.sys.toRecycle.push_back(c.self); return c.ok(); });
    E.add("getGrounded", {}, "true/false", "Standing on something walkable (a short sweep down from its collider)",
          [](Call& c) {
              const auto* col = c.reg().try_get<Collider>(c.self);
              const auto pose = hierarchy::worldPose(c.reg(), c.self);
              float halfY = 0.5f, halfXZ = 0.5f; // bottom distance from the center, footprint radius
              if (col) {
                  switch (col->shape) {
                  case ColliderShape::Sphere: halfY = halfXZ = col->radius * std::max({pose.scale.x, pose.scale.y, pose.scale.z}); break;
                  case ColliderShape::Capsule:
                      halfXZ = col->radius * std::max(pose.scale.x, pose.scale.z);
                      halfY = std::max(col->halfExtents.y * pose.scale.y, halfXZ);
                      break;
                  case ColliderShape::Box:
                  case ColliderShape::Hull: // its bounds
                      halfY = col->halfExtents.y * pose.scale.y;
                      halfXZ = std::min(col->halfExtents.x * pose.scale.x, col->halfExtents.z * pose.scale.z);
                      break;
                  }
              }
              // A ball a bit narrower than the body, swept from the center to just below the feet.
              const float r = std::min(halfXZ, halfY) * 0.85f, travel = halfY - r + 0.12f;
              const auto hit = c.sys.scene->physics().sphereCast({pose.position.x, pose.position.y, pose.position.z}, r, {0, -travel, 0},
                                                                  entt::to_integral(c.self));
              return c.retBool(hit && hit->normal.y > 0.5f); // floors and gentle slopes, not walls
          });
    E.add("cast", {Param("dx", F), Param("dy", F), Param("dz", F)}, "device", "Ray from this entity along (dx,dy,dz), skipping itself",
          [](Call& c) {
              const Vector3 o = c.pos(), d = c.vec(0);
              return c.retHit(c.sys.scene->physics().raycast({o.x, o.y, o.z}, {d.x, d.y, d.z}, entt::to_integral(c.self)), Vector3Length(d));
          });
    // ---- hierarchy: parents and children ----
    const auto D = EType::Device;
    E.add("getParent", {}, "device", "What this is attached to, or null", [](Call& c) { return c.retDevice(hierarchy::parentOf(c.reg(), c.self)); });
    E.add("getRoot", {}, "device", "The top of the chain this is attached under (itself if not attached)",
          [](Call& c) {
              entt::entity e = c.self;
              for (entt::entity p = hierarchy::parentOf(c.reg(), e); p != entt::null; p = hierarchy::parentOf(c.reg(), p)) e = p;
              return c.retDevice(e);
          });
    E.add("getChildCount", {}, "int", "How many things are attached directly to this",
          [](Call& c) { return c.retInt(static_cast<int64_t>(hierarchy::childrenOf(c.reg(), c.self).size())); });
    E.add("child", {Param("index", EType::Int)}, "device", "The index-th thing attached to this (0 first), or null",
          [](Call& c) {
              const auto kids = hierarchy::childrenOf(c.reg(), c.self);
              const int64_t i = c.args[0].I;
              return c.retDevice(i >= 0 && i < static_cast<int64_t>(kids.size()) ? kids[static_cast<size_t>(i)] : entt::null);
          });
    E.add("findChild", {Param("name", S)}, "device", "Something attached under this (at any depth) by name, or null",
          [](Call& c) {
              const std::string want = lower(c.str(0));
              for (const entt::entity x : hierarchy::subtree(c.reg(), c.self))
                  if (const auto* tag = c.reg().try_get<Tag>(x); x != c.self && tag && lower(tag->name) == want) return c.retDevice(x);
              return c.retDevice(entt::null);
          });
    E.add("isChildOf", {Param("other", D)}, "true/false", "Attached under other (at any depth)",
          [](Call& c) { return c.retBool(hierarchy::isAncestor(c.reg(), c.entity(0), c.self)); });
    E.add("attachTo", {Param("parent", D)}, "true/false", "Attach to parent, staying where it is in the world (false if that would loop)",
          [](Call& c) {
              const entt::entity p = c.entity(0);
              if (p == entt::null) return c.fail("attachTo needs an entity, like: me.attachTo(Player)");
              const bool ok = hierarchy::attach(c.reg(), c.self, p);
              if (ok && c.reg().all_of<PhysicsBody>(c.self)) c.sys.scene->invalidateBody(c.self); // re-made where it now is
              return c.retBool(ok);
          });
    E.add("detach", {}, "", "Let go of the parent, staying where it is in the world",
          [](Call& c) { hierarchy::attach(c.reg(), c.self, entt::null); return c.ok(); });

    // ---- interaction (game/Interaction.hpp): needs an Interactor on this entity ----
    static constexpr auto interactorState = [](Call& c) { return c.sys.interactions ? c.sys.interactions->state(c.self) : nullptr; };
    E.add("getFocus", {}, "device", "The Interactable this Interactor is looking at (in reach), or null",
          [](Call& c) { const auto* st = interactorState(c); return c.retDevice(st ? st->focus : entt::null); });
    E.add("getInteractPrompt", {}, "text", "What the interact button would do now: \"Door: Open\", \"Chest: Open (Locked)\", or \"\"",
          [](Call& c) { return c.retString(c.sys.interactions ? c.sys.interactions->prompt(*c.sys.scene, c.self, InteractButton::Use) : ""); });
    E.add("getInteractPromptAlt", {}, "text", "The same for the second interact button (interact2)",
          [](Call& c) { return c.retString(c.sys.interactions ? c.sys.interactions->prompt(*c.sys.scene, c.self, InteractButton::Alt) : ""); });
    E.add("getInteractAllowed", {}, "true/false", "Whether the interact button's option can be used now (else the prompt says why not)",
          [](Call& c) {
              const auto* st = interactorState(c);
              if (st && (st->grabbable || st->dragged != entt::null)) return c.retBool(st->grabAllowed || st->dragged != entt::null);
              return c.retBool(st && std::ranges::any_of(st->offers, [](const InteractOffer& o) { return o.button == InteractButton::Use && o.allowed; }));
          });
    E.add("getInteractProgress", {}, "float", "0..1 while a Hold option is held down, else 0",
          [](Call& c) {
              const auto* st = interactorState(c);
              if (!st || st->holding < 0 || st->focus == entt::null) return c.retFloat(0.0f);
              const auto* it = c.reg().try_get<Interactable>(st->focus);
              const float need = it && st->holding < static_cast<int>(it->options.size()) ? it->options[static_cast<size_t>(st->holding)].holdTime : 1.0f;
              return c.retFloat(std::clamp(st->held / std::max(need, 1e-3f), 0.0f, 1.0f));
          });
    E.add("interact", {}, "true/false", "Use the focus's first allowed interact option now (an NPC, or a button of your own)",
          [](Call& c) {
              const auto* st = interactorState(c);
              if (!st || st->focus == entt::null) return c.retBool(false);
              return c.retBool(c.sys.interactions->interact(*c.sys.scene, *c.sys.owner, c.self, st->focus, ""));
          });
    E.add("interactWith", {Param("thing", D), Param("label", S)}, "true/false",
          "Use thing's option with that label (\"\": its first allowed one), if this may: in reach doesn't matter, the rest does",
          [](Call& c) {
              if (!c.sys.interactions || c.entity(0) == entt::null) return c.retBool(false);
              return c.retBool(c.sys.interactions->interact(*c.sys.scene, *c.sys.owner, c.self, c.entity(0), c.str(1)));
          });

    // Hands (game/Hands.hpp): needs Hands and an Interactor on this entity.
    E.add("getHeldLeft", {}, "device", "What the left hand holds (a two-handed thing is in both), or null",
          [](Call& c) { const auto* st = interactorState(c); return c.retDevice(st ? st->hand[0] : entt::null); });
    E.add("getHeldRight", {}, "device", "What the right hand holds, or null",
          [](Call& c) { const auto* st = interactorState(c); return c.retDevice(st ? st->hand[1] : entt::null); });
    E.add("getDragging", {}, "device", "The physics object it's pulling, or null",
          [](Call& c) { const auto* st = interactorState(c); return c.retDevice(st ? st->dragged : entt::null); });
    E.add("pickUp", {Param("thing", D)}, "true/false", "Take a Pickup into a free hand (right first), wherever it is",
          [](Call& c) {
              return c.retBool(c.sys.interactions && c.entity(0) != entt::null && c.sys.interactions->pickUp(*c.sys.scene, *c.sys.owner, c.self, c.entity(0)));
          });
    E.add("drop", {Param("hand", S), Param("speed", F)}, "true/false", "Let go of what's in \"left\" or \"right\": speed 0 drops it, more throws it (m/s)",
          [](Call& c) {
              const Hand hand = c.str(0) == "left" ? Hand::Left : Hand::Right;
              return c.retBool(c.sys.interactions && c.sys.interactions->release(*c.sys.scene, *c.sys.owner, c.self, hand, std::max(0.0f, c.num(1))));
          });

    // ---- camera arm and shake ----
    static constexpr auto noArm = "This entity has no CameraArm (add one in the inspector)";
    E.add("getArmYaw", {}, "float", "Camera arm turn, degrees", [](Call& c) { return c.arm() ? c.retFloat(c.arm()->yaw) : c.fail(noArm); });
    E.add("setArmYaw", {Param("degrees", F)}, "", "", [](Call& c) { return c.arm() ? (c.arm()->yaw = c.num(0), c.ok()) : c.fail(noArm); });
    E.add("getArmPitch", {}, "float", "Camera arm tilt, degrees (negative looks down)", [](Call& c) { return c.arm() ? c.retFloat(c.arm()->pitch) : c.fail(noArm); });
    E.add("setArmPitch", {Param("degrees", F)}, "", "", [](Call& c) { return c.arm() ? (c.arm()->pitch = std::clamp(c.num(0), -89.0f, 89.0f), c.ok()) : c.fail(noArm); });
    E.add("getArmLength", {}, "float", "Camera arm length, meters", [](Call& c) { return c.arm() ? c.retFloat(c.arm()->length) : c.fail(noArm); });
    E.add("setArmLength", {Param("meters", F)}, "", "", [](Call& c) { return c.arm() ? (c.arm()->length = std::max(0.0f, c.num(0)), c.ok()) : c.fail(noArm); });
    E.add("shake", {Param("amount", F)}, "", "Shake the camera (this one, the one attached under this, or the main one): 0.1 bump .. 1 explosion",
          [](Call& c) {
              const entt::entity cam = c.sys.cameraFor(c.self);
              if (cam == entt::null) return c.ok();
              auto& shake = c.reg().get_or_emplace<CameraShake>(cam);
              shake.trauma = std::clamp(shake.trauma + c.num(0), 0.0f, 1.0f);
              return c.ok();
          });

    // ---- sequences (a SequencePlayer on this entity) ----
    const auto withPlayer = []<class F>(F) -> Fn {
        return [](Call& c) {
            auto* p = c.reg().try_get<SequencePlayer>(c.self);
            return p ? F{}(c, *p) : c.fail("This entity has no SequencePlayer (add one in the inspector)");
        };
    };
    E.add("playSequence", {Param("name", S)}, "", "Play a sequence from the start: \"Intro\" is sequences/Intro.sequence.json (\"\": the one it has)",
          withPlayer([](Call& c, SequencePlayer&) {
              std::string key = c.str(0);
              if (!key.empty() && key.find('/') == std::string::npos && !key.ends_with(".json")) key = "sequences/" + key + ".sequence.json";
              if (!key.empty() && !seq::cached(c.sys.scene->assets(), key)) return c.fail("No sequence " + key);
              seq::play(*c.sys.scene, c.self, key);
              return c.ok();
          }));
    E.add("stopSequence", {}, "", "Pause it where it is (playSequence starts over; sequenceTime = t moves it)",
          withPlayer([](Call& c, SequencePlayer& p) { p.playing = false; return c.ok(); }));
    E.add("resumeSequence", {}, "", "Carry on from where it stopped", withPlayer([](Call& c, SequencePlayer& p) { p.playing = p.started = true; return c.ok(); }));
    E.add("getSequencePlaying", {}, "true/false", "Playing now", withPlayer([](Call& c, SequencePlayer& p) { return c.retBool(p.playing); }));
    E.add("getSequenceTime", {}, "float", "Seconds into it", withPlayer([](Call& c, SequencePlayer& p) { return c.retFloat(p.time); }));
    E.add("setSequenceTime", {Param("seconds", F)}, "", "", withPlayer([](Call& c, SequencePlayer& p) {
              p.time = std::max(c.num(0), 0.0f), p.started = true;
              if (const seq::Sequence* s = seq::cached(c.sys.scene->assets(), p.sequence)) seq::apply({*c.sys.scene, c.self}, *s, p.time = std::min(p.time, s->length));
              return c.ok();
          }));
    E.add("getSequenceLength", {}, "float", "Its length in seconds", withPlayer([](Call& c, SequencePlayer& p) {
              const seq::Sequence* s = seq::cached(c.sys.scene->assets(), p.sequence);
              return c.retFloat(s ? s->length : 0.0f);
          }));
    E.add("getSequenceSpeed", {}, "float", "1 = normal, 2 = twice as fast, -1 = backwards", withPlayer([](Call& c, SequencePlayer& p) { return c.retFloat(p.speed); }));
    E.add("setSequenceSpeed", {Param("speed", F)}, "", "", withPlayer([](Call& c, SequencePlayer& p) { p.speed = std::clamp(c.num(0), -100.0f, 100.0f); return c.ok(); }));

    // ---- skeletal animation (an Animator on this entity: engine/anim) ----
    const auto withAnimator = []<class F>(F) -> Fn { // F: a captureless lambda(Call&, Animator&)
        return [](Call& c) {
            auto* a = c.reg().try_get<Animator>(c.self);
            return a ? F{}(c, *a) : c.fail("This entity has no Animator (add one in the inspector)");
        };
    };
    E.add("playAnimation", {Param("clip", S)}, "true/false", "Crossfade to a clip (its Animator's Blend Time): \"Walk\". False: it has no such clip",
          withAnimator([](Call& c, Animator&) { return c.retBool(anim::play(*c.sys.scene, c.self, c.str(0))); }));
    E.add("blendToAnimation", {Param("clip", S), Param("seconds", F)}, "true/false", "Crossfade to a clip over this many seconds (0: cut to it)",
          withAnimator([](Call& c, Animator&) { return c.retBool(anim::play(*c.sys.scene, c.self, c.str(0), std::max(c.num(1), 0.0f))); }));
    E.add("stopAnimation", {}, "", "Freeze where it is (playAnimation starts again)", withAnimator([](Call& c, Animator&) { anim::stop(*c.sys.scene, c.self); return c.ok(); }));
    E.add("getAnimation", {}, "string", "The clip playing (\"\": none)", withAnimator([](Call& c, Animator&) {
              const SkinPose* p = c.reg().try_get<SkinPose>(c.self);
              return c.retString(p && !p->requested.empty() ? p->requested : p && p->now.clip ? p->now.clip->name : "");
          }));
    E.add("getAnimationTime", {}, "float", "Seconds into the clip", withAnimator([](Call& c, Animator&) {
              const SkinPose* p = c.reg().try_get<SkinPose>(c.self);
              return c.retFloat(p ? p->now.time : 0.0f);
          }));
    E.add("getAnimationSpeed", {}, "float", "1: as made, 0: frozen", withAnimator([](Call& c, Animator& a) { return c.retFloat(a.speed); }));
    E.add("setAnimationSpeed", {Param("speed", F)}, "", "", withAnimator([](Call& c, Animator& a) { a.speed = std::clamp(c.num(0), -10.0f, 10.0f); return c.ok(); }));
    E.add("getAnimationLoop", {}, "true/false", "Starts over at the end", withAnimator([](Call& c, Animator& a) { return c.retBool(a.loop); }));
    E.add("setAnimationLoop", {Param("loop", EType::Bool)}, "", "", withAnimator([](Call& c, Animator& a) { a.loop = c.args[0].B; return c.ok(); }));

    // ---- particles (a ParticleEmitter on this entity) ----
    const auto withEmitter = []<class F>(F) -> Fn { // F: a captureless lambda(Call&, ParticleEmitter&)
        return [](Call& c) { return c.emitter() ? F{}(c, *c.emitter()) : c.fail("This entity has no ParticleEmitter (add one in the inspector)"); };
    };
    E.add("burst", {}, "", "Fire its burst now (Burst Count particles), whatever its mode",
          withEmitter([](Call& c, ParticleEmitter& p) { particles::emit(c.reg(), c.self, p.burstCount); return c.ok(); }));
    E.add("emit", {Param("count", EType::Int)}, "", "Spawn this many particles now",
          withEmitter([](Call& c, ParticleEmitter&) { particles::emit(c.reg(), c.self, static_cast<int>(std::clamp<int64_t>(c.args[0].I, 0, 100000))); return c.ok(); }));
    E.add("resetParticles", {}, "", "Clear its particles and start over (its burst fires again)",
          withEmitter([](Call& c, ParticleEmitter&) { particles::reset(c.reg(), c.self); return c.ok(); }));
    E.add("getEmitting", {}, "true/false", "Spawning particles on its own (off: the living ones finish)",
          withEmitter([](Call& c, ParticleEmitter& p) { return c.retBool(p.playing); }));
    E.add("setEmitting", {Param("on", EType::Bool)}, "", "",
          withEmitter([](Call& c, ParticleEmitter& p) { p.playing = c.args[0].B; return c.ok(); }));
    E.add("getEmitRate", {}, "float", "Particles per second (Continuous)", withEmitter([](Call& c, ParticleEmitter& p) { return c.retFloat(p.rate); }));
    E.add("setEmitRate", {Param("perSecond", F)}, "", "",
          withEmitter([](Call& c, ParticleEmitter& p) { p.rate = std::clamp(c.num(0), 0.0f, 100000.0f); return c.ok(); }));
    E.add("getParticleSpeed", {}, "float", "How fast new particles fly, m/s", withEmitter([](Call& c, ParticleEmitter& p) { return c.retFloat(p.speed); }));
    E.add("setParticleSpeed", {Param("metersPerSecond", F)}, "", "",
          withEmitter([](Call& c, ParticleEmitter& p) { p.speed = std::max(c.num(0), 0.0f); return c.ok(); }));
    E.add("getParticleCount", {}, "int", "Particles alive now",
          withEmitter([](Call& c, ParticleEmitter&) {
              const auto* st = c.reg().try_get<ParticleState>(c.self);
              return c.retInt(st ? static_cast<int64_t>(st->count()) : 0);
          }));
    E.add("setParticleColors", {Param("start", EType::Color), Param("finish", EType::Color)}, "", "Color at birth and at death (new particles)",
          withEmitter([](Call& c, ParticleEmitter& p) { p.colorStart = c.color(0), p.colorEnd = c.color(1); return c.ok(); }));
    E.add("setParticleSize", {Param("start", F), Param("finish", F)}, "", "Size in meters at birth and at death",
          withEmitter([](Call& c, ParticleEmitter& p) { p.sizeStart = std::max(c.num(0), 0.0f), p.sizeEnd = std::max(c.num(1), 0.0f); return c.ok(); }));

    E.add("destroy", {}, "", "Remove from the scene at the end of this step",
          [](Call& c) { c.sys.toDestroy.push_back(c.self); return c.ok(); });

    // ---- input ----
    auto& I = inputClass;
    // Every query reads this tick's InputFrame of the player who owns the entity (me.player), so the same
    // script drives player one's character and player two's. Presses between ticks are never missed.
    I.add("down", {Param("action", S)}, "true/false", "Is a bound action held", [](Call& c) { return c.retBool(c.sys.input.down(c.str(0), c.player())); });
    I.add("pressed", {Param("action", S)}, "true/false", "Was it pressed since the last tick", [](Call& c) { return c.retBool(c.sys.input.pressed(c.str(0), c.player())); });
    I.add("released", {Param("action", S)}, "true/false", "Was it let go since the last tick", [](Call& c) { return c.retBool(c.sys.input.released(c.str(0), c.player())); });
    I.add("value", {Param("action", S)}, "float", "How hard an action is pushed, 0..1 (keys are 0 or 1; sticks and triggers in between)",
          [](Call& c) { return c.retFloat(c.sys.input.value(c.str(0), c.player())); });
    I.add("bind", {Param("action", S), Param("control", S)}, "", "Bind a control for this run: bind(\"jump\", \"space\"). Project Settings > Game > Input keeps bindings for good",
          [](Call& c) {
              const auto control = parseControl(c.str(1));
              if (!control) return c.fail("Unknown control '" + c.str(1) + "' - try a letter, a digit, space, shift, up/down/left/right, f1-f12, mouse1-5, pad_a, pad_lx- ...");
              c.sys.input.bind(c.str(0), *control);
              return c.ok();
          });
    I.add("axis", {Param("negative", S), Param("positive", S)}, "float",
          "-1..1 from two actions: input.axis(\"left\", \"right\") (analog with a stick)",
          [](Call& c) { return c.retFloat(c.sys.input.value(c.str(1), c.player()) - c.sys.input.value(c.str(0), c.player())); });
    I.add("getMouseDX", {}, "float", "Mouse movement right since the last tick, pixels",
          [](Call& c) { return c.retFloat(c.sys.input.step(c.player()).mouseDelta.x); });
    I.add("getMouseDY", {}, "float", "Mouse movement down since the last tick, pixels",
          [](Call& c) { return c.retFloat(c.sys.input.step(c.player()).mouseDelta.y); });
    I.add("getGamepads", {}, "int", "Gamepads plugged in", [](Call& c) { return c.retInt(c.sys.input.gamepadsConnected()); });
    I.add("lockMouse", {Param("on", EType::Bool)}, "", "Hide and capture the mouse for looking around (Esc in the editor frees it)",
          [](Call& c) {
              if (!IsWindowReady()) return c.ok(); // headless (tests, tools): no cursor to lock
              if (c.args[0].B) DisableCursor();
              else EnableCursor();
              return c.ok();
          });
    I.add("getMouseLocked", {}, "true/false", "", [](Call& c) { return c.retBool(IsWindowReady() && IsCursorHidden()); });
    I.add("key", {Param("control", S)}, "true/false", "Is a key or button held (no binding needed)",
          [](Call& c) {
              const auto control = parseControl(c.str(0));
              if (!control) return c.fail("Unknown control '" + c.str(0) + "'");
              return c.retBool(c.sys.input.down(*control, c.player()));
          });

    // ---- world ----
    auto& W = worldClass;
    // ---- players: who's playing (world) -- their controls are `input`, read by each entity's owner ----
    W.add("getPlayerCount", {}, "int", "How many local players are playing: 1..4", [](Call& c) { return c.retInt(c.sys.input.players()); });
    W.add("setPlayerCount", {Param("count", F)}, "", "Set the number of local players; gamepads are handed out automatically",
          [](Call& c) {
              c.sys.input.setPlayers(static_cast<int>(c.num(0)));
              return c.ok();
          });
    W.add("getPlayers", {}, "any", "Every playing player's character, in player order (foreach p in world.players; p.player is its number)",
          [](Call& c) {
              TArray<FSwagValue> characters;
              for (int n = 1; n <= c.sys.input.slots(); ++n)
                  if (const entt::entity e = !c.sys.input.playing(static_cast<PlayerId>(n - 1)) ? entt::null : c.sys.characterOf(static_cast<PlayerId>(n - 1)); e != entt::null)
                      characters.Add(c.sys.deviceValue(e));
              return c.retValue(SwagHeap::NewArray(std::move(characters)));
          });
    W.add("getJoined", {}, "int", "The player who just joined (in `when world.playerJoined`): 1..4",
          [](Call& c) { return c.retInt(c.sys.joined == kAnyPlayer ? 0 : c.sys.joined + 1); });
    W.add("isPlaying", {Param("number", F)}, "true/false", "Whether player n (1..4) is playing (joined and hasn't left)",
          [](Call& c) {
              const int n = static_cast<int>(c.num(0));
              return c.retBool(n >= 1 && n <= kMaxPlayers && c.sys.input.playing(static_cast<PlayerId>(n - 1)));
          });
    W.add("getMaxPlayers", {}, "int", "How many players can play at once (joining stops there)",
          [](Call& c) { return c.retInt(std::max(c.sys.input.joiningUpTo(), c.sys.input.players())); });
    W.add("player", {Param("number", F)}, "device", "Player n's character (1..4): the top-most entity they own, or null",
          [](Call& c) {
              const int n = static_cast<int>(c.num(0));
              return c.retDevice(n < 1 || n > kMaxPlayers ? entt::null : c.sys.characterOf(static_cast<PlayerId>(n - 1)));
          });
    W.add("find", {Param("id", S)}, "device", "The device with this id (from getId), or null",
          [](Call& c) {
              const auto id = EntityId::parse(c.str(0));
              return c.retDevice(id ? c.sys.scene->find(*id) : entt::null);
          });
    W.add("spawn", {Param("prefab", S)}, "device", "Create an entity from prefabs/<name>.prefab.json",
          [](Call& c) {
              const entt::entity e = c.sys.spawn(c.str(0), c.err);
              return e != entt::null && c.retDevice(e);
          });
    W.add("spawnAt", {Param("prefab", S), Param("x", F), Param("y", F), Param("z", F)}, "device", "Spawn at a position",
          [](Call& c) {
              const entt::entity e = c.sys.spawn(c.str(0), c.err);
              if (e == entt::null) return false;
              c.reg().get<TransformComponent>(e).position = c.vec(1);
              return c.retDevice(e);
          });
    W.add("effect", {Param("name", S), Param("x", F), Param("y", F), Param("z", F)}, "device",
          "Play a particle effect once at a position; it removes itself when done. A built-in one (Fire, Smoke, Sparks, Embers, Magic, Dust, "
          "Confetti, Explosion, Poof), a prefab with a ParticleEmitter, a particle system (\"effects/Boom.fx.json\": its emitters "
          "together, made in the Particle System editor) or a cloud effect (\"engine:effects/Dust.cloud.json\": billowing puffs; returns null)",
          [](Call& c) {
              auto& reg = c.reg();
              if (c.str(0).ends_with(Effect::kExtension)) {
                  auto fx = effects::get(c.sys.scene->assets(), c.str(0));
                  if (!fx) return c.fail("There's no particle system '" + c.str(0) + "'");
                  return c.retDevice(effects::play(*c.sys.scene, std::move(fx), c.vec(1)));
              }
              if (c.str(0).ends_with(CloudEffect::kExtension)) {
                  const auto cloud = clouds::get(c.sys.scene->assets(), c.str(0));
                  if (!cloud) return c.fail("There's no cloud effect '" + c.str(0) + "'");
                  c.sys.scene->puff(*cloud, c.vec(1));
                  return c.retDevice(entt::null);
              }
              entt::entity e = entt::null;
              if (const auto fx = particles::preset(c.str(0))) {
                  e = c.sys.scene->create(c.str(0));
                  reg.emplace<ParticleEmitter>(e, particles::oneShot(*fx));
              } else {
                  FString why;
                  e = c.sys.spawn(c.str(0), why);
                  if (e == entt::null) {
                      std::string names;
                      for (const std::string_view n : particles::presetNames()) names += (names.empty() ? "" : ", ") + std::string(n);
                      return c.fail("There's no effect called '" + c.str(0) + "': try " + names + ", or a prefab name");
                  }
                  for (const entt::entity x : hierarchy::subtree(reg, e))
                      if (auto* p = reg.try_get<ParticleEmitter>(x)) *p = particles::oneShot(*p);
              }
              reg.get<TransformComponent>(e).position = c.vec(1);
              return c.retDevice(e);
          });
    W.add("raycast", {Param("x", F), Param("y", F), Param("z", F), Param("dx", F), Param("dy", F), Param("dz", F)}, "device",
          "First thing along (x,y,z) + (dx,dy,dz), or null (skips the calling script's own entity). world.hitX/Y/Z give the point",
          [](Call& c) {
              const Vector3 o = c.vec(0), d = c.vec(3);
              const auto hit = c.sys.scene->physics().raycast({o.x, o.y, o.z}, {d.x, d.y, d.z}, entt::to_integral(c.sys.current));
              return c.retHit(hit, Vector3Length(d));
          });
    W.add("sphereCast", {Param("x", F), Param("y", F), Param("z", F), Param("radius", F), Param("dx", F), Param("dy", F), Param("dz", F)},
          "device", "Sweep a ball along (dx,dy,dz): the first thing it would touch, or null. Fills hitX/Y/Z like raycast",
          [](Call& c) {
              const Vector3 o = c.vec(0), d = c.vec(4);
              const auto hit = c.sys.scene->physics().sphereCast({o.x, o.y, o.z}, c.num(3), {d.x, d.y, d.z}, entt::to_integral(c.sys.current));
              return c.retHit(hit, Vector3Length(d));
          });
    W.add("overlap", {Param("x", F), Param("y", F), Param("z", F), Param("radius", F)}, "int",
          "How many things touch the ball at (x,y,z); world.overlapAt(i) gives each one (0 to count-1)",
          [](Call& c) {
              const Vector3 o = c.vec(0);
              c.sys.lastOverlap.clear();
              for (const uint32_t user : c.sys.scene->physics().overlapSphere({o.x, o.y, o.z}, c.num(3)))
                  if (const entt::entity e = c.sys.entityOf(user); e != entt::null) c.sys.lastOverlap.push_back(e);
              return c.retInt(static_cast<int64_t>(c.sys.lastOverlap.size()));
          });
    W.add("overlapAt", {Param("index", EType::Int)}, "device", "One result of the last world.overlap",
          [](Call& c) {
              const auto i = static_cast<size_t>(std::max<int64_t>(0, c.args[0].I));
              return c.retDevice(i < c.sys.lastOverlap.size() && c.reg().valid(c.sys.lastOverlap[i]) ? c.sys.lastOverlap[i] : entt::null);
          });
    W.add("explode", {Param("x", F), Param("y", F), Param("z", F), Param("radius", F), Param("energy", F)}, "int",
          "A blast: throws everything within radius away from (x,y,z) with its share of energy joules (all at the middle, none "
          "at the edge) and breaks what's breakable (Destructible). Returns how many things it pushed",
          [](Call& c) { return c.retInt(c.sys.scene->explode(c.vec(0), c.num(3), c.num(4))); });
    W.add("take", {Param("prefab", S), Param("x", F), Param("y", F), Param("z", F)}, "device",
          "Like spawnAt, but reuses one given back with me.recycle (bullets, coins, effects: no spawning cost)",
          [](Call& c) {
              const entt::entity e = c.sys.take(c.str(0), c.vec(1), c.err);
              return e != entt::null && c.retDevice(e);
          });
    W.add("getHitNormalX", {}, "float", "Surface direction at the last hit", [](Call& c) { return c.retFloat(c.sys.lastRay.normal.x); });
    W.add("getHitNormalY", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.normal.y); });
    W.add("getHitNormalZ", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.normal.z); });
    W.add("didHit", {}, "bool", "Did the last cast hit anything (the terrain too, which isn't an entity: the cast returns null)",
          [](Call& c) { return c.retBool(c.sys.lastRay.hit); });
    W.add("groundHeight", {Param("x", F), Param("z", F)}, "float", "Height of the ground (the terrain) at (x, z); 0 where there's none",
          [](Call& c) { return c.retFloat(c.sys.scene->groundHeight(c.num(0), c.num(1))); });
    W.add("getHitDistance", {}, "float", "How far along the last cast it hit", [](Call& c) { return c.retFloat(c.sys.lastRay.distance); });
    W.add("getHitX", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.point.x); });
    W.add("getHitY", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.point.y); });
    W.add("getHitZ", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.point.z); });
    W.add("getTimeOfDay", {}, "float", "Local time of day in hours (0..24), where the sun and moon are", [](Call& c) {
        return c.retFloat(static_cast<float>(std::fmod(c.sys.scene->world().sky.timeOfDay + c.sys.scene->skyClock() + 240.0, 24.0)));
    });
    W.add("setTimeOfDay", {Param("hours", F)}, "", "Move the sun and moon to this local time (0..24)", [](Call& c) {
        c.sys.scene->world().sky.timeOfDay = std::fmod(std::fmod(c.num(0), 24.0f) + 24.0f, 24.0f);
        c.sys.scene->setSkyClock(0.0);
        return c.ok();
    });
    W.add("getClouds", {}, "float", "Cloud cover: 0 clear .. 1 overcast (the volumetric layer's when they're on)", [](Call& c) {
        const WorldSettings& w = c.sys.scene->world();
        return c.retFloat(w.clouds.enabled ? w.clouds.layers[0].coverage : w.sky.cloudCover);
    });
    W.add("setClouds", {Param("cover", F)}, "", "The sky's cloud cover, painted and volumetric", [](Call& c) {
        WorldSettings& w = c.sys.scene->world();
        w.sky.cloudCover = w.clouds.layers[0].coverage = std::clamp(c.num(0), 0.0f, 1.0f);
        return c.ok();
    });
    W.add("getVolumetricClouds", {}, "true/false", "Are World Settings > Volumetric Clouds on", [](Call& c) { return c.retBool(c.sys.scene->world().clouds.enabled); });
    W.add("setVolumetricClouds", {Param("on", EType::Bool)}, "", "Turn the volumetric clouds (the layer and CloudBank entities) on or off", [](Call& c) {
        c.sys.scene->world().clouds.enabled = c.args[0].B;
        return c.ok();
    });
    W.add("getCloudDensity", {}, "float", "How opaque the volumetric clouds are inside", [](Call& c) { return c.retFloat(c.sys.scene->world().clouds.density); });
    W.add("setCloudDensity", {Param("density", F)}, "", "", [](Call& c) {
        c.sys.scene->world().clouds.density = std::clamp(c.num(0), 0.0f, 10.0f);
        return c.ok();
    });
    W.add("setWeather", {Param("on", EType::Bool)}, "", "World Settings > Weather on/off", [](Call& c) {
        c.sys.scene->world().weather.enabled = c.args[0].B;
        return c.ok();
    });
    W.add("getRain", {}, "float", "How hard it rains, 0..1", [](Call& c) { return c.retFloat(c.sys.scene->world().weather.rain); });
    W.add("setRain", {Param("amount", F)}, "", "", [](Call& c) {
        c.sys.scene->world().weather.rain = std::clamp(c.num(0), 0.0f, 1.0f);
        return c.ok();
    });
    W.add("getRainGravity", {}, "float", "How fast the rain falls: 1 real (~9 m/s)", [](Call& c) { return c.retFloat(c.sys.scene->world().weather.gravity); });
    W.add("setRainGravity", {Param("gravity", F)}, "", "", [](Call& c) {
        c.sys.scene->world().weather.gravity = std::clamp(c.num(0), 0.05f, 5.0f);
        return c.ok();
    });
    W.add("getSnow", {}, "float", "How hard it snows, 0..1", [](Call& c) { return c.retFloat(c.sys.scene->world().weather.snow); });
    W.add("setSnow", {Param("amount", F)}, "", "", [](Call& c) {
        c.sys.scene->world().weather.snow = std::clamp(c.num(0), 0.0f, 1.0f);
        return c.ok();
    });
    W.add("getSnowCover", {}, "float", "How much snow lies on the ground, 0..1", [](Call& c) { return c.retFloat(c.sys.scene->world().weather.snowCover); });
    W.add("setSnowCover", {Param("amount", F)}, "", "Pile it up while it snows, melt it after", [](Call& c) {
        c.sys.scene->world().weather.snowCover = std::clamp(c.num(0), 0.0f, 1.0f);
        return c.ok();
    });
    W.add("getWetness", {}, "float", "How wet surfaces are, 0..1", [](Call& c) { return c.retFloat(c.sys.scene->world().weather.wetness); });
    W.add("setWetness", {Param("amount", F)}, "", "", [](Call& c) {
        c.sys.scene->world().weather.wetness = std::clamp(c.num(0), 0.0f, 1.0f);
        return c.ok();
    });
    W.add("getFog", {}, "float", "Fog density (0: none)", [](Call& c) { return c.retFloat(c.sys.scene->world().environment.fogDensity); });
    W.add("setFog", {Param("density", F)}, "", "", [](Call& c) {
        c.sys.scene->world().environment.fogDensity = std::clamp(c.num(0), 0.0f, 1.0f);
        return c.ok();
    });
    W.add("getTime", {}, "float", "Seconds since Play", [](Call& c) { return c.retFloat(static_cast<float>(c.sys.time)); });

    // ---- audio: clips by name (no extension: .qoa, .ogg, .wav, .mp3, .flac, first found) ----
    auto& A = audioClass;
    const auto N = EType::Int;
    static constexpr auto play = [](Call& c, int file, SoundParams p, entt::entity follow = entt::null) {
        if (follow != entt::null) p.at = hierarchy::worldPose(c.reg(), follow).position;
        const SoundId id = c.sys.audio.play(c.sys.sound(c.str(file)), p);
        if (id && follow != entt::null) c.sys.followers.emplace_back(id, follow);
        return c.retInt(id);
    };
    static constexpr auto looped = [] { SoundParams p; p.loop = true; return p; };
    static constexpr auto at = [](Vector3 v) { SoundParams p; p.at = v; return p; };
    A.add("play", {Param("file", S)}, "int", "Play a clip from assets/audio, the same for everyone (UI, stingers). Returns the sound",
          [](Call& c) { return play(c, 0, {}); });
    A.add("playAt", {Param("file", S), Param("x", F), Param("y", F), Param("z", F)}, "int",
          "Play a clip at a point: heard from there by the nearest player (split screen: each view listens)",
          [](Call& c) { return play(c, 0, at(c.vec(1))); });
    A.add("playOn", {Param("file", S), Param("thing", D)}, "int", "Play a clip that moves with thing (a voice, a passing car)",
          [](Call& c) { return c.entity(1) == entt::null ? c.retInt(0) : play(c, 0, {}, c.entity(1)); });
    A.add("loop", {Param("file", S)}, "int", "Play a clip over and over until audio.stop (ambience, a hum)",
          [](Call& c) { return play(c, 0, looped()); });
    A.add("loopOn", {Param("file", S), Param("thing", D)}, "int", "Loop a clip that moves with thing (an engine, a fire); stops when thing goes",
          [](Call& c) { return c.entity(1) == entt::null ? c.retInt(0) : play(c, 0, looped(), c.entity(1)); });
    A.add("stop", {Param("sound", N)}, "", "Stop a sound now", [](Call& c) { c.sys.audio.stop(static_cast<SoundId>(c.args[0].I)); return c.ok(); });
    A.add("fadeOut", {Param("sound", N), Param("seconds", F)}, "", "Fade a sound out, then stop it",
          [](Call& c) { c.sys.audio.stop(static_cast<SoundId>(c.args[0].I), c.num(1)); return c.ok(); });
    A.add("isPlaying", {Param("sound", N)}, "true/false", "Still playing (false once it ends or is stopped)",
          [](Call& c) { return c.retBool(c.sys.audio.playing(static_cast<SoundId>(c.args[0].I))); });
    A.add("setVolume", {Param("sound", N), Param("volume", F)}, "", "0 silent, 1 as recorded (more is louder)",
          [](Call& c) { c.sys.audio.setVolume(static_cast<SoundId>(c.args[0].I), std::max(c.num(1), 0.0f)); return c.ok(); });
    A.add("setPitch", {Param("sound", N), Param("pitch", F)}, "", "Playback speed: 2 = an octave up. A little random pitch keeps repeats fresh",
          [](Call& c) { c.sys.audio.setPitch(static_cast<SoundId>(c.args[0].I), std::max(c.num(1), 0.01f)); return c.ok(); });
    A.add("setPan", {Param("sound", N), Param("pan", F)}, "", "-1 left .. 1 right (sounds not in the world)",
          [](Call& c) { c.sys.audio.setPan(static_cast<SoundId>(c.args[0].I), std::clamp(c.num(1), -1.0f, 1.0f)); return c.ok(); });
    A.add("music", {Param("file", S), Param("fade", F)}, "", "Play a music track (streamed, looping), crossfading from the last over fade seconds",
          [](Call& c) { c.sys.audio.playMusic(c.sys.sound(c.str(0)), c.num(1)); return c.ok(); });
    A.add("stopMusic", {Param("fade", F)}, "", "Fade the music out over fade seconds (0: now)",
          [](Call& c) { c.sys.audio.stopMusic(c.num(0)); return c.ok(); });
    A.add("preload", {Param("file", S)}, "", "Load a clip now so its first play doesn't hitch",
          [](Call& c) { c.sys.audio.preload(c.sys.sound(c.str(0))); return c.ok(); });
    A.add("setMasterVolume", {Param("volume", F)}, "", "Everything's volume, 0 to 1",
          [](Call& c) { c.sys.audio.setMasterVolume(std::clamp(c.num(0), 0.0f, 1.0f)); return c.ok(); });

    // ---- math: what Swag's builtins don't have (angles in radians; rad/deg convert) ----
    auto& M = mathClass;
    const auto X = SwagBindings::Param("x", F);
    M.add("sin", {X}, "float", "Sine of an angle in radians", [](Call& c) { return c.retFloat(std::sin(c.num(0))); });
    M.add("cos", {X}, "float", "Cosine of an angle in radians", [](Call& c) { return c.retFloat(std::cos(c.num(0))); });
    M.add("tan", {X}, "float", "Tangent of an angle in radians", [](Call& c) { return c.retFloat(std::tan(c.num(0))); });
    M.add("asin", {X}, "float", "Angle (radians) whose sine is x", [](Call& c) { return c.retFloat(std::asin(std::clamp(c.num(0), -1.0f, 1.0f))); });
    M.add("acos", {X}, "float", "Angle (radians) whose cosine is x", [](Call& c) { return c.retFloat(std::acos(std::clamp(c.num(0), -1.0f, 1.0f))); });
    M.add("rad", {X}, "float", "Degrees -> radians", [](Call& c) { return c.retFloat(c.num(0) * DEG2RAD); });
    M.add("deg", {X}, "float", "Radians -> degrees", [](Call& c) { return c.retFloat(c.num(0) * RAD2DEG); });
    M.add("sign", {X}, "float", "-1, 0 or 1", [](Call& c) { return c.retFloat(static_cast<float>((c.num(0) > 0) - (c.num(0) < 0))); });
    M.add("atan2", {Param("y", F), Param("x", F)}, "float", "Angle (radians) of the direction (x, y)",
          [](Call& c) { return c.retFloat(std::atan2(c.num(0), c.num(1))); });
    M.add("getPi", {}, "float", "3.14159...", [](Call& c) { return c.retFloat(PI); });
    M.add("seed", {Param("n", EType::Int)}, "", "Make math.rand repeat the same sequence (same seed, same level)",
          [](Call& c) { c.sys.rng.seed(static_cast<uint64_t>(c.args[0].I)); return c.ok(); });
    M.add("rand", {Param("min", F), Param("max", F)}, "float", "Seeded random number between min and max",
          [](Call& c) { return c.retFloat(c.num(0) + (c.num(1) - c.num(0)) * c.sys.rng.unit()); });
    M.add("randInt", {Param("min", EType::Int), Param("max", EType::Int)}, "int", "Seeded random whole number, min to max inclusive",
          [](Call& c) {
              const int64_t lo = std::min(c.args[0].I, c.args[1].I), hi = std::max(c.args[0].I, c.args[1].I);
              return c.retInt(lo + static_cast<int64_t>(c.sys.rng.next() % static_cast<uint64_t>(hi - lo + 1)));
          });
    M.add("noise", {Param("x", F), Param("y", F)}, "float", "Smooth noise, -1 to 1 (terrain, wobble, flicker)",
          [](Call& c) { return c.retFloat(noise::perlin(c.num(0), c.num(1), 0.37f)); });
    M.add("noise3", {Param("x", F), Param("y", F), Param("z", F)}, "float", "3D smooth noise, -1 to 1",
          [](Call& c) { return c.retFloat(noise::perlin(c.num(0), c.num(1), c.num(2))); });

    // ---- hud: draw on screen. Immediate mode: draw every tick what should show (pixels, top-left) ----
    const auto C = EType::Color;
    auto& H = hudClass;
    H.add("text", {Param("text", S), Param("x", F), Param("y", F), Param("size", F), Param("color", C)}, "", "Text on screen this tick",
          [](Call& c) {
              c.sys.hudBuild.push_back({HudCommand::Kind::Text, c.num(1), c.num(2), 0, 0, c.num(3), 0, c.color(4), c.str(0), c.hudPlayer()});
              return c.ok();
          });
    H.add("rect", {Param("x", F), Param("y", F), Param("w", F), Param("h", F), Param("color", C)}, "", "Filled box on screen this tick",
          [](Call& c) {
              c.sys.hudBuild.push_back({HudCommand::Kind::Rect, c.num(0), c.num(1), c.num(2), c.num(3), 0, 0, c.color(4), {}, c.hudPlayer()});
              return c.ok();
          });
    H.add("bar", {Param("x", F), Param("y", F), Param("w", F), Param("h", F), Param("fraction", F), Param("color", C)}, "",
          "Health/progress bar, fraction 0 to 1",
          [](Call& c) {
              c.sys.hudBuild.push_back({HudCommand::Kind::Bar, c.num(0), c.num(1), c.num(2), c.num(3), 0, c.num(4), c.color(5), {}, c.hudPlayer()});
              return c.ok();
          });
    H.add("getWidth", {}, "float", "Width of where this script's HUD goes: its player's view (split screen), else the screen",
          [](Call& c) { return c.retFloat(static_cast<float>(c.sys.hudSize(c.hudPlayer())[0])); });
    H.add("getHeight", {}, "float", "Height of the same", [](Call& c) { return c.retFloat(static_cast<float>(c.sys.hudSize(c.hudPlayer())[1])); });
    H.add("getPlayer", {}, "int", "Whose view hud calls draw in: 1..4, or 0 for the whole screen", [](Call& c) {
        const PlayerId p = c.hudPlayer();
        return c.retInt(p == kAnyPlayer ? 0 : p + 1);
    });
    H.add("setPlayer", {Param("player", F)}, "",
          "Draw the following hud calls (this tick) in player 1..4's view, or 0: across the whole screen. Each tick starts in the script's own",
          [](Call& c) {
              const int p = static_cast<int>(c.num(0));
              if (p < 0 || p > kMaxPlayers) return c.fail("hud.player is 0 (the whole screen) or 1 to " + std::to_string(kMaxPlayers));
              c.sys.hudTarget = p == 0 ? kAnyPlayer : static_cast<PlayerId>(p - 1);
              return c.ok();
          });

    // ---- save: values that outlive the game (high score, unlocked levels, settings) ----
    const auto Any = EType::Null;
    auto& V = saveClass;
    V.add("set", {Param("key", S), Param("value", Any)}, "", "Remember a bool, number, text, color, or an array or map of those, under a name",
          [](Call& c) {
              std::string err;
              auto j = toSaveJson(c.args[1], err);
              if (!j) return c.fail(err);
              c.sys.loadSave();
              c.sys.saveData[c.str(0)] = std::move(*j);
              c.sys.saveDirty = true;
              return c.ok();
          });
    V.add("get", {Param("key", S), Param("default", Any)}, "any", "The value saved under a name, or the default",
          [](Call& c) {
              c.sys.loadSave();
              const auto it = c.sys.saveData.find(c.str(0));
              return c.retValue(it == c.sys.saveData.end() ? c.args[1] : fromSaveJson(it->second));
          });
    V.add("has", {Param("key", S)}, "true/false", "", [](Call& c) { c.sys.loadSave(); return c.retBool(c.sys.saveData.contains(c.str(0))); });
    V.add("remove", {Param("key", S)}, "", "", [](Call& c) { c.sys.loadSave(); c.sys.saveDirty |= c.sys.saveData.erase(c.str(0)) > 0; return c.ok(); });
    V.add("clear", {}, "", "Forget everything saved", [](Call& c) { c.sys.loadSave(); c.sys.saveData.clear(); c.sys.saveDirty = true; return c.ok(); });
    V.add("write", {}, "true/false", "Write to disk now (also happens when the game stops)", [](Call& c) { return c.retBool(c.sys.writeSave()); });

    // ---- time ----
    auto& T = timeClass;
    T.add("getDelta", {}, "float", "Seconds this tick covers (same as deltaTime)", [](Call& c) { return c.retFloat(c.sys.tickDt); });
    T.add("getNow", {}, "float", "Game seconds since Play (slows down with time.scale)", [](Call& c) { return c.retFloat(static_cast<float>(c.sys.time)); });
    T.add("getReal", {}, "float", "Real seconds since Play (ignores time.scale)", [](Call& c) { return c.retFloat(static_cast<float>(GetTime() - c.sys.realStart)); });
    T.add("getTicks", {}, "int", "Script ticks since Play", [](Call& c) { return c.retInt(static_cast<int64_t>(c.sys.ticks)); });
    T.add("getScale", {}, "float", "Simulation speed: 1 normal, 0.25 slow motion, 0 frozen, 2 double",
          [](Call& c) { return c.retFloat(c.sys.scene->timeScale()); });
    T.add("setScale", {Param("scale", F)}, "", "", [](Call& c) { c.sys.scene->setTimeScale(std::clamp(c.num(0), 0.0f, 10.0f)); return c.ok(); });
    T.add("getFps", {}, "float", "Frames drawn per second", [](Call& c) { return c.retFloat(static_cast<float>(GetFPS())); });

    // ---- debug: shapes in the world, shown by the debug overlay (Shift+F2) and the editor. Immediate
    // mode like hud: each lasts one tick unless debug.duration says otherwise. Builds without dev
    // tools (release) accept every call and draw nothing.
    auto& Dbg = debugClass;
    static constexpr auto draw = [](Call& c, auto&& fn) { // static: callbacks are plain function pointers
        c.sys.debugStyle.channel = c.sys.debugChannel;
        fn(c.sys.scene->debug(), c.sys.debugStyle);
        return c.ok();
    };
    Dbg.add("line", {Param("x1", F), Param("y1", F), Param("z1", F), Param("x2", F), Param("y2", F), Param("z2", F), Param("color", C)}, "",
          "A line between two points", [](Call& c) {
              return draw(c, [&](DebugDraw& d, DebugStyle s) { s.color = c.color(6), d.line(c.vec(0), c.vec(3), s); });
          });
    Dbg.add("arrow", {Param("x1", F), Param("y1", F), Param("z1", F), Param("x2", F), Param("y2", F), Param("z2", F), Param("color", C)}, "",
          "An arrow from the first point to the second (a direction, a velocity)", [](Call& c) {
              return draw(c, [&](DebugDraw& d, DebugStyle s) { s.color = c.color(6), d.arrow(c.vec(0), c.vec(3), s); });
          });
    Dbg.add("sphere", {Param("x", F), Param("y", F), Param("z", F), Param("radius", F), Param("color", C)}, "", "A wire sphere (a range, a radius)",
          [](Call& c) { return draw(c, [&](DebugDraw& d, DebugStyle s) { s.color = c.color(4), d.sphere(c.vec(0), c.num(3), s); }); });
    Dbg.add("box", {Param("x", F), Param("y", F), Param("z", F), Param("halfX", F), Param("halfY", F), Param("halfZ", F), Param("color", C)}, "",
          "A wire box: centre and half sizes", [](Call& c) {
              return draw(c, [&](DebugDraw& d, DebugStyle s) { s.color = c.color(6), d.box(c.vec(0), c.vec(3), s); });
          });
    Dbg.add("point", {Param("x", F), Param("y", F), Param("z", F), Param("color", C)}, "", "A small cross at a point",
          [](Call& c) { return draw(c, [&](DebugDraw& d, DebugStyle s) { s.color = c.color(3), d.point(c.vec(0), s); }); });
    Dbg.add("text", {Param("text", S), Param("x", F), Param("y", F), Param("z", F), Param("color", C)}, "",
          "A label at a point in the world, facing the camera (\"hp {hp}\")",
          [](Call& c) { return draw(c, [&](DebugDraw& d, DebugStyle s) { s.color = c.color(4), d.text(c.vec(1), c.str(0), s); }); });
    Dbg.add("getDuration", {}, "float", "Seconds the following debug shapes stay (this tick): 0 = one tick, draw them every tick",
          [](Call& c) { return c.retFloat(c.sys.debugStyle.duration); });
    Dbg.add("setDuration", {Param("seconds", F)}, "", "", [](Call& c) { c.sys.debugStyle.duration = std::max(c.num(0), 0.0f); return c.ok(); });
    Dbg.add("getChannel", {}, "text", "Channel of the following debug shapes (this tick): show or hide each in the editor's Show menu",
          [](Call& c) { return c.retString(c.sys.debugChannel); });
    Dbg.add("setChannel", {Param("name", S)}, "", "", [](Call& c) { c.sys.debugChannel = c.str(0); return c.ok(); });
    Dbg.add("getOnTop", {}, "true/false", "Draw the following debug shapes over everything (this tick); else walls hide them",
          [](Call& c) { return c.retBool(c.sys.debugStyle.onTop); });
    Dbg.add("setOnTop", {Param("on", EType::Bool)}, "", "", [](Call& c) { c.sys.debugStyle.onTop = c.args[0].B; return c.ok(); });
    Dbg.add("getAvailable", {}, "true/false", "Whether this build draws debug shapes (false in release builds): skip costly debug work when not",
          [](Call& c) { return c.retBool(DebugDraw::kEnabled); });

    globals = {{"input", &inputClass}, {"world", &worldClass}, {"audio", &audioClass}, {"math", &mathClass},
               {"hud", &hudClass},     {"save", &saveClass},   {"time", &timeClass}, {"debug", &debugClass}};
}

bool ScriptSystem::Impl::CallMethod(FName device, FName method, Args args, FSwagValue& out, FString& err) {
    if (const CommandClass* c = commandDevice(lower(device.S))) return callCommand(*c, method, args, out, err);
    const DeviceClass* cls = globalClass(lower(device.S));
    if (!cls) return err = FString::Printf("There's no device called '%s'", device.S.c_str()), false;
    return callClass(*cls, entt::null, device.S, method, args, out, err);
}

/// door.open(me): a function of the script running on it (its type's), else one every entity has.
bool ScriptSystem::Impl::CallHandle(uint64 handle, FName method, Args args, FSwagValue& out, FString& err) {
    const entt::entity e = entityOfHandle(handle);
    if (e == entt::null) return err = "That entity isn't in the scene (it was destroyed, or its part of the world isn't loaded)", false;
    auto& reg = scene->registry();
    const Script* script = reg.try_get<Script>(e);
    if (Runner* r = script && running && !reg.all_of<Inactive>(e) ? ensureRunner(e, *script) : nullptr) {
        const FSwagProgram& program = r->vm->GetProgram();
        FName fn = method;
        if (program.FindExport(fn) == INDEX_NONE && args.IsEmpty()) fn = FName(("get" + method.S).c_str()); // door.isOpen -> getIsOpen()
        if (program.FindExport(fn) != INDEX_NONE) {
            // It runs as itself: its prints and errors are its file's, its input and hud its player's.
            const std::string* file = currentFile;
            const entt::entity caller = current;
            currentFile = &r->path;
            current = e;
            FSwagRunner& vm = *r->vm; // the map may grow meanwhile (a spawn's runner); the runner itself stays put
            const bool ok = vm.Call(fn, args, out, err, *this);
            currentFile = file;
            current = caller;
            if (!ok) err = FString(err.S + " (" + r->path.substr(1) + ")");
            return ok;
        }
    }
    const Tag* tag = reg.try_get<Tag>(e);
    return callClass(entityClass, e, tag ? tag->name : std::string("this entity"), method, args, out, err);
}

// ---------------------------------------------------------------------------------------------
ScriptSystem::ScriptSystem(const fs::path& assetRoot, Input& input, AudioEngine& audio)
    : impl_(std::make_unique<Impl>(assetRoot, input, audio)) {
    impl_->owner = this;
}

ScriptSystem::~ScriptSystem() { stop(); }

void ScriptSystem::start(Scene& scene) {
    stop();
    Impl& s = *impl_;
    s.scene = &scene;
    s.time = 0.0;
    s.ticks = 0;
    s.realStart = GetTime();
    s.programs.clear(); // recompile: scripts may have changed
    s.prefabCache.clear();
    s.forgetTypes();
    s.running = true;
    s.syncRunners();
    s.refreshContactEvents(true);
    s.report(ScriptMessage::Kind::Info, "Started " + std::to_string(s.runners.size()) + " script(s)", 0);
}

void ScriptSystem::stop() {
    Impl& s = *impl_;
    if (!s.running) return;
    s.runners.clear();
    s.lastHit.clear();
    s.toDestroy.clear();
    s.toRecycle.clear();
    s.pendingEvents.clear();
    s.collectedStep = ~0ull;
    s.pools.clear();
    s.lastOverlap.clear();
    s.hudBuild.clear();
    s.hudShown.clear();
    s.followers.clear();
    s.audio.stopAll(0.1f); // Play's sounds end with it
    s.audio.stopMusic(0.5f);
    if (s.saveDirty) s.writeSave();
    for (const entt::entity e : s.contactListeners)
        if (s.scene->registry().valid(e)) s.scene->registry().remove<ContactEvents>(e);
    s.contactListeners.clear();
    s.listenersDirty = true;
    s.scene = nullptr;
    s.running = false;
}

bool ScriptSystem::running() const noexcept { return impl_->running; }

void ScriptSystem::collectPhysicsEvents() {
    if (impl_->running) impl_->collectPhysicsEvents();
}

std::span<const HudCommand> ScriptSystem::hud() const noexcept { return impl_->hudShown; }

namespace {
/// A C++ value as the Swag value of its own type (entities as handle devices).
FSwagValue swagOf(const ScriptValue& v) {
    return std::visit([](const auto& x) -> FSwagValue {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, bool>) return FSwagValue::MakeBool(x);
        else if constexpr (std::is_same_v<T, int64_t>) return FSwagValue::MakeInt(x);
        else if constexpr (std::is_same_v<T, double>) return FSwagValue::MakeFloat(x);
        else if constexpr (std::is_same_v<T, std::string>) return FSwagValue::MakeString(FString(x));
        else if constexpr (std::is_same_v<T, Color>) return FSwagValue::MakeColor(x.r, x.g, x.b, x.a);
        else return x ? FSwagValue::MakeHandle(x.id.value) : FSwagValue();
    }, v);
}
ScriptValue valueOf(const FSwagValue& v) {
    if (v.Type == FSwagValue::EType::Device && v.Aux == 1) return EntityRef{EntityId{v.Bits}};
    return fromSwag(v);
}
} // namespace

void ScriptSystem::entityEvent(entt::entity e, std::string_view event, std::span<const ScriptValue> values) {
    Impl& s = *impl_;
    if (!s.running || !s.scene->registry().valid(e)) return;
    TArray<FSwagValue> args;
    for (const ScriptValue& v : values) args.Add(swagOf(v));
    s.dispatch(s.deviceValue(e), FName(std::string(event).c_str()), Args(args.GetData(), args.Num())); // when me.<event>
}

ScriptCallResult ScriptSystem::call(entt::entity e, std::string_view function, std::span<const ScriptValue> args) {
    Impl& s = *impl_;
    ScriptCallResult r;
    if (!s.running || !s.scene->registry().valid(e)) return r;
    auto& reg = s.scene->registry();
    const Script* script = reg.try_get<Script>(e);
    Impl::Runner* runner = script && !reg.all_of<Inactive>(e) ? s.ensureRunner(e, *script) : nullptr;
    if (!runner || !runner->vm) return r;
    const FName fn(std::string(function).c_str());
    const FSwagProgram& program = runner->vm->GetProgram();
    const int32 index = program.FindExport(fn);
    if (index == INDEX_NONE) return r;
    r.found = true;
    const FSwagFunction& f = program.Functions[index];
    TArray<FSwagValue> in;
    for (size_t i = 0; i < args.size() && static_cast<int32>(i) < f.Arity; ++i) in.Add(swagOf(args[i]));
    if (in.Num() < f.Required) {
        r.error = std::string(function) + " takes " + std::to_string(f.Required) + " values here; give it at most " + std::to_string(args.size());
        return r;
    }
    FSwagValue out;
    FString err;
    const std::string* file = s.currentFile;
    const entt::entity caller = s.current;
    s.currentFile = &runner->path, s.current = e;
    r.ok = runner->vm->Call(fn, Args(in.GetData(), in.Num()), out, err, s);
    s.currentFile = file, s.current = caller;
    if (r.ok) r.value = valueOf(out);
    else r.error = err.S + " (" + runner->path.substr(1) + ")", s.report(ScriptMessage::Kind::Error, r.error, 0);
    return r;
}

std::vector<std::string> ScriptSystem::functions(const std::string& path) {
    (void)args(path); // compiles and caches both
    const auto game = impl_->gamePath(path);
    const auto it = game ? impl_->argCache.find(*game) : impl_->argCache.end();
    return it == impl_->argCache.end() ? std::vector<std::string>{} : it->second.functions;
}

void ScriptSystem::setInteractions(Interactions* interactions) noexcept { impl_->interactions = interactions; }

void ScriptSystem::playerJoined(PlayerId player) {
    Impl& s = *impl_;
    if (!s.running) return;
    s.syncRunners(); // the joining player's character (just spawned) hears it too
    s.joined = player;
    const FSwagValue number = FSwagValue::MakeInt(player + 1);
    s.dispatch(FSwagValue::MakeDevice(FName("world")), FName("playerJoined"), Args(&number, 1)); // when world.playerJoined(n)
}

void ScriptSystem::playerLeft(PlayerId player) {
    Impl& s = *impl_;
    if (!s.running) return;
    const FSwagValue number = FSwagValue::MakeInt(player + 1);
    s.dispatch(FSwagValue::MakeDevice(FName("world")), FName("playerLeft"), Args(&number, 1)); // when world.playerLeft(n)
}

void ScriptSystem::setViewSize(PlayerId player, int width, int height) noexcept {
    if (player < kMaxPlayers) impl_->viewSize[player] = {width, height};
}

void ScriptSystem::setScreenSize(int width, int height) noexcept {
    impl_->viewSize = {}; // one view: every HUD gets the whole picture
    impl_->screenW = width;
    impl_->screenH = height;
}

void ScriptSystem::setSavePath(fs::path file) {
    Impl& s = *impl_;
    if (s.saveDirty) s.writeSave();
    s.savePath = std::move(file);
    s.saveData.clear();
    s.saveLoaded = s.saveDirty = false;
}

void ScriptSystem::setAssetRoot(const fs::path& assetRoot) {
    stop();
    Impl& s = *impl_;
    s.files.setRoot(assetRoot / "scripts");
    s.prefabRoot = assetRoot / "prefabs";
    s.audioRoot = assetRoot / "audio";
    s.soundPaths.clear();
    s.savePath = assetRoot.parent_path() / ".engine" / "save.json";
    s.saveData.clear();
    s.saveLoaded = false;
    s.programs.clear();
    s.prefabCache.clear();
    s.forgetTypes();
    s.argCache.clear();
    s.commands.clear();
    clearMessages();
}

void ScriptSystem::fixedUpdate(float dt) { // the caller has called Input::beginStep() for this tick
    Impl& s = *impl_;
    if (!s.running) return;
    ENG_PROFILE("Scripts");
    s.time += dt;
    s.instructions = 0;

    s.syncRunners();       // new Script components and spawned entities start here (and hear this step's events)
    s.emitPhysicsEvents(); // from the physics step that just ran
    s.refreshContactEvents(false);

    s.hudBuild.clear();
    s.tickDt = dt;
    ++s.ticks;
    s.scene->registry().clear<HeldForce>(); // forces are re-asked each tick (scripts push every tick they want it)
    const auto& reg = s.scene->registry();
    if (s.listenersDirty) s.rebuildListeners();
    const std::vector<entt::entity> order = s.order; // a copy: calls may make runners (a spawn's) as it goes
    for (const entt::entity e : order) {
        const auto it = s.runners.find(e);
        if (it == s.runners.end()) continue;
        Impl::Runner& r = it->second;
        if (r.vm->HasFailed() || reg.all_of<Inactive>(e)) continue; // switched off: paused
        s.currentFile = &r.path;
        s.current = e;
        s.hudTarget.reset(); // hud.player lasts for one script's tick
        s.debugStyle = {};   // so do debug.duration, channel and onTop
        s.debugChannel.clear();
        ENG_PROFILE_DYNAMIC(r.path); // per script file, summed over its entities
        r.vm->Tick(dt, kBudgetPerStep, s);
        s.instructions += static_cast<uint32_t>(r.vm->InstructionsLastTick());
    }
    ENG_PROFILE_COUNT("Script instructions", s.instructions);
    ENG_PROFILE_COUNT("Scripts running", s.runners.size());
    s.current = entt::null;
    s.currentFile = nullptr;
    s.hudShown.swap(s.hudBuild); // what shows until the next step
    for (const entt::entity e : particles::finished(s.scene->registry())) s.toDestroy.push_back(e); // one-shot effects that played out
    s.flushDestroyed();
    if (!s.followers.empty()) s.moveFollowers();
}

CommandOutcome ScriptSystem::runCommand(Scene& scene, std::string_view source, std::span<const CommandDevice> devices) {
    Impl& s = *impl_;
    CommandOutcome out;
    if (s.running && s.scene != &scene) {
        out.messages.push_back({ScriptMessage::Kind::Error, "Scripts are running for another scene", "/(command)", 0});
        return out;
    }
    static const std::string kFile = "/(command)";
    Scene* const prevScene = s.scene;
    const std::string* const prevFile = s.currentFile;
    const entt::entity prevCurrent = s.current;
    s.scene = &scene;
    s.currentFile = &kFile;
    s.current = entt::null;
    s.capture = &out.messages;
    s.setCommandDevices(devices);
    const Impl::CompiledCommand& c = s.compileCommand(source);
    for (const FSwagDiagnostic& d : c.diagnostics)
        s.report(d.IsError() ? ScriptMessage::Kind::Error : ScriptMessage::Kind::Warning, d.Message.S, d.Span.Line);
    if (c.program.IsValid()) {
        FSwagRunner vm(c.program.ToSharedRef(), FSwagRunnerLimits(), FSwagRunInputs());
        vm.Tick(0.0, 1'000'000, s); // one go: a command doesn't wait
        out.ok = !vm.HasFailed();
        if (!s.running) s.flushDestroyed();
    }
    out.ok = out.ok && std::ranges::none_of(out.messages, [](const ScriptMessage& m) { return m.kind == ScriptMessage::Kind::Error; });
    s.commandDevices.clear();
    s.capture = nullptr;
    s.current = prevCurrent;
    s.currentFile = prevFile;
    s.scene = prevScene;
    return out;
}

std::vector<ScriptMessage> ScriptSystem::checkCommand(std::string_view source, std::span<const CommandDevice> devices) {
    Impl& s = *impl_;
    s.setCommandDevices(devices);
    std::vector<ScriptMessage> out;
    for (const FSwagDiagnostic& d : s.compileCommand(source).diagnostics)
        out.push_back({d.IsError() ? ScriptMessage::Kind::Error : ScriptMessage::Kind::Warning, d.Message.S, "/(command)", d.Span.Line});
    s.commandDevices.clear();
    return out;
}

void ScriptSystem::validate(const Scene& scene) {
    Impl& s = *impl_;
    if (s.running) return;
    s.forgetTypes();
    s.programs.clear();
    for (auto [e, script] : scene.registry().view<const Script>().each()) {
        if (script.path.empty()) continue;
        if (const auto path = s.gamePath(script.path); path && !s.programs.contains(*path)) s.compile(*path);
    }
}

namespace {

/// The declared name in an outline label: "void blink(int times)" -> blink, "arg int x" -> x.
std::string declaredName(const FSwagSymbol& s) {
    std::string label = s.Label.S;
    if (const size_t paren = label.find('('); paren != std::string::npos) label.resize(paren);
    while (!label.empty() && label.back() == ' ') label.pop_back();
    const size_t space = label.find_last_of(' ');
    return space == std::string::npos ? label : label.substr(space + 1);
}

std::string folderOf(const std::string& gamePath) {
    const size_t slash = gamePath.find_last_of('/');
    return slash == std::string::npos ? std::string{} : gamePath.substr(0, slash);
}

} // namespace

std::optional<ScriptLocation> ScriptSystem::findDefinition(const std::string& raw, std::string_view source, const std::string& word) {
    Impl& s = *impl_;
    if (word.empty()) return std::nullopt;
    FString start;
    if (!SwagPath::Normalize(view(raw), start)) return std::nullopt;

    // Depth-first through this file and what it imports; each library once.
    std::vector<std::string> seen;
    std::function<std::optional<ScriptLocation>(const std::string&, const std::string&, int)> search =
        [&](const std::string& gamePath, const std::string& text, int depth) -> std::optional<ScriptLocation> {
        seen.push_back(gamePath);
        fs::path real;
        s.files.resolve(view(gamePath), real);
        TArray<FSwagDiagnostic> diags;
        const FSwagAst ast = Swag::Parse(FStringView(std::string_view(text)), FSwagDialect{}, diags);
        for (const FSwagSymbol& sym : Swag::Outline(ast))
            if (sym.Kind != FSwagSymbol::EKind::Handler && lower(declaredName(sym)) == lower(word)) return ScriptLocation{real, sym.Span.Line, sym.Label.S};
        if (depth >= 4) return std::nullopt;
        for (const FSwagStmtPtr& st : ast.Statements) {
            if (st->Kind != ESwagStmt::Import) continue;
            const auto& imp = SwagCast<FSwagImportStmt>(*st);
            std::string rel = imp.Path.S;
            if (!rel.ends_with(".swag")) rel += ".swag";
            for (const std::string& candidate : {rel.starts_with('/') ? rel : folderOf(gamePath) + "/" + rel, "/lib/" + rel}) {
                FString lib;
                if (!SwagPath::Normalize(view(candidate), lib) || !s.files.Exists(FStringView(lib))) continue;
                fs::path libReal;
                s.files.resolve(FStringView(lib), libReal);
                if (!imp.bInclude && lower(imp.Alias.S) == lower(word)) return ScriptLocation{libReal, 1, "import " + imp.Path.S};
                if (std::ranges::find(seen, lib.S) != seen.end()) break;
                FString libText, err;
                if (s.files.Read(FStringView(lib), libText, err))
                    if (auto found = search(lib.S, libText.S, depth + 1)) return found;
                break;
            }
        }
        return std::nullopt;
    };
    if (auto found = search(start.S, std::string(source), 0)) return found;

    // Built-in device functions: `x` is getX, `moveTo` itself.
    const std::string name = lower(word);
    std::vector<std::pair<std::string, const Impl::DeviceClass*>> classes{{"entity", &s.entityClass}};
    for (const auto& [device, cls] : s.globals) classes.emplace_back(device, cls);
    for (const auto& [device, cls] : classes)
        for (const std::string& candidate : {name, "get" + name, "set" + name})
            if (const auto* m = cls->find(candidate))
                return ScriptLocation{{}, 0, "built-in " + device + "." + word + ": " + m->info.Tooltip.S};
    return std::nullopt;
}

// ---- the API as data (editors) ----

const ScriptApiClass* ScriptApi::find(std::string_view name) const {
    for (const ScriptApiClass& c : classes)
        if (lower(c.name) == lower(name)) return &c;
    return nullptr;
}

namespace {

/// A device function's descriptive type ("true/false", "text") as Swag writes it.
std::string swagType(const std::string& t, EType type = EType::Null) {
    const std::string l = lower(t);
    if (l == "true/false" || l == "bool") return "bool";
    if (l == "text" || l == "string") return "string";
    if (l == "int" || l == "float" || l == "color") return l;
    if (l == "device" || l == "entity") return "Entity";
    if (l.empty() || l == "any") {
        switch (type) {
        case EType::Bool: return "bool";
        case EType::Int: return "int";
        case EType::Float: return "float";
        case EType::String: return "string";
        case EType::Device: return "Entity";
        default: return "auto";
        }
    }
    return t;
}

/// "(int times, string label)" out of an outline label "void blink(int times, string label)".
std::vector<std::pair<std::string, std::string>> paramsOfLabel(const std::string& label) {
    std::vector<std::pair<std::string, std::string>> out;
    const size_t open = label.find('('), close = label.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close <= open + 1) return out;
    std::stringstream ss(label.substr(open + 1, close - open - 1));
    for (std::string part; std::getline(ss, part, ',');) {
        while (!part.empty() && part.front() == ' ') part.erase(0, 1);
        while (!part.empty() && part.back() == ' ') part.pop_back();
        const size_t eq = part.find('=');
        if (eq != std::string::npos) part = part.substr(0, eq), part.erase(part.find_last_not_of(' ') + 1);
        const size_t sp = part.find_last_of(' ');
        out.emplace_back(sp == std::string::npos ? part : part.substr(sp + 1), sp == std::string::npos ? std::string("auto") : part.substr(0, sp));
    }
    return out;
}

/// The // lines right above line `line` (1-based) of `text`.
std::string docAbove(std::string_view text, int line) {
    std::vector<std::string_view> lines;
    for (size_t at = 0; at <= text.size();) {
        const size_t nl = text.find('\n', at);
        lines.push_back(text.substr(at, (nl == std::string_view::npos ? text.size() : nl) - at));
        if (nl == std::string_view::npos) break;
        at = nl + 1;
    }
    std::vector<std::string> doc;
    for (int i = line - 2; i >= 0 && i < static_cast<int>(lines.size()); --i) {
        std::string_view l = lines[static_cast<size_t>(i)];
        while (!l.empty() && (l.front() == ' ' || l.front() == '\t')) l.remove_prefix(1);
        if (!l.starts_with("//")) break;
        l.remove_prefix(2);
        if (!l.empty() && l.front() == ' ') l.remove_prefix(1);
        doc.emplace_back(l);
    }
    std::string out;
    for (auto it = doc.rbegin(); it != doc.rend(); ++it) out += (out.empty() ? "" : "\n") + *it;
    return out;
}

ScriptSymbol::Kind symbolKind(FSwagSymbol::EKind k) { return static_cast<ScriptSymbol::Kind>(k); }

} // namespace

namespace {
/// A C++ file as the API reference shows it: relative to the engine source when it's under it.
std::string sourceRelative(std::string_view file) {
    std::string f(file), root = ENGINE_SOURCE_DIR;
    std::ranges::replace(f, '\\', '/');
    std::ranges::replace(root, '\\', '/');
    if (!root.empty() && lower(f).starts_with(lower(root) + "/")) return f.substr(root.size() + 1);
    return f;
}

/// Collects a component's fields as properties.
struct FieldLister final : Fields {
    std::vector<ScriptApiMember> out;
    void add(const char* n, const char* type, const FieldInfo& i) {
        ScriptApiMember m;
        m.kind = ScriptApiMember::Kind::Property, m.name = n, m.returns = type, m.settable = true;
        m.doc = i.tip ? i.tip : "";
        out.push_back(std::move(m));
    }
    void field(const char* n, bool&, const FieldInfo& i) override { add(n, "bool", i); }
    void field(const char* n, int&, const FieldInfo& i) override {
        if (i.names.empty()) return add(n, "int", i);
        std::string names; // an enum: saved and read by name
        for (const char* v : i.names) names += std::string(names.empty() ? "" : ", ") + "\"" + v + "\"";
        add(n, "string", i);
        out.back().doc += (out.back().doc.empty() ? "" : " ") + std::string("One of: ") + names;
    }
    void field(const char* n, Vector2&, const FieldInfo& i) override { add(n, "Vector2", i); }
    void field(const char* n, float&, const FieldInfo& i) override { add(n, "float", i); }
    void field(const char* n, std::string&, const FieldInfo& i) override { add(n, "string", i); }
    void field(const char* n, Color&, const FieldInfo& i) override { add(n, "color", i); }
    void field(const char* n, Vector3&, const FieldInfo& i) override { add(n, "Vector3", i); }
    void field(const char* n, EntityRef&, const FieldInfo& i) override { add(n, "Entity", i); }
    void list(const char* n, void*, const ListAccess&, const FieldInfo& i) override {
        add(n, "list", i);
        out.back().settable = false;
        out.back().doc += " (a list: edited in the Inspector)";
    }
};
} // namespace

const ScriptApi& ScriptSystem::api() const {
    Impl& s = *impl_;
    if (s.apiCache && s.apiComponents == game::registry().components().size()) return *s.apiCache;
    s.apiComponents = game::registry().components().size();
    ScriptApi api;
    api.sourceRoot = ENGINE_SOURCE_DIR;
    const auto at = [](ScriptApiMember& m, const std::source_location& where) {
        m.cppFile = sourceRelative(where.file_name()), m.cppLine = static_cast<int>(where.line());
    };
    const auto addClass = [&](std::string name, std::string doc, ScriptApiClass::Kind kind, const Impl::DeviceClass& cls,
                              const TArray<FSwagEventInfo>& events) {
        ScriptApiClass& c = api.classes.emplace_back();
        c.kind = kind, c.name = std::move(name), c.doc = std::move(doc);
        if (!cls.methods.empty()) c.cppFile = sourceRelative(cls.methods.front().where.file_name()), c.cppLine = static_cast<int>(cls.methods.front().where.line());
        std::unordered_map<std::string, size_t> props;
        for (const Impl::Method& method : cls.methods) {
            const FSwagFunctionInfo& f = method.info;
            const std::string n = f.Name.S;
            const bool accessor = (n.starts_with("get") || n.starts_with("set")) && n.size() > 3 && std::isupper(static_cast<unsigned char>(n[3]));
            if (accessor) { // getX / setX: the property x
                std::string prop = n.substr(3);
                prop[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(prop[0])));
                const bool getter = n[0] == 'g' && f.Params.Num() == 0, setter = n[0] == 's' && f.Params.Num() == 1;
                if (getter || setter) {
                    auto [it, fresh] = props.try_emplace(lower(prop), c.members.size());
                    if (fresh) {
                        ScriptApiMember& added = c.members.emplace_back();
                        added.kind = ScriptApiMember::Kind::Property, added.name = prop;
                        at(added, method.where);
                    }
                    ScriptApiMember& m = c.members[it->second];
                    if (getter) {
                        m.returns = swagType(f.ReturnType.S);
                        if (!f.Tooltip.S.empty()) m.doc = f.Tooltip.S;
                        at(m, method.where);
                    } else {
                        m.settable = true;
                        if (m.returns.empty()) m.returns = swagType(f.Params[0].TypeName.S, f.Params[0].Type);
                        if (m.doc.empty()) m.doc = f.Tooltip.S;
                    }
                    continue;
                }
            }
            ScriptApiMember& m = c.members.emplace_back();
            m.name = n, m.doc = f.Tooltip.S;
            if (accessor && n[0] == 'g') { // getPlayer(n): scripts write world.player(1)
                m.name = n.substr(3);
                m.name[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(m.name[0])));
            }
            m.returns = f.ReturnType.S.empty() ? "" : swagType(f.ReturnType.S);
            for (const FSwagParamInfo& p : f.Params) m.params.emplace_back(p.Name.S, swagType(p.TypeName.S, p.Type));
            at(m, method.where);
        }
        for (const FSwagEventInfo& e : events) {
            ScriptApiMember& m = c.members.emplace_back();
            m.kind = ScriptApiMember::Kind::Event, m.name = e.Name.S;
            for (const FSwagParamInfo& p : e.Params) m.params.emplace_back(p.Name.S, swagType(p.TypeName.S, p.Type));
            m.doc = "Listen with: when x." + m.name + (m.params.empty() ? "" : "(...)");
            if (const auto w = Impl::eventSources().find(lower(m.name)); w != Impl::eventSources().end()) at(m, w->second);
        }
    };
    addClass("Entity",
             "An entity: `me` (the one running this script), one found by name (find(\"Door\")), a typed variable (Entity door) or "
             "an arg. Properties read and write its components; functions act on it. `when me.hit(other)` listens to its events.",
             ScriptApiClass::Kind::Type, s.entityClass, s.entityInfo().Events);
    const std::pair<const char*, const char*> devices[]{
        {"input", "The player's controls: actions bound in Project Settings > Input (\"jump\", \"move\"), read for the player who owns "
                  "this entity. pressed / down / released, axes, the mouse."},
        {"world", "The level: players, spawning, finding things, raycasts, the time scale, events like playerJoined."},
        {"audio", "Sounds and music: play clips, by name or path, in 2D or at a place."},
        {"math", "Math Swag's builtins don't have: trig (radians; rad / deg convert), noise, vectors."},
        {"hud", "Draw on the screen, immediate mode: draw every tick what should show. Pixels from the top left; width / height "
                "are this player's view (split screen too)."},
        {"save", "Values that outlive the game: high scores, unlocked levels, settings. Saved to disk."},
        {"time", "The clock: seconds since Play started, the frame, timers."},
        {"debug", "Shapes in the world for working things out (shown by the debug overlay, Shift+F2, and the editor)."}};
    for (const auto& [name, doc] : devices)
        if (const auto it = s.globals.find(name); it != s.globals.end())
            addClass(name, doc, ScriptApiClass::Kind::Device, *it->second,
                     std::string_view(name) == "world" ? s.worldInfo().Events : TArray<FSwagEventInfo>{});
    // C++ game components (game/Registry.hpp): their fields, read and written with me.readField / me.writeField.
    for (const game::ComponentType& type : game::registry().components()) {
        ScriptApiClass& c = api.classes.emplace_back();
        c.kind = ScriptApiClass::Kind::Component, c.name = type.name;
        c.doc = "A C++ game component. Scripts read and write its fields by name: me.readField(\"" + type.name + "\", \"field\"), "
                "me.writeField(\"" + type.name + "\", \"field\", value); me.hasComponent(\"" + type.name + "\").";
        c.cppFile = sourceRelative(type.sourceFile), c.cppLine = type.sourceLine;
        if (type.fields) {
            FieldLister lister;
            entt::registry scratch; // a default instance to visit
            const entt::entity e = scratch.create();
            type.emplace(scratch, e);
            if (void* inst = type.get(scratch, e)) type.fields(inst, lister);
            for (ScriptApiMember& m : lister.out) m.cppFile = c.cppFile, m.cppLine = c.cppLine;
            c.members = std::move(lister.out);
        }
    }
    {   // Interaction actions: what an Interactable option's Call can name besides script functions.
        ScriptApiClass& c = api.classes.emplace_back();
        c.kind = ScriptApiClass::Kind::Reference, c.name = "actions";
        c.doc = "Component actions (game/Interaction.hpp): C++ an Interactable option's Call can name instead of a script function. "
                "Not called from scripts. C++ adds more with Interactions::addAction.";
        for (const Interactions::Action& a : Interactions::actions()) {
            ScriptApiMember& m = c.members.emplace_back();
            m.name = a.name, m.doc = a.component.empty() ? "On any entity" : "On entities with " + a.component;
        }
    }
    // Builtins: Swag's own functions (SwagCompiler.cpp), any of them also callable with a dot on the first value.
    const std::tuple<const char*, const char*, const char*, const char*> builtins[]{
        {"print", "values...", "", "Writes to the Console (and the log): print \"score {points}\""},
        {"random", "min, max", "auto", "random() is 0..1; random(1, 6) a whole number from 1 to 6; random(0.5, 2.0) a float between"},
        {"wait", "seconds", "", "Pauses this handler (wait 2s, wait 500ms); the rest of the script carries on"},
        {"assert", "condition, message", "", "Stops the script with the message if the condition is false"},
        {"find", "name", "Entity", "The entity with that name, or null: find(\"Front Door\")"},
        {"isValid", "thing", "bool", "Whether it's still there (not null, not destroyed): lamp.isValid"},
        {"add", "list, value", "", "Appends to an array: lights.add lamp"},
        {"remove", "list, value", "", "Removes from an array: lights.remove lamp"},
        {"count", "list", "int", "How many items: lights.count"},
        {"int", "value", "int", "As a whole number (\"12\" -> 12, 3.7 -> 3)"},
        {"float", "value", "float", "As a float"},
        {"string", "value", "string", "As text"},
        {"deltaTime", "", "float", "Seconds since the last tick: use it in `when tick` to move at a steady speed"},
        {"abs", "x", "auto", "The value without its sign"},
        {"min", "a, b, ...", "auto", "The smallest (of the values, or of a list)"},
        {"max", "a, b, ...", "auto", "The largest"},
        {"clamp", "x, lo, hi", "auto", "x kept between lo and hi: clamp(level, 0, 10)"},
        {"round", "x", "int", "To the nearest whole number (halves away from zero)"},
        {"floor", "x", "int", "Down to a whole number"},
        {"ceil", "x", "int", "Up to a whole number"},
        {"sqrt", "x", "float", "Square root"},
        {"pow", "x, power", "auto", "x to the power (an int to a non-negative int stays an int)"},
        {"lerp", "from, to, t", "auto", "Blends: t 0 is from, 1 is to (numbers or colors)"},
        {"copy", "thing", "auto", "A new array, map or struct with the same contents (one level deep)"},
        {"rgb", "r, g, b, a", "color", "A color, each 0 to 255 (alpha optional): rgb(255, 120, 0)"},
        {"hsv", "hue, saturation, value", "color", "A color from hue 0-360 and saturation / value 0-1: hsv(t * 360, 1, 1) is a rainbow"},
        {"has", "map, key", "bool", "Whether the map has that key: stock.has \"gold\""},
        {"keys", "map", "auto", "A new array of the map's keys, in the order they were added"},
        {"values", "map", "auto", "A new array of its values, same order"}};
    for (const auto& [name, params, returns, doc] : builtins) {
        ScriptApiMember& m = api.builtins.emplace_back();
        m.name = name, m.returns = returns, m.doc = doc;
        std::stringstream ss(params);
        for (std::string p; std::getline(ss, p, ',');) {
            while (!p.empty() && p.front() == ' ') p.erase(0, 1);
            if (!p.empty()) m.params.emplace_back(p, "auto");
        }
        if (const int32 i = Swag::FindBuiltin(FStringView(std::string_view(name))); i != INDEX_NONE) m.minArgs = Swag::GetBuiltin(i).MinArgs;
    }
    api.keywords = {"and", "arg", "as", "async", "await", "break", "continue", "do", "else", "emit", "enum", "event", "false", "foreach",
                    "if", "import", "in", "include", "is", "me", "not", "null", "or", "repeat", "return", "struct", "then", "true",
                    "until", "when", "while", "tick", "begin"};
    api.types = {"int", "float", "bool", "string", "color", "void", "auto", "map", "Entity"};
    s.apiCache = std::move(api);
    return *s.apiCache;
}

std::vector<ScriptSymbol> ScriptSystem::symbols(const std::string& raw, std::string_view source) {
    Impl& s = *impl_;
    std::vector<ScriptSymbol> out;
    FString start;
    if (!SwagPath::Normalize(view(raw.empty() ? std::string("/untitled.swag") : raw), start)) return out;
    std::vector<std::string> seen;
    std::function<void(const std::string&, const std::string&, const std::string&, int)> walk =
        [&](const std::string& gamePath, const std::string& text, const std::string& alias, int depth) {
            seen.push_back(gamePath);
            fs::path real;
            s.files.resolve(view(gamePath), real);
            TArray<FSwagDiagnostic> diags;
            const FSwagAst ast = Swag::Parse(FStringView(std::string_view(text)), FSwagDialect{}, diags);
            for (const FSwagSymbol& sym : Swag::Outline(ast)) {
                ScriptSymbol& o = out.emplace_back();
                o.kind = symbolKind(sym.Kind), o.name = declaredName(sym), o.label = sym.Label.S, o.alias = alias;
                o.doc = docAbove(text, sym.Span.Line), o.file = real, o.line = sym.Span.Line;
                if (sym.Kind == FSwagSymbol::EKind::Function || sym.Kind == FSwagSymbol::EKind::Event) o.params = paramsOfLabel(o.label);
            }
            if (depth >= 4) return;
            for (const FSwagStmtPtr& st : ast.Statements) {
                if (st->Kind != ESwagStmt::Import) continue;
                const auto& imp = SwagCast<FSwagImportStmt>(*st);
                std::string rel = imp.Path.S;
                if (!rel.ends_with(".swag")) rel += ".swag";
                for (const std::string& candidate : {rel.starts_with('/') ? rel : folderOf(gamePath) + "/" + rel, "/lib/" + rel}) {
                    FString lib;
                    if (!SwagPath::Normalize(view(candidate), lib) || !s.files.Exists(FStringView(lib))) continue;
                    if (std::ranges::find(seen, lib.S) != seen.end()) break;
                    FString libText, err;
                    if (s.files.Read(FStringView(lib), libText, err)) walk(lib.S, libText.S, imp.bInclude ? alias : imp.Alias.S, depth + 1);
                    break;
                }
            }
        };
    walk(start.S, std::string(source), "", 0);
    return out;
}

std::vector<ScriptSymbol> ScriptSystem::typeMembers(std::string_view type) {
    Impl& s = *impl_;
    const std::string path = s.scriptOfType(typeKey(type));
    if (path.empty()) return {};
    FString text, err;
    if (!s.files.Read(view(path), text, err)) return {};
    std::vector<ScriptSymbol> out;
    for (ScriptSymbol& sym : symbols(path, text.S))
        if (sym.alias.empty() && (sym.kind == ScriptSymbol::Kind::Function || sym.kind == ScriptSymbol::Kind::Event) && !sym.name.starts_with("_"))
            out.push_back(std::move(sym));
    return out;
}

const std::vector<ScriptArgInfo>& ScriptSystem::args(const std::string& raw) {
    Impl& s = *impl_;
    const auto path = s.gamePath(raw);
    fs::path real;
    if (!path || !s.files.resolve(view(*path), real)) return s.noArgs;
    std::error_code ec;
    const auto stamp = fs::last_write_time(real, ec);
    auto& slot = s.argCache[*path];
    if (!ec && slot.stamp == stamp) return slot.args;
    slot = {stamp, {}, {}};

    std::ifstream in(real, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string source = ss.str();
    const FSwagCompileResult r = Swag::Compile(FStringView(std::string_view(source)), FSwagDialect{}, s, &s.files, FString(*path));
    if (!r.Program.IsValid()) return slot.args; // errors show in the Console / code editor
    for (const FSwagFunction& f : r.Program->Functions)
        if (const std::string& n = f.Name.S; f.bExported && !((n.starts_with("get") || n.starts_with("set")) && n.size() > 3 && std::isupper(static_cast<unsigned char>(n[3]))))
            slot.functions.push_back(n); // not the property accessors (getIsOpen: door.isOpen)
    for (const FSwagArgSpec& spec : r.Program->Args) {
        ScriptArgInfo& a = slot.args.emplace_back();
        a.name = spec.Name.S;
        a.value = spec.Type == EType::Device ? ScriptValue{EntityRef{}} : fromSwag(spec.Default);
        if (spec.Type == EType::Device) a.entityType = spec.TypeName.IsNone() ? "Entity" : spec.TypeName.S;
    }
    annotateArgs(source, slot.args);
    return slot.args;
}

void ScriptSystem::applyArgs(entt::entity e) {
    Impl& s = *impl_;
    const auto it = s.runners.find(e);
    if (it == s.runners.end() || !it->second.vm) return;
    const auto prog = s.programs.find(it->second.path);
    if (prog == s.programs.end() || !prog->second.program.IsValid()) return;
    const FSwagProgram& program = *prog->second.program;
    const TArray<FSwagValue> values = s.argValues(program, e);
    // A Swag older than FSwagRunner::SetArg (submodule not updated): restart the script with the
    // new values instead of changing them in place, so the engine still builds and works.
    const auto apply = [&](auto& vm) {
        if constexpr (requires { vm.SetArg(FName(), FSwagValue()); }) {
            for (int32 i = 0; i < program.Args.Num(); ++i) {
                const FSwagArgSpec& spec = program.Args[i];
                vm.SetArg(spec.Name, i < values.Num() && !values[i].IsNull() ? values[i] : spec.Default);
            }
        } else {
            it->second.vm = s.makeRunner(prog->second, e);
        }
    };
    apply(*it->second.vm);
}

std::vector<ScriptMessage> ScriptSystem::diagnose(const std::string& path, std::string_view source) {
    Impl& s = *impl_;
    std::vector<ScriptMessage> out;
    FString normalized, err;
    if (!SwagPath::Normalize(view(path), normalized, &err)) return out;
    const FSwagCompileResult r = Swag::Compile(FStringView(source), FSwagDialect{}, s, &s.files, normalized);
    for (const FSwagDiagnostic& d : r.Diagnostics)
        out.push_back({d.IsError() ? ScriptMessage::Kind::Error : ScriptMessage::Kind::Warning, d.Message.S,
                       normalized.S, d.Span.Line});
    return out;
}

void ScriptSystem::pollHotReload(float dt) {
    Impl& s = *impl_;
    if ((s.pollTimer += dt) < 0.5f) return;
    s.pollTimer = 0.0f;

    std::vector<std::string> changed;
    for (const auto& [path, c] : s.programs) {
        fs::path real;
        std::error_code ec;
        if (!s.files.resolve(view(path), real)) continue;
        const auto stamp = fs::last_write_time(real, ec);
        if (!ec && stamp != c.stamp) changed.push_back(path);
    }
    if (!changed.empty()) s.forgetTypes(); // what the changed scripts offer may have changed
    for (const std::string& path : changed) {
        const auto before = s.programs[path].program;
        const Impl::Compiled& c = s.compile(path, true);
        const bool fresh = c.program.IsValid() && c.program.P != before.P;
        if (!fresh) continue; // errors were reported; the old version keeps running
        s.currentFile = &path;
        s.report(ScriptMessage::Kind::Info, "Reloaded", 0);
        s.currentFile = nullptr;
        if (!s.running) continue;
        for (auto& [e, r] : s.runners)
            if (r.path == path) r.vm = s.makeRunner(c, e); // restart: state resets, `on begin` runs again
        s.listenersDirty = true;
    }
}

std::span<const ScriptMessage> ScriptSystem::messages() const noexcept { return impl_->log; }

void ScriptSystem::clearMessages() {
    impl_->log.clear();
    impl_->errors = 0;
}

uint32_t ScriptSystem::errorCount() const noexcept { return impl_->errors; }

std::string ScriptSystem::typeName(std::string_view scriptPath) {
    std::string out;
    bool upper = true;
    for (const char c : fs::path(scriptPath).stem().string()) {
        if (!std::isalnum(static_cast<unsigned char>(c))) { upper = true; continue; }
        out += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        upper = false;
    }
    return out;
}

std::vector<std::string> ScriptSystem::listScripts() const {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path& root = impl_->files.root();
    for (const auto& entry : fs::recursive_directory_iterator(root, ec))
        if (entry.is_regular_file() && entry.path().extension() == ".swag") out.push_back(eng::utf8Generic(fs::relative(entry.path(), root)));
    std::ranges::sort(out);
    return out;
}

const fs::path& ScriptSystem::scriptRoot() const noexcept { return impl_->files.root(); }

uint32_t ScriptSystem::instructionsLastStep() const noexcept { return impl_->instructions; }

} // namespace eng
