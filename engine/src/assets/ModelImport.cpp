#include "engine/assets/ModelImport.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

#include <nlohmann/json.hpp>
#include <raymath.h>

namespace eng {
namespace {
std::filesystem::path sidecar(const std::filesystem::path& model) {
    std::filesystem::path p = model;
    p += ".import.json";
    return p;
}
} // namespace

Quaternion ModelImport::rotation() const {
    const Quaternion up = zUp ? QuaternionFromAxisAngle({1, 0, 0}, -PI / 2) : QuaternionIdentity(); // Z-up -> Y-up: (x, y, z) -> (x, z, -y)
    return QuaternionMultiply(QuaternionFromAxisAngle({0, 1, 0}, static_cast<float>(turn) * DEG2RAD), up); // up first, then the turn
}

Matrix ModelImport::matrix() const { return MatrixMultiply(MatrixScale(scale, scale, scale), QuaternionToMatrix(rotation())); }

ModelImport ModelImport::read(const std::filesystem::path& modelFile) {
    ModelImport m;
    std::ifstream in(sidecar(modelFile));
    if (!in) return m;
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_object()) return m;
    m.zUp = j.value("up", std::string("y")) == "z";
    m.turn = (static_cast<int>(std::lround(j.value("turn", 0.0) / 90.0)) * 90 % 360 + 360) % 360;
    m.scale = std::clamp(j.value("scale", 1.0f), 1e-4f, 1e4f);
    return m;
}

bool ModelImport::write(const std::filesystem::path& modelFile) const {
    std::error_code ec;
    if (identity()) return std::filesystem::remove(sidecar(modelFile), ec), true;
    std::ofstream out(sidecar(modelFile));
    out << nlohmann::json{{"up", zUp ? "z" : "y"}, {"turn", turn}, {"scale", scale}}.dump(2) << '\n';
    return static_cast<bool>(out);
}

} // namespace eng
