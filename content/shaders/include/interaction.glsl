// The interaction map (engine/render/InteractionMap.hpp): what moving bodies did to the world around the camera, one
// RGBA32F texture pinned to the world and wrapping as it scrolls. R the snow (the lowest bottom of what pressed in,
// 1e9: nothing), G the water's ripple height (m), B its velocity, A free. Usable in vertex and fragment code alike.
// Channels hold data only while something uses them (interactionChannels): read through these, which check.
#include "frame.glsl"

uniform sampler2D interactionMap;

bool interactionSnowOn() { return interactionChannels.x > 0.5 && interactionArea.x > 0.0; }
bool interactionWaterOn() { return interactionChannels.y > 0.5 && interactionArea.x > 0.0; }

// The map's texel holding world texel t (wrapped), or false off the map.
bool interactionTexel(ivec2 t, out ivec2 w) {
    int res = int(interactionArea.w);
    ivec2 o = ivec2(interactionArea.yz);
    w = t - ivec2(res) * ivec2(floor(vec2(t) / float(res))); // t mod res, negatives too
    return all(greaterThanEqual(t, o)) && all(lessThan(t, o + ivec2(res)));
}
ivec2 interactionWorldTexel(vec3 p) { return ivec2(floor(p.xz / interactionArea.x)); }

float interactionSnowCeiling(vec3 p) {
    ivec2 w;
    if (!interactionSnowOn() || !interactionTexel(interactionWorldTexel(p), w)) return 1e9;
    return texelFetch(interactionMap, w, 0).r;
}

float interactionWaterAt(ivec2 t) {
    ivec2 w;
    return interactionTexel(t, w) ? texelFetch(interactionMap, w, 0).g : 0.0;
}
float interactionWaterHeight(vec3 p) { return interactionWaterOn() ? interactionWaterAt(interactionWorldTexel(p)) : 0.0; }
// The ripples' slope along x and z (rise per metre).
vec2 interactionWaterSlope(vec3 p) {
    if (!interactionWaterOn()) return vec2(0.0);
    ivec2 t = interactionWorldTexel(p);
    return vec2(interactionWaterAt(t + ivec2(1, 0)) - interactionWaterAt(t - ivec2(1, 0)),
                interactionWaterAt(t + ivec2(0, 1)) - interactionWaterAt(t - ivec2(0, 1))) / (2.0 * interactionArea.x);
}
