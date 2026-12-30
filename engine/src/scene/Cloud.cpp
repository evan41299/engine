#include "engine/scene/Cloud.hpp"

#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "engine/assets/AssetManager.hpp"
#include "engine/scene/SceneSerializer.hpp"

namespace eng {

void CloudEffect::fields(Fields& f) {
    f("rate", rate, {.min = 1, .max = 2000, .tip = "Puffs a second while it lasts"});
    f("duration", duration, {.min = 0.05f, .max = 20, .tip = "Seconds it keeps puffing"});
    f("radius", radius, {.min = 0, .max = 10, .tip = "Puffs start within this many metres of where it's played"});
    f("size", size, {.min = 0.02f, .max = 5, .tip = "Metres across, a puff as it's born"});
    f("growTo", growTo, {.min = 0.02f, .max = 10, .tip = "Metres across at the end of its life"});
    f("life", life, {.min = 0.1f, .max = 20, .tip = "Seconds a puff lives"});
    f("lifeSpread", lifeSpread, {.min = 0, .max = 1, .tip = "Give or take this much of its life, at random"});
    f("outSpeed", outSpeed, {.min = 0, .max = 20, .tip = "m/s it's thrown outward"});
    f("upSpeed", upSpeed, {.min = -10, .max = 20, .tip = "m/s it's thrown up"});
    f("rise", rise, {.min = -10, .max = 10, .tip = "m/s\xC2\xB2 up: warm smoke rises, dust barely, grit (negative) falls"});
    f("drag", drag, {.min = 0, .max = 10, .tip = "How quickly it slows to the air's own motion: high hangs and drifts, low flies"});
    f("wind", wind, {.min = 0, .max = 2, .tip = "How much the wind and its eddies carry it (World Settings > Weather)"});
    f("carry", carry, {.min = 0, .max = 1, .tip = "How much of what it was played from's motion it takes along"});
    f("color", color, {.tip = "Its colour (alpha: how thick)"});
    f("colorSpread", colorSpread, {.min = 0, .max = 1, .tip = "Each puff a little lighter or darker"});
}

std::optional<CloudEffect> CloudEffect::load(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) return std::nullopt;
    std::stringstream text;
    text << in.rdbuf();
    CloudEffect c;
    if (!scene_io::fieldsFromJson(text.str(), [&](Fields& f) { c.fields(f); })) return std::nullopt;
    return c;
}

bool CloudEffect::save(const std::filesystem::path& file) const {
    CloudEffect copy = *this;
    std::ofstream out(file);
    return static_cast<bool>(out << scene_io::fieldsToJson([&](Fields& f) { copy.fields(f); }) << '\n');
}

namespace clouds {

std::optional<CloudEffect> get(const AssetManager& assets, std::string_view key) {
    struct Entry {
        std::filesystem::file_time_type stamp;
        std::optional<CloudEffect> effect;
    };
    static std::mutex lock;
    static std::unordered_map<std::string, Entry> cache;
    const std::filesystem::path file = assets.path(key);
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec) return std::nullopt;
    const std::scoped_lock hold(lock);
    Entry& e = cache[file.string()];
    if (!e.effect || e.stamp != stamp) e = {stamp, CloudEffect::load(file)};
    return e.effect;
}

CloudEffect dust(const AssetManager& assets) { return get(assets, "engine:effects/Dust.cloud.json").value_or(CloudEffect{}); }

} // namespace clouds

} // namespace eng
