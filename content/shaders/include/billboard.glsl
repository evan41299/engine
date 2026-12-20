// Camera facing, for a material's vertex section. The mesh is a quad in its local XY plane (facing +Z):
// builtin:quad. Its corners are laid out around the entity's position, sized by the entity's X and Y
// scale, facing the camera:
//
//     #pragma vertex
//     #include "engine:shaders/include/billboard.glsl"
//     void vertex(inout Vertex v) { faceCamera(v); }
//     #pragma endvertex
//
//   faceCamera     parallel to the screen (particles, sprites, impostors): never seen edge-on
//   facePosition   turned toward the camera's position (big sprites: no stretching at the screen edges)
//   faceUpright    turns only around world up (trees, grass, characters: they stand)
//   faceAxis       turns only around an axis you give (beams, flames along a direction)
// Each has a version with a rotation in its plane (radians), for spinning particles.

vec3 billboardOrigin() { return (modelMatrix() * vec4(0.0, 0.0, 0.0, 1.0)).xyz; }
vec2 billboardScale() { return vec2(length(modelMatrix()[0].xyz), length(modelMatrix()[1].xyz)); }

// Lay the quad's local (x, y) out on the plane spanned by `right` and `up`, facing `toward`.
void billboardPlace(inout Vertex v, vec3 right, vec3 up, vec3 toward, float spin) {
    vec2 p = v.position.xy * billboardScale();
    float c = cos(spin), s = sin(spin);
    p = vec2(c * p.x - s * p.y, s * p.x + c * p.y);
    v.worldPos = billboardOrigin() + right * p.x + up * p.y;
    v.worldNormal = toward;
}

void faceCamera(inout Vertex v, float spin) {
    vec3 f = normalize(viewForward);
    vec3 right = cross(f, vec3(0.0, 1.0, 0.0));
    right = dot(right, right) < 1e-6 ? vec3(1.0, 0.0, 0.0) : normalize(right); // looking straight up or down
    billboardPlace(v, right, cross(right, f), -f, spin);
}
void faceCamera(inout Vertex v) { faceCamera(v, 0.0); }

void facePosition(inout Vertex v, float spin) {
    vec3 toward = viewPos - billboardOrigin();
    toward = dot(toward, toward) < 1e-8 ? -viewForward : normalize(toward);
    vec3 right = cross(vec3(0.0, 1.0, 0.0), toward);
    right = dot(right, right) < 1e-6 ? vec3(1.0, 0.0, 0.0) : normalize(right);
    billboardPlace(v, right, cross(toward, right), toward, spin);
}
void facePosition(inout Vertex v) { facePosition(v, 0.0); }

void faceAxis(inout Vertex v, vec3 axis, float spin) {
    vec3 up = normalize(axis);
    vec3 toward = viewPos - billboardOrigin();
    toward -= up * dot(toward, up); // only around the axis
    toward = dot(toward, toward) < 1e-8 ? -normalize(viewForward - up * dot(viewForward, up) + vec3(1e-4, 0.0, 0.0)) : normalize(toward);
    vec3 right = normalize(cross(up, toward));
    billboardPlace(v, right, up, toward, spin);
}
void faceAxis(inout Vertex v, vec3 axis) { faceAxis(v, axis, 0.0); }
void faceUpright(inout Vertex v) { faceAxis(v, vec3(0.0, 1.0, 0.0), 0.0); }
