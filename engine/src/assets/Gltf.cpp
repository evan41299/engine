#include "engine/assets/Gltf.hpp"

#include <cstdint>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/core/Platform.hpp"

namespace eng::gltf {
namespace {

std::string decode(std::string_view uri) { // %XX escapes
    std::string out;
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size()) {
            const auto hex = [](char c) { return c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0'; };
            out += static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
            i += 2;
        } else {
            out += uri[i];
        }
    }
    return out;
}

nlohmann::json document(const std::filesystem::path& file, std::string* binary = nullptr) {
    std::ifstream in(file, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    std::string ext = utf8(file.extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".glb") { // header (12), then the JSON chunk: length, type, data
        if (bytes.size() < 20 || bytes.compare(0, 4, "glTF") != 0) return {};
        uint32_t len = 0;
        std::memcpy(&len, bytes.data() + 12, 4);
        if (20 + static_cast<size_t>(len) > bytes.size()) return {};
        if (binary && 28 + static_cast<size_t>(len) <= bytes.size()) { // the BIN chunk after it: length, type, data
            uint32_t binLen = 0;
            std::memcpy(&binLen, bytes.data() + 20 + len, 4);
            if (28 + static_cast<size_t>(len) + binLen <= bytes.size()) *binary = bytes.substr(28 + len, binLen);
        }
        bytes = bytes.substr(20, len);
    } else if (ext != ".gltf") {
        return {};
    }
    return nlohmann::json::parse(bytes, nullptr, false);
}

std::string base64(std::string_view in) {
    static constexpr std::string_view kChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    uint32_t acc = 0;
    int bits = 0;
    for (const char c : in) {
        const size_t v = kChars.find(c);
        if (v == std::string_view::npos) continue; // '=' padding, whitespace
        acc = acc << 6 | static_cast<uint32_t>(v);
        if ((bits += 6) >= 8) out += static_cast<char>(acc >> (bits -= 8) & 0xFF);
    }
    return out;
}

} // namespace

Document load(const std::filesystem::path& file) {
    Document d;
    std::string bin;
    nlohmann::json j = document(file, &bin);
    if (!j.is_object()) return d;
    for (const auto& b : j.value("buffers", nlohmann::json::array())) {
        const std::string uri = b.value("uri", std::string{});
        if (uri.empty()) {
            d.buffers.push_back(std::exchange(bin, {})); // the GLB's own chunk
        } else if (uri.starts_with("data:")) {
            const size_t comma = uri.find(',');
            d.buffers.push_back(comma == std::string::npos ? std::string{} : base64(std::string_view(uri).substr(comma + 1)));
        } else {
            std::ifstream in(file.parent_path() / fromUtf8(decode(uri)), std::ios::binary);
            d.buffers.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>{});
        }
    }
    d.json = std::make_shared<const nlohmann::json>(std::move(j));
    return d;
}

Floats read(const Document& doc, int index) {
    Floats out;
    if (!doc) return out;
    const nlohmann::json& j = *doc.json;
    const auto& accessors = j.value("accessors", nlohmann::json::array());
    if (index < 0 || static_cast<size_t>(index) >= accessors.size()) return out;
    const nlohmann::json& a = accessors[static_cast<size_t>(index)];
    static constexpr std::pair<std::string_view, int> kTypes[] = {{"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
    const std::string type = a.value("type", std::string{});
    for (const auto& [name, n] : kTypes)
        if (type == name) out.components = n;
    const int componentType = a.value("componentType", 0);
    const size_t size = componentType == 5126 || componentType == 5125 ? 4 : componentType == 5123 || componentType == 5122 ? 2 : 1;
    const size_t count = a.value("count", size_t{0});
    const int viewIndex = a.value("bufferView", -1);
    const auto& views = j.value("bufferViews", nlohmann::json::array());
    if (!out.components || viewIndex < 0 || static_cast<size_t>(viewIndex) >= views.size()) return out; // (no sparse-only accessors)
    const nlohmann::json& v = views[static_cast<size_t>(viewIndex)];
    const size_t buffer = v.value("buffer", size_t{0});
    if (buffer >= doc.buffers.size()) return out;
    const std::string& bytes = doc.buffers[buffer];
    const size_t elem = size * static_cast<size_t>(out.components);
    const size_t stride = v.value("byteStride", elem);
    const size_t start = v.value("byteOffset", size_t{0}) + a.value("byteOffset", size_t{0});
    if (count == 0 || start + stride * (count - 1) + elem > bytes.size()) return out;
    const bool normalized = a.value("normalized", false);
    out.values.resize(count * static_cast<size_t>(out.components));
    for (size_t i = 0; i < count; ++i)
        for (size_t c = 0; c < static_cast<size_t>(out.components); ++c) {
            const char* p = bytes.data() + start + i * stride + c * size;
            float f = 0;
            switch (componentType) {
            case 5126: std::memcpy(&f, p, 4); break;
            case 5125: { uint32_t u; std::memcpy(&u, p, 4); f = static_cast<float>(u); break; }
            case 5123: { uint16_t u; std::memcpy(&u, p, 2); f = static_cast<float>(u); if (normalized) f /= 65535.0f; break; }
            case 5122: { int16_t s; std::memcpy(&s, p, 2); f = static_cast<float>(s); if (normalized) f = std::max(f / 32767.0f, -1.0f); break; }
            case 5121: { const auto u = static_cast<uint8_t>(*p); f = static_cast<float>(u); if (normalized) f /= 255.0f; break; }
            case 5120: { const auto s = static_cast<int8_t>(*p); f = static_cast<float>(s); if (normalized) f = std::max(f / 127.0f, -1.0f); break; }
            default: out.values.clear(); return out;
            }
            out.values[i * static_cast<size_t>(out.components) + c] = f;
        }
    return out;
}

std::vector<External> externalFiles(const std::filesystem::path& file) {
    std::vector<External> out;
    const nlohmann::json doc = document(file);
    if (!doc.is_object()) return out;
    for (const char* list : {"buffers", "images"})
        if (const auto it = doc.find(list); it != doc.end() && it->is_array())
            for (const auto& item : *it)
                if (const auto uri = item.find("uri"); uri != item.end() && uri->is_string() && !uri->get<std::string>().starts_with("data:"))
                    out.push_back({decode(uri->get<std::string>()), std::strcmp(list, "buffers") == 0});
    return out;
}

std::optional<Material> mainMaterial(const std::filesystem::path& file, const std::filesystem::path& imageOut) {
    std::string bin;
    const nlohmann::json doc = document(file, &bin);
    if (!doc.is_object() || !doc.contains("materials") || !doc["materials"].is_array() || doc["materials"].empty()) return std::nullopt;
    // The one most primitives draw with.
    std::vector<int> uses(doc["materials"].size(), 0);
    if (const auto meshes = doc.find("meshes"); meshes != doc.end() && meshes->is_array())
        for (const auto& m : *meshes)
            for (const auto& p : m.value("primitives", nlohmann::json::array()))
                if (const int i = p.value("material", -1); i >= 0 && static_cast<size_t>(i) < uses.size()) ++uses[static_cast<size_t>(i)];
    const auto best = static_cast<size_t>(std::ranges::max_element(uses) - uses.begin());
    const nlohmann::json& m = doc["materials"][best];
    Material out;
    out.name = m.value("name", std::string{});
    out.doubleSided = m.value("doubleSided", false);
    const nlohmann::json pbr = m.value("pbrMetallicRoughness", nlohmann::json::object());
    if (const auto c = pbr.find("baseColorFactor"); c != pbr.end() && c->is_array() && c->size() == 4)
        for (size_t i = 0; i < 4; ++i) out.baseColor[i] = (*c)[i].get<float>();
    out.metallic = pbr.value("metallicFactor", 1.0f), out.roughness = pbr.value("roughnessFactor", 1.0f);
    if (const auto e = m.find("emissiveFactor"); e != m.end() && e->is_array() && e->size() == 3)
        for (size_t i = 0; i < 3; ++i) out.emissive[i] = (*e)[i].get<float>();
    // Its base color image: a file beside it, or bytes in a buffer view (written out).
    const int tex = pbr.contains("baseColorTexture") ? pbr["baseColorTexture"].value("index", -1) : -1;
    const auto& textures = doc.value("textures", nlohmann::json::array());
    const int src = tex >= 0 && static_cast<size_t>(tex) < textures.size() ? textures[static_cast<size_t>(tex)].value("source", -1) : -1;
    const auto& images = doc.value("images", nlohmann::json::array());
    if (src < 0 || static_cast<size_t>(src) >= images.size()) return out;
    const nlohmann::json& img = images[static_cast<size_t>(src)];
    if (const std::string uri = img.value("uri", std::string{}); !uri.empty() && !uri.starts_with("data:")) {
        out.albedo = file.parent_path() / fromUtf8(decode(uri));
        return out;
    }
    const int view = img.value("bufferView", -1);
    const auto& views = doc.value("bufferViews", nlohmann::json::array());
    if (view < 0 || static_cast<size_t>(view) >= views.size() || bin.empty()) return out;
    const nlohmann::json& v = views[static_cast<size_t>(view)];
    const size_t offset = v.value("byteOffset", size_t{0}), length = v.value("byteLength", size_t{0});
    if (v.value("buffer", 0) != 0 || offset + length > bin.size()) return out;
    std::filesystem::path to = imageOut;
    to += img.value("mimeType", std::string{}) == "image/jpeg" ? ".jpg" : ".png";
    std::ofstream(to, std::ios::binary).write(bin.data() + offset, static_cast<std::streamsize>(length));
    out.albedo = to;
    return out;
}

std::string problem(const std::filesystem::path& file) {
    for (const External& x : externalFiles(file)) {
        std::error_code ec;
        if (x.buffer && !std::filesystem::exists(file.parent_path() / fromUtf8(x.path), ec)) return "missing " + x.path + " (copy it next to " + utf8(file.filename()) + ")";
    }
    return {};
}

} // namespace eng::gltf
