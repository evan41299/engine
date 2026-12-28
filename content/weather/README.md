# Weather

Rain, snow, wetness and the raised snow. World Settings > Weather sets it per level; Project Settings > Rendering > Snow sets how it's built.

## Change how it looks (here, `content/weather/`)

| What | File |
|---|---|
| Rain drops and splashes: shape, motion | `shaders/rain.vs`, `shaders/rain.fs` |
| Snowflakes and wind streaks: shape, motion | `shaders/snow.vs`, `shaders/snow.fs` |
| What both share (the repeating boxes, shelter, rain mask, lamplight) | `shaders/particles.glsl` |
| Painted snow on every material (coverage, patches, Side Snow) | `shaders/weather_maps.glsl` |
| Wetness, puddles, ripples, drops and drips on materials (the Weather group of a material's settings) | `shaders/weather.glsl` |
| The raised snow's look (shading, Pixel Bands, dithered fade) | `materials/Snow.material.glsl` |
| The raised snow's shape on the GPU | `shaders/snowtile.comp` (keep in step with `SnowCaps.cpp`: tests compare them) |
| The shelter map, and the raised snow's top-down height render | `shaders/shelter.vs`, `shaders/shelter.fs`, `shaders/snowtop.fs` |
| Tracks: what pressed into the snow, as the snow reads it | `shaders/trail.glsl` (over the engine's interaction map: `engine:shaders/include/interaction.glsl`; its writes: `engine:shaders/interaction.vs/.fs`, `engine/src/render/InteractionMap.cpp`) |
| Spray's look (snow puffs, water splashes: a particle material, flipbook-ready) | `materials/Spray.mat.json`; how they move: `engine/src/render/weather/Spray.cpp` |
| Ripple, drop, drip and distortion textures | `textures/` |

## Change how many, how big, how it's built (`engine/src/render/weather/`)

| What | File |
|---|---|
| Particle counts, sizes and box layers | `Particles.hpp` |
| The raised snow's shape on the CPU (height grids, edges, lumps, drifts) | `SnowCaps.cpp` (header: `engine/include/engine/render/weather/SnowCaps.hpp`) |
| Drawing the particles, the shelter map, building and rebuilding snow tiles | `Weather.cpp` (header: `engine/include/engine/render/weather/Weather.hpp`) |

The settings themselves are `WeatherSettings` in `engine/include/engine/scene/WorldSettings.hpp`, and their UI is `editor/src/panels/WorldSettingsPanel.cpp`. Volumetric clouds are a separate system (`engine/src/render/Clouds.cpp`).
