// The Http plugin's server, over real HTTP on localhost.
#include <cstdio>
#include <filesystem>
#include <future>
#include <vector>

#include <httplib.h>

#include "http/Server.hpp"

using namespace eng;
using json = nlohmann::json;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}
} // namespace

int main() {
    http::Server& s = http::server();
    s.mount({"/pad", "Controller", "A phone as a gamepad", [](const http::Request& req, http::Response& res) {
                 if (req.path == "/") return res.page("<p>pad page</p>");
                 if (req.path == "/api/press") return res.json({{"button", req.param("b")}, {"body", req.body}, {"method", req.method}});
                 res.notFound();
             }});
    s.mount({"/pad/admin", "Admin", "", [](const http::Request& req, http::Response& res) { res.text("admin " + req.path); }});
    int port = 18621;
    std::string error;
    while (!s.start(port, false, &error) && port < 18650) ++port;
    check(s.running() && s.url("/pad").find(":" + std::to_string(port) + "/pad/?t=" + s.token()) != std::string::npos, "listens; the link has the port, the mount and the token");
    httplib::Client cli("127.0.0.1", port);
    const std::string t = "?t=" + s.token();
    const httplib::Headers auth{{"X-Token", s.token()}};

    check(cli.Get("/")->status == 403 && cli.Get("/pad/")->status == 403 && cli.Post("/pad/api/press", "", "text/plain")->status == 403, "no token: nothing");
    const auto home = cli.Get("/" + t);
    check(home && home->status == 200 && home->body.find("Controller") != std::string::npos && home->body.find("/pad/" + t) != std::string::npos,
          "the home page lists the mounts, with the token in their links");
    const auto bare = cli.Get("/pad" + t);
    check(bare && bare->status == 302 && bare->get_header_value("Location") == "/pad/" + t, "/pad goes to /pad/ (relative links work)");
    const auto page = cli.Get("/pad/" + t), press = cli.Post("/pad/api/press?b=a", auth, "down", "text/plain");
    const json pj = json::parse(press->body);
    check(page->body == "<p>pad page</p>" && pj["button"] == "a" && pj["body"] == "down" && pj["method"] == "POST", "a mount gets its requests, its own path");
    check(cli.Get("/pad/admin/x", auth)->body == "admin /x" && cli.Get("/padding", auth)->status == 404 && cli.Get("/nothing", auth)->status == 404,
          "the longest prefix wins; nothing else matches");

    // onMain: the handler waits for the main thread's next pump.
    s.mount({"/main", "Main", "", [](const http::Request&, http::Response& res) {
                 res.json(http::server().onMain([] { return json{{"on", "main"}}; }));
             }});
    auto asked = std::async(std::launch::async, [&] { return httplib::Client("127.0.0.1", port).Get("/main/x", auth); });
    std::vector<std::string> notes;
    while (asked.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready) s.pump([&](const std::string& n) { notes.push_back(n); });
    check(json::parse(asked.get()->body)["on"] == "main", "onMain runs on the thread that pumps");
    const auto quick = s.onMain([] { return json{{"x", 1}}; }, std::chrono::milliseconds(20));
    s.pump();
    check(quick.contains("error"), "nobody pumping: onMain gives up with an error");

    s.seen("Ana", "1.2.3.4", "Controller");
    s.note("Ana pressed A");
    s.pump([&](const std::string& n) { notes.push_back(n); });
    check(s.people().size() == 1 && s.people()[0].where == "Controller" && notes.size() == 2 && s.recent().back() == "Ana pressed A", "who's here; notes for the console");

    s.setRequireToken(false);
    const bool open = cli.Get("/pad/")->status == 200 && s.url("/pad").find("?t=") == std::string::npos;
    s.setRequireToken(true);
    const std::string old = s.token();
    s.newToken();
    check(open && cli.Get("/pad/", auth)->status == 403 && old != s.token(), "the token off (plain links), on again; a new token retires the old");
    s.unmount("/pad");
    check(cli.Get("/pad/?t=" + s.token())->status == 404, "unmounted: gone");
    s.stop();
    check(!s.running() && !httplib::Client("127.0.0.1", port).Get("/"), "stops");

    { // limits: one thread, no keep-alive, a 1 MB cap; four clients at once still all get answers
        s.setLimits({.threads = 0, .maxThreads = 4, .keepAliveSeconds = 0, .maxBodyMB = 1});
        const http::Limits l = s.limits();
        s.setRequireToken(false);
        s.mount({"/echo", "Echo", "", [](const http::Request& req, http::Response& res) { res.text(std::to_string(req.body.size())); }});
        const bool started = s.start(port, false, &error);
        std::vector<std::future<int>> all;
        for (int i = 0; i < 4; ++i)
            all.push_back(std::async(std::launch::async, [port] { auto r = httplib::Client("127.0.0.1", port).Post("/echo/", std::string(1000, 'x'), "text/plain"); return r ? r->status : 0; }));
        bool allOk = true;
        for (auto& f : all) allOk &= f.get() == 200;
        auto big = httplib::Client("127.0.0.1", port).Post("/echo/", std::string(2 << 20, 'x'), "text/plain");
        s.stop();
        s.setLimits({});
        s.setRequireToken(true);
        check(started && l.threads == 1 && l.maxThreads == 4 && allOk && (!big || big->status == 413), "limits: clamped, a small pool grows to answer everyone, big bodies refused");
    }
#ifdef CPPHTTPLIB_MBEDTLS_SUPPORT
    { // HTTPS: a certificate made and kept, the link says https, a client gets through (it doesn't trust it: no check)
        const auto dir = std::filesystem::temp_directory_path() / "eng_http_tls";
        std::filesystem::remove_all(dir);
        s.setCertDir(dir);
        s.setHttps(true);
        s.mount({"/s", "Secure", "", [](const http::Request&, http::Response& res) { res.text("secret"); }, {}, true});
        const bool started = s.start(port, false, &error);
        httplib::SSLClient sc("127.0.0.1", port);
        sc.enable_server_certificate_verification(false);
        const auto r = sc.Get("/s/?t=" + s.token());
        const bool plainRefused = !httplib::Client("127.0.0.1", port).Get("/s/?t=" + s.token());
        const std::string cert = std::filesystem::exists(dir / "cert.pem") ? "made" : "";
        s.stop();
        const auto again = std::filesystem::last_write_time(dir / "cert.pem");
        (void)s.start(port, false, &error); // the same certificate, not a new one
        const bool kept = std::filesystem::last_write_time(dir / "cert.pem") == again;
        s.stop();
        s.setHttps(false);
        s.unmount("/s");
        check(started && r && r->status == 200 && r->body == "secret" && plainRefused && !cert.empty() && kept && s.anyNeedsHttps() == false,
              ("HTTPS: self-signed certificate made once, served, plain HTTP refused (" + error + ")").c_str());
        std::filesystem::remove_all(dir);
    }
#endif
    std::printf(failures ? "FAILED (%d failed)\n" : "OK (0 failed)\n", failures);
    return failures ? 1 : 0;
}
