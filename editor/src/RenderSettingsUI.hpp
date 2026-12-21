#pragma once
#include <string>
#include <vector>

#include <engine/project/Project.hpp>

struct EditorContext;

/// The rendering pages of Project Settings, one function each. Each returns true when an edit
/// finished (save now); edits in progress apply live.
class RenderSettingsUI {
public:
    bool resolution(eng::ProjectSettings& s);  // resolution, anti-aliasing, depth prepass
    bool meshes(eng::ProjectSettings& s);      // LODs and instancing
    bool lighting(eng::LightingSettings& l);   // shadows (cascades / blobs) and glowing objects
    bool globalIllumination(eng::GlobalIlluminationSettings& g);
    bool contactShadows(SwagGI::AOSettings& a);
    bool reflections(eng::ReflectionSettings& r);
    bool post(eng::ProjectSettings& s, EditorContext& ctx);
    // The post page's sections on their own (the Post Process component draws them too).
    bool tonemap(eng::PostEffect& tonemap, EditorContext& ctx);
    bool bloom(eng::BloomSettings& b);
    bool screenReflections(eng::ScreenReflectionSettings& r);
    bool lightShafts(eng::LightShaftSettings& l);
    bool effects(std::vector<eng::PostEffect>& list, EditorContext& ctx);

private:
    bool shadows(eng::ShadowSettings& s);
    bool blobs(eng::BlobShadowSettings& b);
    bool effect(eng::PostEffect& e, EditorContext& ctx, bool& up, bool& down, bool& remove);
    const std::vector<std::string>& effectFiles(EditorContext& ctx);

    std::vector<std::string> effectFiles_;
    double listedAt_ = -10.0;
};

/// Starting points: resolution + post chain together, since the look is both.
namespace render_presets {
inline constexpr const char* kNames[] = {"Clean", "Retro (240p, 15-bit color)", "Retro CRT"};
void apply(int preset, eng::ProjectSettings& s);
} // namespace render_presets
