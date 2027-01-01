#include "engine/anim/Mannequin.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace eng::anim {
namespace {

// Two sides from one list: "_s" becomes "_l" then "_r".
struct Side {
    const char* name;
    const char* parent;
    bool core;
};
constexpr std::array<Side, 27> kArm{{
    {"clavicle_s", "spine_05", true},          {"upperarm_s", "clavicle_s", true},        {"lowerarm_s", "upperarm_s", true},
    {"hand_s", "lowerarm_s", true},            {"index_metacarpal_s", "hand_s", false},    {"index_01_s", "index_metacarpal_s", false},
    {"index_02_s", "index_01_s", false},       {"index_03_s", "index_02_s", false},        {"middle_metacarpal_s", "hand_s", false},
    {"middle_01_s", "middle_metacarpal_s", false}, {"middle_02_s", "middle_01_s", false}, {"middle_03_s", "middle_02_s", false},
    {"pinky_metacarpal_s", "hand_s", false},   {"pinky_01_s", "pinky_metacarpal_s", false}, {"pinky_02_s", "pinky_01_s", false},
    {"pinky_03_s", "pinky_02_s", false},       {"ring_metacarpal_s", "hand_s", false},     {"ring_01_s", "ring_metacarpal_s", false},
    {"ring_02_s", "ring_01_s", false},         {"ring_03_s", "ring_02_s", false},          {"thumb_01_s", "hand_s", false},
    {"thumb_02_s", "thumb_01_s", false},       {"thumb_03_s", "thumb_02_s", false},        {"lowerarm_twist_01_s", "lowerarm_s", false},
    {"lowerarm_twist_02_s", "lowerarm_s", false}, {"upperarm_twist_01_s", "upperarm_s", false}, {"upperarm_twist_02_s", "upperarm_s", false},
}};
constexpr std::array<Side, 8> kLeg{{
    {"thigh_s", "pelvis", true},
    {"calf_s", "thigh_s", true},
    {"foot_s", "calf_s", true},
    {"ball_s", "foot_s", true},
    {"calf_twist_01_s", "calf_s", false},
    {"calf_twist_02_s", "calf_s", false},
    {"thigh_twist_01_s", "thigh_s", false},
    {"thigh_twist_02_s", "thigh_s", false},
}};

struct Table {
    std::vector<std::string> names; // owns the generated side names
    std::vector<BoneSpec> bones;
};

const Table& table() {
    static const Table t = [] {
        Table out;
        std::vector<std::pair<std::string, std::string>> raw;
        std::vector<bool> core;
        const auto add = [&](std::string name, std::string parent, bool c) { raw.emplace_back(std::move(name), std::move(parent)), core.push_back(c); };
        add("root", "", true);
        add("pelvis", "root", true);
        add("spine_01", "pelvis", true);
        add("spine_02", "spine_01", true);
        add("spine_03", "spine_02", true);
        add("spine_04", "spine_03", true);
        add("spine_05", "spine_04", true);
        add("neck_01", "spine_05", true);
        add("neck_02", "neck_01", true);
        add("head", "neck_02", true);
        const auto sided = [](const char* s, char side) {
            std::string v = s;
            if (const size_t p = v.rfind("_s"); p != std::string::npos && p + 2 == v.size()) v[p + 1] = side;
            return v;
        };
        for (const char side : {'l', 'r'})
            for (const Side& b : kArm) add(sided(b.name, side), sided(b.parent, side), b.core);
        for (const char side : {'l', 'r'})
            for (const Side& b : kLeg) add(sided(b.name, side), sided(b.parent, side), b.core);
        add("ik_foot_root", "root", false);
        add("ik_foot_l", "ik_foot_root", false);
        add("ik_foot_r", "ik_foot_root", false);
        add("ik_hand_root", "root", false);
        add("ik_hand_gun", "ik_hand_root", false);
        add("ik_hand_l", "ik_hand_gun", false);
        add("ik_hand_r", "ik_hand_gun", false);
        add("interaction", "root", false);
        add("center_of_mass", "root", false);
        out.names.reserve(raw.size() * 2);
        for (auto& [name, parent] : raw) out.names.push_back(name), out.names.push_back(parent);
        for (size_t i = 0; i < raw.size(); ++i) out.bones.push_back({out.names[i * 2].c_str(), out.names[i * 2 + 1].c_str(), core[i]});
        return out;
    }();
    return t;
}

} // namespace

std::span<const BoneSpec> mannequinBones() { return table().bones; }

Compatibility checkMannequin(const Skeleton& s) {
    Compatibility c;
    for (const BoneSpec& b : mannequinBones()) {
        const int i = s.find(b.name);
        if (i < 0) {
            (b.core ? c.missing : c.optional).emplace_back(b.name);
            continue;
        }
        const int p = s.parents[static_cast<size_t>(i)];
        const std::string_view has = p < 0 ? std::string_view{} : std::string_view(s.names[static_cast<size_t>(p)]);
        if (has != b.parent) c.misplaced.emplace_back(b.name);
    }
    for (const std::string& name : s.names)
        if (std::ranges::none_of(mannequinBones(), [&](const BoneSpec& b) { return name == b.name; })) c.extra.push_back(name);
    return c;
}

} // namespace eng::anim
