// Engine headers first: Swag's standalone shim (pulled in by ScriptFileSystem.hpp) defines global
// macros such as check() and TEXT() that must not leak into raylib/EnTT/nlohmann.
#include "engine/script/ScriptSystem.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <functional>
#include <optional>
#include <regex>
#include <sstream>
#include <unordered_map>

#include <entt/core/hashed_string.hpp>
#include <entt/entity/registry.hpp>
#include <raylib.h>
#include <raymath.h>

#include "engine/audio/AudioEngine.hpp"
#include "engine/core/Input.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/SceneSerializer.hpp"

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

// Swag keywords and the global devices can't be entity device names.
constexpr std::array<std::string_view, 37> kReserved{
    "if", "else", "while", "foreach", "in", "return", "true", "false", "null", "me", "and", "or",
    "not", "is", "are", "then", "do", "arg", "when", "on", "await", "enum", "async", "as",
    "import", "include", "struct", "repeat", "break", "continue", "fn", "function", "until",
    "input", "world", "audio", "math"};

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
    return std::nullopt;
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

bool reserved(std::string_view lowerName) { return std::ranges::find(kReserved, lowerName) != kReserved.end(); }

/// Entity names can hold anything; device names must be identifiers.
std::string sanitize(std::string_view name) {
    std::string r;
    r.reserve(name.size());
    for (const char c : name) r += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (r.empty() || std::isdigit(static_cast<unsigned char>(r[0]))) r.insert(r.begin(), '_');
    return r;
}

struct KeyCode {
    int code;
    bool mouse;
};

std::optional<KeyCode> parseKey(std::string_view name) {
    static constexpr std::array<std::pair<std::string_view, KeyCode>, 16> kNamed{{
        {"space", {KEY_SPACE, false}}, {"enter", {KEY_ENTER, false}}, {"escape", {KEY_ESCAPE, false}},
        {"tab", {KEY_TAB, false}}, {"shift", {KEY_LEFT_SHIFT, false}}, {"ctrl", {KEY_LEFT_CONTROL, false}},
        {"alt", {KEY_LEFT_ALT, false}}, {"up", {KEY_UP, false}}, {"down", {KEY_DOWN, false}},
        {"left", {KEY_LEFT, false}}, {"right", {KEY_RIGHT, false}}, {"backspace", {KEY_BACKSPACE, false}},
        {"mouse1", {MOUSE_BUTTON_LEFT, true}}, {"mouse2", {MOUSE_BUTTON_RIGHT, true}},
        {"mouse3", {MOUSE_BUTTON_MIDDLE, true}}, {"delete", {KEY_DELETE, false}},
    }};
    const std::string n = lower(name);
    if (n.size() == 1 && n[0] >= 'a' && n[0] <= 'z') return KeyCode{KEY_A + (n[0] - 'a'), false};
    if (n.size() == 1 && n[0] >= '0' && n[0] <= '9') return KeyCode{KEY_ZERO + (n[0] - '0'), false};
    if (n.size() >= 2 && n.size() <= 3 && n[0] == 'f' && std::all_of(n.begin() + 1, n.end(), ::isdigit)) {
        const int f = std::stoi(n.substr(1));
        if (f >= 1 && f <= 12) return KeyCode{KEY_F1 + f - 1, false};
    }
    for (const auto& [key, code] : kNamed)
        if (n == key) return code;
    return std::nullopt;
}

/// FStringView from std::string is ambiguous in the shim (string_view vs FString); be explicit.
FStringView view(const std::string& s) { return FStringView(std::string_view(s)); }

Action actionId(std::string_view name) {
    const std::string n = lower(name); // Swag is case-insensitive; so are action names
    return entt::hashed_string::value(n.data(), n.size());
}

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
    };

    /// The functions one kind of device has. Lookups are by lowercase name.
    struct DeviceClass {
        std::vector<Method> methods;
        std::unordered_map<std::string, size_t> index;

        void add(const char* name, std::initializer_list<FSwagParamInfo> params, const char* returns, const char* tooltip, Fn fn) {
            FSwagFunctionInfo info;
            info.Name = FName(name);
            for (const auto& p : params) info.Params.Add(p);
            info.ReturnType = FString(returns);
            info.Tooltip = FString(tooltip);
            index[lower(name)] = methods.size();
            methods.push_back({std::move(info), fn});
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

    // ---- ISwagSchema ----------------------------------------------------------------------
    bool HasDevice(FName device) const override { return classOf(lower(device.S)) != nullptr; }

    void DeviceNames(TArray<FName>& out) const override {
        for (const auto& [name, cls] : globals) out.Add(FName(name.c_str()));
        for (const auto& [e, name] : nameOf) out.Add(FName(name.c_str()));
    }

    int32 MethodArity(FName device, FName method) const override {
        const DeviceClass* cls = classOf(lower(device.S));
        const Method* m = cls ? cls->find(lower(method.S)) : nullptr;
        return m ? m->info.Params.Num() : INDEX_NONE;
    }

    void MethodNames(FName device, TArray<FName>& out) const override {
        if (const DeviceClass* cls = classOf(lower(device.S)))
            for (const Method& m : cls->methods) out.Add(m.info.Name);
    }

    bool DescribeMethod(FName device, FName method, FSwagFunctionInfo& outInfo) const override {
        const DeviceClass* cls = classOf(lower(device.S));
        const Method* m = cls ? cls->find(lower(method.S)) : nullptr;
        if (m) outInfo = m->info;
        return m != nullptr;
    }

    // ---- ISwagHost --------------------------------------------------------------------------
    bool CallMethod(FName device, FName method, Args args, FSwagValue& out, FString& err) override;

    bool IsDeviceAlive(FName device) const override {
        entt::entity e = entt::null;
        const DeviceClass* cls = classOf(lower(device.S), &e);
        return cls && (e == entt::null || (scene && scene->registry().valid(e)));
    }

    void Print(const FString& text) override { report(ScriptMessage::Kind::Print, text.S, 0); }

    void RuntimeError(const FSwagDiagnostic& error) override {
        report(ScriptMessage::Kind::Error, error.Message.S, error.Span.Line);
    }

    // ---- devices ------------------------------------------------------------------------------
    const DeviceClass* classOf(const std::string& lowerName, entt::entity* outEntity = nullptr) const {
        if (const auto g = globals.find(lowerName); g != globals.end()) return g->second;
        if (const auto it = byName.find(lowerName); it != byName.end()) {
            if (outEntity) *outEntity = it->second;
            return &entityClass;
        }
        return nullptr;
    }

    void registerDevice(entt::entity e, std::string_view tagName) {
        const std::string base = sanitize(tagName);
        std::string name = base;
        for (int n = 2; byName.contains(lower(name)) || reserved(lower(name)); ++n) name = base + "_" + std::to_string(n);
        byName.emplace(lower(name), e);
        nameOf.emplace(e, std::move(name));
    }

    /// Fresh, deterministic names: entities in id order, so a scene names the same way every run.
    void rebuildDevices(const entt::registry& reg) {
        byName.clear();
        nameOf.clear();
        auto view = reg.view<const Tag>();
        std::vector<entt::entity> order(view.begin(), view.end());
        std::ranges::sort(order, {}, [](entt::entity e) { return entt::to_integral(e); });
        for (const entt::entity e : order) registerDevice(e, view.get<const Tag>(e).name);
        devicesDirty = false;
    }

    /// While running: name new entities, forget destroyed ones. Existing names never change.
    void syncDevices() {
        if (!devicesDirty) return;
        const auto& reg = scene->registry();
        std::erase_if(byName, [&](const auto& kv) { return !reg.valid(kv.second); });
        std::erase_if(nameOf, [&](const auto& kv) { return !reg.valid(kv.first); });
        for (auto [e, tag] : reg.view<const Tag>().each())
            if (!nameOf.contains(e)) registerDevice(e, tag.name);
        devicesDirty = false;
    }

    void markDirty(entt::registry&, entt::entity) { devicesDirty = true; }

    [[nodiscard]] FSwagValue deviceValue(entt::entity e) {
        syncDevices();
        const auto it = nameOf.find(e);
        return it == nameOf.end() ? FSwagValue() : FSwagValue::MakeDevice(FName(it->second.c_str()));
    }

    [[nodiscard]] entt::entity entityOf(uint32_t userData) const {
        const auto e = static_cast<entt::entity>(userData);
        return scene && scene->registry().valid(e) ? e : entt::null;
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
                if (auto v = toSwag(it->second, spec.Default.Type)) out[i] = std::move(*v);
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
        std::erase_if(runners, [&](const auto& kv) {
            const Script* s = reg.valid(kv.first) ? reg.try_get<Script>(kv.first) : nullptr;
            return !s || s->path != kv.second.rawPath;
        });
        for (auto [e, script] : reg.view<const Script>().each()) {
            if (script.path.empty() || runners.contains(e)) continue;
            const auto path = gamePath(script.path);
            if (!path) continue;
            const Compiled& c = compile(*path);
            if (!c.program.IsValid()) continue; // errors already reported once (cached)
            runners.emplace(e, Runner{script.path, *path, makeRunner(c, e)});
            // Scripts move things at the fixed rate too: interpolate them like physics bodies.
            if (const auto* t = reg.try_get<TransformComponent>(e)) reg.emplace_or_replace<PreviousPose>(e, t->position, t->rotation);
        }
    }

    // ---- gameplay ----------------------------------------------------------------------------
    void emit(entt::entity e, const char* event) {
        const auto it = nameOf.find(e);
        if (it == nameOf.end()) return;
        const FName device(it->second.c_str()), name(event);
        for (auto& [_, r] : runners) r.vm->Emit(device, name);
    }

    void emitPhysicsEvents() {
        const PhysicsWorld& phys = scene->physics();
        auto pairs = [&](std::span<const BodyPair> events, const char* name) {
            for (const BodyPair& p : events) {
                const entt::entity a = entityOf(p.a), b = entityOf(p.b);
                if (a == entt::null || b == entt::null) continue;
                lastHit[a] = b;
                lastHit[b] = a;
                emit(a, name);
                emit(b, name);
            }
        };
        pairs(phys.contactsBegan(), "hit");
        pairs(phys.sensorsEntered(), "enter");
        pairs(phys.sensorsExited(), "exit");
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
        for (const entt::entity e : toDestroy) {
            if (!scene->registry().valid(e)) continue; // already gone with its parent
            for (const entt::entity x : hierarchy::subtree(scene->registry(), e)) { // children go too
                runners.erase(x);
                lastHit.erase(x);
            }
            scene->destroy(e);
        }
        toDestroy.clear();
    }

    // ---- messages ------------------------------------------------------------------------------
    void report(ScriptMessage::Kind kind, std::string text, int line) {
        if (log.size() >= kMaxMessages) log.erase(log.begin(), log.begin() + kMaxMessages / 4);
        if (kind == ScriptMessage::Kind::Error) ++errors;
        log.push_back({kind, std::move(text), currentFile ? *currentFile : std::string{}, line});
    }

    static constexpr size_t kMaxMessages = 1000;

    // ---- state ----------------------------------------------------------------------------------
    ScriptFileSystem files;
    fs::path prefabRoot, audioRoot;
    Input& input;
    AudioEngine& audio;

    Scene* scene = nullptr;
    bool running = false;

    DeviceClass entityClass, inputClass, worldClass, audioClass, mathClass;
    std::unordered_map<std::string, const DeviceClass*> globals;

    std::unordered_map<std::string, entt::entity> byName; // lowercase device name -> entity
    std::unordered_map<entt::entity, std::string> nameOf; // entity -> device name as shown
    bool devicesDirty = true;

    std::unordered_map<std::string, Compiled> programs; // in-game path -> program
    std::unordered_map<entt::entity, Runner> runners;
    const std::string* currentFile = nullptr; // attributes prints/errors to a file

    std::unordered_map<entt::entity, entt::entity> lastHit;
    std::vector<entt::entity> toDestroy;
    std::unordered_map<std::string, std::string> prefabCache;
    struct ArgCache {
        fs::file_time_type stamp{};
        std::vector<ScriptArgInfo> args;
    };
    std::unordered_map<std::string, ArgCache> argCache; // in-game path -> its args (inspector)
    const std::vector<ScriptArgInfo> noArgs;
    struct {
        bool hit = false;
        Vector3 point{};
    } lastRay;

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
    [[nodiscard]] const PhysicsBody* body() const { return reg().try_get<PhysicsBody>(self); }
    [[nodiscard]] float num(int i) const { return static_cast<float>(args[i].AsDouble()); }
    [[nodiscard]] Vector3 vec(int i) const { return {num(i), num(i + 1), num(i + 2)}; }
    [[nodiscard]] const std::string& str(int i) const { return args[i].GetString().S; }

    bool ok() const { return true; }
    bool retFloat(float v) const { out = FSwagValue::MakeFloat(v); return true; }
    bool retBool(bool v) const { out = FSwagValue::MakeBool(v); return true; }
    bool retString(std::string v) const { out = FSwagValue::MakeString(FString(std::move(v))); return true; }
    bool retDevice(entt::entity e) const { out = e == entt::null ? FSwagValue() : sys.deviceValue(e); return true; }
    bool fail(std::string message) const { err = FString(std::move(message)); return false; }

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

// ---------------------------------------------------------------------------------------------
ScriptSystem::Impl::Impl(const fs::path& assetRoot, Input& in, AudioEngine& au)
    : files(assetRoot / "scripts"), prefabRoot(assetRoot / "prefabs"), audioRoot(assetRoot / "audio"), input(in), audio(au) {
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

    E.add("getYaw", {}, "float", "Turn around the up axis, degrees", [](Call& c) { return c.retFloat(eulerDeg(c.tf()).y); });
    E.add("getPitch", {}, "float", "Tilt up/down, degrees", [](Call& c) { return c.retFloat(eulerDeg(c.tf()).x); });
    E.add("getRoll", {}, "float", "Roll, degrees", [](Call& c) { return c.retFloat(eulerDeg(c.tf()).z); });
    E.add("setYaw", {Param("degrees", F)}, "", "", [](Call& c) { auto e = eulerDeg(c.tf()); e.y = c.num(0); setEulerDeg(c.tf(), e); return c.moved(); });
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
    E.add("push", {Param("x", F), Param("y", F), Param("z", F)}, "", "Force for this step",
          [](Call& c) { return c.withBody([&](PhysicsWorld& p, BodyId b) { const Vector3 v = c.vec(0); p.applyForce(b, {v.x, v.y, v.z}); }); });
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

    E.add("getName", {}, "text", "Device name", [](Call& c) { return c.retString(c.sys.nameOf.at(c.self)); });
    E.add("getLastHit", {}, "device", "What this last hit, entered or left (null if nothing yet)",
          [](Call& c) {
              const auto it = c.sys.lastHit.find(c.self);
              return c.retDevice(it != c.sys.lastHit.end() && c.reg().valid(it->second) ? it->second : entt::null);
          });
    E.add("destroy", {}, "", "Remove from the scene at the end of this step",
          [](Call& c) { c.sys.toDestroy.push_back(c.self); return c.ok(); });

    // ---- input ----
    auto& I = inputClass;
    I.add("down", {Param("action", S)}, "true/false", "Is a bound action held", [](Call& c) { return c.retBool(c.sys.input.down(actionId(c.str(0)))); });
    I.add("pressed", {Param("action", S)}, "true/false", "Was it pressed this frame", [](Call& c) { return c.retBool(c.sys.input.pressed(actionId(c.str(0)))); });
    I.add("released", {Param("action", S)}, "true/false", "", [](Call& c) { return c.retBool(c.sys.input.released(actionId(c.str(0)))); });
    I.add("bind", {Param("action", S), Param("key", S)}, "", "Map a key: bind(\"jump\", \"space\")",
          [](Call& c) {
              const auto key = parseKey(c.str(1));
              if (!key) return c.fail("Unknown key '" + c.str(1) + "' - try a letter, a digit, space, shift, up/down/left/right, f1-f12 or mouse1-3");
              if (key->mouse) c.sys.input.bind(actionId(c.str(0)), static_cast<MouseButton>(key->code));
              else c.sys.input.bind(actionId(c.str(0)), static_cast<KeyboardKey>(key->code));
              return c.ok();
          });
    I.add("axis", {Param("negative", S), Param("positive", S)}, "float",
          "-1, 0 or 1 from two actions: input.axis(\"left\", \"right\")",
          [](Call& c) {
              return c.retFloat(static_cast<float>(c.sys.input.down(actionId(c.str(1)))) - static_cast<float>(c.sys.input.down(actionId(c.str(0)))));
          });
    I.add("key", {Param("key", S)}, "true/false", "Is a key held (no binding needed)",
          [](Call& c) {
              const auto key = parseKey(c.str(0));
              if (!key) return c.fail("Unknown key '" + c.str(0) + "'");
              return c.retBool(!c.sys.input.blocked() && (key->mouse ? IsMouseButtonDown(key->code) : IsKeyDown(key->code)));
          });

    // ---- world ----
    auto& W = worldClass;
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
    W.add("raycast", {Param("x", F), Param("y", F), Param("z", F), Param("dx", F), Param("dy", F), Param("dz", F)}, "device",
          "First thing along (x,y,z) + (dx,dy,dz), or null. world.hitX/Y/Z give the point",
          [](Call& c) {
              const Vector3 o = c.vec(0), d = c.vec(3);
              const auto hit = c.sys.scene->physics().raycast({o.x, o.y, o.z}, {d.x, d.y, d.z});
              c.sys.lastRay.hit = hit.has_value();
              if (!hit) return c.retDevice(entt::null);
              c.sys.lastRay.point = {hit->point.x, hit->point.y, hit->point.z};
              return c.retDevice(c.sys.entityOf(hit->userData));
          });
    W.add("getHitX", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.point.x); });
    W.add("getHitY", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.point.y); });
    W.add("getHitZ", {}, "float", "", [](Call& c) { return c.retFloat(c.sys.lastRay.point.z); });
    W.add("getTime", {}, "float", "Seconds since Play", [](Call& c) { return c.retFloat(static_cast<float>(c.sys.time)); });

    // ---- audio ----
    audioClass.add("play", {Param("file", S)}, "", "Play a sound from assets/audio",
                   [](Call& c) { c.sys.audio.playOneShot(c.sys.audioRoot / c.str(0)); return c.ok(); });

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

    globals = {{"input", &inputClass}, {"world", &worldClass}, {"audio", &audioClass}, {"math", &mathClass}};
}

bool ScriptSystem::Impl::CallMethod(FName device, FName method, Args args, FSwagValue& out, FString& err) {
    entt::entity self = entt::null;
    const DeviceClass* cls = classOf(lower(device.S), &self);
    if (!cls) return err = FString::Printf("There's no device called '%s'", device.S.c_str()), false;
    if (self != entt::null && !scene->registry().valid(self))
        return err = FString::Printf("'%s' isn't in the scene anymore", device.S.c_str()), false;

    const std::string name = lower(method.S);
    const Method* m = cls->find(name);
    if (!m && args.IsEmpty()) m = cls->find("get" + name); // me.x -> getX()
    if (!m) {
        TArray<FString> known;
        for (const Method& k : cls->methods) known.Add(k.info.Name.ToString());
        err = FString::Printf("'%s' doesn't have a function called '%s'%s", device.S.c_str(), method.S.c_str(),
                              Swag::Suggest(method.ToString(), known).S.c_str());
        return false;
    }

    // Same rules as FSwagNativeDevices: exact types, except an int may go where a float is wanted.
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
ScriptSystem::ScriptSystem(const fs::path& assetRoot, Input& input, AudioEngine& audio)
    : impl_(std::make_unique<Impl>(assetRoot, input, audio)) {}

ScriptSystem::~ScriptSystem() { stop(); }

void ScriptSystem::start(Scene& scene) {
    stop();
    Impl& s = *impl_;
    s.scene = &scene;
    s.time = 0.0;
    s.programs.clear(); // recompile against this scene's devices
    s.prefabCache.clear();
    s.rebuildDevices(scene.registry());
    scene.registry().on_construct<Tag>().connect<&Impl::markDirty>(s);
    scene.registry().on_destroy<Tag>().connect<&Impl::markDirty>(s);
    s.running = true;
    s.syncRunners();
    s.report(ScriptMessage::Kind::Info, "Started " + std::to_string(s.runners.size()) + " script(s)", 0);
}

void ScriptSystem::stop() {
    Impl& s = *impl_;
    if (!s.running) return;
    s.runners.clear();
    s.lastHit.clear();
    s.toDestroy.clear();
    s.scene->registry().on_construct<Tag>().disconnect<&Impl::markDirty>(s);
    s.scene->registry().on_destroy<Tag>().disconnect<&Impl::markDirty>(s);
    s.scene = nullptr;
    s.running = false;
}

bool ScriptSystem::running() const noexcept { return impl_->running; }

void ScriptSystem::setAssetRoot(const fs::path& assetRoot) {
    stop();
    Impl& s = *impl_;
    s.files.setRoot(assetRoot / "scripts");
    s.prefabRoot = assetRoot / "prefabs";
    s.audioRoot = assetRoot / "audio";
    s.programs.clear();
    s.prefabCache.clear();
    s.byName.clear();
    s.nameOf.clear();
    clearMessages();
}

void ScriptSystem::fixedUpdate(float dt) {
    Impl& s = *impl_;
    if (!s.running) return;
    s.time += dt;
    s.instructions = 0;

    s.syncDevices();
    s.emitPhysicsEvents(); // from the physics step that just ran
    s.syncRunners();       // new Script components and spawned entities start here

    for (auto& [e, r] : s.runners) {
        if (r.vm->HasFailed()) continue;
        s.currentFile = &r.path;
        r.vm->Tick(dt, kBudgetPerStep, s);
        s.instructions += static_cast<uint32_t>(r.vm->InstructionsLastTick());
    }
    s.currentFile = nullptr;
    s.flushDestroyed();
}

void ScriptSystem::validate(const Scene& scene) {
    Impl& s = *impl_;
    if (s.running) return;
    s.rebuildDevices(scene.registry());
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

const std::vector<ScriptArgInfo>& ScriptSystem::args(const std::string& raw) {
    Impl& s = *impl_;
    const auto path = s.gamePath(raw);
    fs::path real;
    if (!path || !s.files.resolve(view(*path), real)) return s.noArgs;
    std::error_code ec;
    const auto stamp = fs::last_write_time(real, ec);
    auto& slot = s.argCache[*path];
    if (!ec && slot.stamp == stamp) return slot.args;
    slot = {stamp, {}};

    std::ifstream in(real, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string source = ss.str();
    const FSwagCompileResult r = Swag::Compile(FStringView(std::string_view(source)), FSwagDialect{}, s, &s.files, FString(*path));
    if (!r.Program.IsValid()) return slot.args; // errors show in the Console / code editor
    for (const FSwagArgSpec& spec : r.Program->Args) slot.args.push_back({spec.Name.S, fromSwag(spec.Default), {}, {}, 0, 0});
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
    for (int32 i = 0; i < program.Args.Num(); ++i) {
        const FSwagArgSpec& spec = program.Args[i];
        it->second.vm->SetArg(spec.Name, i < values.Num() && !values[i].IsNull() ? values[i] : spec.Default);
    }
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
    }
}

std::span<const ScriptMessage> ScriptSystem::messages() const noexcept { return impl_->log; }

void ScriptSystem::clearMessages() {
    impl_->log.clear();
    impl_->errors = 0;
}

uint32_t ScriptSystem::errorCount() const noexcept { return impl_->errors; }

std::string ScriptSystem::deviceName(entt::entity e) const {
    const auto it = impl_->nameOf.find(e);
    return it == impl_->nameOf.end() ? std::string{} : it->second;
}

std::vector<std::string> ScriptSystem::listScripts() const {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path& root = impl_->files.root();
    for (const auto& entry : fs::recursive_directory_iterator(root, ec))
        if (entry.is_regular_file() && entry.path().extension() == ".swag") out.push_back(fs::relative(entry.path(), root).generic_string());
    std::ranges::sort(out);
    return out;
}

const fs::path& ScriptSystem::scriptRoot() const noexcept { return impl_->files.root(); }

uint32_t ScriptSystem::instructionsLastStep() const noexcept { return impl_->instructions; }

} // namespace eng
