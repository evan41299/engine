#include "engine/assets/Gltf.hpp"

#include <cstdint>
#include <cstring>
#include <algorithm>
#include <fstream>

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

} // namespace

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
