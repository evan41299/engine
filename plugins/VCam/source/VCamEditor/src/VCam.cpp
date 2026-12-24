#include "VCam.hpp"

#include <algorithm>
#include <cmath>

#include <raylib.h>
#include <raymath.h>

#include <engine/scene/Components.hpp>

namespace vcam {

using json = nlohmann::json;
namespace seq = eng::seq;

namespace {

Quaternion yawRot(float deg) { return QuaternionFromAxisAngle({0, 1, 0}, deg * DEG2RAD); }
Quaternion pitchRot(float deg) { return QuaternionFromAxisAngle({1, 0, 0}, deg * DEG2RAD); }
float pitchOf(Quaternion q) { return std::asin(std::clamp(eng::forwardOf(q).y, -1.0f, 1.0f)) * RAD2DEG; }
float dot(Quaternion a, Quaternion b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
float num(const json& j, const char* k, float fallback) { return j.contains(k) && j[k].is_number() ? j[k].get<float>() : fallback; }

} // namespace

Input Input::fromJson(const json& j) {
    Input in;
    if (const auto it = j.find("orient"); it != j.end() && it->is_array() && it->size() == 4) {
        in.orient = {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>(), (*it)[3].get<float>()};
        in.orient = QuaternionNormalize(in.orient);
        in.gyro = j.value("gyro", true);
    }
    in.dragYaw = num(j, "dragYaw", 0), in.dragPitch = num(j, "dragPitch", 0);
    in.moveX = std::clamp(num(j, "moveX", 0), -1.0f, 1.0f), in.moveY = std::clamp(num(j, "moveY", 0), -1.0f, 1.0f);
    in.rise = std::clamp(num(j, "rise", 0), -1.0f, 1.0f);
    in.focal = std::clamp(num(j, "focal", 35), 4.0f, 600.0f), in.focus = std::clamp(num(j, "focus", 5), 0.05f, 10000.0f);
    in.dof = j.value("dof", false);
    return in;
}

float Rig::yawOf(Quaternion q) noexcept {
    const Vector3 f = eng::forwardOf(q);
    return std::atan2(-f.x, -f.z) * RAD2DEG;
}

Pose Rig::step(const Pose& cur, const Input& in, float dt, float speed, float smoothing) {
    Quaternion aim;
    if (in.gyro) {
        if (!calibrated_) offset_ = yawOf(cur.rotation) - yawOf(in.orient) - in.dragYaw, calibrated_ = true; // the phone's heading now = the camera's
        aim = QuaternionMultiply(yawRot(offset_ + in.dragYaw), in.orient);
    } else {
        if (!calibrated_) offset_ = yawOf(cur.rotation) - in.dragYaw, pitch_ = pitchOf(cur.rotation) - in.dragPitch, calibrated_ = true;
        aim = QuaternionMultiply(yawRot(offset_ + in.dragYaw), pitchRot(std::clamp(pitch_ + in.dragPitch, -89.0f, 89.0f)));
    }
    aim = QuaternionNormalize(aim);
    if (!smooth_ || smoothing <= 0.0f) smooth_ = aim;
    else {
        Quaternion target = aim;
        if (dot(*smooth_, target) < 0) target = QuaternionScale(target, -1.0f); // the short way
        smooth_ = QuaternionSlerp(*smooth_, target, 1.0f - std::pow(std::clamp(smoothing, 0.0f, 0.95f), dt * 60.0f));
    }
    Pose out{cur.position, *smooth_};
    Vector3 fwd = eng::forwardOf(out.rotation);
    fwd.y = 0;
    fwd = Vector3LengthSqr(fwd) > 1e-6f ? Vector3Normalize(fwd) : Vector3RotateByQuaternion({0, 1, 0}, out.rotation); // straight down: its top is ahead
    fwd.y = 0;
    fwd = Vector3Normalize(fwd);
    const Vector3 right = Vector3CrossProduct(fwd, {0, 1, 0});
    const Vector3 move = Vector3Add(Vector3Add(Vector3Scale(fwd, in.moveY), Vector3Scale(right, in.moveX)), {0, in.rise, 0});
    out.position = Vector3Add(out.position, Vector3Scale(move, speed * dt));
    return out;
}

Sample mix(const Sample& a, const Sample& b, float u) {
    u = std::clamp(u, 0.0f, 1.0f);
    Quaternion q = b.pose.rotation;
    if (dot(a.pose.rotation, q) < 0) q = QuaternionScale(q, -1.0f);
    return {a.t + (b.t - a.t) * u, {Vector3Lerp(a.pose.position, b.pose.position, u), QuaternionNormalize(QuaternionSlerp(a.pose.rotation, q, u))},
            a.focal + (b.focal - a.focal) * u, a.focus + (b.focus - a.focus) * u, u < 0.5f ? a.dof : b.dof};
}

size_t reduce(seq::Track& track, float tolerance) {
    auto& k = track.keys;
    if (k.size() < 3) return k.size();
    std::vector<seq::Key> kept{k.front()};
    for (size_t i = 1; i + 1 < k.size(); ++i) {
        const seq::Key &a = kept.back(), &b = k[i + 1];
        const float u = (k[i].time - a.time) / std::max(b.time - a.time, 1e-6f);
        float off = 0;
        for (size_t c = 0; c < 4; ++c) off = std::max(off, std::fabs(a.value.v[c] + (b.value.v[c] - a.value.v[c]) * u - k[i].value.v[c]));
        if (off > tolerance) kept.push_back(k[i]);
    }
    kept.push_back(k.back());
    k = std::move(kept);
    return k.size();
}

seq::Sequence toSequence(const std::vector<Sample>& take, const seq::Binding& camera, bool physical, float sensorHeight, float fps) {
    seq::Sequence s;
    s.fps = fps;
    s.length = take.empty() ? 1.0f : std::max(take.back().t, 0.1f);
    s.bindings.push_back(camera);
    const auto track = [&](const char* comp, const char* prop, seq::Kind kind) {
        seq::Track t;
        t.target = camera, t.component = comp, t.property = prop, t.kind = kind;
        return t;
    };
    seq::Track pos = track("Transform", "position", seq::Kind::Vec3), rot = track("Transform", "rotation", seq::Kind::Quat);
    seq::Track zoom = physical ? track("Camera", "focalLength", seq::Kind::Float) : track("Camera", "fov", seq::Kind::Float);
    seq::Track focus = track("Camera", "depthOfField.focusDistance", seq::Kind::Float);
    Quaternion last{0, 0, 0, 1};
    for (size_t i = 0; i < take.size(); ++i) {
        const Sample& f = take[i];
        Quaternion q = f.pose.rotation;
        if (i && dot(q, last) < 0) q = QuaternionScale(q, -1.0f); // no flips between keys
        last = q;
        const float zoomValue = physical ? f.focal : 2.0f * std::atan(sensorHeight / (2.0f * std::max(f.focal, 1.0f))) * RAD2DEG;
        const auto key = [&](seq::Track& t, seq::Value v) { t.keys.push_back({f.t, v, seq::Interp::Linear}); };
        key(pos, {{f.pose.position.x, f.pose.position.y, f.pose.position.z, 0}});
        key(rot, {{q.x, q.y, q.z, q.w}});
        key(zoom, {{zoomValue, 0, 0, 0}});
        key(focus, {{f.focus, 0, 0, 0}});
    }
    reduce(pos, 0.002f), reduce(rot, 0.0005f), reduce(zoom, 0.02f), reduce(focus, 0.01f);
    s.tracks.push_back(std::move(pos));
    s.tracks.push_back(std::move(rot));
    s.tracks.push_back(std::move(zoom));
    if (!take.empty() && take.back().dof) s.tracks.push_back(std::move(focus));
    s.cuts.push_back({0.0f, camera});
    return s;
}

bool Controller::input(const std::string& name, const Input& in, double now) {
    std::scoped_lock lock(mutex_);
    if (pilot_ != name && !pilot_.empty() && now - lastInput_ < kGone) return false;
    pilot_ = name, input_ = in, lastInput_ = now;
    return true;
}

bool Controller::takeOver(const std::string& name, double now) {
    std::scoped_lock lock(mutex_);
    pilot_ = name, lastInput_ = now;
    commands_.push_back({{"do", "recenter"}}); // their phone points somewhere else
    return true;
}

void Controller::release(const std::string& name) {
    std::scoped_lock lock(mutex_);
    if (pilot_ == name) pilot_.clear();
}

void Controller::command(const std::string& name, json cmd) {
    std::scoped_lock lock(mutex_);
    cmd["name"] = name;
    commands_.push_back(std::move(cmd));
}

std::vector<json> Controller::takeCommands() {
    std::scoped_lock lock(mutex_);
    return std::exchange(commands_, {});
}

std::optional<Input> Controller::latest(double now, double quiet) const {
    std::scoped_lock lock(mutex_);
    if (pilot_.empty() || now - lastInput_ > quiet) return std::nullopt;
    return input_;
}

std::string Controller::pilot(double now) const {
    std::scoped_lock lock(mutex_);
    return now - lastInput_ < kGone ? pilot_ : std::string{};
}

Controller::Status Controller::status() const {
    std::scoped_lock lock(mutex_);
    Status s = status_;
    s.pilot = pilot_;
    return s;
}

void Controller::setStatus(const Status& s) {
    std::scoped_lock lock(mutex_);
    const std::string pilot = status_.pilot;
    status_ = s;
    status_.pilot = pilot;
}

} // namespace vcam
