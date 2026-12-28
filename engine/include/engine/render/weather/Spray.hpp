#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <raylib.h>

#include "engine/render/Instancing.hpp"
#include "engine/render/InteractionMap.hpp"

namespace eng {

/// Spray: puffs of snow and splashes of water kicked up where bodies move through them (InteractionMap::contacts).
/// One pool for both (each particle remembers which it is: its colour, how it falls), simulated on the CPU and drawn
/// as one instanced draw of particle cards with engine:weather/materials/Spray.mat.json (a particle material: swap
/// its shape for a flipbook Picture there). Costs nothing while nothing moves through snow or water.
struct SpraySettings {
    float amount = 1.0f, size = 1.0f;
    Color snow{235, 240, 250, 255}, water{170, 195, 215, 200};
};

class SprayPool {
public:
    static constexpr size_t kMax = 4096;
    void update(std::span<const InteractionContact> contacts, const SpraySettings& s, float dt);
    void clear();
    [[nodiscard]] const std::vector<Instance>& instances() const noexcept { return instances_; }
    [[nodiscard]] size_t count() const noexcept { return age_.size(); }
    [[nodiscard]] Vector3 boundsMin() const noexcept { return lo_; }
    [[nodiscard]] Vector3 boundsMax() const noexcept { return hi_; }

private:
    float random();               // 0..1
    std::vector<Vector3> pos_, vel_;
    std::vector<float> age_, life_, size_, angle_;
    std::vector<uint8_t> water_;  // 1: a splash (else snow)
    std::vector<Instance> instances_;
    Vector3 lo_{}, hi_{};
    uint32_t rng_ = 0x9e3779b9u;
};

} // namespace eng
