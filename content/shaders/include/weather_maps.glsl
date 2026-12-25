// The engine's weather textures, bound by MaterialLibrary (not material parameters: weather.glsl's @params stop short of here).
uniform sampler2D shelterMap;      // around the camera, the height of the highest surface over each spot + 10000 (Weather.cpp)
#ifdef WEATHER_TEXTURES // where unit 17 exists and the shader has a sampler to spare (MaterialLibrary)
uniform sampler2DArray weatherTex; // layers (engine:textures/weather): 0 ripples (r ring gradient, gb normal, a time offset),
                                   // 1 drops (rg normal, b time offset, a mask), 2 drips (rg normal, b streak, a column offset), 3 noise
#endif
// cloudShadowMap (lighting.glsl): its g is how hard it rains over each spot, when weather.z (Clouds.cpp)
