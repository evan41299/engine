#version 450
// The snow's trail map (Weather.cpp, trail.glsl). mode 0: a value (clearing a stretch that's scrolled into view, or the
// snow filling tracks back in: added); mode 1: a body pressing in: the lowest point of its collider over this spot
// (the map keeps the lower of it and what's there).
layout(location = 0) in vec2 vWorld;
uniform int mode;
uniform float value;
uniform int shape;      // 0 sphere, 1 capsule, 2 box
uniform vec3 center;
uniform vec3 axis;      // a capsule: from its centre to one end's centre
uniform float radius;   // a sphere's or a capsule's
uniform vec3 axisX;     // a box: its local axes in the world
uniform vec3 axisY;
uniform vec3 axisZ;
uniform vec3 halfSize;  // a box's half extents
out vec4 finalColor;

float sphereBottom(vec3 c, float r) { // the lowest point of a sphere over this spot (1e9: not over it)
    vec2 d = vWorld - c.xz;
    float d2 = dot(d, d);
    return d2 > r * r ? 1e9 : c.y - sqrt(r * r - d2);
}

void main() {
    if (mode == 0) { finalColor = vec4(value, 0.0, 0.0, 1.0); return; }
    float y = 1e9;
    if (shape == 0) y = sphereBottom(center, radius);
    else if (shape == 1) { // a capsule: spheres along its segment
        for (int k = 0; k <= 8; ++k) y = min(y, sphereBottom(center + axis * (float(k) / 4.0 - 1.0), radius));
    } else { // a box: where a ray up through this spot enters it
        mat3 rotation = mat3(axisX, axisY, axisZ);
        vec3 o = transpose(rotation) * (vec3(vWorld.x, -1e4, vWorld.y) - center), d = transpose(rotation) * vec3(0.0, 1.0, 0.0);
        float t0 = -1e9, t1 = 1e9;
        for (int a = 0; a < 3; ++a) {
            if (abs(d[a]) < 1e-6) { if (abs(o[a]) > halfSize[a]) discard; continue; }
            float ta = (-halfSize[a] - o[a]) / d[a], tb = (halfSize[a] - o[a]) / d[a];
            t0 = max(t0, min(ta, tb)), t1 = min(t1, max(ta, tb));
        }
        if (t0 > t1) discard;
        y = -1e4 + t0;
    }
    if (y > 1e8) discard;
    finalColor = vec4(y, 0.0, 0.0, 1.0);
}
