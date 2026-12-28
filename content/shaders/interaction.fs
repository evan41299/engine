#version 450
// The interaction map (InteractionMap.cpp, include/interaction.glsl). Which channels a draw writes is the colour mask's
// business, how they combine the blend's (min for the snow, added for the water):
//   mode 0: `value` (clearing what scrolled into view or a channel just turned on; the snow filling tracks back in)
//   mode 1: a body pressing into the snow: the lowest point of its collider over this spot, in R
//   mode 2: a body pushing the water down where it stands (`value`: how far), in G
//   mode 3: a step of the water's wave simulation: reads the other map (prevMap), copies R and A
layout(location = 0) in vec2 vWorld;
uniform int mode;
uniform vec4 value;
uniform int shape;      // 0 sphere, 1 capsule, 2 box
uniform vec3 center;
uniform vec3 axis;      // a capsule: from its centre to one end's centre
uniform float radius;   // a sphere's or a capsule's
uniform vec3 axisX;     // a box: its local axes in the world
uniform vec3 axisY;
uniform vec3 axisZ;
uniform vec3 halfSize;  // a box's half extents
uniform sampler2D prevMap;
uniform float res;
uniform vec2 wave;      // the simulation: stiffness (0..2: how fast ripples run), damping per step
out vec4 finalColor;

float sphereBottom(vec3 c, float r) { // the lowest point of a sphere over this spot (1e9: not over it)
    vec2 d = vWorld - c.xz;
    float d2 = dot(d, d);
    return d2 > r * r ? 1e9 : c.y - sqrt(r * r - d2);
}

float bottom() { // the collider's lowest point over this spot, 1e9 if it isn't over it
    if (shape == 0) return sphereBottom(center, radius);
    if (shape == 1) { // a capsule: spheres along its segment
        float y = 1e9;
        for (int k = 0; k <= 8; ++k) y = min(y, sphereBottom(center + axis * (float(k) / 4.0 - 1.0), radius));
        return y;
    }
    // a box: where a ray up through this spot enters it
    mat3 rotation = mat3(axisX, axisY, axisZ);
    vec3 o = transpose(rotation) * (vec3(vWorld.x, -1e4, vWorld.y) - center), d = transpose(rotation) * vec3(0.0, 1.0, 0.0);
    float t0 = -1e9, t1 = 1e9;
    for (int a = 0; a < 3; ++a) {
        if (abs(d[a]) < 1e-6) { if (abs(o[a]) > halfSize[a]) return 1e9; continue; }
        float ta = (-halfSize[a] - o[a]) / d[a], tb = (halfSize[a] - o[a]) / d[a];
        t0 = max(t0, min(ta, tb)), t1 = min(t1, max(ta, tb));
    }
    return t0 > t1 ? 1e9 : -1e4 + t0;
}

void main() {
    if (mode == 0) { finalColor = value; return; }
    if (mode == 3) {
        int n = int(res);
        ivec2 p = ivec2(gl_FragCoord.xy);
        vec4 c = texelFetch(prevMap, p, 0);
        float around = texelFetch(prevMap, ivec2((p.x + 1) % n, p.y), 0).g + texelFetch(prevMap, ivec2((p.x + n - 1) % n, p.y), 0).g +
                       texelFetch(prevMap, ivec2(p.x, (p.y + 1) % n), 0).g + texelFetch(prevMap, ivec2(p.x, (p.y + n - 1) % n), 0).g;
        float v = (c.b + (around * 0.25 - c.g) * wave.x) * wave.y;
        finalColor = vec4(c.r, (c.g + v) * 0.998, v, c.a); // (and the surface settles back to flat)
        return;
    }
    float y = bottom();
    if (y > 1e8) discard;
    finalColor = mode == 1 ? vec4(y, 0.0, 0.0, 0.0) : vec4(0.0, value.y, 0.0, 0.0);
}
