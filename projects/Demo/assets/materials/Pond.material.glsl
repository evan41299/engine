// Pond: still water that bodies moving through ripple (the interaction map's water channel). Put it on a flat plane at
// the water's surface; give the plane a collider (what's under a body is how it knows it's in the water). Calling
// interactionRipple is all it takes: drawing this material asks the engine for the water channel, weather or no weather.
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
