#include "WebIDEServer.hpp"

#include <algorithm>
#include <fstream>
#include <future>
#include <random>
#include <sstream>

#include <httplib.h>

namespace webide {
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

void reply(httplib::Response& res, const json& j, int status = 200) {
    res.status = status;
    res.set_content(j.dump(), "application/json");
}

} // namespace

/// This computer's address on the local network (the route out, no packets sent), "" if none.
std::string lanAddress() {
#ifdef _WIN32
    using Socket = SOCKET;
    const Socket bad = INVALID_SOCKET;
#else
    using Socket = int;
    const Socket bad = -1;
#endif
    const Socket s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == bad) return {};
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_port = htons(53);
    inet_pton(AF_INET, "192.0.2.1", &to.sin_addr); // TEST-NET: never routed anywhere, only chooses the interface
    std::string out;
    if (::connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0) {
        sockaddr_in me{};
        socklen_t len = sizeof me;
        char buf[INET_ADDRSTRLEN]{};
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0 && inet_ntop(AF_INET, &me.sin_addr, buf, sizeof buf)) out = buf;
    }
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
    return out == "0.0.0.0" ? std::string{} : out;
}

Server::Server(std::vector<Root> roots, fs::path webDir, Assist assist) : roots_(std::move(roots)), webDir_(std::move(webDir)), assist_(std::move(assist)) {
    newToken();
}

Server::~Server() { stop(); }

void Server::newToken() {
    std::random_device rd;
    std::mt19937_64 rng((static_cast<uint64_t>(rd()) << 32) ^ rd());
    char buf[33];
    std::snprintf(buf, sizeof buf, "%016llx%016llx", static_cast<unsigned long long>(rng()), static_cast<unsigned long long>(rng()));
    std::scoped_lock lock(mutex_); // handlers read it on their threads
    token_ = buf;
}

std::string Server::token() const {
    std::scoped_lock lock(mutex_);
    return token_;
}

double Server::now() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count(); }

bool Server::editable(const fs::path& file) {
    const std::string ext = lower(utf8(file.extension()));
    return ext == ".swag" || ext == ".glsl" || ext == ".vs" || ext == ".fs";
}

std::string Server::version(const fs::path& file) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    if (ec) return {};
    const auto size = fs::file_size(file, ec);
    return std::to_string(time.time_since_epoch().count()) + "-" + std::to_string(ec ? 0 : size);
}

std::vector<File> Server::files() const {
    std::vector<File> out;
    for (const Root& r : roots_) {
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
            // The generated API headers (swag/api, assets/api) are rewritten by the editor: look, don't touch.
            f.readOnly = r.readOnly || utf8(rel).starts_with("api/") || utf8(rel).starts_with("swag/api/");
            out.push_back(std::move(f));
        }
    }
    // The roots in order (the project's first), then by folder and name.
    std::ranges::stable_sort(out, {}, [](const File& f) { return std::tie(f.folder, f.name); });
    std::ranges::stable_sort(out, {}, [this](const File& f) { return std::ranges::find(roots_, f.id.substr(0, f.id.find(':')), &Root::name) - roots_.begin(); });
    return out;
}

std::optional<fs::path> Server::resolve(std::string_view id, bool* readOnly) const {
    const size_t colon = id.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    const auto root = std::ranges::find(roots_, id.substr(0, colon), &Root::name);
    if (root == roots_.end()) return std::nullopt;
    const fs::path rel = fromUtf8(id.substr(colon + 1)).lexically_normal();
    if (rel.empty() || rel.is_absolute() || rel.has_root_name() || *rel.begin() == ".." || !editable(rel)) return std::nullopt; // inside it, a script or shader
    const std::string generic = utf8(rel);
    if (readOnly) *readOnly = root->readOnly || generic.starts_with("api/") || generic.starts_with("swag/api/");
    return root->dir / rel;
}

json Server::onMain(std::function<json()> f) {
    auto task = std::make_shared<std::packaged_task<json()>>(std::move(f));
    std::future<json> done = task->get_future();
    {
        std::scoped_lock lock(mutex_);
        jobs_.emplace_back([task] { (*task)(); });
    }
    if (done.wait_for(std::chrono::seconds(4)) != std::future_status::ready) return json{{"error", "The editor is busy (a long frame or a modal dialog): try again"}};
    return done.get();
}

void Server::note(std::string text) {
    std::scoped_lock lock(mutex_);
    notes_.push_back(text);
    recent_.push_back(std::move(text));
    if (recent_.size() > 50) recent_.erase(recent_.begin());
}

void Server::pump(const std::function<void(const std::string&)>& note) {
    std::deque<std::function<void()>> jobs;
    std::vector<std::string> notes;
    {
        std::scoped_lock lock(mutex_);
        jobs.swap(jobs_);
        notes.swap(notes_);
    }
    for (auto& j : jobs) j();
    if (note)
        for (const auto& n : notes) note(n);
}

std::vector<Person> Server::people() const {
    std::scoped_lock lock(mutex_);
    std::vector<Person> out;
    for (const Person& p : people_)
        if (now() - p.seen < 10.0) out.push_back(p);
    return out;
}

std::vector<std::string> Server::recent() const {
    std::scoped_lock lock(mutex_);
    return recent_;
}

bool Server::start(int port, bool lan, std::string* error) {
    stop();
    http_ = std::make_unique<httplib::Server>();
    routes();
    if (!http_->bind_to_port(lan ? "0.0.0.0" : "127.0.0.1", port)) {
        if (error) *error = "Port " + std::to_string(port) + " is taken (or not allowed): try another";
        http_.reset();
        return false;
    }
    port_ = port;
    running_ = true;
    listening_ = true;
    thread_ = std::thread([this] {
        http_->listen_after_bind(); // returns once stopped and its handlers are done
        listening_ = false;
    });
    return true;
}

void Server::stop() {
    if (http_) http_->stop();
    while (listening_) { // a handler may be waiting for the main thread (this one): answer it
        pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (thread_.joinable()) thread_.join();
    http_.reset();
    running_ = false;
    std::scoped_lock lock(mutex_);
    for (auto& j : jobs_) j(); // nobody's waiting for these past the timeout, but run them so their futures are done
    jobs_.clear();
    people_.clear();
}

void Server::routes() {
    httplib::Server& s = *http_;
    const auto allowed = [this](const httplib::Request& req) {
        if (!requireToken_) return true;
        const std::string t = token();
        return req.get_header_value("X-Token") == t || req.get_param_value("t") == t;
    };
    s.set_pre_routing_handler([allowed](const httplib::Request& req, httplib::Response& res) {
        if (req.path.starts_with("/api/") && !allowed(req)) {
            reply(res, {{"error", "Wrong or missing token: open the link from the editor's Web IDE window"}}, 403);
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    s.Get("/", [this, allowed](const httplib::Request& req, httplib::Response& res) {
        if (!allowed(req)) {
            res.status = 403;
            res.set_content("<p style='font-family:sans-serif'>Open the link shown in the editor's <b>Web IDE</b> window (it has the access token).</p>",
                            "text/html");
            return;
        }
        const auto page = readText(webDir_ / "index.html");
        if (!page) return res.status = 500, res.set_content("index.html is missing from the WebIDE plugin's content/web", "text/plain");
        res.set_header("Cache-Control", "no-store");
        res.set_content(*page, "text/html; charset=utf-8");
    });

    s.Get("/api/files", [this](const httplib::Request&, httplib::Response& res) {
        json list = json::array();
        for (const File& f : files()) list.push_back({{"id", f.id}, {"name", f.name}, {"folder", f.folder}, {"kind", f.kind}, {"readOnly", f.readOnly}});
        reply(res, {{"files", list}});
    });

    s.Get("/api/file", [this](const httplib::Request& req, httplib::Response& res) {
        bool readOnly = false;
        const auto file = resolve(req.get_param_value("id"), &readOnly);
        if (!file) return reply(res, {{"error", "Not a script or shader of this project"}}, 404);
        const auto text = readText(*file);
        if (!text) return reply(res, {{"error", "Can't read it"}}, 404);
        reply(res, {{"text", *text}, {"version", version(*file)}, {"readOnly", readOnly}});
    });

    s.Put("/api/file", [this](const httplib::Request& req, httplib::Response& res) {
        bool readOnly = false;
        const std::string id = req.get_param_value("id"), base = req.get_param_value("version");
        const auto file = resolve(id, &readOnly);
        if (!file) return reply(res, {{"error", "Not a script or shader of this project"}}, 404);
        if (readOnly) return reply(res, {{"error", "This file is read-only here"}}, 403);
        const std::string current = version(*file);
        if (base == "new" ? !current.empty() : current != base) // someone saved it since you opened it
            return reply(res, {{"error", current.empty() ? "It was deleted" : "It changed since you opened it"}, {"version", current}}, 409);
        std::error_code ec;
        fs::create_directories(file->parent_path(), ec);
        const fs::path temp = fs::path(*file) += ".webide-tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!(out << req.body)) return reply(res, {{"error", "Can't write it"}}, 500);
        }
        fs::rename(temp, *file, ec); // whole or not at all: the editor's hot reload never sees half a file
        if (ec) return fs::remove(temp, ec), reply(res, {{"error", "Can't write it: " + ec.message()}}, 500);
        const std::string who = req.get_param_value("name").empty() ? req.remote_addr : req.get_param_value("name");
        note(who + (base == "new" ? " made " : " saved ") + id);
        reply(res, {{"version", version(*file)}});
    });

    s.Get("/api/versions", [this](const httplib::Request& req, httplib::Response& res) {
        {
            std::scoped_lock lock(mutex_);
            const std::string name = req.get_param_value("name").empty() ? "someone" : req.get_param_value("name");
            auto it = std::ranges::find_if(people_, [&](const Person& p) { return p.name == name && p.address == req.remote_addr; });
            if (it == people_.end()) {
                people_.push_back({name, req.remote_addr, {}, 0.0});
                it = people_.end() - 1;
                notes_.push_back(name + " opened the Web IDE (" + req.remote_addr + ")");
            }
            it->file = req.get_param_value("file"), it->seen = now();
        }
        json versions = json::object();
        for (const File& f : files()) {
            bool ro = false;
            if (const auto p = resolve(f.id, &ro)) versions[f.id] = version(*p);
        }
        json people = json::array();
        for (const Person& p : this->people()) people.push_back({{"name", p.name}, {"file", p.file}});
        reply(res, {{"versions", versions}, {"people", people}});
    });

    s.Post("/api/assist", [this](const httplib::Request& req, httplib::Response& res) {
        const auto file = resolve(req.get_param_value("id"));
        if (!file) return reply(res, {{"error", "Not a script or shader of this project"}}, 404);
        json body = json::parse(req.body, nullptr, false);
        if (!body.is_object()) return reply(res, {{"error", "Expected JSON"}}, 400);
        const std::string action = req.get_param_value("action");
        if (!assist_) return reply(res, json::object());
        reply(res, onMain([this, action, path = *file, body = std::move(body)] { return assist_(action, path, body); }));
    });
}

} // namespace webide
