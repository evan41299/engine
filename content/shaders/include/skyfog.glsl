// Fog over the sky and what's beyond the fog (the clouds): the same exp2 fog as geometry (lighting.glsl applyFog),
// over the path out of a fog layer `height` m deep above the camera. Height 0: the sky isn't fogged.
float skyFogAmount(vec3 dir, float density, float height) {
    if (density <= 0.0 || height <= 0.0) return 0.0;
    float dist = height / max(dir.y, height * 1e-5); // toward the horizon and below: 100 km (all of it)
    return clamp(1.0 - exp(-density * density * dist * dist), 0.0, 1.0);
}
