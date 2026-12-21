// Exponential height fog from depth: thick low down, thinning with height, building with distance
// (Unreal's Exponential Height Fog). Exact along each view ray, so flying up through it looks right.

// @group(Fog)
uniform vec3 fogColor = vec3(0.66, 0.73, 0.82); // @color
uniform float density = 0.04;                   // @range(0,0.5)
uniform float baseHeight = 0.0;                 // @range(-200,500) @label(Base Height (m))
uniform float falloff = 0.2;                    // @range(0.005,2) @label(Height Falloff)
uniform float startDistance = 2.0;              // @range(0,500) @label(Start (m))
uniform float maxOpacity = 0.95;                // @range(0,1)
uniform float skyDistance = 400.0;              // @range(10,5000) @label(Sky Distance (m))

vec3 post(vec2 uv) {
    vec3 c = source(uv);
    if (hasDepth == 0) return c;
    float d = sceneDepth(uv);
    vec3 ray = viewRay(uv);
    float depth = d > 0.0 ? d : skyDistance;
    float len = length(ray) * depth; // metres along the ray
    float t0 = clamp(startDistance / max(len, 1e-4), 0.0, 1.0);
    vec3 a = cameraPos + ray * depth * t0, p = cameraPos + ray * depth;
    // density(h) = density * exp(-falloff (h - base)), integrated from a to p
    float dy = p.y - a.y, run = len * (1.0 - t0);
    float k = falloff * dy;
    float shape = abs(k) > 1e-3 ? (1.0 - exp(-k)) / k : 1.0 - 0.5 * k;
    float amount = density * exp(-falloff * (a.y - baseHeight)) * shape * run;
    float fog = min(1.0 - exp(-amount), maxOpacity);
    return mix(c, fogColor, fog);
}
