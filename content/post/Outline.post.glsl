// Ink outlines from the depth + normal prepass: silhouettes where depth jumps, creases where the
// surface turns. Toon, blueprint and "comic" looks. Inverse depth is linear across flat surfaces in
// screen space, so its second difference is ~0 on any plane, however grazing: only real edges show.

// @group(Lines)
uniform vec3 lineColor = vec3(0.04, 0.04, 0.06); // @color
uniform float strength = 1.0;                    // @range(0,1)
uniform float thickness = 1.0;                   // @range(0.5,4) @label(Thickness (render px))
uniform float depthSensitivity = 0.02;           // @range(0.002,0.3) @label(Silhouettes)
uniform float normalSensitivity = 0.35;          // @range(0.02,1) @label(Creases)
uniform float fadeDistance = 120.0;              // @range(5,2000) @label(Fade Out (m))

float inv(float d) { return d > 0.0 ? 1.0 / d : 0.0; }

vec3 post(vec2 uv) {
    vec3 c = source(uv);
    float d = sceneDepth(uv);
    if (hasDepth == 0) return c;
    vec2 px = thickness / renderResolution;
    float ic = inv(d);
    vec2 ox = vec2(px.x, 0.0), oy = vec2(0.0, px.y);
    float l = sceneDepth(uv - ox), r = sceneDepth(uv + ox), b = sceneDepth(uv - oy), t = sceneDepth(uv + oy);
    float lap = max(abs(inv(l) + inv(r) - 2.0 * ic), abs(inv(b) + inv(t) - 2.0 * ic));
    float near = max(ic, max(max(inv(l), inv(r)), max(inv(b), inv(t)))); // relative to the nearest
    float silhouette = smoothstep(depthSensitivity, depthSensitivity * 2.0, lap / max(near, 1e-6));
    float crease = 0.0;
    if (d > 0.0) {
        vec3 n = sceneNormal(uv);
        float turn = max(max(1.0 - dot(n, sceneNormal(uv - ox)), 1.0 - dot(n, sceneNormal(uv + ox))),
                         max(1.0 - dot(n, sceneNormal(uv - oy)), 1.0 - dot(n, sceneNormal(uv + oy))));
        crease = smoothstep(normalSensitivity, normalSensitivity * 1.5, turn);
    }
    float dist = d > 0.0 ? d : 1.0 / max(near, 1e-6);
    float edge = max(silhouette, crease) * (1.0 - smoothstep(fadeDistance * 0.6, fadeDistance, dist));
    return mix(c, lineColor, edge * strength);
}
