#include "engine/render/weather/Spray.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

namespace eng {

namespace {
struct Kind { // how each kind moves and looks
    float perMetre;     // spawned per metre a body moves, per metre of its footprint
    float up0, up1;     // m/s thrown up
    float out;          // m/s thrown outward (and backward along the motion's share below)
    float carry;        // share of the body's velocity it takes
    float gravity, drag;
    float life0, life1; // s
    float size0, size1; // m: born, at death (a puff grows, a splash doesn't much)
};
constexpr Kind kSnow{30.0f, 0.8f, 2.0f, 0.9f, 0.35f, 3.5f, 2.5f, 0.45f, 0.9f, 0.07f, 0.32f};
constexpr Kind kWater{24.0f, 1.2f, 2.8f, 0.7f, 0.25f, 9.81f, 0.4f, 0.3f, 0.55f, 0.035f, 0.07f};
} // namespace

// Curl noise: the curl of a smooth potential field, so the flow has no sources or sinks (it swirls, it doesn't bunch up
// or thin out). P = (sin(ky + t) cos(kz), sin(kz + 1.3t) cos(kx), sin(kx + 0.7t) cos(ky)), its curl analytic.
Vector3 curl(Vector3 p, float t) {
    constexpr float k = 1.1f; // 1 / m: eddies about 5 m across
    const float cx = std::cos(k * p.x), cy = std::cos(k * p.y), cz = std::cos(k * p.z);
    // dP3/dy - dP2/dz, dP1/dz - dP3/dx, dP2/dx - dP1/dy
    const float p3y = -k * std::sin(k * p.x + 0.7f * t) * std::sin(k * p.y), p2z = k * std::cos(k * p.z + 1.3f * t) * cx;
    const float p1z = -k * std::sin(k * p.y + t) * std::sin(k * p.z), p3x = k * std::cos(k * p.x + 0.7f * t) * cy;
    const float p2x = -k * std::sin(k * p.z + 1.3f * t) * std::sin(k * p.x), p1y = k * std::cos(k * p.y + t) * cz;
    return {p3y - p2z, p1z - p3x, p2x - p1y};
}

float SprayPool::random() {
    rng_ ^= rng_ << 13, rng_ ^= rng_ >> 17, rng_ ^= rng_ << 5;
    return static_cast<float>(rng_ >> 8) * (1.0f / 16777216.0f);
}

void SprayPool::clear() {
    pos_.clear(), vel_.clear(), age_.clear(), life_.clear(), size_.clear(), angle_.clear(), kind_.clear(), color_.clear(), instances_.clear();
    gravity_.clear(), drag_.clear(), wind_.clear(), grow_.clear();
    lo_ = hi_ = {};
}

void SprayPool::update(std::span<const InteractionContact> contacts, std::span<const Scene::Cloud> clouds, const SpraySettings& s, float dt) {
    if (dt <= 0.0f) return;
    time_ += dt;
    const float windEffect = std::clamp(s.windEffect, 0.0f, 2.0f), swirl = std::clamp(s.turbulence, 0.0f, 2.0f) * 0.9f;
    // Age, move, and drop the dead (swap-remove: order doesn't matter, they're dithered: no sorting).
    for (size_t i = 0; i < age_.size();) {
        age_[i] += dt;
        if (age_[i] >= life_[i]) {
            const size_t last = age_.size() - 1;
            pos_[i] = pos_[last], vel_[i] = vel_[last], age_[i] = age_[last], life_[i] = life_[last], size_[i] = size_[last],
            angle_[i] = angle_[last], kind_[i] = kind_[last], color_[i] = color_[last];
            gravity_[i] = gravity_[last], drag_[i] = drag_[last], wind_[i] = wind_[last], grow_[i] = grow_[last];
            pos_.pop_back(), vel_.pop_back(), age_.pop_back(), life_.pop_back(), size_.pop_back(), angle_.pop_back(), kind_.pop_back(), color_.pop_back();
            gravity_.pop_back(), drag_.pop_back(), wind_.pop_back(), grow_.pop_back();
            continue;
        }
        vel_[i].y -= gravity_[i] * dt;
        // Air drag pulls it toward the air's own motion: the wind, and eddies in it (curl noise). Light snow follows
        // the air closely, drops barely.
        const Vector3 c = curl(pos_[i], time_);
        const float w = wind_[i];
        const Vector3 air{(s.wind.x * windEffect + c.x * swirl) * w, c.y * swirl * 0.5f * w, (s.wind.y * windEffect + c.z * swirl) * w};
        vel_[i] = Vector3Add(vel_[i], Vector3Scale(Vector3Subtract(air, vel_[i]), std::min(drag_[i] * dt, 1.0f)));
        pos_[i] = Vector3Add(pos_[i], Vector3Scale(vel_[i], dt));
        ++i;
    }
    // Spawn: by how far each body moved through it and how big its footprint is (a fraction left over: by chance).
    const float amount = std::clamp(s.amount, 0.0f, 4.0f), scale = std::clamp(s.size, 0.25f, 4.0f);
    for (const InteractionContact& c : contacts) {
        const bool water = c.channel == kInteractWater;
        const Kind& k = water ? kWater : kSnow;
        const float speed = Vector3Length(c.velocity);
        const float want = amount * k.perMetre * speed * dt * std::max(c.size, 0.15f) * std::min(speed / 2.0f, 1.0f); // walking pace and up: full
        int n = static_cast<int>(want);
        if (random() < want - static_cast<float>(n)) ++n;
        const Vector3 dir = speed > 1e-3f ? Vector3Scale(c.velocity, 1.0f / speed) : Vector3{0, 0, 0};
        for (int j = 0; j < n && age_.size() < kMax; ++j) {
            const float a = random() * 6.2831853f, r = std::sqrt(random()) * c.size * 0.8f;
            const Vector3 o{std::cos(a), 0.0f, std::sin(a)};
            pos_.push_back({c.point.x + o.x * r, c.point.y + 0.03f, c.point.z + o.z * r});
            const float out = k.out * (0.4f + random());
            vel_.push_back({c.velocity.x * k.carry + o.x * out - dir.x * out * 0.3f, k.up0 + (k.up1 - k.up0) * random() * std::min(speed / 3.0f + 0.4f, 1.3f),
                            c.velocity.z * k.carry + o.z * out - dir.z * out * 0.3f});
            age_.push_back(0.0f);
            life_.push_back(k.life0 + (k.life1 - k.life0) * random());
            size_.push_back((0.7f + 0.6f * random()) * scale);
            angle_.push_back(random() * 6.2831853f + (water ? 100.0f : 0.0f)); // (Spray.material.glsl: water's angle +100)
            kind_.push_back(water ? 1 : 0);
            color_.push_back(water ? s.water : s.snow);
            gravity_.push_back(k.gravity), drag_.push_back(k.drag), wind_.push_back(1.0f), grow_.push_back(k.size1 / k.size0);
            size_.back() *= k.size0;
        }
    }
    // Clouds: each puffs at its rate (a fraction left over: by chance), out of a ball around its middle; at most
    // kMaxDust puffs at once (a building coming down shouldn't fill the screen, or starve the snow).
    size_t clouded = static_cast<size_t>(std::ranges::count(kind_, uint8_t{2}));
    for (const Scene::Cloud& cl : clouds) {
        const CloudEffect& e = cl.effect;
        const float want = e.rate * dt;
        int n = static_cast<int>(want);
        if (random() < want - static_cast<float>(n)) ++n;
        for (int j = 0; j < n && age_.size() < kMax && clouded < kMaxDust; ++j, ++clouded) {
            Vector3 o{random() * 2.0f - 1.0f, random() * 2.0f - 1.0f, random() * 2.0f - 1.0f};
            o = Vector3Scale(o, 1.0f / std::max(Vector3Length(o), 1e-3f));
            pos_.push_back(Vector3Add(cl.at, Vector3Scale(o, std::cbrt(random()) * e.radius)));
            const float out = e.outSpeed * (0.3f + random());
            vel_.push_back({cl.velocity.x * e.carry + o.x * out, e.upSpeed * (0.25f + 1.5f * random()) + cl.velocity.y * e.carry, cl.velocity.z * e.carry + o.z * out});
            age_.push_back(0.0f);
            life_.push_back(std::max(e.life * (1.0f + e.lifeSpread * (2.0f * random() - 1.0f)), 0.05f));
            size_.push_back(e.size * (0.7f + 0.6f * random()));
            angle_.push_back(random() * 6.2831853f);
            kind_.push_back(2);
            const float shade = 1.0f + e.colorSpread * (2.0f * random() - 1.0f);
            const auto ch = [&](unsigned char v) { return static_cast<unsigned char>(std::clamp(static_cast<float>(v) * shade, 0.0f, 255.0f)); };
            color_.push_back({ch(e.color.r), ch(e.color.g), ch(e.color.b), e.color.a});
            gravity_.push_back(-e.rise), drag_.push_back(e.drag), wind_.push_back(e.wind), grow_.push_back(e.growTo / std::max(e.size, 1e-3f));
        }
    }
    // Cards: position and size in the model matrix, colour and fade in the tint, angle and age (particle.glsl).
    instances_.resize(age_.size());
    lo_ = {1e30f, 1e30f, 1e30f}, hi_ = {-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < age_.size(); ++i) {
        const Color& col = kind_[i] == 2 ? color_[i] : kind_[i] == 1 ? s.water : s.snow;
        const float t = age_[i] / life_[i];
        const float sz = size_[i] * (1.0f + (grow_[i] - 1.0f) * std::sqrt(t));
        const float fade = std::min(t * 10.0f, 1.0f) * std::min((1.0f - t) / (kind_[i] == 2 ? 0.7f : 0.4f), 1.0f); // dust thins out slowly
        Instance& in = instances_[i];
        std::fill(std::begin(in.model), std::end(in.model), 0.0f);
        in.model[0] = in.model[5] = sz, in.model[10] = in.model[15] = 1.0f;
        in.model[12] = pos_[i].x, in.model[13] = pos_[i].y, in.model[14] = pos_[i].z;
        in.tint[0] = col.r / 255.0f, in.tint[1] = col.g / 255.0f, in.tint[2] = col.b / 255.0f, in.tint[3] = col.a / 255.0f * fade;
        in.data[0] = in.data[1] = 0.0f, in.data[2] = angle_[i], in.data[3] = t;
        const Vector3 h{sz, sz, sz};
        lo_ = Vector3Min(lo_, Vector3Subtract(pos_[i], h)), hi_ = Vector3Max(hi_, Vector3Add(pos_[i], h));
    }
    if (age_.empty()) lo_ = hi_ = {};
}

} // namespace eng
