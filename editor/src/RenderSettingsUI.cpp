#include <cmath>
#include "ui/NumberFields.hpp"
#include "RenderSettingsUI.hpp"

#include <engine/render/PointLights.hpp>

#include <algorithm>
#include <filesystem>

#include <imgui.h>
#include <raylib.h>

#include <engine/gfx/Gfx.hpp>
#include <engine/render/MaterialLibrary.hpp>

#include "ParamWidgets.hpp"
#include "panels/Panels.hpp"

namespace fs = std::filesystem;
using namespace eng;

namespace {

const ImVec4 kErrorColor{1, 0.45f, 0.4f, 1};

std::string displayName(std::string_view key) {
    std::string name(key.substr(key.find_last_of("/:") + 1));
    if (name.ends_with(material::kPostExt)) name.resize(name.size() - material::kPostExt.size());
    return name;
}

PostEffect effectOf(std::string_view stem, std::initializer_list<std::pair<const char*, float>> params) {
    PostEffect e = PostEffect::of("engine:post/" + std::string(stem) + std::string(material::kPostExt));
    for (const auto& [name, value] : params) {
        material::ParamValue v = material::ParamValue::of(material::ParamType::Float);
        v.v[0] = value;
        e.params[name] = v;
    }
    return e;
}

} // namespace

void render_presets::apply(int preset, ProjectSettings& s) {
    s.post.enabled = true;
    s.post.hdr = true;
    s.post.effects.clear();
    s.resolution = {};
    if (preset == 0) return;
    // A PS1-era look: 240 lines, crisp pixel upscale, 5 bits per channel with ordered dithering.
    s.resolution.height = 240;
    s.resolution.pixelated = true;
    s.post.effects.push_back(effectOf("Retro", {{"colorBits", 5.0f}, {"dither", 1.0f}}));
    if (preset == 2) s.post.effects.push_back(effectOf("CRT", {}));
}

bool RenderSettingsUI::resolution(ProjectSettings& s) {
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    Resolution& r = s.resolution;
    int mode = r.height > 0 ? 1 : 0;
    static constexpr const char* kModes[] = {"Scale of the window", "Fixed pixel height"};
    if (ImGui::Combo("Resolution", &mode, kModes, 2)) r.height = mode == 1 ? 240 : 0, done = true;
    ImGui::SetItemTooltip("What the 3D view and post effects render at. Lower = faster, and the retro look.");
    if (mode == 0) {
        ui::SliderFloat("Render Scale", &r.scale, 0.1f, 2.0f, "%.2fx");
        track();
        ImGui::SetItemTooltip("Fraction of the window (or viewport) size: 0.5 renders a quarter of the pixels");
    } else {
        ui::SliderInt("Pixel Height", &r.height, 90, 1080, "%d lines");
        track();
        ImGui::SetItemTooltip("Width follows the window's shape. 224/240 = 16-bit/PS1 era, 480 = DC/PS2");
        for (const int h : {144, 240, 360, 480, 720}) {
            ImGui::SameLine();
            if (ImGui::SmallButton(TextFormat("%d", h))) r.height = h, done = true;
        }
    }
    done |= ImGui::Checkbox("Pixelated Upscale", &r.pixelated);
    ImGui::SetItemTooltip("Stretch the low-resolution image with nearest-neighbour (crisp, blocky pixels) instead of smoothing");
    int aa = static_cast<int>(s.antiAliasing);
    if (ImGui::Combo("Anti-aliasing", &aa, kAntiAliasingLabels.data(), static_cast<int>(kAntiAliasingLabels.size())))
        s.antiAliasing = static_cast<AntiAliasing>(aa), done = true;
    ImGui::SetItemTooltip("MSAA smooths what's drawn straight to the game window (the HUD/UI), not the 3D view.\nTakes effect the next time the game starts.");
    done |= ImGui::Checkbox("Depth Prepass", &s.depthPrepass);
    ImGui::SetItemTooltip("Draw every opaque mesh's depth first, so the lit shader (shadows, GI) runs only for the surface\n"
                          "you see in each pixel instead of everything behind it too. Costs a second, cheap draw per mesh.");
    done |= ImGui::Checkbox("Occlusion Culling", &s.occlusionCulling);
    ImGui::SetItemTooltip("Meshes hidden behind others aren't drawn: the last frame's depth, shrunk and read back without waiting.\n"
                          "Big savings inside buildings and behind walls; something uncovered fast can appear a frame or two late.");
    ImGui::SeparatorText("Retro Precision");
    {
        RetroPrecision& rp = s.retro;
        int p = static_cast<int>(rp.preset);
        if (ImGui::Combo("Preset##retro", &p, "Off\0PS1\0Saturn\0Wobbly\0Custom\0")) rp.apply(static_cast<RetroPrecision::Preset>(p)), done = true;
        ImGui::SetItemTooltip("Old consoles' wobble, faked: PS1 (integer screen coordinates, warping textures), Saturn (milder),\n"
                              "Wobbly (exaggerated). Pair with a low Resolution (pixelated) and the Retro post effect (colour depth).\n"
                              "Costs a few shader instructions; it's the look, not a speed-up.");
        const auto custom = [&](bool changed) { if (changed) rp.preset = RetroPrecision::Preset::Custom; return changed; };
        done |= custom(ImGui::SliderInt("Vertex Snap", &rp.vertexSnap, 0, 1080, rp.vertexSnap ? "%d px tall" : "off"));
        ImGui::SetItemTooltip("Vertices land on a grid this many pixels tall: the jitter as things and the camera move (PS1: 240). 0: off");
        float cm = rp.worldSnap * 100.0f;
        if (custom(ImGui::SliderFloat("World Snap", &cm, 0.0f, 50.0f, cm > 0.0f ? "%.1f cm" : "off"))) rp.worldSnap = cm / 100.0f, done = true;
        ImGui::SetItemTooltip("World positions rounded to this step: fixed-point geometry, everything swims a little. 0: off");
        done |= custom(ImGui::SliderFloat("Affine Textures", &rp.affine, 0.0f, 1.0f));
        ImGui::SetItemTooltip("0: perspective-correct. 1: interpolated straight across the screen, so textures warp and swim on\n"
                              "big polygons (the PS1's floors). Subdivide what's close to the camera to tame it, as PS1 games did");
    }
    return done;
}

bool RenderSettingsUI::meshes(ProjectSettings& s) {
    bool done = false;
    ImGui::SeparatorText("Camera Clipping");
    ui::DragFloat("Near Plane", &s.nearPlane, 0.005f, 0.001f, 10.0f, "%.3f m");
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("Nothing nearer the camera than this is drawn. Larger = much more depth precision far away\n"
                          "(distant surfaces a few cm apart flicker when it's too small): 0.1 m suits most games;\n"
                          "lower it only if the camera must get closer to things (first-person hands, tiny scenes).");
    ui::DragFloat("Far Plane", &s.farPlane, 10.0f, 10.0f, 100000.0f, "%.0f m");
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("Nothing farther than this is drawn (meshes past it are culled). The sky and clouds aren't\n"
                          "affected. Smaller = cheaper big worlds and a little more precision.");
    s.farPlane = std::max(s.farPlane, s.nearPlane * 2.0f);
    ImGui::SeparatorText("Snow");
    static constexpr const char* kBuilders[] = {"Auto", "CPU", "GPU (compute)"};
    done |= ImGui::Combo("Snow Caps Built On", &s.snowCaps, kBuilders, 3);
    ImGui::SetItemTooltip("Where the raised snow (World Settings > Weather > Snow Depth) is built: Auto uses the GPU\n"
                          "when it has compute shaders (GL 4.3 / GLES 3.1), else the CPU. Both give the same snow; the\n"
                          "GPU writes it straight into the vertex buffer. Each build's time is in the Log (WEATHER:).%s",
                          gfx::caps().compute ? "" : "\nThis GPU has no compute shaders: always the CPU.");
    { // vertex density: a preset, or the spacing itself
        static constexpr std::pair<const char*, float> kDetail[] = {{"Low", 1.0f}, {"Medium", 0.5f}, {"High", 0.25f}, {"Ultra", 0.125f}};
        const char* now = "Custom";
        for (const auto& [name, spacing] : kDetail)
            if (std::abs(s.snowDetail - spacing) < 1e-4f) now = name;
        if (ImGui::BeginCombo("Snow Detail Level", now)) {
            for (const auto& [name, spacing] : kDetail)
                if (ImGui::Selectable(name, now == name)) s.snowDetail = spacing, done = true;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("How dense the raised snow's vertices are up close: Low 1 m apart, Medium 0.5, High 0.25,\nUltra 0.125 (each level of detail further out doubles it)");
    }
    ui::DragFloat("Snow Detail", &s.snowDetail, 0.01f, 0.1f, 4.0f, "%.2f m");
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("How far apart the snow's vertices are up close; each level of detail further out doubles it");
    ui::DragFloat("Snow LOD Distance", &s.snowLodDistance, 0.5f, 1.0f, 500.0f, "%.0f m");
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("Out to here the snow is at full detail; each next level of detail starts at twice the distance\n"
                          "(5 levels; past the last the raised snow isn't drawn, the painted-on snow still is)");
    done |= ImGui::SliderInt("Snow Triangle Budget", &s.snowBudget, 10000, 2000000, "%d", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("The most triangles the raised snow may have: its levels of detail coarsen to fit");
    ui::DragFloat("Snow Min Size", &s.snowMinSize, 0.05f, 0.0f, 20.0f, "%.2f m");
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("Things narrower than this (across, seen from above) get no raised snow, only the painted-on\n"
                          "snow (crates, barrels, bins, benches): far fewer chunks to build and draw. 0: everything");
    ImGui::SeparatorText("Interaction Map");
    {
        int k = std::clamp(static_cast<int>(std::lround(std::log2(static_cast<float>(s.interactionResolution)))) - 7, 0, 4);
        if (ImGui::Combo("Resolution##interaction", &k, "128\0" "256\0" "512\0" "1024\0" "2048\0")) s.interactionResolution = 128 << k, done = true;
    }
    ImGui::SetItemTooltip("Texels a side of the map moving bodies write into around the camera: tracks in the snow, ripples\n"
                          "in puddles. More: finer tracks (each step up: 4x the memory, 16 bytes a texel; 512: 4 MB, 8 with puddles)");
    ui::DragFloat("Coverage##interaction", &s.interactionCoverage, 1.0f, 8.0f, 1024.0f, "%.0f m");
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("How far it reaches: a square this wide around the camera (tracks farther behind are forgotten).\n"
                          "Its texel: Coverage / Resolution (64 m / 512: 12.5 cm)");
    ImGui::SeparatorText("Level of Detail");
    done |= ImGui::Checkbox("Enabled##lod", &s.lod.enabled);
    ImGui::SetItemTooltip("Models get simplified copies (about 1/2, 1/4, 1/8 of the triangles, made automatically and cached),\n"
                          "drawn when the difference can't be seen. Shadows and reflections use a level coarser; GI always uses LOD1.\n"
                          "Per model: <model>.lod.json beside it ({\"enabled\": false}, \"levels\", \"reduction\", \"error\").");
    if (s.lod.enabled) {
        ui::SliderFloat("Pixel Error", &s.lod.pixelError, 0.25f, 8.0f, "%.2f px", ImGuiSliderFlags_Logarithmic);
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("A simpler level is used while its shape differs from the original by less than this many pixels.\n"
                              "Higher = switches sooner (faster, more visible); 1 is about invisible.");
        ui::SliderFloat("Cross-fade", &s.lod.fade, 0.0f, 1.0f, "%.2f s");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("Seconds a switch dissolves over (0 = instant)");
    }
    ImGui::SeparatorText("Instancing");
    done |= ImGui::Checkbox("Enabled##instancing", &s.instancing.enabled);
    ImGui::SetItemTooltip("Every frame, meshes drawn at the same LOD with the same material (and Cast Shadow casters) are\n"
                          "grouped and drawn with one call per group, in the view, the prepass and the shadow maps.\n"
                          "Every other mesh is packed into the same buffer: its material is bound once for all its meshes,\n"
                          "then each is one call with no uniforms. Automatic: nothing to set up. Tints and LOD fades still\n"
                          "work per mesh; planar reflectors draw alone. Off: every mesh is an ordinary draw (to compare).");
    if (s.instancing.enabled) {
        ui::SliderInt("Minimum Group", &s.instancing.minBatch, 2, 64);
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("Fewer identical meshes than this are a call each (still packed)");
    }
    return done;
}

bool RenderSettingsUI::lighting(LightingSettings& l) {
    bool done = false;
    ImGui::SeparatorText("Shadows");
    int method = static_cast<int>(l.method);
    if (ImGui::Combo("Illumination", &method, kIlluminationLabels.data(), static_cast<int>(kIlluminationLabels.size())))
        l.method = static_cast<Illumination>(method), done = true;
    ImGui::SetItemTooltip("How the sun/moon light is blocked (shadows). Bounced light is the Global Illumination page.");
    if (l.method == Illumination::CascadedShadows) done |= shadows(l.shadows);
    if (l.method == Illumination::BlobShadows) done |= blobs(l.blobs);
    ImGui::SeparatorText("Glowing Objects");
    done |= ImGui::Checkbox("Moving Glow Casts Light", &l.emitters.enabled);
    ImGui::SetItemTooltip("Moving (not Static) meshes with a glowing material light their surroundings: point lights at\n"
                          "their centres, the %d that matter most per view, no shadows. Static glowing meshes light\n"
                          "things through Global Illumination instead.", kMaxPointLights);
    if (l.emitters.enabled) {
        ui::SliderFloat("Light Range", &l.emitters.range, 0.5f, 30.0f, "%.1f m");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("Where their light has faded out. With GI on, probes this close to one that moved re-light first");
    }
    return done;
}

bool RenderSettingsUI::blobs(BlobShadowSettings& b) {
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    ImGui::PushID("blobs");
    ImGui::TextDisabled("Soft shadows under moving objects only (Static meshes and wide ones cast none).");
    ui::SliderFloat("Opacity", &b.opacity, 0.0f, 1.0f, "%.2f");
    track();
    ui::SliderFloat("Sun Direction", &b.direction, 0.0f, 0.95f, "%.2f");
    track();
    ImGui::SetItemTooltip("0: straight down. Higher leans and stretches them away from the sun (long shadows at sunset at 0.9)");
    ui::SliderFloat("Softness", &b.softness, 0.01f, 1.0f, "%.2f");
    track();
    ui::SliderFloat("Size", &b.size, 0.5f, 3.0f, "%.2fx");
    track();
    ImGui::SetItemTooltip("Footprint compared with the object's width");
    ui::SliderFloat("Ambient Darkening", &b.ambient, 0.0f, 1.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("How much they also darken indirect light, so objects look grounded in the shade too");
    ui::SliderFloat("Distance", &b.distance, 5.0f, 300.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
    track();
    ui::SliderFloat("Max Object Size", &b.maxSize, 0.5f, 30.0f, "%.1f m");
    track();
    ImGui::SetItemTooltip("Moving objects wider than this cast no blob (a ship's blob would look like a puddle of ink)");
    ui::SliderInt("Max Casters", &b.maxCasters, 1, kMaxBlobs);
    track();
    ImGui::SetItemTooltip("Nearest to the camera first; each adds a little per-pixel work");
    ImGui::PopID();
    return done;
}

bool RenderSettingsUI::reflections(ReflectionSettings& r) {
    bool done = false;
    bool custom = false; // a slider moved: the values no longer match a preset
    const auto track = [&] {
        done |= ImGui::IsItemDeactivatedAfterEdit();
        custom |= ImGui::IsItemEdited();
    };
    ImGui::PushID("reflections");
    done |= ImGui::Checkbox("Enabled", &r.enabled);
    ImGui::SetItemTooltip("Meshes with a PlanarReflection component (floors, water, mirrors) show the scene mirrored in them.\n"
                          "Each reflection re-renders the scene from a mirrored camera, so only the nearest planes get one,\n"
                          "smaller the farther away they are. Sharpness follows the material's roughness.");
    if (r.enabled) {
        int q = static_cast<int>(r.quality);
        if (ImGui::Combo("Quality", &q, kReflectionQualityLabels.data(), static_cast<int>(kReflectionQualityLabels.size()))) {
            r.apply(static_cast<ReflectionSettings::Quality>(q));
            done = true;
        }
        ImGui::SetItemTooltip("Low: one quarter-res reflection near you. Ultra: up to four, full res out to 30 m.\n"
                              "Changing a value below makes it Custom.");
        ui::SliderFloat("Resolution", &r.resolution, 0.1f, 1.0f, "%.2fx");
        track();
        ImGui::SetItemTooltip("Of the view's size, for planes close to you");
        ui::SliderFloat("Full-Res Distance", &r.fullDistance, 1.0f, 60.0f, "%.0f m");
        track();
        ImGui::SetItemTooltip("Planes this close get the full resolution. Each doubling of the distance halves it (down to a quarter),\n"
                              "and reflections blur with distance at the same rate.");
        ui::SliderFloat("Max Distance", &r.distance, 5.0f, 300.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
        track();
        ImGui::SetItemTooltip("Planes farther than this get no reflection: surfaces fade to the plain sky reflection towards it");
        ui::SliderInt("Max Planes", &r.maxPlanes, 1, 8);
        track();
        ImGui::SetItemTooltip("Reflections per view, nearest first. Each costs about one more scene draw at its resolution.\n"
                              "Meshes on the same plane (floor tiles at one height) share one.");
        ui::SliderFloat("Distance Blur", &r.blur, 0.0f, 3.0f, "%.2f");
        track();
        ImGui::SetItemTooltip("How quickly reflections soften with distance from you (0: sharp all the way)");
        if (custom) r.quality = ReflectionSettings::Quality::Custom;
    }
    ImGui::PopID();
    return done;
}

bool RenderSettingsUI::shadows(ShadowSettings& s) {
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };

    ImGui::PushID("shadows");
    ui::SliderInt("Cascades", &s.cascades, 1, ShadowSettings::kMaxCascades);
    track();
    ImGui::SetItemTooltip("Slices of the view, near to far, each with its own shadow map: more = sharper far shadows, more draws");
    static constexpr int kSizes[] = {512, 1024, 2048, 4096};
    if (ImGui::BeginCombo("Resolution", TextFormat("%d", s.resolution))) {
        for (const int size : kSizes)
            if (ImGui::Selectable(TextFormat("%d", size), size == s.resolution)) s.resolution = size, done = true;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Texels per cascade side. Memory: %.0f MB", static_cast<double>(s.resolution) * s.resolution *
                          (s.cascades > 1 ? 2 : 1) * (s.cascades > 2 ? 2 : 1) * 4.0 / (1024.0 * 1024.0));
    ui::SliderFloat("Distance", &s.distance, 5.0f, 500.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
    track();
    ImGui::SetItemTooltip("How far from the camera shadows reach (they fade out at the end)");
    ui::SliderFloat("Split Distribution", &s.splitLambda, 0.0f, 1.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("0 = even slices, 1 = logarithmic (most detail close to the camera)");
    static constexpr const char* kSoftness[] = {"Hard", "Soft", "Softer", "Softest"};
    ui::SliderInt("Softness", &s.softness, 0, 3, kSoftness[std::clamp(s.softness, 0, 3)]);
    track();
    ImGui::SetItemTooltip("Filter width: 2x2, 4x4, 6x6 or 8x8 shadow-map taps per pixel");
    ui::SliderFloat("Strength", &s.strength, 0.0f, 1.0f, "%.2f");
    track();
    ui::SliderFloat("Cascade Blend", &s.blend, 0.0f, 0.5f, "%.2f");
    track();
    ImGui::SetItemTooltip("Fraction of each cascade cross-faded into the next, hiding the seam");
    ui::SliderFloat("Depth Bias", &s.bias, 0.0f, 5.0f, "%.2f texels");
    track();
    ImGui::SetItemTooltip("Raise if surfaces shadow themselves in stripes (acne); lower if shadows detach from their casters");
    ui::SliderFloat("Normal Bias", &s.normalBias, 0.0f, 5.0f, "%.2f texels");
    track();
    ImGui::SetItemTooltip("Pushes the lookup off the surface: fixes acne on slopes with less detaching than depth bias");
    done |= ImGui::Checkbox("Far Shadows", &s.farShadows);
    ImGui::SetItemTooltip("Past the cascades: one wide, coarse map of Static meshes only (buildings, terrain, trees),\n"
                          "redrawn only when the camera has moved a quarter of its range, the sun turned or static geometry changed.\n"
                          "The last cascade fades into it instead of into no shadow. Moving objects get no far shadow.");
    if (s.farShadows) {
        ui::SliderFloat("Far Distance", &s.farDistance, 50.0f, 2000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
        track();
        ImGui::SetItemTooltip("How far around the camera it reaches. Wider = coarser (same map size as one cascade)");
    }
    ImGui::PopID();
    return done;
}

bool RenderSettingsUI::contactShadows(SwagGI::AOSettings& a) {
    bool done = false;
    ImGui::PushID("ao");
    done |= ImGui::Checkbox("Enabled", &a.enabled);
    ImGui::SetItemTooltip("Screen-space ambient occlusion (SwaGI's GTAO): darkens the indirect light in creases and where\n"
                          "things meet, finer than the GI probes can. Needs Depth Prepass (Rendering). Costs two full-screen passes.");
    if (a.enabled) {
        // Generated from SwaGI's reflected settings ("ao.*"): new AO options show up here by themselves.
        SwagGI::GISettings holder;
        holder.ao = a;
        bool edited = false;
        const auto field = [&](const SwagGI::SettingField& f) {
            const char* label = f.name.c_str() + 3;
            switch (f.kind) {
            case SwagGI::SettingField::Kind::Int:
                ui::SliderInt(label, static_cast<int*>(f.ptr), static_cast<int>(f.min), static_cast<int>(f.max));
                edited |= ImGui::IsItemDeactivatedAfterEdit();
                break;
            case SwagGI::SettingField::Kind::Float:
                ui::SliderFloat(label, static_cast<float*>(f.ptr), f.min, f.max, "%.2f");
                edited |= ImGui::IsItemDeactivatedAfterEdit();
                break;
            case SwagGI::SettingField::Kind::Bool: edited |= ImGui::Checkbox(label, static_cast<bool*>(f.ptr)); break;
            }
            if (f.help) ImGui::SetItemTooltip("%s", f.help);
        };
        static constexpr std::string_view kMain[] = {"ao.radius", "ao.strength", "ao.halfRes"};
        const auto fields = holder.fields();
        for (const SwagGI::SettingField& f : fields)
            if (std::ranges::find(kMain, std::string_view(f.name)) != std::end(kMain)) field(f);
        if (ImGui::TreeNode("Advanced")) {
            for (const SwagGI::SettingField& f : fields)
                if (f.name.starts_with("ao.") && f.name != "ao.enabled" && std::ranges::find(kMain, std::string_view(f.name)) == std::end(kMain)) field(f);
            ImGui::TreePop();
        }
        if (edited) {
            holder.sanitize();
            a = holder.ao;
            a.enabled = true;
            done = true;
        } else {
            a = holder.ao;
        }
    }
    ImGui::PopID();
    return done;
}

bool RenderSettingsUI::globalIllumination(GlobalIlluminationSettings& g) {
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    ImGui::PushID("gi");
    done |= ImGui::Checkbox("Enabled", &g.enabled);
    ImGui::SetItemTooltip("Light bouncing off surfaces, sky light kept out from under roofs, glowing materials lighting\n"
                          "their surroundings. Probes around the camera re-light on the worker threads.\n"
                          "Rays hit Static meshes (MeshRenderer > Static); moving glowing meshes light things too.");
    if (!g.enabled) {
        ImGui::PopID();
        return done;
    }
    SwagGI::GISettings& p = g.probes;
    static constexpr SwagGI::Quality kQualities[] = {SwagGI::Quality::Low, SwagGI::Quality::Medium, SwagGI::Quality::High, SwagGI::Quality::Ultra};
    if (ImGui::BeginCombo("Quality", SwagGI::qualityName(p.quality))) {
        for (const SwagGI::Quality q : kQualities)
            if (ImGui::Selectable(SwagGI::qualityName(q), q == p.quality)) p.applyPreset(q), done = true;
        ImGui::EndCombo();
    }
    const SwagGI::SettingsCost cost = p.estimateCost();
    ImGui::SetItemTooltip("%d probes, %d rays a frame (all probes re-lit every %d frames), %.1f MB atlas", cost.probes, cost.rayBudgetPerFrame,
                          cost.fullRefreshFrames, cost.atlasMB);
    ui::SliderFloat("Intensity", &g.intensity, 0.0f, 4.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("Scales the bounced and sky light (1 = physically matched to the plain ambient)");
    ui::SliderFloat("Smoothing", &g.smoothing, 0.0f, 1.0f, "%.2f s");
    track();
    ImGui::SetItemTooltip("Changes in bounced light fade in over about this long instead of popping (moving glow re-lights\n"
                          "probes in steps). 0 = at once. New probes (walking into new space) show at once either way.");
    ui::SliderFloat("Geometry Interval", &g.geometryInterval, 0.05f, 2.0f, "%.2f s");
    track();
    ImGui::SetItemTooltip("How often to look for static geometry that changed (moved, broken, added). Everything since the last look\n"
                          "is one update: longer is cheaper when much breaks, shorter shows it sooner");
    done |= ImGui::Checkbox("Moving Glow Bounces", &g.dynamicEmitters);
    ImGui::SetItemTooltip("The light of moving glowing objects (Glowing Objects, above) bounces off surfaces too");
    ImGui::TextDisabled("%d probes | %d rays/frame | full refresh %d frames", cost.probes, cost.rayBudgetPerFrame, cost.fullRefreshFrames);
    if (ImGui::TreeNode("Advanced")) {
        // Generated from SwaGI's reflected settings table: new SwaGI options show up here by themselves.
        bool edited = false;
        for (const SwagGI::SettingField& f : p.fields()) {
            if (f.name.starts_with("ao.") || f.name.find("variance") != std::string::npos) continue; // no AO pass yet; not wired in SwaGI
            const char* label = f.name.c_str() + (f.name.starts_with("gi.") ? 3 : 0);
            switch (f.kind) {
            case SwagGI::SettingField::Kind::Int:
                ui::SliderInt(label, static_cast<int*>(f.ptr), static_cast<int>(f.min), static_cast<int>(f.max));
                edited |= ImGui::IsItemDeactivatedAfterEdit();
                break;
            case SwagGI::SettingField::Kind::Float:
                ui::SliderFloat(label, static_cast<float*>(f.ptr), f.min, f.max, "%.3f");
                edited |= ImGui::IsItemDeactivatedAfterEdit();
                break;
            case SwagGI::SettingField::Kind::Bool: edited |= ImGui::Checkbox(label, static_cast<bool*>(f.ptr)); break;
            }
            ImGui::SetItemTooltip("%s%s", f.help ? f.help : "", f.structural ? "\n(Rebuilds the probe grid)" : "");
        }
        if (edited) {
            p.sanitize();
            p.refreshQuality(); // "Custom" once it no longer matches a preset
            done = true;
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    return done;
}


const std::vector<std::string>& RenderSettingsUI::effectFiles(EditorContext& ctx) {
    if (ImGui::GetTime() - listedAt_ < 2.0) return effectFiles_;
    listedAt_ = ImGui::GetTime();
    effectFiles_.clear();
    auto& assets = ctx.materials->assets();
    std::error_code ec;
    for (const fs::path& dir : {engineContentDir(), assets.root()})
        for (const auto& e : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
            if (e.is_regular_file() && material::isPost(e.path().filename().string()))
                if (auto key = assets.keyOf(e.path()); !key.empty() && key != PostSettings::kTonemap) effectFiles_.push_back(std::move(key));
    std::ranges::sort(effectFiles_);
    return effectFiles_;
}

// One effect of the chain: on/off, reorder, remove, open its code, its errors and parameters.
bool RenderSettingsUI::effect(PostEffect& e, EditorContext& ctx, bool& up, bool& down, bool& remove) {
    MaterialLibrary& lib = *ctx.materials;
    const MaterialProgram& prog = lib.program(e.shader);
    bool done = ImGui::Checkbox("##on", &e.enabled);
    ImGui::SetItemTooltip("Run this effect");
    ImGui::SameLine();
    const std::string name = displayName(e.shader) + (prog.failed ? "  (error)" : "");
    const bool open = ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_SpanAvailWidth);
    const float buttons = ImGui::GetFrameHeight() * 2 + ImGui::CalcTextSize("Code x").x + ImGui::GetStyle().ItemSpacing.x * 4 + ImGui::GetStyle().FramePadding.x * 4;
    ImGui::SameLine(std::max(ImGui::GetContentRegionMax().x - buttons, ImGui::GetCursorPosX()));
    up = ImGui::ArrowButton("##up", ImGuiDir_Up);
    ImGui::SameLine();
    down = ImGui::ArrowButton("##down", ImGuiDir_Down);
    ImGui::SameLine();
    if (ImGui::SmallButton("Code") && ctx.openCode) ctx.openCode(lib.assets().path(e.shader), 1);
    ImGui::SetItemTooltip("%s", e.shader.c_str());
    ImGui::SameLine();
    remove = ImGui::SmallButton("x");
    if (!open) return done;
    for (const auto& d : prog.diagnostics)
        ImGui::TextColored(d.error ? kErrorColor : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "%s:%d %s", displayName(d.file).c_str(), d.line, d.message.c_str());
    if (!prog.valid) ImGui::TextDisabled("Skipped until it compiles (the image passes through).");
    const ParamEdit edit = paramList(prog.params, e.params, lib.assets());
    ImGui::TreePop();
    return done || edit.finished;
}

bool RenderSettingsUI::post(ProjectSettings& s, EditorContext& ctx) {
    PostSettings& p = s.post;
    bool done = false;
    if (ImGui::BeginCombo("Preset", "Apply a look...")) {
        for (int i = 0; i < static_cast<int>(std::size(render_presets::kNames)); ++i)
            if (ImGui::Selectable(render_presets::kNames[i])) render_presets::apply(i, s), done = true;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Sets the render resolution and the effect chain together (replaces the current effects)");
    done |= ImGui::Checkbox("Enabled", &p.enabled);
    ImGui::SetItemTooltip("Off: materials tonemap themselves and nothing else runs (the cheapest path)");
    if (!p.enabled) return done;
    ImGui::SameLine();
    done |= ImGui::Checkbox("HDR", &p.hdr);
    ImGui::SetItemTooltip("Render the scene in 16-bit float: needed for bloom and the tonemapper's curve. Off = 8-bit, less memory bandwidth.");
    if (!ctx.materials) return done;

    if (p.hdr && ImGui::TreeNode("Tonemapping")) {
        done |= tonemap(p.tonemap, ctx);
        ImGui::TreePop();
    }
    if (p.hdr && ImGui::TreeNode("Bloom")) {
        done |= bloom(p.bloom);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Screen-Space Reflections")) {
        done |= screenReflections(p.reflections);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Light Shafts")) {
        done |= lightShafts(p.lightShafts);
        ImGui::TreePop();
    }
    done |= effects(p.effects, ctx);
    return done;
}

bool RenderSettingsUI::tonemap(PostEffect& t, EditorContext& ctx) {
    if (!ctx.materials) return false;
    const MaterialProgram& prog = ctx.materials->program(t.shader);
    return paramList(prog.params, t.params, ctx.materials->assets()).finished;
}

bool RenderSettingsUI::bloom(BloomSettings& b) {
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    ui::SliderFloat("Intensity", &b.intensity, 0.0f, 2.0f, b.intensity == 0.0f ? "off" : "%.2f");
    track();
    ImGui::SetItemTooltip("Glow around bright pixels; 0 skips its passes entirely");
    ImGui::BeginDisabled(b.intensity == 0.0f);
    ui::SliderFloat("Threshold", &b.threshold, 0.0f, 5.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("Linear brightness where glow starts (1 = white before exposure)");
    ui::SliderFloat("Knee", &b.knee, 0.0f, 1.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("How gradually glow fades in below the threshold");
    ui::SliderInt("Levels", &b.levels, 1, 8);
    track();
    ImGui::SetItemTooltip("Blur mip levels: more = wider glow (each is a quarter of the one before)");
    ImGui::EndDisabled();
    return done;
}

bool RenderSettingsUI::screenReflections(ScreenReflectionSettings& r) {
    bool done = ImGui::Checkbox("Enabled##ssr", &r.enabled);
    ImGui::SetItemTooltip("Smooth surfaces reflect what's on screen (needs the depth prepass; it turns on for this)");
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    ImGui::BeginDisabled(!r.enabled);
    ui::SliderFloat("Intensity##ssr", &r.intensity, 0.0f, 2.0f, "%.2f");
    track();
    ui::SliderFloat("Max roughness", &r.maxRoughness, 0.05f, 1.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("Materials rougher than this don't reflect (their roughness parameter); reflections fade toward it");
    ui::SliderFloat("Distance", &r.maxDistance, 1.0f, 200.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
    track();
    ImGui::SetItemTooltip("How far a reflected ray travels");
    ui::SliderFloat("Thickness", &r.thickness, 0.05f, 5.0f, "%.2f m", ImGuiSliderFlags_Logarithmic);
    track();
    ImGui::SetItemTooltip("How deep surfaces count: too thin and rays slip behind things, too thick and thin things smear");
    ui::SliderInt("Steps", &r.steps, 8, 128);
    track();
    ImGui::SetItemTooltip("Samples per ray (plus 5 to refine the hit): more = fewer gaps, slower");
    done |= ImGui::Checkbox("Half resolution##ssr", &r.halfResolution);
    ImGui::SetItemTooltip("Trace a quarter of the pixels (much faster; slightly softer)");
    ImGui::EndDisabled();
    return done;
}

bool RenderSettingsUI::lightShafts(LightShaftSettings& l) {
    bool done = ImGui::Checkbox("Enabled##shafts", &l.enabled);
    ImGui::SetItemTooltip("God rays: the bright sky around the sun streaks past what's in front of it (needs the depth prepass)");
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    ImGui::BeginDisabled(!l.enabled);
    ui::SliderFloat("Intensity##shafts", &l.intensity, 0.0f, 4.0f, "%.2f");
    track();
    ui::SliderFloat("Length", &l.length, 0.05f, 1.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("How far toward the sun each pixel gathers light");
    ui::SliderFloat("Threshold##shafts", &l.threshold, 0.0f, 5.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("Sky dimmer than this (linear) doesn't streak");
    ui::SliderFloat("Decay", &l.decay, 0.8f, 1.0f, "%.3f");
    track();
    ImGui::SetItemTooltip("Fade along each ray: lower = shorter, softer shafts");
    ui::SliderFloat("Sky distance", &l.skyDistance, 10.0f, 5000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
    track();
    ImGui::SetItemTooltip("Anything farther away counts as sky (distant terrain lets light through)");
    ImGui::EndDisabled();
    return done;
}

bool RenderSettingsUI::effects(std::vector<PostEffect>& list, EditorContext& ctx) {
    bool done = false;
    ImGui::TextUnformatted("Effects");
    ImGui::SameLine();
    ImGui::TextDisabled("(in order, after tonemapping)");
    int moveUp = -1, moveDown = -1, removeAt = -1;
    for (size_t i = 0; i < list.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        bool up = false, down = false, remove = false;
        done |= effect(list[i], ctx, up, down, remove);
        if (up) moveUp = static_cast<int>(i);
        if (down) moveDown = static_cast<int>(i);
        if (remove) removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (moveUp > 0) std::swap(list[static_cast<size_t>(moveUp)], list[static_cast<size_t>(moveUp - 1)]), done = true;
    if (moveDown >= 0 && moveDown + 1 < static_cast<int>(list.size()))
        std::swap(list[static_cast<size_t>(moveDown)], list[static_cast<size_t>(moveDown + 1)]), done = true;
    if (removeAt >= 0) list.erase(list.begin() + removeAt), done = true;
    if (ImGui::BeginCombo("##add", "+ Add Effect")) {
        for (const std::string& key : effectFiles(ctx))
            if (ImGui::Selectable(displayName(key).c_str())) list.push_back(PostEffect::of(key)), done = true;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Any *.post.glsl in the engine's content/post or your project's assets");
    return done;
}
