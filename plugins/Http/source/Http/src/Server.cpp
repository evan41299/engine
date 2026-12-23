#include "http/Server.hpp"

#include <algorithm>
#include <future>
#include <random>

#include <fstream>
#include <sstream>

#include <httplib.h>

#include <engine/core/Platform.hpp>

#include "Tls.hpp"

namespace eng::http {
namespace {

std::string escape(std::string_view s) { // for the home page
    std::string out;
    for (const char c : s) {
        switch (c) {
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '&': out += "&amp;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

} // namespace

std::string Request::param(const std::string& name) const {
    const auto it = params.find(name);
    return it == params.end() ? std::string{} : it->second;
}

std::string Request::header(const std::string& name) const {
    for (const auto& [k, v] : headers) // case-insensitive, as HTTP's are
        if (std::ranges::equal(k, name, [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }))
            return v;
    return {};
}

void Response::json(const nlohmann::json& j, int code) {
    status = code, body = j.dump(), type = "application/json";
}

void Response::text(std::string s, std::string contentType, int code) {
    status = code, body = std::move(s), type = std::move(contentType);
}

void Response::page(std::string html) {
    text(std::move(html), "text/html; charset=utf-8");
    headers.emplace_back("Cache-Control", "no-store");
}

struct Server::Impl {
    std::unique_ptr<httplib::Server> http; // an SSLServer for HTTPS
};

namespace {

std::optional<std::string> readFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

/// This machine's certificate from `dir`, made (again) if missing or not for `hosts`.
std::optional<tls::Pem> certificate(const std::filesystem::path& dir, const std::vector<std::string>& hosts, std::string* error) {
    std::string want;
    for (const auto& h : hosts) want += h + "\n";
    const auto cert = readFile(dir / "cert.pem"), key = readFile(dir / "key.pem"), had = readFile(dir / "hosts.txt");
    if (cert && key && had == want) return tls::Pem{*cert, *key};
    auto made = tls::selfSigned(hosts, error);
    if (!made) return std::nullopt;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::ofstream(dir / "cert.pem", std::ios::binary) << made->cert;
    std::ofstream(dir / "key.pem", std::ios::binary) << made->key; // (a key for a LAN test server: not a secret worth more)
    std::ofstream(dir / "hosts.txt", std::ios::binary) << want;
    return made;
}

} // namespace

bool Server::httpsAvailable() noexcept { return tls::available(); }

void Server::setCertDir(std::filesystem::path dir) {
    std::scoped_lock lock(mutex_);
    certDir_ = std::move(dir);
}

std::filesystem::path Server::certDir() const {
    std::scoped_lock lock(mutex_);
    return certDir_.empty() ? platform::configDir() / "engine-http" : certDir_;
}

bool Server::anyNeedsHttps() const {
    std::scoped_lock lock(mutex_);
    return std::ranges::any_of(mounts_, &Mount::needsHttps);
}

Server::Server() { newToken(); }
Server::~Server() { stop(); }

Server& server() {
    static Server s;
    return s;
}

double Server::now() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - made_).count(); }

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

std::string Server::url(const std::string& prefix, bool network) const {
    std::string host = "localhost";
    if (network && lan_)
        if (std::string ip = lanAddress(); !ip.empty()) host = std::move(ip);
    std::string path = prefix.empty() || prefix == "/" ? "/" : prefix + "/";
    return (servingHttps_ ? "https://" : "http://") + host + ":" + std::to_string(port_) + path + (requireToken_ ? "?t=" + token() : "");
}

void Server::mount(Mount m) {
    std::scoped_lock lock(mutex_);
    std::erase_if(mounts_, [&](const Mount& x) { return x.prefix == m.prefix; });
    mounts_.push_back(std::move(m));
    std::ranges::sort(mounts_, {}, &Mount::prefix);
}

void Server::unmount(const std::string& prefix) {
    std::scoped_lock lock(mutex_);
    std::erase_if(mounts_, [&](const Mount& x) { return x.prefix == prefix; });
}

std::vector<Mount> Server::mounts() const {
    std::scoped_lock lock(mutex_);
    return mounts_;
}

nlohmann::json Server::onMain(std::function<nlohmann::json()> f, std::chrono::milliseconds timeout) {
    auto task = std::make_shared<std::packaged_task<nlohmann::json()>>(std::move(f));
    std::future<nlohmann::json> done = task->get_future();
    {
        std::scoped_lock lock(mutex_);
        jobs_.emplace_back([task] { (*task)(); });
    }
    pending_ = true;
    if (done.wait_for(timeout) != std::future_status::ready) return {{"error", "The editor or game is busy (a long frame, a loading screen or a dialog): try again"}};
    return done.get();
}

void Server::note(std::string text) {
    std::scoped_lock lock(mutex_);
    notes_.push_back(text);
    pending_ = true;
    recent_.push_back(std::move(text));
    if (recent_.size() > 50) recent_.erase(recent_.begin());
}

void Server::pump(const std::function<void(const std::string&)>& note) {
    if (!pending_.exchange(false, std::memory_order_acquire)) return; // most frames: nothing queued, no lock
    std::vector<std::function<void()>> jobs;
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

void Server::seen(const std::string& name, const std::string& address, const std::string& where) {
    std::scoped_lock lock(mutex_);
    auto it = std::ranges::find_if(people_, [&](const Person& p) { return p.name == name && p.address == address; });
    if (it == people_.end()) {
        people_.push_back({name, address, where, now()});
        notes_.push_back(name + " connected (" + address + ")");
        pending_ = true;
        return;
    }
    it->where = where, it->seen = now();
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

void Server::dispatch(const Request& req, Response& res) {
    if (requireToken_) {
        const std::string t = token();
        if (req.header("X-Token") != t && req.param("t") != t) {
            if (req.method == "GET" && !req.path.contains("/api/"))
                return res.text("<p style='font-family:sans-serif'>Open the link (or scan the QR code) from the <b>Web Server</b> window: it has the access token.</p>",
                                "text/html; charset=utf-8", 403);
            return res.error(403, "Wrong or missing token: open the link from the Web Server window");
        }
    }
    // The longest prefix that matches: /ide/api/files goes to /ide with path /api/files.
    std::vector<Mount> list = mounts();
    const Mount* best = nullptr;
    for (const Mount& m : list)
        if ((req.path == m.prefix || req.path.starts_with(m.prefix + "/")) && (!best || m.prefix.size() > best->prefix.size())) best = &m;
    if (!best) {
        if (req.path != "/") return res.notFound();
        // Home: what's here. Links keep the token.
        const std::string t = requireToken_ ? "?t=" + token() : "";
        std::string html = "<!DOCTYPE html><meta name=viewport content='width=device-width,initial-scale=1'><title>Engine</title>"
                           "<body style='background:#16181d;color:#d7dae0;font:16px system-ui,sans-serif;max-width:560px;margin:40px auto;padding:0 16px'>"
                           "<h2 style='color:#ffb347'>On this server</h2>";
        if (list.empty()) html += "<p>Nothing yet: turn on a plugin that uses it (Web Edit...).</p>";
        for (const Mount& m : list)
            if (!m.title.empty()) // untitled: a redirect or helper, not a page to list
                html += "<p><a style='color:#8ecbff;font-size:20px' href='" + escape(m.prefix) + "/" + t + "'>" + escape(m.title) +
                        "</a><br><span style='color:#8a909c'>" + escape(m.description) + "</span></p>";
        return res.page(html);
    }
    if (req.path == best->prefix && req.method == "GET") { // /ide -> /ide/ (so the page's relative links work)
        res.status = 302;
        res.headers.emplace_back("Location", best->prefix + "/" + (requireToken_ ? "?t=" + token() : ""));
        return;
    }
    Request inner = req;
    inner.path = req.path == best->prefix ? "/" : req.path.substr(best->prefix.size());
    best->handle(inner, res);
}

void Server::setLimits(const Limits& l) {
    std::scoped_lock lock(mutex_);
    limits_ = l;
    limits_.threads = std::clamp(l.threads, 1, 256);
    limits_.maxThreads = std::clamp(l.maxThreads, limits_.threads, 1024);
    limits_.keepAliveSeconds = std::clamp(l.keepAliveSeconds, 0, 120);
    limits_.maxBodyMB = std::clamp(l.maxBodyMB, 1, 4096);
}

Limits Server::limits() const {
    std::scoped_lock lock(mutex_);
    return limits_;
}

bool Server::start(int port, bool lan, std::string* error) {
    stop();
    impl_ = std::make_unique<Impl>();
    servingHttps_ = false;
    if (https_) {
        if (!tls::available()) {
            if (error) *error = "This build has no HTTPS (ENGINE_HTTP_TLS off)";
            return impl_.reset(), false;
        }
#ifdef CPPHTTPLIB_MBEDTLS_SUPPORT
        tls::init();
        std::vector<std::string> hosts{"localhost", "127.0.0.1"};
        if (const std::string ip = lanAddress(); !ip.empty()) hosts.push_back(ip);
        std::string why;
        const auto pem = certificate(certDir(), hosts, &why);
        if (!pem) {
            if (error) *error = "HTTPS: no certificate (" + why + ")";
            return impl_.reset(), false;
        }
        auto ssl = std::make_unique<httplib::SSLServer>(httplib::SSLServer::PemMemory{pem->cert.c_str(), pem->cert.size(), pem->key.c_str(), pem->key.size(), nullptr, 0, nullptr});
        if (!ssl->is_valid()) {
            if (error) *error = "HTTPS: the certificate didn't load (delete " + utf8(certDir()) + " to make a new one)";
            return impl_.reset(), false;
        }
        impl_->http = std::move(ssl);
        servingHttps_ = true;
#endif
    }
    if (!impl_->http) impl_->http = std::make_unique<httplib::Server>();
    const Limits l = limits();
    impl_->http->new_task_queue = [l] { return new httplib::ThreadPool(size_t(l.threads), size_t(l.maxThreads)); };
    impl_->http->set_keep_alive_timeout(time_t(l.keepAliveSeconds)).set_keep_alive_max_count(l.keepAliveSeconds ? 100 : 1);
    impl_->http->set_payload_max_length(size_t(l.maxBodyMB) << 20);
    const auto handler = [this](const httplib::Request& hr, httplib::Response& hres) {
        Request req;
        req.method = hr.method, req.path = hr.path, req.body = hr.body, req.remote = hr.remote_addr;
        for (const auto& [k, v] : hr.params) req.params.emplace(k, v);
        for (const auto& [k, v] : hr.headers) req.headers.emplace(k, v);
        Response res;
        try {
            dispatch(req, res);
        } catch (const std::exception& e) {
            res.error(500, e.what());
        }
        hres.status = res.status;
        for (const auto& [k, v] : res.headers) hres.set_header(k, v);
        hres.set_content(res.body, res.type);
    };
    const char* any = R"(/.*)";
    impl_->http->Get(any, handler).Post(any, handler).Put(any, handler).Delete(any, handler).Patch(any, handler);
    if (!impl_->http->bind_to_port(lan ? "0.0.0.0" : "127.0.0.1", port)) {
        if (error) *error = "Port " + std::to_string(port) + " is taken (or not allowed): try another";
        impl_.reset();
        return false;
    }
    port_ = port, lan_ = lan;
    running_ = listening_ = true;
    thread_ = std::thread([this] {
        impl_->http->listen_after_bind(); // returns once stopped and its handlers are done
        listening_ = false;
    });
    return true;
}

void Server::stop() {
    if (impl_ && impl_->http) impl_->http->stop();
    while (listening_) { // a handler may be waiting for the main thread (this one): answer it
        pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (thread_.joinable()) thread_.join();
    impl_.reset();
    running_ = false;
    pump(); // nobody waits for these any more, but finish them
    std::scoped_lock lock(mutex_);
    people_.clear();
}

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

} // namespace eng::http
