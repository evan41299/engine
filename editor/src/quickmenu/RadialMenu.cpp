#include "quickmenu/RadialMenu.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace quickmenu {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kTile = 38.0f; // an item: a square tile with its icon (its label shows when it's highlighted)

float wrap(float a) { // to (-pi, pi]
    while (a <= -kPi) a += kTwoPi;
    while (a > kPi) a -= kTwoPi;
    return a;
}

ImVec2 add(ImVec2 a, ImVec2 b) { return {a.x + b.x, a.y + b.y}; }
ImVec2 polar(ImVec2 c, float r, float a) { return {c.x + r * std::cos(a), c.y + r * std::sin(a)}; }

ImU32 withAlpha(ImU32 c, float a) {
    const auto alpha = static_cast<unsigned>(static_cast<float>((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.0f, 1.0f));
    return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}
ImU32 styleColor(ImGuiCol idx, float alpha = 1.0f) {
    ImVec4 v = ImGui::GetStyleColorVec4(idx);
    v.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(v);
}
ImU32 mix(ImU32 a, ImU32 b, float t) {
    const ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32({x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t});
}

} // namespace

// ---- state ------------------------------------------------------------------------------------

void RadialMenu::open(ImVec2 center, std::vector<Section> sections, std::optional<Choice> last) {
    open_ = !sections.empty();
    click_ = false;
    center_ = center;
    sections_ = std::move(sections);
    section_ = item_ = -1;
    openT_ = 0.0f;
    keyboard_ = false;
    if (last && last->section >= 0 && last->section < static_cast<int>(sections_.size())) { // remembered: highlighted, ready to choose again
        section_ = last->section;
        const int n = static_cast<int>(sections_[static_cast<size_t>(section_)].items.size());
        item_ = last->item >= 0 && last->item < n ? last->item : -1;
        keyboard_ = item_ >= 0;
        keyboardMouse_ = center;
    }
}

float RadialMenu::sectionAngle(int s) const { return -kPi / 2.0f + kTwoPi * static_cast<float>(s) / static_cast<float>(sections_.size()); }

int RadialMenu::sectionAt(float angle) const {
    const auto n = static_cast<float>(sections_.size());
    float t = wrap(angle + kPi / 2.0f) / kTwoPi * n; // 0 at the top, clockwise
    t = std::fmod(t + 0.5f + n, n);
    return std::clamp(static_cast<int>(t), 0, static_cast<int>(sections_.size()) - 1);
}

namespace {
float itemRadius(size_t n) { return RadialMenu::kItems + (n > 8 ? 40.0f : 0.0f); }
} // namespace

float RadialMenu::itemStep(int s) const { return (kTile + 8.0f) / itemRadius(sections_[static_cast<size_t>(s)].items.size()); }

float RadialMenu::itemAngle(int s, int i) const {
    const size_t n = std::max<size_t>(sections_[static_cast<size_t>(s)].items.size(), 1);
    const float step = itemStep(s);
    return sectionAngle(s) - step * static_cast<float>(n - 1) / 2.0f + step * static_cast<float>(i);
}

ImVec2 RadialMenu::itemAnchor(int s, int i) const { return polar(center_, itemRadius(sections_[static_cast<size_t>(s)].items.size()), itemAngle(s, i)); }

int RadialMenu::itemNearest(int s, float angle) const {
    const int n = static_cast<int>(sections_[static_cast<size_t>(s)].items.size());
    int best = -1;
    float bestD = 1e9f;
    for (int i = 0; i < n; ++i)
        if (const float d = std::abs(wrap(angle - itemAngle(s, i))); d < bestD) bestD = d, best = i;
    return best;
}

std::optional<Choice> RadialMenu::update(const MenuInput& in) {
    if (!open_) return std::nullopt;
    openT_ = std::min(1.0f, openT_ + in.dt / 0.09f);
    const int sections = static_cast<int>(sections_.size());
    const auto itemsOf = [&](int s) { return s < 0 ? 0 : static_cast<int>(sections_[static_cast<size_t>(s)].items.size()); };

    // Keys: they take over until the mouse moves again.
    if (in.left || in.right) {
        section_ = section_ < 0 ? 0 : (section_ + (in.right ? 1 : sections - 1)) % sections;
        item_ = itemsOf(section_) > 0 ? 0 : -1;
        keyboard_ = true, keyboardMouse_ = in.mouse;
    }
    if ((in.up || in.down) && section_ >= 0 && itemsOf(section_) > 0) {
        const int n = itemsOf(section_);
        item_ = item_ < 0 ? 0 : (item_ + (in.down ? 1 : n - 1)) % n;
        keyboard_ = true, keyboardMouse_ = in.mouse;
    }
    if (in.number > 0) {
        if (section_ < 0) section_ = 0;
        if (in.number <= itemsOf(section_)) item_ = in.number - 1, keyboard_ = true, keyboardMouse_ = in.mouse;
    }
    if (keyboard_) {
        const float dx = in.mouse.x - keyboardMouse_.x, dy = in.mouse.y - keyboardMouse_.y;
        if (dx * dx + dy * dy > 36.0f) keyboard_ = false;
    }

    // Mouse: by direction. Inside the ring it picks the section; past it, that section's nearest item.
    if (!keyboard_) {
        const float dx = in.mouse.x - center_.x, dy = in.mouse.y - center_.y, d = std::sqrt(dx * dx + dy * dy), a = std::atan2(dy, dx);
        if (d < kDead) {
            item_ = -1; // the middle: nothing (keeps the section so a slip doesn't lose it)
        } else if (d < kRing) {
            section_ = sectionAt(a);
            item_ = -1;
        } else {
            if (section_ < 0) section_ = sectionAt(a);
            item_ = itemNearest(section_, a);
        }
    }

    if (in.cancel) {
        open_ = false;
        return std::nullopt;
    }
    if (in.release) {
        open_ = false;
        if (section_ >= 0 && item_ >= 0) return Choice{section_, item_};
    }
    return std::nullopt;
}

// ---- drawing ------------------------------------------------------------------------------------

void RadialMenu::draw(ImDrawList& dl) const {
    if (!open_) return;
    const float t = 1.0f - (1.0f - openT_) * (1.0f - openT_); // ease out
    const float scale = 0.88f + 0.12f * t, alpha = t;
    const ImVec2 c = center_;
    const float hole = kHole * scale, ring = kRing * scale;
    const ImU32 text = styleColor(ImGuiCol_Text, alpha), muted = styleColor(ImGuiCol_TextDisabled, alpha);
    const ImU32 panel = styleColor(ImGuiCol_WindowBg, 0.94f * alpha), slice = styleColor(ImGuiCol_FrameBg, alpha);
    const ImU32 border = styleColor(ImGuiCol_Border, alpha);
    const int n = static_cast<int>(sections_.size());
    const float span = kTwoPi / static_cast<float>(n), gap = 0.03f;

    // The ring: one slice per section, the current one in its color.
    dl.AddCircleFilled(c, ring + 5.0f, panel, 64);
    dl.AddCircle(c, ring + 5.0f, border, 64, 1.0f);
    for (int s = 0; s < n; ++s) {
        const float a0 = sectionAngle(s) - span / 2.0f + gap, a1 = sectionAngle(s) + span / 2.0f - gap;
        const bool current = s == section_;
        const ImU32 fill = current ? withAlpha(sections_[static_cast<size_t>(s)].color, (item_ >= 0 ? 0.65f : 0.9f) * alpha) : slice;
        dl.PathArcTo(c, (ring + hole + 3.0f) / 2.0f, a0, a1, 32); // the slice: a thick arc
        dl.PathStroke(fill, 0, ring - hole - 3.0f);
        if (!current) { // a thin accent along the outer edge says which color the section is
            dl.PathArcTo(c, ring - 1.5f, a0, a1, 24);
            dl.PathStroke(withAlpha(sections_[static_cast<size_t>(s)].color, 0.8f * alpha), 0, 3.0f);
        }
        const std::string& name = sections_[static_cast<size_t>(s)].name;
        const ImVec2 size = ImGui::CalcTextSize(name.c_str());
        const ImVec2 at = polar(c, (hole + ring) / 2.0f, sectionAngle(s));
        dl.AddText({at.x - size.x / 2.0f, at.y - size.y / 2.0f}, current ? IM_COL32(255, 255, 255, static_cast<int>(255 * alpha)) : text, name.c_str());
    }

    // The middle: what's highlighted, and how to use it.
    dl.AddCircleFilled(c, hole, styleColor(ImGuiCol_PopupBg, alpha), 40);
    dl.AddCircle(c, hole, border, 40, 1.0f);
    std::string title = "Quick Menu", hint = "move to choose";
    if (section_ >= 0) {
        const Section& s = sections_[static_cast<size_t>(section_)];
        title = item_ >= 0 ? s.items[static_cast<size_t>(item_)].label : s.name;
        hint = item_ >= 0 ? (click_ ? "click" : "release") : s.items.empty() ? "empty" : "go further";
    }
    const float fontScale = 0.85f;
    ImFont* font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize();
    const ImVec2 ts = font->CalcTextSizeA(fs, hole * 2.0f, 0.0f, title.c_str());
    dl.AddText(font, fs, {c.x - std::min(ts.x, hole * 1.8f) / 2.0f, c.y - ts.y + 2.0f}, text, title.c_str(), nullptr, hole * 1.8f);
    const ImVec2 hs = font->CalcTextSizeA(fs * fontScale, 1e9f, 0.0f, hint.c_str());
    dl.AddText(font, fs * fontScale, {c.x - hs.x / 2.0f, c.y + 3.0f}, muted, hint.c_str());

    // The current section's items, fanned out.
    if (section_ < 0) return;
    const Section& sec = sections_[static_cast<size_t>(section_)];
    if (sec.items.empty()) {
        const ImVec2 at = polar(c, kItems * scale, sectionAngle(section_));
        const ImVec2 size = ImGui::CalcTextSize(sec.emptyHint.c_str());
        const ImVec2 lo{at.x - size.x / 2.0f - 10.0f, at.y - kTile / 2.0f}, hi{at.x + size.x / 2.0f + 10.0f, at.y + kTile / 2.0f};
        dl.AddRectFilled(lo, hi, panel, 5.0f);
        dl.AddRect(lo, hi, border, 5.0f);
        dl.AddText({lo.x + 10.0f, at.y - size.y / 2.0f}, muted, sec.emptyHint.c_str());
        return;
    }
    const float r = itemRadius(sec.items.size()) * scale, half = kTile / 2.0f;
    for (int i = 0; i < static_cast<int>(sec.items.size()); ++i) {
        const Entry& e = sec.items[static_cast<size_t>(i)];
        const float a = itemAngle(section_, i);
        const ImVec2 at = polar(c, r, a);
        const bool on = i == item_;
        const ImVec2 lo{at.x - half, at.y - half}, hi{at.x + half, at.y + half};
        if (on) dl.AddLine(polar(c, ring + 5.0f, a), polar(c, r - half - 2.0f, a), withAlpha(sec.color, alpha), 2.0f);
        dl.AddRectFilled(lo, hi, on ? withAlpha(sec.color, alpha) : panel, 6.0f);
        dl.AddRect(lo, hi, on ? withAlpha(mix(sec.color, IM_COL32_WHITE, 0.45f), alpha) : border, 6.0f, 0, on ? 1.5f : 1.0f);
        const ImU32 fg = on ? IM_COL32(255, 255, 255, static_cast<int>(255 * alpha)) : text;
        drawIcon(dl, e.icon, at, kTile * 0.5f, fg);
        if (i < 9) { // its number key, small in the corner
            const char digit[2] = {static_cast<char>('1' + i), 0};
            dl.AddText(font, fs * 0.7f, {hi.x - fs * 0.5f, hi.y - fs * 0.78f}, on ? fg : withAlpha(muted, 0.9f), digit);
        }
    }
    // The highlighted item's name in a label just past its tile (outward), so it reads where you're looking.
    if (item_ >= 0) {
        const Entry& e = sec.items[static_cast<size_t>(item_)];
        const float a = itemAngle(section_, item_), cs = std::cos(a), sn = std::sin(a);
        const ImVec2 size = ImGui::CalcTextSize(e.label.c_str());
        const ImVec2 tip = polar(c, r + half + 8.0f, a);
        const float w = size.x + 16.0f, h = size.y + 8.0f;
        // Grow away from the wheel: right on the right, left on the left, above at the top, below at the bottom.
        const float x0 = std::abs(cs) < 0.35f ? tip.x - w / 2.0f : cs > 0.0f ? tip.x : tip.x - w;
        const float y0 = std::abs(cs) < 0.35f ? (sn < 0.0f ? tip.y - h : tip.y) : tip.y - h / 2.0f;
        dl.AddRectFilled({x0, y0}, {x0 + w, y0 + h}, panel, 5.0f);
        dl.AddRect({x0, y0}, {x0 + w, y0 + h}, withAlpha(sec.color, alpha), 5.0f);
        dl.AddText({x0 + 8.0f, y0 + 4.0f}, text, e.label.c_str());
    }
}

// ---- icons --------------------------------------------------------------------------------------

void drawIcon(ImDrawList& dl, const std::string& icon, ImVec2 c, float size, ImU32 col) {
    const float h = size / 2.0f, th = 1.4f;
    const auto P = [&](float x, float y) { return ImVec2{c.x + x * h, c.y + y * h}; };
    const auto line = [&](float x0, float y0, float x1, float y1) { dl.AddLine(P(x0, y0), P(x1, y1), col, th); };
    if (icon == "cube" || icon == "prefab") { // a little isometric box (prefab: with a dot)
        const ImVec2 top[4] = {P(0, -1), P(0.9f, -0.5f), P(0, 0), P(-0.9f, -0.5f)};
        dl.AddPolyline(top, 4, col, ImDrawFlags_Closed, th);
        line(-0.9f, -0.5f, -0.9f, 0.5f), line(0.9f, -0.5f, 0.9f, 0.5f), line(0, 0, 0, 1);
        line(-0.9f, 0.5f, 0, 1), line(0.9f, 0.5f, 0, 1);
        if (icon == "prefab") dl.AddCircleFilled(P(0, -0.5f), h * 0.18f, col);
    } else if (icon == "wall") {
        dl.AddRect(P(-1, -0.8f), P(1, 0.8f), col, 0, 0, th);
        line(-1, 0, 1, 0), line(0, -0.8f, 0, 0), line(-0.5f, 0, -0.5f, 0.8f), line(0.5f, 0, 0.5f, 0.8f);
    } else if (icon == "floor") {
        const ImVec2 q[4] = {P(-1, 0.2f), P(0, -0.5f), P(1, 0.2f), P(0, 0.9f)};
        dl.AddPolyline(q, 4, col, ImDrawFlags_Closed, th);
    } else if (icon == "ramp") {
        const ImVec2 q[3] = {P(-1, 0.8f), P(1, 0.8f), P(1, -0.8f)};
        dl.AddPolyline(q, 3, col, ImDrawFlags_Closed, th);
    } else if (icon == "stairs") {
        const ImVec2 q[9] = {P(-1, 0.9f), P(-1, 0.4f), P(-0.35f, 0.4f), P(-0.35f, -0.2f), P(0.3f, -0.2f), P(0.3f, -0.8f), P(1, -0.8f), P(1, 0.9f), P(-1, 0.9f)};
        dl.AddPolyline(q, 9, col, 0, th);
    } else if (icon == "cylinder" || icon == "pillar") {
        const float w = icon == "pillar" ? 0.45f : 0.85f;
        dl.AddEllipse(P(0, -0.7f), ImVec2{w * h, 0.25f * h}, col, 0.0f, 16, th);
        line(-w, -0.7f, -w, 0.7f), line(w, -0.7f, w, 0.7f);
        dl.PathArcTo(P(0, 0.7f), w * h, 0.0f, kPi, 12); // only the front half of the bottom
        dl.PathStroke(col, 0, th);
    } else if (icon == "play") {
        dl.AddTriangleFilled(P(-0.6f, -0.8f), P(0.8f, 0), P(-0.6f, 0.8f), col);
    } else if (icon == "stop") {
        dl.AddRectFilled(P(-0.65f, -0.65f), P(0.65f, 0.65f), col);
    } else if (icon == "restart") {
        dl.PathArcTo(c, h * 0.75f, -kPi * 0.25f, kPi * 1.45f, 16);
        dl.PathStroke(col, 0, th * 1.3f);
        dl.AddTriangleFilled(P(0.35f, -0.95f), P(0.95f, -0.55f), P(0.3f, -0.25f), col);
    } else if (icon == "player") {
        dl.AddCircleFilled(P(0, -0.55f), h * 0.33f, col);
        dl.AddTriangleFilled(P(-0.7f, 0.9f), P(0, -0.15f), P(0.7f, 0.9f), col);
    } else if (icon == "close") {
        line(-0.7f, -0.7f, 0.7f, 0.7f), line(0.7f, -0.7f, -0.7f, 0.7f);
    } else if (icon == "sphere") {
        dl.AddCircle(c, h * 0.95f, col, 20, th);
        dl.AddEllipse(c, ImVec2{h * 0.95f, h * 0.3f}, col, 0.0f, 16, th);
    } else if (icon == "cone") {
        line(0, -0.95f, -0.85f, 0.65f), line(0, -0.95f, 0.85f, 0.65f);
        dl.AddEllipse(P(0, 0.65f), ImVec2{0.85f * h, 0.25f * h}, col, 0.0f, 16, th);
    } else if (icon == "sun" || icon == "sunset") {
        const bool set = icon == "sunset";
        dl.AddCircle(set ? P(0, 0.3f) : c, h * 0.42f, col, 16, th);
        for (int i = 0; i < 8; ++i) {
            const float a = kTwoPi * static_cast<float>(i) / 8.0f;
            if (set && std::sin(a) > 0.1f) continue;
            const ImVec2 o = set ? P(0, 0.3f) : c;
            dl.AddLine(polar(o, h * 0.62f, a), polar(o, h * 0.95f, a), col, th);
        }
        if (set) line(-1, 0.75f, 1, 0.75f);
    } else if (icon == "moon") {
        dl.PathArcTo(c, h * 0.9f, kPi * 0.35f, kPi * 1.65f, 20);
        dl.PathArcTo(P(0.35f, 0), h * 0.7f, kPi * 1.45f, kPi * 0.55f, 16);
        dl.PathStroke(col, ImDrawFlags_Closed, th);
    } else if (icon == "drop") {
        line(0, -0.9f, 0, 0.4f), line(-0.45f, -0.05f, 0, 0.45f), line(0.45f, -0.05f, 0, 0.45f), line(-0.9f, 0.85f, 0.9f, 0.85f);
    } else if (icon == "rotate") {
        dl.PathArcTo(c, h * 0.8f, -kPi * 0.2f, kPi * 1.4f, 20);
        dl.PathStroke(col, 0, th);
        const ImVec2 tip = polar(c, h * 0.8f, -kPi * 0.2f);
        dl.AddTriangleFilled(add(tip, {-h * 0.45f, -h * 0.1f}), add(tip, {h * 0.2f, -h * 0.35f}), add(tip, {h * 0.1f, h * 0.3f}), col);
    } else if (icon == "grid") {
        dl.AddRect(P(-0.9f, -0.9f), P(0.9f, 0.9f), col, 0, 0, th);
        line(-0.3f, -0.9f, -0.3f, 0.9f), line(0.3f, -0.9f, 0.3f, 0.9f), line(-0.9f, -0.3f, 0.9f, -0.3f), line(-0.9f, 0.3f, 0.9f, 0.3f);
    } else if (icon == "light") { // a bulb: a round glass on a little base, with rays
        dl.AddCircle(P(0, -0.25f), h * 0.45f, col, 16, th);
        dl.AddRectFilled(P(-0.2f, 0.3f), P(0.2f, 0.6f), col);
        for (int i = 0; i < 3; ++i) {
            const float a = -kPi * 0.5f + (static_cast<float>(i) - 1.0f) * 0.7f;
            dl.AddLine(polar(P(0, -0.25f), h * 0.62f, a), polar(P(0, -0.25f), h * 0.92f, a), col, th);
        }
    } else if (icon == "vfx") {
        for (int i = 0; i < 4; ++i) {
            const float a = kPi / 4.0f + kPi / 2.0f * static_cast<float>(i);
            dl.AddLine(c, polar(c, h * 0.95f, a), col, th);
        }
        dl.AddCircleFilled(c, h * 0.22f, col);
    } else { // an action: a play mark
        dl.AddTriangle(P(-0.6f, -0.8f), P(-0.6f, 0.8f), P(0.8f, 0), col, th);
    }
}

} // namespace quickmenu
