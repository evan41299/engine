#include <chrono>
#include "WebEditFiles.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace webedit {
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string utf8(const fs::path& p) {
    const auto s = p.generic_u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
fs::path fromUtf8(std::string_view s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size())); }

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::optional<std::string> readText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream s;
    s << in.rdbuf();
    return std::move(s).str();
}

/// The generated API headers (swag/api, assets/api) are rewritten by the editor: look, don't touch.
bool generated(const std::string& rel) { return rel.starts_with("api/") || rel.starts_with("swag/api/"); }

} // namespace

void Files::setReadOnly(const std::string& root, bool readOnly) {
    std::scoped_lock lock(mutex_);
    for (Root& r : roots_)
        if (r.name == root) r.readOnly = readOnly;
    stale_ = true;
}

bool Files::readOnly(const std::string& root) const {
    std::scoped_lock lock(mutex_);
    const auto it = std::ranges::find(roots_, root, &Root::name);
    return it == roots_.end() || it->readOnly;
}

bool Files::editable(const fs::path& file) {
    const std::string ext = lower(utf8(file.extension()));
    return ext == ".swag" || ext == ".glsl" || ext == ".vs" || ext == ".fs";
}

std::string Files::version(const fs::path& file) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    if (ec) return {};
    const auto size = fs::file_size(file, ec);
    return std::to_string(time.time_since_epoch().count()) + "-" + std::to_string(ec ? 0 : size);
}

Files::List Files::files(unsigned* stamp) const {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    {
        std::scoped_lock lock(mutex_);
        if (list_ && !stale_ && now - scanned_ < tuning.rescanS.load()) {
            if (stamp) *stamp = stamp_;
            return list_;
        }
        stale_ = false, scanned_ = now; // others asking meanwhile get the old list instead of walking too
    }
    auto fresh = std::make_shared<const std::vector<File>>(scan());
    std::scoped_lock lock(mutex_);
    const auto same = [](const File& a, const File& b) { return a.id == b.id && a.readOnly == b.readOnly; };
    if (!list_ || !std::ranges::equal(*list_, *fresh, same)) list_ = std::move(fresh), ++stamp_;
    if (stamp) *stamp = stamp_;
    return list_;
}

std::vector<File> Files::scan() const {
    std::vector<Root> roots;
    {
        std::scoped_lock lock(mutex_);
        roots = roots_;
    }
    std::vector<File> out;
    for (size_t ri = 0; ri < roots.size(); ++ri) {
        const Root& r = roots[ri];
        std::vector<File> mine;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(r.dir, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            const fs::path& p = it->path();
            if (it->is_directory(ec) && p.filename().string().starts_with(".")) { // .git, .cache
                it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec) || !editable(p)) continue;
            const fs::path rel = fs::relative(p, r.dir, ec);
            if (ec || rel.empty()) continue;
            File f;
            f.id = r.name + ":" + utf8(rel);
            f.name = utf8(p.filename());
            f.folder = utf8(fs::path(r.name) / rel.parent_path());
            f.kind = lower(utf8(p.extension())) == ".swag" ? "swag" : "shader";
            f.readOnly = r.readOnly || generated(utf8(rel));
            mine.push_back(std::move(f));
        }
        std::ranges::sort(mine, {}, [](const File& f) { return std::tie(f.folder, f.name); });
        out.insert(out.end(), std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end())); // the roots in order: the project's first
    }
    return out;
}

std::optional<fs::path> Files::resolve(std::string_view id, bool* readOnly) const {
    const size_t colon = id.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    std::scoped_lock lock(mutex_);
    const auto root = std::ranges::find(roots_, id.substr(0, colon), &Root::name);
    if (root == roots_.end()) return std::nullopt;
    const fs::path rel = fromUtf8(id.substr(colon + 1)).lexically_normal();
    if (rel.empty() || rel.is_absolute() || rel.has_root_name() || *rel.begin() == ".." || !editable(rel)) return std::nullopt; // inside it, a script or shader
    if (readOnly) *readOnly = root->readOnly || generated(utf8(rel));
    return root->dir / rel;
}

eng::http::Mount mount(std::shared_ptr<Files> files, fs::path webDir, Assist assist, Level level) {
    using eng::http::Request, eng::http::Response;
    auto handle = [files, webDir = std::move(webDir), assist = std::move(assist), level = std::move(level)](const Request& req, Response& res) {
        auto& server = eng::http::server();
        if (req.path == "/" && req.method == "GET") {
            const auto page = readText(webDir / "index.html");
            return page ? res.page(*page) : res.error(500, "index.html is missing from the WebEdit plugin's content/web");
        }
        if (req.path == "/api/files" && req.method == "GET") {
            json list = json::array();
            unsigned stamp = 0;
            for (const File& f : *files->files(&stamp)) list.push_back({{"id", f.id}, {"name", f.name}, {"folder", f.folder}, {"kind", f.kind}, {"readOnly", f.readOnly}});
            return res.json({{"files", list}, {"list", stamp}});
        }
        if (req.path == "/api/file" && req.method == "GET") {
            bool readOnly = false;
            const auto file = files->resolve(req.param("id"), &readOnly);
            if (!file) return res.error(404, "Not a script or shader of this project");
            const auto text = readText(*file);
            if (!text) return res.error(404, "Can't read it");
            return res.json({{"text", *text}, {"version", Files::version(*file)}, {"readOnly", readOnly}});
        }
        if (req.path == "/api/file" && req.method == "PUT") {
            bool readOnly = false;
            const std::string id = req.param("id"), base = req.param("version");
            const auto file = files->resolve(id, &readOnly);
            if (!file) return res.error(404, "Not a script or shader of this project");
            if (readOnly) return res.error(403, "This file is read-only here");
            const std::string current = Files::version(*file);
            if (base == "new" ? !current.empty() : current != base) // someone saved it since you opened it
                return res.json({{"error", current.empty() ? "It was deleted" : "It changed since you opened it"}, {"version", current}}, 409);
            std::error_code ec;
            fs::create_directories(file->parent_path(), ec);
            const fs::path temp = fs::path(*file) += ".webedit-tmp";
            {
                std::ofstream out(temp, std::ios::binary | std::ios::trunc);
                if (!(out << req.body)) return res.error(500, "Can't write it");
            }
            fs::rename(temp, *file, ec); // whole or not at all: the editor's hot reload never sees half a file
            if (ec) return fs::remove(temp, ec), res.error(500, "Can't write it: " + ec.message());
            if (base == "new") files->invalidate();
            server.note((req.param("name").empty() ? req.remote : req.param("name")) + (base == "new" ? " made " : " saved ") + id);
            return res.json({{"version", Files::version(*file)}});
        }
        if (req.path == "/api/versions" && req.method == "GET") {
            const std::string name = req.param("name").empty() ? "someone" : req.param("name"), file = req.param("file");
            server.seen(name, req.remote, "Web Edit" + (file.empty() ? std::string{} : ": " + file));
            json versions = json::object(); // only the open tabs': a stat each, never a walk of the project
            const std::string idList = req.param("ids");
            for (std::string_view ids = idList; !ids.empty();) {
                const size_t comma = std::min(ids.find('\n'), ids.size());
                if (const auto p = files->resolve(ids.substr(0, comma))) versions[std::string(ids.substr(0, comma))] = Files::version(*p);
                ids.remove_prefix(std::min(comma + 1, ids.size()));
            }
            unsigned stamp = 0;
            (void)files->files(&stamp);
            json people = json::array();
            for (const auto& p : server.people()) {
                const std::string prefix = "Web Edit: ";
                people.push_back({{"name", p.name}, {"file", p.where.starts_with(prefix) ? p.where.substr(prefix.size()) : std::string{}}});
            }
            const Tuning& t = files->tuning;
            return res.json({{"versions", versions}, {"list", stamp}, {"poll", t.pollMs.load()}, {"check", t.checkMs.load()}, {"people", people}});
        }
        if (req.path.starts_with("/api/level/") && level) {
            json args = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
            if (!args.is_object()) return res.error(400, "Expected JSON");
            for (const auto& [k, v] : req.params)
                if (k != "t" && !args.contains(k)) args[k] = v;
            if (!args.contains("name")) args["name"] = req.remote;
            const std::string action = req.path.substr(std::string_view("/api/level/").size());
            json out = server.onMain([level, action, args = std::move(args)] { return level(action, args); });
            const int status = out.value("status", 200);
            out.erase("status");
            return res.json(out, status);
        }
        if (req.path == "/api/assist" && req.method == "POST") {
            const auto file = files->resolve(req.param("id"));
            if (!file) return res.error(404, "Not a script or shader of this project");
            json body = json::parse(req.body, nullptr, false);
            if (!body.is_object()) return res.error(400, "Expected JSON");
            if (!assist) return res.json(json::object());
            return res.json(server.onMain([assist, action = req.param("action"), path = *file, body = std::move(body)] { return assist(action, path, body); }));
        }
        res.notFound();
    };
    return {"/edit", "Web Edit", "The project's Swag scripts and shaders: edit, save, errors and completion from the editor", std::move(handle), {}};
}

} // namespace webedit
