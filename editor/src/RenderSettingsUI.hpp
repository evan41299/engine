#pragma once
#include <string>
#include <vector>

#include <engine/project/Project.hpp>

struct EditorContext;

/// The Rendering, Lighting and Post Processing sections of Project Settings. Each draw returns
/// true when an edit finished (save now); edits in progress apply live.
class RenderSettingsUI {
public:
    bool resolution(eng::ProjectSettings& s);
    bool lighting(eng::LightingSettings& l);
    bool post(eng::ProjectSettings& s, EditorContext& ctx);

private:
    bool shadows(eng::ShadowSettings& s);
    bool globalIllumination(eng::GlobalIlluminationSettings& g);
    bool contactShadows(SwagGI::AOSettings& a);
    bool reflections(eng::ReflectionSettings& r);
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
