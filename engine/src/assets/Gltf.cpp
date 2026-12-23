#include "engine/assets/Gltf.hpp"

#include <cstdint>
#include <cstring>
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

nlohmann::json document(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    std::string ext = utf8(file.extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".glb") { // header (12), then the JSON chunk: length, type, data
        if (bytes.size() < 20 || bytes.compare(0, 4, "glTF") != 0) return {};
        uint32_t len = 0;
        std::memcpy(&len, bytes.data() + 12, 4);
        if (20 + static_cast<size_t>(len) > bytes.size()) return {};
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

std::string problem(const std::filesystem::path& file) {
    for (const External& x : externalFiles(file)) {
        std::error_code ec;
        if (x.buffer && !std::filesystem::exists(file.parent_path() / fromUtf8(x.path), ec)) return "missing " + x.path + " (copy it next to " + utf8(file.filename()) + ")";
    }
    return {};
}

} // namespace eng::gltf
