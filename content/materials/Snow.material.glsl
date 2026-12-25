// Snow caps (WeatherRenderer, SnowCaps.hpp): the raised, low-poly snow standing on what faces the sky. Flat shaded
// (each facet's own normal, from the screen-space slope of the surface), so the jittered grid reads as low-poly;
// patchy exactly like the snow painted on the surfaces below (the same coverage, dithered at its edge), and never
// under a roof. Not for use on your own meshes: the engine makes and draws these.
#include "engine:shaders/include/weather_maps.glsl"

void surface(SurfaceInput i, inout Surface s) {
    // Same coverage test as the painted snow under it (weather.glsl): where that's bare, the cap isn't there either.
#ifdef WEATHER_TEXTURES
    float noise = weather.w > 0.0 ? texture(weatherTex, vec3(i.worldPos.xz * 0.35, 3.0)).r : weatherHash(floor(i.worldPos * 3.0));
#else
    float noise = weatherHash(floor(i.worldPos * 3.0));
#endif
    if (snowCoverage(i.worldPos - vec3(0.0, snow.z * snow.y, 0.0), vec3(0.0, 1.0, 0.0), noise) < 0.5) discard;

    vec3 n = normalize(cross(dFdx(i.worldPos), dFdy(i.worldPos)));
    if (dot(n, i.viewDir) < 0.0) n = -n; // toward the camera (the caps carry no normals)
    SurfaceInput faceted = i;
    faceted.normal = n;
    s.normal = n;
    s.albedo = vec3(0.86, 0.89, 0.94);
    s.roughness = 0.8;
    s.metallic = 0.0;
    snowLook(s, faceted, 1.0);
}
