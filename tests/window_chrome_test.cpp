// Editor title bar (editor/src/WindowChrome): window buttons, dragging and edge resizing, driven with
// simulated ImGui input against a fake OS window. No real window or GPU.
#include "WindowChrome.hpp"

#include <cmath>
#include <cstdio>
#include <imgui.h>

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

/// The OS side: a window on a 3000x2000 desktop. ImGui hears about the cursor like raylib does, through
/// window-relative events that may lag behind a move (`lag` frames), as they do on Windows.
struct FakeOs {
    static inline Vector2 cursor{}, pos{100, 100}, size{1280, 720}, restored{1280, 720};
    static inline bool maximized = false;
    static inline int minimized = 0;
    static WindowOps ops() {
        return {.cursor = [] { return cursor; },
                .position = [] { return pos; },
                .size = [] { return size; },
                .move = [](int x, int y) { pos = {static_cast<float>(x), static_cast<float>(y)}; },
                .resize = [](int w, int h) { size = {static_cast<float>(w), static_cast<float>(h)}; },
                .maximized = [] { return maximized; },
                .minimize = [] { ++minimized; },
                .maximize =
                    [] {
                        restored = size;
                        maximized = true;
                        pos = {0, 0};
                        size = {3000, 2000};
                    },
                .restore =
                    [] {
                        maximized = false;
                        size = restored;
                    },
                .decorate = [](bool) {}};
    }
};

struct Harness {
    WindowChrome chrome{FakeOs::ops()};
    Vector2 heard{}; // the window-relative cursor ImGui last heard
    bool closed = false;
    Harness() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        unsigned char* px;
        int w, h;
        io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
        chrome.setCustom(true);
        frame();
    }
    ~Harness() { ImGui::DestroyContext(); }

    /// One editor frame. `stale`: ImGui gets the cursor relative to the window's previous position.
    void frame(bool stale = false) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = {FakeOs::size.x, FakeOs::size.y};
        const Vector2 local{FakeOs::cursor.x - FakeOs::pos.x, FakeOs::cursor.y - FakeOs::pos.y};
        if (!stale) heard = local;
        io.AddMousePosEvent(heard.x, heard.y);
        ImGui::NewFrame();
        if (ImGui::BeginMainMenuBar()) {
            ImGui::MenuItem("File");
            closed |= chrome.titleBar("Engine");
            ImGui::EndMainMenuBar();
        }
        chrome.edges();
        ImGui::Render();
        if (stale) heard = local; // the event finally arrives, measured against the old position
    }
    void at(float localX, float localY) { FakeOs::cursor = {FakeOs::pos.x + localX, FakeOs::pos.y + localY}; }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    [[nodiscard]] static float buttonX(int i) { // centre of window button i (0 min, 1 max, 2 close)
        const float h = ImGui::GetFrameHeight();
        return FakeOs::size.x - h * 1.5f * (3.0f - static_cast<float>(i) - 0.5f);
    }
};

void buttons() {
    Harness t;
    const float y = ImGui::GetFrameHeight() * 0.5f;
    t.at(Harness::buttonX(0), y);
    t.frame();
    t.click();
    check(FakeOs::minimized == 1, "minimize button minimizes");

    t.at(Harness::buttonX(1), y);
    t.frame();
    t.click();
    check(FakeOs::maximized, "maximize button maximizes");
    t.at(Harness::buttonX(1), y);
    t.frame();
    t.click();
    check(!FakeOs::maximized && FakeOs::size.x == 1280, "maximize button again restores");

    t.at(Harness::buttonX(2), y);
    t.frame();
    t.click();
    check(t.closed, "close button reports close");
}

void drag() {
    FakeOs::pos = {100, 100};
    Harness t;
    t.at(600, ImGui::GetFrameHeight() * 0.5f); // empty bar between the menus and the title
    t.frame();
    const Vector2 grab = FakeOs::cursor;
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    t.frame();
    for (int i = 1; i <= 20; ++i) {
        FakeOs::cursor = {grab.x + 15.0f * static_cast<float>(i), grab.y + 10.0f * static_cast<float>(i)};
        t.frame(true); // every event lags a move: the old code drifted further each frame
    }
    check(FakeOs::pos.x == 400 && FakeOs::pos.y == 300, "dragging moves the window exactly with the cursor");
    for (int i = 0; i < 10; ++i)
        t.frame(true); // cursor still: the window must stay put
    check(FakeOs::pos.x == 400 && FakeOs::pos.y == 300, "window stays under a still cursor");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    t.frame();

    // Dragging a maximized window restores it, keeping the grab point under the cursor.
    FakeOs::ops().maximize();
    t.frame();
    t.at(1500, ImGui::GetFrameHeight() * 0.5f); // halfway across
    t.frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    t.frame();
    FakeOs::cursor.y += 50;
    t.frame(true);
    check(!FakeOs::maximized && FakeOs::size.x == 1280, "dragging a maximized window restores it");
    check(std::fabs(FakeOs::cursor.x - FakeOs::pos.x - 640) < 1.0f,
          "restored window keeps the grab point proportional");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    t.frame();
}

void resize() {
    FakeOs::pos = {100, 100};
    FakeOs::size = {1280, 720};
    Harness t;
    t.at(1278, 400); // right edge
    t.frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    t.frame();
    FakeOs::cursor.x += 100;
    t.frame(true);
    check(FakeOs::size.x == 1380 && FakeOs::pos.x == 100, "right edge widens the window");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    t.frame();

    t.at(2, 400); // left edge: right side stays still
    t.frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    t.frame();
    FakeOs::cursor.x -= 50;
    t.frame(true);
    check(FakeOs::size.x == 1430 && FakeOs::pos.x == 50, "left edge widens leftwards");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    t.frame();
}

} // namespace

int main() {
    buttons();
    drag();
    resize();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
