#include "../ui/NumberFields.hpp"
#include "AssetPicker.hpp"
#include "panels/Panels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <imgui.h>
#include <raymath.h>

#include <engine/core/Platform.hpp>
#include <engine/render/Sky.hpp>
#include <engine/scene/Scene.hpp>

#include "EditActions.hpp"
#include "EditorExtensions.hpp"

namespace panels {

namespace {

using namespace eng;

/// Color as an sRGB picker. Returns true when an edit finished (time to record undo).
bool color(const char* label, Color& c, bool& changed) {
    float v[3] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
    if (ImGui::ColorEdit3(label, v)) {
        c = ColorFromNormalized({v[0], v[1], v[2], 1.0f});
        changed = true;
    }
    return ImGui::IsItemDeactivatedAfterEdit();
}

template <class F>
bool edit(bool& changed, F&& widget) {
    changed |= widget();
    return ImGui::IsItemDeactivatedAfterEdit();
}

} // namespace

void skyTime(EditorContext& ctx, bool compact) {
    Scene& scene = ctx.scene;
    SkySettings& sky = scene.world().sky;
    const SkyState st = evaluateSky(sky, scene.skyClock());
    ImGui::PushID("skyTime");
    const bool running = scene.skyPreview();
    if (ImGui::Button(running ? (compact ? "||" : "Pause") : (compact ? ">" : "Play"))) {
        if (running && !scene.simulating()) { // pausing in the editor keeps the time you stopped at
            sky.timeOfDay = st.localHours;
            sky.year = st.date.year, sky.month = st.date.month, sky.day = st.date.day;
            scene.setSkyClock(0.0);
            ctx.actions->commit();
        }
        scene.setSkyPreview(!running);
    }
    ImGui::SetItemTooltip(running ? "Stop time (keeps the current time of day)" : "Let time pass (speed: World Settings)");
    ImGui::SameLine();
    float hours = st.localHours;
    const int minutes = static_cast<int>(hours * 60.0f) % (24 * 60);
    char label[32];
    std::snprintf(label, sizeof label, "%02d:%02d  %d-%02d-%02d", minutes / 60, minutes % 60, st.date.year, st.date.month, st.date.day);
    ImGui::SetNextItemWidth(compact ? 190.0f : -1.0f);
    if (ui::SliderFloat("##time", &hours, 0.0f, 23.99f, label)) {
        sky.timeOfDay = hours;
        sky.year = st.date.year, sky.month = st.date.month, sky.day = st.date.day;
        scene.setSkyClock(0.0);
    }
    ImGui::SetItemTooltip("Time of day (local). The sun and moon move to where they'd really be.");
    ImGui::PopID();
}

void worldSettings(EditorContext& ctx, bool* open) {
    if (!*open) return;
    if (!ImGui::Begin("World Settings", open)) return ImGui::End();

    Scene& scene = ctx.scene;
    WorldSettings& w = scene.world();
    Environment& env = w.environment;
    bool changed = false, done = false;
    ImGui::TextDisabled("This level's settings: saved with the scene, undoable.");

    // ---- Sky & time of day ----
    SkySettings& sky = w.sky;
    if (ImGui::CollapsingHeader("Sky & Time of Day", ImGuiTreeNodeFlags_DefaultOpen)) {
        done |= edit(changed, [&] { return ImGui::Checkbox("Sky", &sky.enabled); });
        ImGui::SameLine();
        done |= edit(changed, [&] { return ImGui::Checkbox("Sky lights the scene", &sky.drivesLight); });
        ImGui::SetItemTooltip("Sunlight by day, moonlight at night; ambient and fog follow the sky");
        skyTime(ctx, false);

        done |= edit(changed, [&] { return ImGui::Checkbox("Physical Sun", &sky.physical); });
        ImGui::SetItemTooltip("On: the real sun and moon for a place on Earth and a date.\n"
                              "Off: a simple arc: it rises at 6:00, is highest at noon facing Sun Direction, sets at 18:00");
        if (!sky.physical) {
            done |= edit(changed, [&] { return ui::SliderFloat("Sun Direction", &sky.sunAzimuth, 0.0f, 360.0f, "%.0f deg"); });
            ImGui::SetItemTooltip("Compass bearing of the sun at noon: 0 north (-Z), 90 east (+X), 180 south");
            done |= edit(changed, [&] { return ui::SliderFloat("Sun Height", &sky.sunHeight, 1.0f, 90.0f, "%.0f deg"); });
            ImGui::SetItemTooltip("How high it climbs at noon");
        } else {
            int date[3] = {sky.year, sky.month, sky.day};
            if (ImGui::InputInt3("Date (Y M D)", date)) {
                sky.year = std::clamp(date[0], 1900, 2100);
                sky.month = std::clamp(date[1], 1, 12);
                sky.day = std::clamp(date[2], 1, 31);
                changed = true;
            }
            done |= ImGui::IsItemDeactivatedAfterEdit();

            struct Place { const char* name; float lat, lon, utc; };
            static constexpr Place kPlaces[] = {{"San Francisco", 37.77f, -122.42f, -7}, {"New York", 40.71f, -74.01f, -4},
                                                {"London", 51.51f, -0.13f, 1},          {"Tokyo", 35.68f, 139.69f, 9},
                                                {"Sydney", -33.87f, 151.21f, 10},       {"Reykjavik", 64.15f, -21.94f, 0},
                                                {"Equator (Quito)", -0.18f, -78.47f, -5}};
            if (ImGui::BeginCombo("Place", "Pick a city...")) {
                for (const Place& p : kPlaces)
                    if (ImGui::Selectable(p.name)) sky.latitude = p.lat, sky.longitude = p.lon, sky.utcOffset = p.utc, changed = done = true;
                ImGui::EndCombo();
            }
            done |= edit(changed, [&] { return ui::SliderFloat("Latitude", &sky.latitude, -90.0f, 90.0f, "%.2f deg"); });
            done |= edit(changed, [&] { return ui::SliderFloat("Longitude", &sky.longitude, -180.0f, 180.0f, "%.2f deg"); });
            done |= edit(changed, [&] { return ui::SliderFloat("UTC Offset", &sky.utcOffset, -12.0f, 14.0f, "%+.1f h"); });
            ImGui::SetItemTooltip("Local clock time = UTC + this (include daylight saving)");
        }

        done |= edit(changed, [&] { return ImGui::Checkbox("Time passes in Play", &sky.timeRunning); });
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        done |= edit(changed, [&] { return ui::SliderFloat("##speed", &sky.timeScale, 1.0f, 3600.0f, "%.0fx speed", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("Sky seconds per real second: 60 = a minute every second, 3600 = an hour");
        done |= edit(changed, [&] { return ui::SliderFloat("Clouds", &sky.cloudCover, 0.0f, 1.0f); });
        done |= edit(changed, [&] { return ui::SliderFloat("Cloud Speed", &sky.cloudSpeed, 0.0f, 5.0f); });
        done |= edit(changed, [&] { return ui::SliderFloat("Sun Size", &sky.sunSize, 0.3f, 4.0f); });
        done |= edit(changed, [&] { return ui::SliderFloat("Night Sky Brightness", &sky.nightBrightness, 0.0f, 4.0f); });
        ImGui::SetItemTooltip("How much the night sky glows and lights the scene (ambient and fog). 0 = pitch black");
        done |= edit(changed, [&] { return ui::SliderFloat("Moon Brightness", &sky.moonBrightness, 0.0f, 4.0f); });
        ImGui::SetItemTooltip("Moonlight, and how much the moon brightens the sky and clouds around it.\n"
                              "Scaled by how much of the moon is lit: a new moon gives none");

        const SkyState st = evaluateSky(sky, scene.skyClock());
        ImGui::TextDisabled("Sun %.0f deg up, bearing %.0f | Moon %.0f deg up, %s, %.0f%% lit", st.sun.altitude * RAD2DEG,
                            st.sun.azimuth * RAD2DEG, st.moon.altitude * RAD2DEG, astro::phaseName(st.moonPhase.phase),
                            st.moonPhase.fraction * 100.0f);
    }
    if (ImGui::CollapsingHeader("Volumetric Clouds", ImGuiTreeNodeFlags_DefaultOpen)) {
        CloudSettings& c = w.clouds;
        done |= edit(changed, [&] { return ImGui::Checkbox("Enabled##clouds", &c.enabled); });
        ImGui::SetItemTooltip("Ray-marched 3D clouds lit by the sun and sky (they replace the sky's painted clouds), plus\n"
                              "CloudBank entities: add one to an entity with a Spline to lay a bank of cloud along it");
        ImGui::BeginDisabled(!c.enabled);
        done |= edit(changed, [&] { return ImGui::SliderInt("Layers", &c.layerCount, 0, CloudSettings::kMaxLayers); });
        ImGui::SetItemTooltip("Sky layers at their own altitudes (low cumulus, middle, high thin sheets). 0: only CloudBank entities");
        static constexpr const char* kLayerNames[] = {"Layer 1 (low)", "Layer 2 (middle)", "Layer 3 (high)"};
        for (int i = 0; i < std::clamp(c.layerCount, 0, CloudSettings::kMaxLayers); ++i) {
            CloudLayer& l = c.layers[static_cast<size_t>(i)];
            ImGui::PushID(i);
            if (ImGui::TreeNodeEx(kLayerNames[i], i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
                done |= edit(changed, [&] { return ui::SliderFloat("Coverage", &l.coverage, 0.0f, 1.0f); });
                ImGui::SetItemTooltip("0 clear .. 1 overcast");
                done |= edit(changed, [&] { return ui::SliderFloat("Type", &l.type, 0.0f, 1.0f); });
                ImGui::SetItemTooltip("0 flat, layered clouds .. 1 towering cumulus");
                done |= edit(changed, [&] { return ui::SliderFloat("Anvil", &l.anvil, 0.0f, 1.0f); });
                ImGui::SetItemTooltip("Towering clouds' tops spread out flat (cumulonimbus). Best with Type near 1 and a thick layer;\n"
                                      "for one hero thunderstorm, use Create > Storm Cloud instead");
                done |= edit(changed, [&] { return ui::SliderFloat("Base", &l.bottom, 0.0f, 12000.0f, "%.0f m"); });
                ImGui::SetItemTooltip("Altitude of the layer's base");
                done |= edit(changed, [&] { return ui::SliderFloat("Thickness", &l.thickness, 100.0f, 10000.0f, "%.0f m"); });
                done |= edit(changed, [&] { return ui::SliderFloat("Density", &l.density, 0.0f, 4.0f); });
                done |= edit(changed, [&] { return ui::SliderFloat("Cloud Size", &l.size, 500.0f, 40000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); });
                ImGui::SetItemTooltip("How big the cloud shapes are (the noise repeats at this size)");
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::BeginDisabled(c.layerCount <= 0);
        done |= edit(changed, [&] { return ui::SliderFloat("Breakup", &c.breakup, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("A vast noise that clears whole regions of the layers, so their shapes never read as a repeating tile");
        done |= edit(changed, [&] { return ui::SliderFloat("Breakup Size", &c.breakupSize, 5000.0f, 200000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); });
        ImGui::EndDisabled();
        done |= edit(changed, [&] { return ui::SliderFloat("Density##clouds", &c.density, 0.0f, 4.0f); });
        done |= edit(changed, [&] { return ui::SliderFloat("Detail", &c.detail, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("0 smooth blobs .. 1 ragged, wispy edges");
        done |= edit(changed, [&] { return ui::SliderFloat("Wisp Size", &c.detailSize, 50.0f, 5000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); });
        done |= edit(changed, [&] { return ImGui::DragFloat3("Wind", &c.wind.x, 0.1f, -100.0f, 100.0f, "%.1f m/s"); });
        ImGui::SetItemTooltip("How the clouds drift (x, up, z)");
        if (ImGui::TreeNodeEx("Lighting##clouds", ImGuiTreeNodeFlags_DefaultOpen)) {
            done |= edit(changed, [&] { return ui::SliderFloat("Sun Light", &c.sunLight, 0.0f, 3.0f); });
            ImGui::SetItemTooltip("How bright the sun makes them");
            done |= edit(changed, [&] { return ui::SliderFloat("Sky Light##clouds", &c.ambient, 0.0f, 3.0f); });
            ImGui::SetItemTooltip("How much the sky lights them from all round. Too much washes out their shading");
            done |= edit(changed, [&] { return ui::SliderFloat("Base Brightness", &c.baseBrightness, 0.0f, 1.0f); });
            ImGui::SetItemTooltip("Sky light at their bases next to their tops: low gives dark, heavy undersides");
            done |= edit(changed, [&] { return ui::SliderFloat("Absorption", &c.absorption, 0.25f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic); });
            ImGui::SetItemTooltip("How fast sunlight dies inside them (with Self Shadows): higher gives deeper shade on bases and far sides");
            done |= edit(changed, [&] { return ui::SliderFloat("Inner Light", &c.multiScatter, 0.0f, 2.0f); });
            ImGui::SetItemTooltip("Light bounced around inside reaching their shaded parts (multiple scattering): lower, darker backs");
            done |= edit(changed, [&] { return ui::SliderFloat("Silver Lining", &c.silverLining, 0.0f, 3.0f); });
            ImGui::SetItemTooltip("The bright rim through their edges when looking towards the sun");
            done |= edit(changed, [&] { return ui::SliderFloat("Dark Edges", &c.powder, 0.0f, 1.0f); });
            ImGui::SetItemTooltip("The darker rims of clouds lit from behind you");
            ImGui::TreePop();
        }
        done |= edit(changed, [&] { return ui::SliderFloat("Fade Distance", &c.distance, 5000.0f, 200000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); });
        static constexpr const char* kQuality[] = {"Low", "Medium", "High"};
        done |= edit(changed, [&] { return ImGui::Combo("Quality##clouds", &c.quality, kQuality, 3); });
        ImGui::SetItemTooltip("Ray-march steps: Low 32, Medium 56, High 96 (at half resolution, smoothed over frames)");
        done |= edit(changed, [&] { return ImGui::Checkbox("Self Shadows", &c.selfShadows); });
        ImGui::SetItemTooltip("The clouds shade themselves: sunlit tops and edges, darker bases and far sides.\nOff: flatter, and cheaper");
        done |= edit(changed, [&] { return ImGui::Checkbox("Shadows##clouds", &c.shadows); });
        ImGui::SetItemTooltip("The clouds shade the ground (a map around the camera)");
        if (c.shadows) {
            done |= edit(changed, [&] { return ui::SliderFloat("Shadow Strength", &c.shadowStrength, 0.0f, 1.0f); });
            done |= edit(changed, [&] { return ui::SliderFloat("Shadow Area", &c.shadowArea, 200.0f, 20000.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); });
            ImGui::SetItemTooltip("The square around the camera the shadows fall in");
        }
        ImGui::EndDisabled();
    }
    if (ImGui::CollapsingHeader("Weather", ImGuiTreeNodeFlags_DefaultOpen)) {
        WeatherSettings& wt = w.weather;
        done |= edit(changed, [&] { return ImGui::Checkbox("Enabled##weather", &wt.enabled); });
        ImGui::SetItemTooltip("Rain around the camera, wet surfaces (materials with Weather > Wet on: MasterLit) and rain\n"
                              "shafts under raining clouds. Roofs keep what's under them dry. CloudBanks rain by their Rain");
        ImGui::BeginDisabled(!wt.enabled);
        done |= edit(changed, [&] { return ui::SliderFloat("Rain", &wt.rain, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How hard it rains everywhere (0: only under raining CloudBanks)");
        done |= edit(changed, [&] { return ImGui::Checkbox("Only Under Clouds", &wt.underClouds); });
        ImGui::SetItemTooltip("Rain falls only under the cloud layers where they're thick (needs Volumetric Clouds on)");
        done |= edit(changed, [&] { return ui::SliderFloat("Wetness", &wt.wetness, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How wet surfaces are: darker, glossier (dries only by turning it down, for now)");
        done |= edit(changed, [&] { return ImGui::DragFloat2("Wind##rain", &wt.slant.x, 0.1f, -20.0f, 20.0f, "%.1f m/s"); });
        ImGui::SetItemTooltip("How the rain slants: sideways speed (x, z)");
        done |= edit(changed, [&] { return ui::SliderFloat("Drop Size", &wt.dropSize, 0.2f, 3.0f); });
        done |= edit(changed, [&] { return ui::SliderFloat("Gravity##rain", &wt.gravity, 0.1f, 3.0f); });
        ImGui::SetItemTooltip("How fast the rain falls: 1 is real rain (~9 m/s); lower floats, higher hammers down.\n"
                              "With Wind it sets the slant: roofs and walls shelter along it");
        done |= edit(changed, [&] { return ui::SliderFloat("Rain Shafts", &wt.shafts, 0.0f, 3.0f); });
        ImGui::SetItemTooltip("How visible the curtains of rain under distant clouds are (needs Volumetric Clouds on)");
        ImGui::SeparatorText("Snow");
        done |= edit(changed, [&] { return ui::SliderFloat("Snowfall", &wt.snow, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("Flakes around the camera: square, a few pixels each (crisp at low render resolutions)");
        done |= edit(changed, [&] { return ui::SliderFloat("Flake Density", &wt.flakeDensity, 0.25f, 4.0f, "%.2fx"); });
        ImGui::SetItemTooltip("How many flakes fall at full Snowfall");
        done |= edit(changed, [&] { return ui::SliderFloat("Flake Size Variation", &wt.flakeSizeVariation, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("0: every flake the same size; 1: a mix of small and big ones");
        done |= edit(changed, [&] { return ui::SliderFloat("Wind Streaks", &wt.windStreaks, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("Thin streaks of blown snow racing along Wind near the ground, while it snows (more the harder it blows)");
        done |= edit(changed, [&] { return ui::SliderFloat("Snow Cover", &wt.snowCover, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How much snow lies on what faces the sky (materials with Weather > Gets Snow), not under roofs.\n"
                              "Scripts can pile it up while it snows (world.setSnowCover)");
        done |= edit(changed, [&] { return ui::SliderFloat("Snow Depth", &wt.snowDepth, 0.0f, 1.0f, "%.2f m"); });
        ImGui::SetItemTooltip("How high it stands at full cover: low-poly snow caps on static meshes (0: flat, painted on only)");
        done |= edit(changed, [&] { return ui::SliderFloat("Patch Size", &wt.snowPatchScale, 0.25f, 8.0f, "%.2fx", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("The tiling of the noise that breaks the snow into patches as it creeps in: larger, bigger patches");
        done |= edit(changed, [&] { return ui::SliderFloat("Patch Edge", &wt.snowPatchEdge, 0.01f, 0.5f); });
        ImGui::SetItemTooltip("How gradually a patch's edge goes from bare to white (dithered): small is crisp");
        done |= edit(changed, [&] { return ui::SliderFloat("Side Snow", &wt.snowSides, 0.0f, 2.0f); });
        ImGui::SetItemTooltip("Flat, patchy snow (painted on, never raised) where it can't fall freely: on walls and the sides of things, thickest\n"
                              "on the side Wind blows at (no wind: all round), and in the lee of walls. Never under a roof");
        done |= edit(changed, [&] { return ui::SliderFloat("Side Snow Intensity", &wt.snowSideIntensity, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How solid Side Snow's patches are: 1 solid white, lower a thinner dithered speckle (Side Snow: how much they cover)");
        done |= color("Trampled Color", wt.trampleColor, changed);
        ImGui::SetItemTooltip("Packed snow where something went through: tracks of moving bodies (their colliders)");
        done |= edit(changed, [&] { return ui::SliderFloat("Trampled Edge", &wt.trampleEdge, 0.0f, 1.0f, "%.2f m"); });
        ImGui::SetItemTooltip("How far a track's edge blends from packed into fresh snow (0: crisp, 12.5 cm steps)");
        done |= edit(changed, [&] { return ImGui::Checkbox("Dithered Trampled Edge", &wt.trampleDither); });
        ImGui::SetItemTooltip("Blend the edge with a dither pattern (pixel art); off: a smooth gradient");
        done |= edit(changed, [&] { return ui::SliderFloat("Trampled Thinning", &wt.trampleThinning, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How much painted snow (on pavements, flat ground) thins where trampled, the ground showing through");
        done |= edit(changed, [&] { return ui::SliderFloat("Melt Water", &wt.meltWater, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How wet melting snow leaves the ground: puddles fill where it lay longest (they share its patches)");
        done |= edit(changed, [&] { return ui::SliderFloat("Melt Dries In", &wt.meltDrySeconds, 5.0f, 600.0f, "%.0f s", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("How long the melt water takes to dry off");
        ImGui::SeparatorText("Ripples");
        done |= edit(changed, [&] { return ui::SliderFloat("Wake", &wt.rippleWake, 0.0f, 4.0f); });
        ImGui::SetItemTooltip("How hard bodies moving through water push it (puddles, and any material using interactionRipple)");
        done |= edit(changed, [&] { return ui::SliderFloat("Ripple Speed", &wt.rippleSpeed, 0.25f, 1.6f); });
        ImGui::SetItemTooltip("How fast ripples run outward");
        done |= edit(changed, [&] { return ui::SliderFloat("Ripple Fade", &wt.rippleFade, 0.1f, 4.0f, "%.2fx", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("How long they last (1: about a second and a half)");
        done |= edit(changed, [&] { return ui::SliderFloat("Ripple Look", &wt.rippleLook, 0.0f, 4.0f); });
        ImGui::SetItemTooltip("How strongly they bend reflections");
        ImGui::SeparatorText("Spray");
        done |= edit(changed, [&] { return ui::SliderFloat("Spray Amount", &wt.sprayAmount, 0.0f, 4.0f); });
        ImGui::SetItemTooltip("Puffs of snow and splashes of water kicked up by bodies moving through them (0: none).\n"
                              "Their look: engine:weather/materials/Spray.mat.json (a particle material: a flipbook Picture, its shape, softness)");
        done |= edit(changed, [&] { return ui::SliderFloat("Spray Size", &wt.spraySize, 0.25f, 4.0f, "%.2fx"); });
        done |= edit(changed, [&] { return ui::SliderFloat("Spray Wind", &wt.sprayWind, 0.0f, 2.0f); });
        ImGui::SetItemTooltip("How much the wind (Slant) carries the spray: light snow drifts off downwind, drops barely");
        done |= edit(changed, [&] { return ui::SliderFloat("Spray Turbulence", &wt.sprayTurbulence, 0.0f, 2.0f); });
        ImGui::SetItemTooltip("Eddies swirling it (curl noise: it swirls without bunching up), a few metres across");
        done |= color("Snow Spray Color", wt.snowSprayColor, changed);
        done |= color("Water Spray Color", wt.waterSprayColor, changed);
        ImGui::SeparatorText("Shape");
        done |= edit(changed, [&] { return ui::SliderFloat("Lumps", &wt.snowLumps, 0.0f, 1.0f); });
        ImGui::SetItemTooltip("How lumpy the snow's surface is: smooth mounds and hollows");
        done |= edit(changed, [&] { return ui::SliderFloat("Lump Size", &wt.snowLumpSize, 0.25f, 20.0f, "%.2f m", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("The tiling of the mounds: about how far apart they are");
        done |= edit(changed, [&] { return ui::SliderFloat("Edge Roundness", &wt.snowRim, 0.02f, 2.0f, "%.2f m"); });
        ImGui::SetItemTooltip("How far in from an edge the snow rounds down to it: small, a sharp slab; large, a soft pillow");
        done |= edit(changed, [&] { return ui::SliderFloat("Drifts", &wt.snowDrifts, 0.0f, 2.0f); });
        ImGui::SetItemTooltip("How much it piles up in the lee of walls and against them, along Wind");
        static constexpr const char* kShading[] = {"Faceted", "Smooth", "Pixel Bands"};
        done |= edit(changed, [&] { return ImGui::Combo("Shading##snow", &wt.snowShading, kShading, 3); });
        ImGui::SetItemTooltip("Faceted: each triangle flat (low-poly). Smooth: soft mounds. Pixel Bands: soft mounds lit in a few\n"
                              "dithered steps of light, like pixel art");
        if (wt.snowShading == 2) {
            done |= edit(changed, [&] { return ImGui::SliderInt("Bands", &wt.snowBands, 2, 8); });
            ImGui::SetItemTooltip("Steps of light across the snow");
        }
        ImGui::EndDisabled();
    }
    const bool skyLights = sky.enabled && sky.drivesLight;
    if (skyLights) ImGui::TextDisabled("The sky sets the sun direction and the colors below, shown as they are now\n(turn off \"Sky lights the scene\" to set them by hand).");

    if (ImGui::CollapsingHeader("Sun", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(skyLights);
        // Direction as compass heading + elevation: easier to aim than a vector.
        const Vector3 d = Vector3Normalize(env.lightDir);
        // Compass heading of the sun (0 = north/-Z, 90 = east/+X); the light travels the other way.
        float heading = std::atan2(-d.x, d.z) * RAD2DEG, elevation = std::asin(std::clamp(-d.y, -1.0f, 1.0f)) * RAD2DEG;
        const bool h = ui::SliderFloat("Heading", &heading, -180.0f, 180.0f, "%.0f deg");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        const bool el = ui::SliderFloat("Elevation", &elevation, -10.0f, 90.0f, "%.0f deg");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("How high the sun is: 90 = straight down, 5 = sunset");
        if (h || el) {
            const float hr = heading * DEG2RAD, er = elevation * DEG2RAD;
            env.lightDir = {-std::sin(hr) * std::cos(er), -std::sin(er), std::cos(hr) * std::cos(er)};
            changed = true;
        }
        done |= color("Color##sun", env.lightColor, changed);
        ImGui::EndDisabled();
        done |= edit(changed, [&] { return ui::SliderFloat("Intensity##sun", &env.lightIntensity, 0.0f, 10.0f); });
    }
    if (ImGui::CollapsingHeader("Sky Light", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (skyLights) { // the sky picks the colors (shown live, read-only); the intensity still scales daylight
            Environment live = skyEnvironment(env, evaluateSky(sky, scene.skyClock()), sky);
            ImGui::BeginDisabled();
            bool ignored = false;
            color("Sky", live.ambientSky, ignored);
            color("Ground", live.ambientGround, ignored);
            ImGui::EndDisabled();
            done |= edit(changed, [&] { return ui::SliderFloat("Day Intensity##sky", &env.ambientIntensity, 0.0f, 3.0f); });
            ImGui::SetItemTooltip("How bright the sky light is by day. At night, Night Sky Brightness and Moon Brightness\n"
                                  "(Sky & Time of Day) set it. Now: %.2f", live.ambientIntensity);
        } else {
            done |= color("Sky", env.ambientSky, changed);
            done |= color("Ground", env.ambientGround, changed);
            done |= edit(changed, [&] { return ui::SliderFloat("Intensity##sky", &env.ambientIntensity, 0.0f, 3.0f); });
        }
    }
    if (ImGui::CollapsingHeader("Fog", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(skyLights);
        done |= color("Color##fog", env.fogColor, changed);
        ImGui::EndDisabled();
        done |= edit(changed, [&] { return ui::SliderFloat("Density", &env.fogDensity, 0.0f, 0.1f, "%.3f"); });
        done |= edit(changed, [&] { return ui::SliderFloat("Height##fog", &env.fogHeight, 0.0f, 5000.0f, "%.0f m"); });
        ImGui::SetItemTooltip("How deep the fog is above the camera: the sky and clouds are fogged by the path\n"
                              "out through it (the horizon most). 0: the sky and clouds aren't fogged.");
        if (ImGui::SmallButton("Background = fog color")) w.background = env.fogColor, changed = done = true;
    }
    if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        done |= edit(changed, [&] { return ui::SliderFloat("Exposure", &env.exposure, 0.1f, 4.0f); });
        done |= color("Background", w.background, changed);
    }
    if (ImGui::CollapsingHeader("Players", ImGuiTreeNodeFlags_DefaultOpen)) {
        // The setting is the prefab's name; asset keys are paths under assets/ (prefabs/<name>.prefab.json).
        static constexpr AssetKind kPrefabs[]{AssetKind::Prefab};
        constexpr std::string_view kExt = ".prefab.json";
        eng::AssetManager& assets = ctx.scene.assets();
        std::error_code ec;
        const std::string dir = eng::utf8Generic(std::filesystem::relative(ctx.prefabDir, assets.root(), ec)) + "/";
        std::string key = w.playerPrefab.empty() ? std::string() : dir + w.playerPrefab + std::string(kExt);
        if (editor::assetField("Player Prefab", key, {.kinds = kPrefabs, .engineContent = false, .none = "(none: the level has its own)", .under = dir},
                               assets, w.playerPrefab)) {
            w.playerPrefab = key.empty() ? std::string() : key.substr(dir.size(), key.size() - dir.size() - kExt.size());
            changed = done = true;
        }
        ImGui::SetItemTooltip("Spawned for every player as they join (the starting ones too), at a Player Start,\n"
                              "owned by them. Scripts hear it: when world.playerJoined");
        PlayerSettings& ps = w.players;
        done |= edit(changed, [&] { return ImGui::Checkbox("Own player setup", &ps.override); });
        ImGui::SetItemTooltip("This level decides how many play, whether more can join or leave and split screen,\n"
                              "instead of Project Settings > Game > Input (a split-screen level and a party level in one project)");
        if (ps.override) {
            ImGui::Indent();
            done |= edit(changed, [&] { return ui::SliderInt("Local Players", &ps.localPlayers, 1, kMaxPlayers); });
            ImGui::SetItemTooltip("Playing from the start");
            ps.maxPlayers = std::max(ps.maxPlayers, ps.localPlayers);
            done |= edit(changed, [&] { return ui::SliderInt("Can Join Up To", &ps.maxPlayers, ps.localPlayers, kMaxPlayers); });
            ImGui::SetItemTooltip("More join during Play: Start on a free gamepad, Enter on a free keyboard (bind \"join\" to change)");
            done |= edit(changed, [&] { return ImGui::Checkbox("Players Can Leave", &ps.allowLeaving); });
            ImGui::SetItemTooltip("Back on a pad, Backspace on the keyboard drops that player out (bind \"leave\" to change).\n"
                                  "Their character goes; the others keep their numbers. Scripts: when world.playerLeft");
            done |= edit(changed, [&] { return ImGui::Checkbox("Split Screen", &ps.splitScreen); });
            ImGui::SetItemTooltip("Off: everyone shares one view through a camera nobody owns (party games, top-down co-op)");
            ImGui::Unindent();
        }
    }
    for (const auto& section : editor::extensions::worldSettingsSections()) // plugins' (Terrain, ...)
        if (ImGui::CollapsingHeader(section.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::PushID(section.name.c_str());
            section.draw(ctx);
            ImGui::PopID();
        }
    if (ImGui::CollapsingHeader("World Partition", ImGuiTreeNodeFlags_DefaultOpen)) {
        PartitionSettings& p = w.partition;
        done |= edit(changed, [&] { return ImGui::Checkbox("Stream in Play", &p.enabled); });
        ImGui::SetItemTooltip("During Play, put away level content in cells far from every player (or camera) and bring it\n"
                              "back as they near. The editor always has everything loaded");
        done |= edit(changed, [&] { return ui::SliderFloat("Cell Size", &p.cellSize, 32.0f, 2048.0f, "%.0f m", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("A cell's side: also the terrain's tile size");
        done |= edit(changed, [&] { return ui::SliderFloat("Load Range", &p.loadRange, 0.0f, 8000.0f, "%.0f m"); });
        ImGui::SetItemTooltip("Cells within this of a player are loaded");
        done |= edit(changed, [&] { return ui::SliderFloat("Unload Margin", &p.unloadMargin, 0.0f, 2000.0f, "%.0f m"); });
        ImGui::SetItemTooltip("...and stay loaded until this much further, so walking along a border doesn't thrash");
        done |= edit(changed, [&] { return ui::SliderInt("Cells per Sweep", &p.cellsPerFrame, 1, 16); });
        ImGui::SetItemTooltip("At most this many cells load or unload per sweep (4 a second): spreads the cost");
        ImGui::TextDisabled("Streams top-level meshes and bodies. Add a Streaming component to keep one loaded.");
    }
    if (ImGui::CollapsingHeader("Physics", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (edit(changed, [&] { return ui::DragFloat3("Gravity", &w.gravity.x, 0.05f, -100.0f, 100.0f, "%.2f"); })) done = true;
        ImGui::SetItemTooltip("m/s^2. Earth: (0, -9.81, 0)");
    }
    ImGui::Separator();
    if (ImGui::Button("Reset to Defaults")) w = {}, changed = done = true;

    if (changed) scene.applyWorld(); // gravity takes effect immediately, even in Play
    if (done) ctx.actions->commit();
    ImGui::End();
}

} // namespace panels
