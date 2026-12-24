#include <cmath>
#include <cstdio>

#include <raylib.h>
#include <raymath.h>

#include <engine/scene/Components.hpp>

#include "VCam.hpp"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}
bool near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
Quaternion yaw(float deg) { return QuaternionFromAxisAngle({0, 1, 0}, deg * DEG2RAD); }
} // namespace

int main() {
    using namespace vcam;
    // ---- the rig ----
    Rig rig;
    const Pose cam{{0, 1, 0}, yaw(90)}; // looking down -X
    Input in;
    in.gyro = true, in.orient = yaw(-30); // the phone points somewhere else entirely
    Pose p = rig.step(cam, in, 1.0f / 60, 3.0f, 0.0f);
    check(near(Rig::yawOf(p.rotation), 90.0f, 0.01f), "the phone's heading is matched to the camera's when it starts");
    in.orient = yaw(-10); // the phone turns 20 degrees left
    p = rig.step(p, in, 1.0f / 60, 3.0f, 0.0f);
    check(near(Rig::yawOf(p.rotation), 110.0f, 0.01f), "then it turns as the phone turns");
    in.moveY = 1.0f;
    const Pose moved = rig.step({{0, 1, 0}, p.rotation}, in, 0.5f, 2.0f, 0.0f);
    const Vector3 fwd = eng::forwardOf(p.rotation);
    check(near(moved.position.x, fwd.x, 1e-3f) && near(moved.position.z, fwd.z, 1e-3f) && near(moved.position.y, 1.0f), "forward moves along the ground the way it looks (speed x time)");
    in.moveY = 0, in.rise = 1.0f;
    check(near(rig.step({{0, 1, 0}, p.rotation}, in, 0.5f, 2.0f, 0.0f).position.y, 2.0f), "up goes straight up");
    in.rise = 0;
    Rig smooth;
    in.orient = yaw(0);
    (void)smooth.step(cam, in, 1.0f / 60, 1, 0.9f);
    in.orient = yaw(60);
    const float halfway = Rig::yawOf(smooth.step(cam, in, 1.0f / 60, 1, 0.9f).rotation);
    check(halfway > 90.0f && halfway < 140.0f, "smoothing eases toward the aim instead of jumping");
    Rig drag;
    Input noGyro;
    noGyro.dragYaw = 15;
    const Pose start = drag.step(cam, noGyro, 1.0f / 60, 1, 0);
    noGyro.dragYaw = 45;
    check(near(Rig::yawOf(start.rotation), 90.0f, 0.01f) && near(Rig::yawOf(drag.step(start, noGyro, 1.0f / 60, 1, 0).rotation), 120.0f, 0.05f), "no gyro: dragging aims, from where it was");

    // ---- one pilot at a time ----
    Controller c;
    check(c.input("Ana", Input{}, 0.0) && !c.input("Ben", Input{}, 1.0) && c.pilot(1.0) == "Ana", "the first one in pilots; the next is ignored");
    check(c.input("Ben", Input{}, 0.0 + Controller::kGone + 1.0), "once they go quiet, someone else can");
    check(c.takeOver("Ana", 7.0) && c.pilot(7.0) == "Ana" && !c.takeCommands().empty() && !c.latest(9.0), "take over (and recenter for their phone); no input lately: nothing to apply");

    // ---- a take ----
    std::vector<Sample> take;
    for (int i = 0; i <= 60; ++i) { // two seconds: straight along X, turning at a steady rate, a zoom
        const float t = static_cast<float>(i) / 30.0f;
        take.push_back({t, {{t * 2.0f, 1, 0}, yaw(t * 10.0f)}, 35.0f + t * 10.0f, 4.0f, false});
    }
    const eng::seq::Binding b{eng::EntityId{42}, {}, "VCam"};
    const auto s = toSequence(take, b, true, 24.0f);
    check(s.tracks.size() == 3 && near(s.length, 2.0f) && s.cuts.size() == 1 && s.cuts[0].camera.same(b) && s.bindings.size() == 1, "a take: position, rotation, zoom (no focus without depth of field), a cut to it");
    check(s.tracks[0].keys.size() == 2 && s.tracks[2].keys.size() == 2 && s.tracks[1].keys.size() < 12, "a straight move and a steady zoom keep only their ends");
    take.back().dof = true;
    const auto fov = toSequence(take, b, false, 24.0f);
    check(fov.tracks.size() == 4 && fov.tracks[2].property == "fov" && near(fov.tracks[2].keys[0].value.v[0], 2.0f * std::atan(24.0f / 70.0f) * RAD2DEG, 0.01f),
          "a camera that isn't physical gets its fov; depth of field adds focus");
    {
        const Sample s0{0.0f, {{0, 0, 0}, yaw(0)}, 30, 2, false}, s1{0.1f, {{1, 0, 0}, yaw(90)}, 50, 4, true};
        const Sample m = mix(s0, s1, 0.5f);
        check(near(m.t, 0.05f) && near(m.pose.position.x, 0.5f) && near(Rig::yawOf(m.pose.rotation), 45.0f, 0.05f) && near(m.focal, 40) && near(m.focus, 3),
              "samples between two frames are blended (no holds then jumps when the editor runs under 30 fps)");
    }
    std::printf(failures ? "FAILED (%d failed)\n" : "OK (0 failed)\n", failures);
    return failures ? 1 : 0;
}
