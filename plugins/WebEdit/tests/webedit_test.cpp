// The Web Edit's mount on the Http server, over real HTTP on localhost.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>

#include <httplib.h>

#include "WebEditFiles.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}
void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}
} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / "eng_webedit";
    fs::remove_all(dir);
    write(dir / "project/scripts/door.swag", "arg Entity target\n");
    write(dir / "project/textures/rock.png", "not a script");
    write(dir / "project/api/Hands.swag", "// generated\n");
    write(dir / "engine/shaders/lit.fs", "void main() {}\n");
    write(dir / "web/index.html", "<html>the page</html>");

    auto files = std::make_shared<webedit::Files>(std::vector<webedit::Root>{{"project", dir / "project", false}, {"engine", dir / "engine", true}});
    eng::http::Server& server = eng::http::server();
    server.mount(webedit::mount(files, dir / "web", [](const std::string& action, const fs::path& file, const json& req) {
        return json{{"action", action}, {"file", file.filename().string()}, {"line", req.value("line", -1)}};
    }));
    int port = 18571;
    std::string error;
    while (!server.start(port, false, &error) && port < 18600) ++port;
    check(server.running(), "listens on localhost");
    httplib::Client cli("127.0.0.1", port);
    const httplib::Headers auth{{"X-Token", server.token()}};

    check(cli.Get("/edit/api/files")->status == 403 && cli.Get("/edit/")->status == 403, "no token: no files, no page");
    const auto page = cli.Get("/edit/?t=" + server.token());
    check(page && page->status == 200 && page->body.find("the page") != std::string::npos, "the page, with the token");

    const json list = json::parse(cli.Get("/edit/api/files", auth)->body)["files"];
    bool sawApi = false, sawShader = false, sawPng = false;
    for (const auto& f : list) {
        sawApi |= f["id"] == "project:api/Hands.swag" && f["readOnly"] == true;
        sawShader |= f["id"] == "engine:shaders/lit.fs" && f["kind"] == "shader" && f["readOnly"] == true;
        sawPng |= f["name"] == "rock.png";
    }
    check(list.size() == 3 && sawApi && sawShader && !sawPng, "scripts and shaders listed (generated headers and read-only roots marked)");

    const json doc = json::parse(cli.Get("/edit/api/file?id=project:scripts/door.swag", auth)->body);
    const std::string v1 = doc["version"];
    check(doc["text"] == "arg Entity target\n" && !v1.empty(), "a file and its version");

    const auto put = [&](const std::string& id, const std::string& version, const std::string& text) {
        return cli.Put("/edit/api/file?id=" + id + "&version=" + version + "&name=Ana", auth, text, "text/plain");
    };
    const auto saved = put("project:scripts/door.swag", v1, "arg Entity target\narg speed = 2\n");
    const std::string v2 = json::parse(saved->body).value("version", "");
    const auto stale = put("project:scripts/door.swag", v1, "old\n");
    check(saved->status == 200 && v2 != v1 && read(dir / "project/scripts/door.swag").find("speed") != std::string::npos && stale->status == 409 &&
              json::parse(stale->body)["version"] == v2 && read(dir / "project/scripts/door.swag").find("old") == std::string::npos,
          "saving: with the version it was opened at; a stale one is refused (409, the current version)");

    check(put("engine:shaders/lit.fs", json::parse(cli.Get("/edit/api/file?id=engine:shaders/lit.fs", auth)->body)["version"], "x")->status == 403 &&
              put("project:api/Hands.swag", "x", "x")->status == 403,
          "read-only: the engine's content (unless allowed) and generated headers");
    files->setReadOnly("engine", false); // Allow editing the engine's content
    check(put("engine:shaders/lit.fs", json::parse(cli.Get("/edit/api/file?id=engine:shaders/lit.fs", auth)->body)["version"], "void main() { }\n")->status == 200,
          "the engine's content, once allowed");
    check(put("project:../outside.swag", "new", "x")->status == 404 && put("project:scripts/../../outside.swag", "new", "x")->status == 404 &&
              put("project:textures/rock.png", "x", "x")->status == 404 && !fs::exists(dir / "outside.swag"),
          "nothing outside the roots, nothing but scripts and shaders");
    const auto made = put("project:scripts/new/thing.swag", "new", "on begin\n");
    check(made->status == 200 && fs::exists(dir / "project/scripts/new/thing.swag") && put("project:scripts/new/thing.swag", "new", "again")->status == 409,
          "a new file (version \"new\"), only if it isn't there");

    // Assist: answered on the main thread (pump), like the editor does once a frame.
    auto asked = std::async(std::launch::async, [&] {
        httplib::Client c("127.0.0.1", port);
        return c.Post("/edit/api/assist?id=project:scripts/door.swag&action=hover", httplib::Headers{{"X-Token", server.token()}}, R"({"text":"x","line":3})",
                      "application/json");
    });
    std::vector<std::string> notes;
    const auto collect = [&](const std::string& n) { notes.push_back(n); };
    while (asked.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready) server.pump(collect);
    const auto answer = asked.get();
    const json a = json::parse(answer->body);
    check(a["action"] == "hover" && a["file"] == "door.swag" && a["line"] == 3, "assist calls run on the main thread");

    const json versions = json::parse(cli.Get("/edit/api/versions?name=Ana&file=project:scripts/door.swag&ids=project:scripts/door.swag%0Aproject:nope.swag", auth)->body);
    const auto people = server.people();
    server.pump(collect);
    check(versions["versions"]["project:scripts/door.swag"] == v2 && versions["versions"].size() == 2 && versions["versions"]["project:nope.swag"] == "" && versions["poll"] == 3000 && people.size() == 1 && people[0].name == "Ana" && people[0].where == "Web Edit: project:scripts/door.swag" &&
              notes.size() >= 3,
          "versions of the open tabs only, the poll rate; who's here; saves noted for the console");

    { // the list is cached: a file that appears behind its back shows after invalidate() (or rescanS)
        webedit::Files f({{"project", dir / "project", false}});
        unsigned s1 = 0, s2 = 0, s3 = 0;
        const auto before = f.files(&s1)->size();
        std::ofstream(dir / "project/scripts/late.swag") << "on begin\n";
        const auto cached = f.files(&s2)->size();
        f.invalidate();
        const auto after = f.files(&s3)->size();
        check(cached == before && s2 == s1 && after == before + 1 && s3 != s1, "the file list is cached; invalidate() walks it again and bumps its stamp");
    }

    server.setRequireToken(false);
    const bool open = cli.Get("/edit/api/files")->status == 200 && cli.Get("/edit/")->status == 200;
    server.setRequireToken(true);
    check(open && cli.Get("/edit/api/files")->status == 403, "the token can be turned off (anyone who reaches the port) and on again");

    const std::string old = server.token();
    server.newToken();
    check(cli.Get("/edit/api/files", auth)->status == 403 && old != server.token(), "a new link: the old token stops working");
    server.stop();
    check(!server.running() && !httplib::Client("127.0.0.1", port).Get("/"), "stops");
    fs::remove_all(dir);
    std::printf(failures ? "FAILED (%d failed)\n" : "OK (0 failed)\n", failures);
    return failures ? 1 : 0;
}
