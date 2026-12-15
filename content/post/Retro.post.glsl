// Retro color: fewer bits per channel (or a fixed palette) with ordered (Bayer) dithering,
// like 15/16-bit consoles. Pairs with a low render resolution (Project Settings > Rendering).

// @group(Color Depth)
uniform int colorBits = 5;             // @range(1,8) @label(Bits Per Channel)
uniform float dither = 1.0;            // @range(0,1) @label(Dither Strength)
uniform int ditherSize = 1;            // @range(1,4) @label(Dither Pixel Size)
// @group(Palette)
uniform bool usePalette = false;       // @label(Snap To Palette)
uniform sampler2D palette;             // @default(white) one row of colors (e.g. 16x1 pixels)
uniform float paletteSpread = 0.08;    // @range(0,0.5) @label(Palette Dither Spread)

// 4x4 Bayer threshold in [0, 1): 0, 8, 2, 10 / 12, 4, 14, 6 / ...
float bayer(ivec2 p) {
    ivec2 a = p & 1, b = (p >> 1) & 1;
    int lo = ((a.x ^ a.y) << 1) | a.y, hi = ((b.x ^ b.y) << 1) | b.y;
    return (float(lo * 4 + hi) + 0.5) / 16.0;
}

vec3 nearestInPalette(vec3 c) {
    int n = min(textureSize(palette, 0).x, 256);
    vec3 best = c;
    float bestD = 1e9;
    for (int i = 0; i < n; ++i) {
        vec3 p = texelFetch(palette, ivec2(i, 0), 0).rgb;
        vec3 d = (p - c) * vec3(0.30, 0.59, 0.11); // weighted toward how bright each channel looks
        float dist = dot(d, d);
        if (dist < bestD) bestD = dist, best = p;
    }
    return best;
}

vec3 post(vec2 uv) {
    vec3 c = source(uv);
    float t = mix(0.5, bayer(pixel() / max(ditherSize, 1)), dither);
    if (usePalette && textureSize(palette, 0).x > 1) return nearestInPalette(c + (t - 0.5) * paletteSpread);
    float levels = exp2(float(clamp(colorBits, 1, 8))) - 1.0;
    return floor(c * levels + t) / levels;
}
