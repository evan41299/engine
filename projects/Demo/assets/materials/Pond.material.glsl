// Pond: still water that bodies moving through ripple and splash (the interaction map's water channel; the spray).
// Calling interactionRipple is all it takes: drawing this material asks the engine for the water channel, and makes the
// mesh water, weather or no weather. Shallow: a plane at the surface with a solid collider (bodies walk on it). Deep: a
// box with a *trigger* collider, its top at the surface: bodies wade through it, splashing where they cross the top.
// The ripples' feel: World Settings > Weather > Ripples (Wake, Speed, Fade, Look).
#include "engine:shaders/include/interaction.glsl"

// @group(Look)
uniform vec3 deepColor = vec3(0.02, 0.05, 0.07); // @color
uniform float roughness = 0.03;                  // @range(0.01,1)

void surface(SurfaceInput i, inout Surface s) {
    s.albedo = deepColor;
    s.roughness = roughness;
    s.metallic = 0.0;
    s.normal = interactionRipple(normalize(i.normal), i.worldPos, 1.0);
}
