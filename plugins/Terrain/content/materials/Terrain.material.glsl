// Terrain: the landscape's material. Four layers (grass, rock, snow, sand) blended by the weights the
// terrain paints into its vertex colors from World Settings > Terrain > Layers (r grass, g rock,
// b snow, a sand), each broken up with world-space noise so no tile repeats.
// Make an instance (.mat.json) and pick it in the Terrain window to restyle a level's ground.
#include "engine:shaders/include/noise.glsl"

// @group(Grass)
uniform vec3 grassColor = vec3(0.23, 0.34, 0.12);    // @color
uniform vec3 grassDry = vec3(0.42, 0.40, 0.18);      // @color @label(Dry Patches)
uniform float grassRoughness = 0.9;                  // @range(0.03,1) @label(Roughness)

// @group(Rock)
uniform vec3 rockColor = vec3(0.36, 0.33, 0.30);     // @color
uniform vec3 rockDark = vec3(0.18, 0.17, 0.16);      // @color @label(Cracks)
uniform float rockRoughness = 0.8;                   // @range(0.03,1) @label(Roughness)
uniform float rockBump = 0.8;                        // @range(0,3) @label(Bump)

// @group(Snow)
uniform vec3 snowColor = vec3(0.92, 0.94, 0.98);     // @color
uniform float snowRoughness = 0.45;                  // @range(0.03,1) @label(Roughness)

// @group(Sand)
uniform vec3 sandColor = vec3(0.76, 0.67, 0.48);     // @color
uniform float sandRoughness = 0.85;                  // @range(0.03,1) @label(Roughness)

// @group(Detail)
uniform float detailScale = 0.08;                    // @range(0.005,1) @label(Noise Scale)
uniform float variation = 0.6;                       // @range(0,1)
uniform float blendNoise = 0.5;                      // @range(0,1) @label(Ragged Edges)

void surface(SurfaceInput i, inout Surface s) {
    vec3 p = i.worldPos * detailScale;
    float large = fbm(p * 0.15, 4);
    float fine = fbm(p * 2.0, 3);
    vec4 w = i.vertexColor;
    // Ragged layer borders: noise nudges each weight before they're normalised.
    vec4 jitter = (vec4(large, fine, large, fine) - 0.5) * blendNoise;
    w = max(w + jitter * step(0.02, w) * w * 2.0, 0.0);
    w /= max(dot(w, vec4(1.0)), 1e-3);

    vec3 grass = mix(grassColor, grassDry, smoothstep(0.35, 0.75, large) * variation);
    float crack = cells(p * 1.5).y - cells(p * 1.5).x;
    vec3 rock = mix(rockDark, rockColor, mix(1.0, smoothstep(0.0, 0.15, crack) * (0.7 + 0.6 * fine), variation));
    vec3 snow = snowColor * (0.95 + 0.05 * fine);
    vec3 sand = sandColor * (0.9 + 0.2 * fine * variation);

    s.albedo = (grass * w.r + rock * w.g + snow * w.b + sand * w.a) * i.tint.rgb;
    s.roughness = dot(w, vec4(grassRoughness, rockRoughness, snowRoughness, sandRoughness));
    s.metallic = 0.0;
    s.occlusion = 1.0 - 0.3 * w.g * (1.0 - smoothstep(0.0, 0.1, crack));
    if (rockBump > 0.0 && w.g > 0.01) s.normal = bumpNormal(s.normal, i.worldPos, fine + crack, rockBump * w.g * 0.3);
}
