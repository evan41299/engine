#pragma once
#include <string>

#include <raylib.h>

#include <engine/scene/Cloud.hpp>

struct EditorContext;

/// The Cloud Effect editor (a .cloud.json: dust, smoke, steam puffs): its values with tips, Save / Revert, and Puff to
/// play it in front of the viewport's camera (again and again with Loop) while you tune it. Opened from the Content
/// Browser (double-click, or New Cloud Effect).
class CloudPanel {
public:
    void open(std::string key);
    /// `view`: the viewport's camera (where Puff plays it).
    void draw(EditorContext& ctx, const Camera3D& view);
    [[nodiscard]] bool isOpen() const noexcept { return open_; }

private:
    void puff(EditorContext& ctx, const Camera3D& view);
    std::string key_;
    eng::CloudEffect effect_;
    bool open_ = false, dirty_ = false, loop_ = false, focus_ = false;
    double nextLoop_ = 0.0;
    std::string status_;
};
