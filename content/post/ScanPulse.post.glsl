// A sci-fi scanner sweep: a ring of light expanding over the world from the camera, a grid left in
// its wake. World positions come from the depth prepass.

// @group(Pulse)
uniform vec3 pulseColor = vec3(0.25, 0.9, 1.0); // @color
uniform float intensity = 1.2;                  // @range(0,4)
uniform float speed = 25.0;                     // @range(1,200) @label(Speed (m/s))
uniform float interval = 4.0;                   // @range(0.5,30) @label(Every (s))
uniform float width = 3.0;                      // @range(0.2,30) @label(Ring Width (m))
uniform float reach = 80.0;                     // @range(5,1000) @label(Reach (m))
// @group(Grid)
uniform float grid = 0.5;                       // @range(0,1) @label(Grid Strength)
uniform float gridSize = 2.0;                   // @range(0.25,20) @label(Grid Size (m))

vec3 post(vec2 uv) {
    vec3 c = source(uv);
    float d = sceneDepth(uv);
    if (hasDepth == 0 || d <= 0.0) return c;
    vec3 p = sceneWorldPos(uv);
    float dist = length(p.xz - cameraPos.xz);
    float r = mod(time, interval) * speed;
    if (r > reach) return c;
    float behind = r - dist; // > 0: the ring has passed here
    float ring = behind > 0.0 ? exp(-behind / width) : 0.0;
    vec2 g = abs(fract(p.xz / gridSize + 0.5) - 0.5) * gridSize; // metres to the nearest line
    float line = 1.0 - smoothstep(0.0, 0.04 * gridSize, min(g.x, g.y));
    float glow = (ring + grid * line * ring * 0.6) * (1.0 - r / reach) * intensity;
    return c + pulseColor * glow;
}
