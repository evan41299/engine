// The Http plugin's runtime module: the shared server, pumped once a frame while the game runs, and
// console commands to run it from a game (a party game shows its URL / QR code itself, from Swag or C++).
#include <charconv>

#include <engine/core/Console.hpp>
#include <engine/game/Registry.hpp>
#include <engine/plugin/Plugins.hpp>

#include "http/Server.hpp"

namespace {

using namespace eng;

void pumpServer(game::Context&) {
    http::server().pump([](const std::string& n) { console().print("Http: " + n); });
}

class HttpModule final : public plugins::Module {
public:
    void startup() override {
        game::registry().addSystem({"Http.Pump", game::Phase::Frame, pumpServer, -100});
        Console& c = console();
        c.add({"http.start", "[port] [lan 0/1] [https 0/1]", "Start the web server (default 8079, on the network)", [](Console::Args a) {
                   int port = 8079, lan = 1, https = http::server().https() ? 1 : 0;
                   if (!a.empty()) std::from_chars(a[0].data(), a[0].data() + a[0].size(), port);
                   if (a.size() > 1) std::from_chars(a[1].data(), a[1].data() + a[1].size(), lan);
                   if (a.size() > 2) std::from_chars(a[2].data(), a[2].data() + a[2].size(), https);
                   http::server().setHttps(https != 0);
                   std::string error;
                   if (http::server().start(port, lan != 0, &error)) console().print("Web server: " + http::server().url());
                   else console().error(error);
               }});
        c.add({"http.stop", "", "Stop the web server", [](Console::Args) { http::server().stop(); }});
        c.add({"http.status", "", "The web server's address and what's on it", [](Console::Args) {
                   http::Server& s = http::server();
                   if (!s.running()) return console().print("Web server: off (http.start)");
                   console().print("Web server: " + s.url());
                   for (const auto& m : s.mounts()) console().print("  " + m.prefix + "  " + m.title);
               }});
    }
    void shutdown() override {
        http::server().stop();
        game::registry().removeSystem("Http.Pump");
        for (const char* name : {"http.start", "http.stop", "http.status"}) console().remove(name);
    }
};

} // namespace

ENGINE_MODULE(Http, HttpModule);
