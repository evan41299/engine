#include "engine/project/QuickMenu.hpp"

namespace eng {

QuickMenu QuickMenu::defaults() {
    QuickMenu m;
    m.sections.push_back({"Shapes",
                          {90, 140, 210, 255},
                          false,
                          "",
                          {{"Cube", "cube", "shape", R"(editor.place("builtin:cube"))"},
                           {"Wall", "wall", "shape", R"(editor.placeScaled("builtin:cube", 4, 3, 0.25))"},
                           {"Floor", "floor", "shape", R"(editor.placeScaled("builtin:cube", 4, 0.2, 4))"},
                           {"Ramp", "ramp", "shape", R"(editor.placeScaled("builtin:wedge", 2, 1, 3))"},
                           {"Stairs", "stairs", "shape", R"(editor.placeScaled("builtin:stairs", 2, 1, 2))"},
                           {"Cylinder", "cylinder", "shape", R"(editor.place("builtin:cylinder"))"},
                           {"Pillar", "pillar", "shape", R"(editor.placeScaled("builtin:cylinder", 0.6, 3, 0.6))"},
                           {"Sphere", "sphere", "shape", R"(editor.place("builtin:sphere"))"}}});
    m.sections.push_back({"Prefabs", {200, 140, 80, 255}, false, "", {}});
    m.sections.push_back({"World",
                          {110, 180, 120, 255},
                          false,
                          "",
                          {{"Noon", "sun", "action", "world.timeOfDay = 12"},
                           {"Sunset", "sunset", "action", "world.timeOfDay = 19.3"},
                           {"Night", "moon", "action", "world.timeOfDay = 23"},
                           {"Drop to Ground", "drop", "action", "editor.dropSelection()"},
                           {"Random Turn", "rotate", "action", "foreach e in editor.selection\n    e.turn(math.rand(0, 360))"},
                           {"Toggle Snap", "grid", "action", "editor.snap = not editor.snap"}}});
    // Point lights by pointing (editor.placeLight presets; Alt+wheel raises them while placing).
    m.sections.push_back({"Lights",
                          {250, 210, 90, 255},
                          false,
                          "",
                          {{"Warm", "light", "light", R"(editor.placeLight("Warm"))"},
                           {"Cool", "light", "light", R"(editor.placeLight("Cool"))"},
                           {"Bright", "light", "light", R"(editor.placeLight("Bright"))"},
                           {"Candle", "light", "light", R"(editor.placeLight("Candle"))"},
                           {"Torch", "light", "light", R"(editor.placeLight("Torch"))"},
                           {"Neon", "light", "light", R"(editor.placeLight("Neon"))"},
                           {"Spot", "light", "light", R"(editor.placeLight("Spot"))"},
                           {"Siren", "light", "light", R"(editor.placeLight("Siren"))"}}});
    // Built-in effects (particles::presetNames), then any prefab saved in assets/vfx.
    m.sections.push_back({"VFX",
                          {190, 110, 200, 255},
                          false,
                          "vfx",
                          {{"Fire", "vfx", "vfx", R"(editor.placeVfx("Fire"))"},
                           {"Smoke", "vfx", "vfx", R"(editor.placeVfx("Smoke"))"},
                           {"Sparks", "vfx", "vfx", R"(editor.placeVfx("Sparks"))"},
                           {"Embers", "vfx", "vfx", R"(editor.placeVfx("Embers"))"},
                           {"Magic", "vfx", "vfx", R"(editor.placeVfx("Magic"))"},
                           {"Dust", "vfx", "vfx", R"(editor.placeVfx("Dust"))"},
                           {"Confetti", "vfx", "vfx", R"(editor.placeVfx("Confetti"))"},
                           {"Explosion", "vfx", "vfx", R"(editor.placeVfx("Explosion"))"}}});
    return m;
}

} // namespace eng
