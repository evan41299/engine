// The VCam plugin's editor module: /vcam on the Http plugin's server. A phone aims and moves a Camera
// entity (Edit and Simulate), the viewport looks through it, the phone gets a small JPEG of the shot
// when it asks (optional), and Record counts down, records the move and makes a sequence of it.
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>

#include <imgui.h>
#include <raylib.h>
#include <raymath.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/scene/CameraLens.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/Sequence.hpp>

#include <http/Server.hpp>

#include "EditorExtensions.hpp"
#include "Preview.hpp"
#include "VCam.hpp"
#include "panels/Panels.hpp"

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using eng::EntityId;
using Rec = vcam::Controller::Rec;

struct Settings {
    float speed = 3.0f;      // m/s at full stick
    float smoothing = 0.5f;  // 0 raw .. 0.95 floaty
    float countdown = 3.0f;  // seconds before a take starts
    bool look = true;        // the viewport looks through the VCam while someone pilots it
    bool preview = true;     // the phone may ask for the shot
    int previewWidth = 360, previewFps = 8, quality = 55;
};

struct State {
    vcam::Controller ctl;
    vcam::Rig rig;
    vcam::Preview preview;
    Settings set;
    EntityId camera;
    bool mounted = false, lookingThrough = false;
    // recording
    Rec rec = Rec::Idle;
    double recAt = 0.0; // countdown: when it ends; recording: when it started
    double nextSample = 0.0;
    std::vector<vcam::Sample> take;
    vcam::Sample lastFrame; // the camera last frame (samples between frames are blended)
    std::string lastTake, message;
    // the shot (the server's threads hand it out)
    std::mutex shotMutex;
    std::string shot;
    double shotWanted = -100.0, shotAt = -100.0;
};

State& state() {
    static State s;
    return s;
}

double now() { return GetTime(); }

json cameras(eng::Scene& scene) {
    json list = json::array();
    for (const auto [e, cam, tag] : scene.registry().view<const eng::CameraComponent, const eng::Tag>().each()) list.push_back({{"id", scene.idOf(e).str()}, {"name", tag.name}});
    return list;
}

/// The take as a new sequence (sequences/VCam_Take_001...), opened in the Sequencer.
void finishTake(EditorContext& ctx, State& st) {
    st.rec = Rec::Idle;
    const entt::entity e = ctx.scene.find(st.camera);
    if (st.take.size() < 2 || e == entt::null) return (void)(st.message = "The take was too short");
    const auto& cam = ctx.scene.registry().get<eng::CameraComponent>(e);
    const auto* tag = ctx.scene.registry().try_get<eng::Tag>(e);
    const eng::seq::Sequence s = vcam::toSequence(st.take, {st.camera, {}, tag ? tag->name : std::string("VCam")}, cam.physical, eng::lens::filmHeight(cam, 0.0f));
    std::string key;
    std::error_code ec;
    for (int i = 1; key.empty() || fs::exists(ctx.scene.assets().path(key), ec); ++i) key = std::format("sequences/VCam_Take_{:03}.sequence.json", i);
    fs::create_directories(ctx.scene.assets().path(key).parent_path(), ec);
    if (!eng::seq::save(s, ctx.scene.assets().path(key))) return (void)(st.message = "Couldn't save " + key);
    st.lastTake = key, st.message = std::format("Saved {} ({:.1f} s)", fs::path(key).filename().string(), s.length);
    eng::http::server().note(st.message);
    if (ctx.openSequence) ctx.openSequence(key);
    st.take.clear();
}

entt::entity makeCamera(EditorContext& ctx) {
    eng::Scene& scene = ctx.scene;
    const entt::entity e = scene.create("VCam");
    auto& cam = scene.registry().emplace<eng::CameraComponent>(e);
    cam.primary = false, cam.physical = true, cam.focalLength = 35.0f;
    // Where the viewport is looking from, if it says; else a little back from the middle.
    auto& t = scene.registry().get<eng::TransformComponent>(e);
    t.position = {0, 1.6f, 6};
    if (ctx.remote.record) ctx.remote.record(199, "Make VCam", scene.idOf(e), ""); // an undo step (and the editor's)
    return e;
}

void command(EditorContext& ctx, State& st, const json& c) {
    const std::string what = c.value("do", std::string{});
    if (what == "pick") {
        if (const auto id = EntityId::parse(c.value("id", std::string{})); id && ctx.scene.find(*id) != entt::null) st.camera = *id, st.rig.recenter();
    } else if (what == "new") {
        st.camera = ctx.scene.idOf(makeCamera(ctx)), st.rig.recenter();
    } else if (what == "recenter") {
        st.rig.recenter();
    } else if (what == "record") {
        if (st.rec == Rec::Idle) st.rec = Rec::Countdown, st.recAt = now() + st.set.countdown, st.message.clear();
        else if (st.rec == Rec::Countdown) st.rec = Rec::Idle, st.message = "Cancelled";
        else finishTake(ctx, st);
    }
}

void tick(EditorContext& ctx) {
    State& st = state();
    const double t = now();
    const int run = ctx.runState ? ctx.runState() : 0;
    for (const json& c : st.ctl.takeCommands()) command(ctx, st, c);

    auto& reg = ctx.scene.registry();
    entt::entity e = ctx.scene.find(st.camera);
    if (e != entt::null && !reg.all_of<eng::CameraComponent>(e)) e = entt::null;
    const std::string pilot = st.ctl.pilot(t);
    if (e == entt::null && !pilot.empty()) // someone's here and nothing's picked: a VCam in the level, or the first camera
        for (const auto [c, cam, tag] : reg.view<const eng::CameraComponent, const eng::Tag>().each())
            if (e == entt::null || tag.name == "VCam") e = c, st.camera = ctx.scene.idOf(c);

    // Play: the game's cameras are the view; the VCam waits (a take in progress ends).
    if (run == 2) {
        if (st.rec == Rec::Recording) finishTake(ctx, st);
        st.rec = Rec::Idle;
        st.message = pilot.empty() ? std::string{} : "Waiting: the game is playing (Edit or Simulate)";
    } else if (e != entt::null) {
        if (const auto in = st.ctl.latest(t)) {
            const auto pose = eng::hierarchy::worldPose(reg, e);
            const vcam::Pose next = st.rig.step({pose.position, pose.rotation}, *in, GetFrameTime(), st.set.speed, st.set.smoothing);
            eng::hierarchy::setWorldPose(reg, e, next.position, next.rotation);
            auto& cam = reg.get<eng::CameraComponent>(e);
            if (cam.physical) cam.focalLength = in->focal;
            else cam.fov = 2.0f * std::atan(eng::lens::filmHeight(cam, 0.0f) / (2.0f * in->focal)) * RAD2DEG;
            cam.focusDistance = in->focus, cam.depthOfField = in->dof;
        }
        if (pilot.empty() && st.rec != Rec::Idle) { // they left (or their phone slept): the take ends there
            if (st.rec == Rec::Recording) finishTake(ctx, st);
            st.rec = Rec::Idle;
        }
        const auto now = [&] { // where it is this frame, as a sample at `s` seconds into the take
            const auto pose = eng::hierarchy::worldPose(reg, e);
            const auto& cam = reg.get<eng::CameraComponent>(e);
            return vcam::Sample{static_cast<float>(t - st.recAt), {pose.position, pose.rotation}, eng::lens::focalLength(cam, 0.0f), cam.focusDistance, cam.depthOfField};
        };
        if (st.rec == Rec::Countdown && t >= st.recAt) st.rec = Rec::Recording, st.recAt = t, st.nextSample = 0.0, st.take.clear(), st.lastFrame = now();
        if (st.rec == Rec::Recording) {
            // 30 samples a second on the sequence's frames, each in between this frame and the last: the
            // editor's frames don't line up with them (and at under 30 fps several fall in one frame).
            const vcam::Sample cur = now();
            for (; cur.t >= st.nextSample; st.nextSample += 1.0 / 30.0) {
                const float span = cur.t - st.lastFrame.t;
                vcam::Sample s = vcam::mix(st.lastFrame, cur, span > 1e-6f ? (static_cast<float>(st.nextSample) - st.lastFrame.t) / span : 1.0f);
                s.t = static_cast<float>(st.nextSample);
                st.take.push_back(s);
            }
            st.lastFrame = cur;
            if (t - st.recAt > 600.0) finishTake(ctx, st); // ten minutes: enough
        }
    }

    // The viewport looks through it while someone pilots (and gives it back after).
    const bool look = st.set.look && e != entt::null && run != 2 && (!pilot.empty() || st.rec != Rec::Idle);
    if (look) ctx.lookThrough = e, st.lookingThrough = true;
    else if (st.lookingThrough) {
        if (ctx.lookThrough == e || e == entt::null) ctx.lookThrough = entt::null;
        st.lookingThrough = false;
    }

    // The shot, when a phone asked for it lately.
    if (st.set.preview && look && ctx.viewportImage && t - st.shotWanted < 2.0 && t - st.shotAt >= 1.0 / std::max(st.set.previewFps, 1)) {
        std::string jpeg = st.preview.jpeg(ctx.viewportImage(), st.set.previewWidth, st.set.quality);
        std::scoped_lock lock(st.shotMutex);
        st.shot = std::move(jpeg), st.shotAt = t;
    }

    vcam::Controller::Status s;
    s.rec = st.rec;
    s.countdown = st.rec == Rec::Countdown ? static_cast<float>(st.recAt - t) : 0.0f;
    s.seconds = st.rec == Rec::Recording ? static_cast<float>(t - st.recAt) : 0.0f;
    s.lastTake = st.lastTake, s.message = st.message;
    st.ctl.setStatus(s);
}

/// GET /vcam/api/state, POST /vcam/api/input (often: no main thread), POST /vcam/api/cmd, GET /vcam/shot.jpg.
void handle(EditorContext& ctx, const eng::http::Request& req, eng::http::Response& res) {
    State& st = state();
    auto& server = eng::http::server();
    const std::string name = req.param("name").empty() ? req.remote : req.param("name");
    if (req.path == "/" && req.method == "GET") {
        std::ifstream in(eng::plugins::enginePluginDir() / "VCam" / "content" / "web" / "index.html", std::ios::binary);
        std::ostringstream page;
        page << in.rdbuf();
        return in ? res.page(page.str()) : res.error(500, "index.html is missing from the VCam plugin's content/web");
    }
    const auto answer = [&](bool you) {
        const auto s = st.ctl.status();
        static constexpr const char* kRec[]{"idle", "countdown", "recording"};
        return json{{"you", you},
                    {"pilot", st.ctl.pilot(now())},
                    {"rec", kRec[static_cast<int>(s.rec)]},
                    {"countdown", s.countdown},
                    {"seconds", s.seconds},
                    {"lastTake", s.lastTake},
                    {"message", s.message},
                    {"preview", st.set.preview},
                    {"secure", server.serving_https()}};
    };
    if (req.path == "/api/input" && req.method == "POST") {
        const json body = json::parse(req.body, nullptr, false);
        if (!body.is_object()) return res.error(400, "Expected JSON");
        return res.json(answer(st.ctl.input(name, vcam::Input::fromJson(body), now())));
    }
    if (req.path == "/api/state" && req.method == "GET") {
        server.seen(name, req.remote, "VCam");
        json out = answer(st.ctl.pilot(now()) == name);
        json more = server.onMain([&ctx] {
            const entt::entity e = ctx.scene.find(state().camera);
            json lens = json::object();
            if (e != entt::null)
                if (const auto* cam = ctx.scene.registry().try_get<eng::CameraComponent>(e))
                    lens = {{"focal", eng::lens::focalLength(*cam, 0.0f)}, {"focus", cam->focusDistance}, {"dof", cam->depthOfField}};
            return json{{"cameras", cameras(ctx.scene)}, {"camera", e != entt::null ? state().camera.str() : std::string{}}, {"lens", lens}};
        });
        out.update(more);
        return res.json(out);
    }
    if (req.path == "/api/cmd" && req.method == "POST") {
        const json body = json::parse(req.body, nullptr, false);
        if (!body.is_object()) return res.error(400, "Expected JSON");
        const std::string what = body.value("do", std::string{});
        if (what == "takeover") st.ctl.takeOver(name, now());
        else if (what == "release") st.ctl.release(name);
        else if (st.ctl.pilot(now()) != name && !st.ctl.pilot(now()).empty()) return res.json({{"error", st.ctl.pilot(now()) + " is piloting"}}, 409);
        else st.ctl.command(name, body);
        return res.json(answer(st.ctl.pilot(now()) == name));
    }
    if (req.path == "/shot.jpg" && req.method == "GET") {
        std::scoped_lock lock(st.shotMutex);
        st.shotWanted = now();
        if (st.shot.empty()) return res.notFound();
        res.text(st.shot, "image/jpeg");
        res.headers.emplace_back("Cache-Control", "no-store");
        return;
    }
    res.notFound();
}

void settings() {
    State& st = state();
    Settings& s = st.set;
    const std::string pilot = st.ctl.pilot(now());
    ImGui::Text("Piloting: %s", pilot.empty() ? "nobody" : pilot.c_str());
    if (!pilot.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Let go")) st.ctl.release(pilot);
    }
    if (!st.lastTake.empty()) ImGui::TextDisabled("Last take: %s", st.lastTake.c_str());
    ImGui::Checkbox("The viewport looks through it", &s.look);
    ImGui::SetItemTooltip("While someone pilots (or a take records), the viewport shows the VCam's view");
    ImGui::SetNextItemWidth(160);
    ImGui::SliderFloat("Move speed", &s.speed, 0.2f, 20.0f, "%.1f m/s", ImGuiSliderFlags_Logarithmic);
    ImGui::SetNextItemWidth(160);
    ImGui::SliderFloat("Smoothing", &s.smoothing, 0.0f, 0.95f, "%.2f");
    ImGui::SetItemTooltip("Steadies a shaky hand (and hides the network's hiccups); more is floatier");
    ImGui::SetNextItemWidth(160);
    ImGui::SliderFloat("Countdown", &s.countdown, 0.0f, 10.0f, "%.0f s");
    ImGui::Checkbox("Phones can see the shot", &s.preview);
    ImGui::SetItemTooltip("A small JPEG of the viewport, only while a phone has its preview on (a little GPU read back each time)");
    ImGui::BeginDisabled(!s.preview);
    ImGui::SetNextItemWidth(160);
    ImGui::SliderInt("Preview width", &s.previewWidth, 160, 960, "%d px");
    ImGui::SetNextItemWidth(160);
    ImGui::SliderInt("Preview rate", &s.previewFps, 1, 20, "%d fps");
    ImGui::SetNextItemWidth(160);
    ImGui::SliderInt("JPEG quality", &s.quality, 10, 95);
    ImGui::EndDisabled();
}

class VCamEditorModule final : public eng::plugins::Module {
public:
    void startup() override {
        editor::extensions::addTicker({"VCam", [](EditorContext& ctx) {
                                           State& st = state();
                                           if (!st.mounted) {
                                               st.mounted = true;
                                               eng::http::Mount m{"/vcam", "VCam", "A phone as a virtual camera: aim, move, zoom, focus, record a take",
                                                                  [&ctx](const eng::http::Request& req, eng::http::Response& res) { handle(ctx, req, res); }, settings, true};
                                               eng::http::server().mount(std::move(m));
                                           }
                                           tick(ctx);
                                       }});
    }
    void shutdown() override {
        eng::http::server().unmount("/vcam");
        editor::extensions::removeTicker("VCam");
        state().mounted = false;
    }
};

} // namespace

ENGINE_MODULE(VCamEditor, VCamEditorModule);
