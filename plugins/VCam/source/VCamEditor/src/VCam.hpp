#pragma once
// The VCam's workings, without the editor: what the phone sends, turning it into the camera's pose,
// one pilot at a time, and a recorded take into a sequence. Safe from the server's threads where said.
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <raylib.h>

#include <engine/scene/EntityId.hpp>
#include <engine/scene/Sequence.hpp>

namespace vcam {

/// What the phone sends, about 30 times a second.
struct Input {
    Quaternion orient{0, 0, 0, 1}; ///< the phone as a camera, world-ish (Y up, looking down -Z); its heading is arbitrary
    bool gyro = false;             ///< orient is real (else aim with the drag below)
    float dragYaw = 0, dragPitch = 0; ///< degrees, from dragging the preview: added (gyro) or the whole aim (no gyro)
    float moveX = 0, moveY = 0, rise = 0; ///< -1..1: right, forward, up
    float focal = 35.0f;           ///< mm (the zoom)
    float focus = 5.0f;            ///< metres
    bool dof = false;
    static Input fromJson(const nlohmann::json& j);
};

struct Pose {
    Vector3 position{};
    Quaternion rotation{0, 0, 0, 1};
};

/// Phone -> camera. The phone's heading is matched to the camera's when it starts (and on Recenter),
/// so you aim from wherever the camera points; moving goes along the ground the way it looks.
class Rig {
public:
    void recenter() { calibrated_ = false; }
    /// One frame: `cur` is where the camera is. `smoothing` 0 (none) .. 0.95 (floaty), per 1/60 s.
    Pose step(const Pose& cur, const Input& in, float dt, float speed, float smoothing);
    [[nodiscard]] static float yawOf(Quaternion q) noexcept; ///< degrees: the heading it looks along

private:
    bool calibrated_ = false;
    float offset_ = 0.0f; // degrees added to the phone's heading
    float pitch_ = 0.0f;  // no gyro: degrees added to the drag's pitch
    std::optional<Quaternion> smooth_;
};

/// One frame of a take.
struct Sample {
    float t = 0;
    Pose pose;
    float focal = 35, focus = 5;
    bool dof = false;
};

/// Between two samples (u 0..1): positions, zoom and focus straight, the rotation the short way round.
[[nodiscard]] Sample mix(const Sample& a, const Sample& b, float u);

/// A recorded move as a sequence: the camera's position, rotation, zoom and (with depth of field) focus (linear keys, the
/// ones a straight line between their neighbours would give dropped), and a camera cut to it.
/// `physical`: the camera's zoom is its focal length (else its fov, from `sensorHeight`).
[[nodiscard]] eng::seq::Sequence toSequence(const std::vector<Sample>& take, const eng::seq::Binding& camera, bool physical, float sensorHeight, float fps = 30.0f);
/// Keys a straight line already gives (within `tolerance`) are dropped. Returns how many are left.
size_t reduce(eng::seq::Track& track, float tolerance);

/// Who's piloting and what they've asked for, between the server's threads and the main thread.
class Controller {
public:
    enum class Rec { Idle, Countdown, Recording };
    struct Status {
        std::string pilot;     ///< "" nobody
        Rec rec = Rec::Idle;
        float countdown = 0;   ///< seconds left
        float seconds = 0;     ///< recorded so far
        std::string lastTake;  ///< the last take's sequence key
        std::string message;
    };

    /// Server thread: `name` sends input. Taken if nobody's piloting (or they went quiet), else ignored.
    /// Returns whether they're the pilot.
    bool input(const std::string& name, const Input& in, double now);
    bool takeOver(const std::string& name, double now);
    void release(const std::string& name);
    /// Commands for the main thread (record, stop, recenter, pick a camera, make one).
    void command(const std::string& name, nlohmann::json cmd);
    [[nodiscard]] std::vector<nlohmann::json> takeCommands();

    /// Main thread: the pilot's latest input (nullopt: nobody, or quiet for `quiet` seconds).
    [[nodiscard]] std::optional<Input> latest(double now, double quiet = 1.0) const;
    [[nodiscard]] Status status() const;
    void setStatus(const Status& s);
    [[nodiscard]] std::string pilot(double now) const;
    static constexpr double kGone = 5.0; // seconds quiet: someone else may take it

private:
    mutable std::mutex mutex_;
    std::string pilot_;
    double lastInput_ = -100.0;
    Input input_;
    std::vector<nlohmann::json> commands_;
    Status status_;
};

} // namespace vcam
