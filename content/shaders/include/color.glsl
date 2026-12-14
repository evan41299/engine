// Color space helpers. Lighting happens in linear space; the screen wants sRGB.
const float PI = 3.14159265359;

vec3 toLinear(vec3 srgb) { return pow(max(srgb, vec3(0.0)), vec3(2.2)); }
vec3 toSrgb(vec3 linear) { return pow(max(linear, vec3(0.0)), vec3(1.0 / 2.2)); }

// ACES filmic curve (Narkowicz fit): keeps highlights from clipping to flat white.
vec3 tonemapAces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
