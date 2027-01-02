// MasterLit: the engine's procedural master material.
// Don't copy it: make instances (.mat.json, Content Browser > New Material Instance) and tweak
// their parameters in the Material panel.
//
// Parameters are the uniforms below. A trailing comment sets how they're edited:
//   @range(min,max)  slider          @color      color picker (vec3/vec4, uploaded as linear)
//   @enum(A,B,..)    dropdown (int)  @label(Text) display name
//   @default(white|black|normal|gray) for textures, @hidden to not show it
// A line with just // @group(Name) starts a new section.
#include "engine:shaders/include/noise.glsl"
#include "engine:weather/shaders/weather.glsl" // rain makes it wet (its parameters: the Weather group)

// @group(Color)
uniform vec3 baseColor = vec3(0.8, 0.8, 0.8);        // @color
uniform vec3 secondColor = vec3(0.25, 0.22, 0.2);    // @color
uniform float colorVariation = 0.0;                  // @range(0,1) @label(Pattern Mix)
uniform bool multiplyTint = true;                    // @label(Use MeshRenderer Tint)
uniform bool useVertexColor = false;
uniform bool useAlbedoMap = false;
uniform sampler2D albedoMap;                         // @default(white)
uniform float mapTiling = 1.0;                       // @range(0.01,32)
uniform bool mapByUV = false;                        // @label(Map By UV) the albedo map by the mesh's own UVs (imported models), not projected

// @group(Pattern)
uniform int pattern = 0;                             // @enum(Noise, Cells, Cracks, Stripes, Checker)
uniform float patternScale = 2.0;                    // @range(0.05,50)
uniform int octaves = 4;                             // @range(1,8)
uniform float contrast = 1.0;                        // @range(0.1,6)
uniform bool invertPattern = false;
uniform bool objectSpace = false;                    // @label(Stick To Object)
uniform vec3 scroll = vec3(0.0, 0.0, 0.0);           // @label(Scroll Speed)

// @group(Surface)
uniform float roughness = 0.55;                      // @range(0.03,1)
uniform float roughnessVariation = 0.0;              // @range(-1,1)
uniform float metallic = 0.0;                        // @range(0,1)
uniform float bumpStrength = 0.0;                    // @range(0,3)
uniform float occlusionFromPattern = 0.0;            // @range(0,1) @label(Cavity Darkening)
uniform bool twoSided = false;                       // @label(Two Sided) back faces drawn and lit too (leaves, cloth, paper, single planes)

// @group(Glow)
uniform vec3 emissiveColor = vec3(1.0, 0.45, 0.1);   // @color
uniform float emissiveStrength = 0.0;                // @range(0,20)
uniform float emissiveMask = 0.0;                    // @range(0,1) @label(Glow Only In Pattern)
uniform float pulseSpeed = 0.0;                      // @range(0,10)
uniform vec3 rimColor = vec3(0.6, 0.8, 1.0);         // @color
uniform float rimStrength = 0.0;                     // @range(0,10)
uniform float rimPower = 4.0;                        // @range(0.5,16)

float patternAt(vec3 p, vec3 n) {
    if (pattern == 1) return cells(p).x;
    if (pattern == 2) { vec2 c = cells(p); return smoothstep(0.0, 0.08, c.y - c.x); }
    if (pattern == 3) return 0.5 + 0.5 * sin(p.y * 6.2831 + fbm(p, octaves) * 3.0);
    if (pattern == 4) { // read a hair inside the surface: a face lying on a cell boundary (a wall at x = -14) would flip
        vec3 q = p - n * 0.01; // between cells pixel by pixel as the interpolated position wobbles by a last bit (z-fighting-like flicker)
        return mod(floor(q.x) + floor(q.y) + floor(q.z), 2.0);
    }
    return fbm(p, octaves);
}

void surface(SurfaceInput i, inout Surface s) {
    vec3 p = (objectSpace ? i.localPos : i.patternPos) * patternScale + scroll * i.time; // (pieces of it broken: their own bit of it)
    vec3 n = objectSpace ? i.localNormal : i.patternNormal;
    float h = clamp((patternAt(p, n) - 0.5) * contrast + 0.5, 0.0, 1.0);
    if (invertPattern) h = 1.0 - h;

    vec3 albedo = mix(baseColor, secondColor, h * colorVariation);
    if (useAlbedoMap) albedo *= toLinear(mapByUV ? texture(albedoMap, i.uv * mapTiling).rgb : triplanar(albedoMap, p / patternScale * mapTiling, n, 4.0).rgb);
    if (useVertexColor) albedo *= i.vertexColor.rgb;
    if (multiplyTint) albedo *= i.tint.rgb;

    s.albedo = albedo;
    s.roughness = clamp(roughness + roughnessVariation * (h - 0.5), 0.03, 1.0);
    s.metallic = metallic;
    s.occlusion = 1.0 - occlusionFromPattern * (1.0 - h);
    if (bumpStrength > 0.0) s.normal = bumpNormal(s.normal, i.worldPos, h, bumpStrength);

    float pulse = pulseSpeed > 0.0 ? 0.6 + 0.4 * sin(i.time * pulseSpeed) : 1.0;
    float mask = mix(1.0, h, emissiveMask);
    float rim = pow(1.0 - max(dot(s.normal, i.viewDir), 0.0), rimPower);
    s.emissive = emissiveColor * emissiveStrength * mask * pulse + rimColor * rimStrength * rim;
}
