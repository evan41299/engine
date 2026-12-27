// Snow caps (WeatherRenderer, SnowCaps.hpp): the raised snow standing on what faces the sky: smooth mounds with lumps
// and drifts, drawn by levels of detail. Solid, no dithered edge: it stands only where the snow painted on the surface
// below is fully white, so whatever shows around it is white too. Shaded as World Settings > Weather > Shading says:
// faceted (each triangle's own slope), smooth (the mound's normals), or pixel bands (the light stepped into a few
// dithered bands: pixel-art lighting on smooth shapes). Bodies press tracks into it (the trail map: trail.glsl). Where cover keeps it off it tapers away, dithered out. Not for use on your own meshes: the engine makes and draws these.
#include "engine:weather/shaders/weather_maps.glsl"

#pragma vertex
#include "engine:weather/shaders/trail.glsl"
// Sunk where something pressed into it (the trail map: a body's collider went through), never below the ground under
// it (its thickness: the vertex colour's red, 0..2 m). The lowest of five spots around the vertex, so a track narrower
// than the snow's cells still pulls it down.
void vertex(inout Vertex v) {
    vec3 p = v.worldPos;
    float c = min(trailCeiling(p), min(min(trailCeiling(p + vec3(0.25, 0.0, 0.0)), trailCeiling(p - vec3(0.25, 0.0, 0.0))),
                                       min(trailCeiling(p + vec3(0.0, 0.0, 0.25)), trailCeiling(p - vec3(0.0, 0.0, 0.25)))));
    if (c < p.y) v.worldPos.y = max(p.y - v.color.r * 2.0, c);
}
#pragma endvertex

uniform bool twoSided = true; // @label(Two Sided) its inside drawn too, as snow: wherever it's open, it still reads closed

// n turned so its light (dot with l) falls in one of `bands` steps, the step edges dithered per pixel.
vec3 snowBanded(vec3 n, vec3 l, float bands) {
    float d = dot(n, l);
    // A thin dithered line where one band meets the next (not over whole faces that sit between two).
    float q = clamp(floor(d * bands + 0.5 + (ditherThreshold(gl_FragCoord.xy) - 0.5) * 0.3) / bands, -1.0, 1.0);
    vec3 t = n - l * d;
    float tl = length(t);
    t = tl > 1e-4 ? t / tl : vec3(0.0, 1.0, 0.0);
    return normalize(l * q + t * sqrt(max(1.0 - q * q, 0.0)));
}

void surface(SurfaceInput i, inout Surface s) {
    vec3 base = i.worldPos - vec3(0.0, snow.z * snow.y, 0.0);
float noise = snowPatchNoise(base);
    if (snowAmount(base, vec3(0.0, 1.0, 0.0), noise) < 0.15) discard; // only where there's next to none: it tapers away under cover itself
    // Where it tapers away (its vertex alpha: how much it stands), dithered out pixel by pixel rather than sinking into
    // the surface and fighting it: the painted snow's own patches take over.
    if (i.vertexColor.a < 0.98 && i.vertexColor.a < ditherThreshold(gl_FragCoord.xy) * 0.8 + 0.15) discard;

    vec3 n;
    if (!gl_FrontFacing) {
        n = vec3(0.0, 1.0, 0.0); // its inside, seen through an opening: lit like the top, so it closes up white
    } else if (snowStyle.x < 0.5) {
        n = normalize(cross(dFdx(i.worldPos), dFdy(i.worldPos)));
        if (dot(n, i.viewDir) < 0.0) n = -n;
    } else {
        n = normalize(i.normal);
        if (snowStyle.x > 1.5) n = snowBanded(n, -lightDir, max(snowStyle.y, 2.0));
    }
    SurfaceInput shaded = i;
    shaded.normal = n;
    s.normal = n;
    s.albedo = vec3(0.86, 0.89, 0.94);
    if (trailCeiling(i.worldPos) < i.worldPos.y + 0.06) s.albedo = vec3(0.66, 0.70, 0.78); // packed where it was pressed: crisp to the trail map's texel
    s.roughness = 0.8;
    s.metallic = 0.0;
    snowLook(s, shaded, 1.0);
}
