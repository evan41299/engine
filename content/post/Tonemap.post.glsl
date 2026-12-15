// Tonemapping: the scene's linear HDR light -> display colors, plus bloom and a light grade.
// Always first in the chain (when the scene renders in HDR).

// @group(Tonemapping)
uniform int curve = 0;                 // @enum(ACES, AgX, Reinhard, Clamp) @label(Tone Curve)
uniform vec3 colorFilter = vec3(1.0);  // @color @label(Color Filter)
uniform float saturation = 1.0;        // @range(0,2)
uniform float contrast = 1.0;          // @range(0.5,2)

// AgX (Benjamin Wrensch's polynomial fit, MIT): softer highlights and truer hues than ACES.
vec3 agx(vec3 c) {
    const mat3 inMat = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                            0.0784335999999992, 0.878468636469772, 0.0784336,
                            0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 outMat = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                             -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                             -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    const float minEv = -12.47393, maxEv = 4.026069;
    c = clamp(log2(max(inMat * c, vec3(1e-10))), minEv, maxEv);
    c = (c - minEv) / (maxEv - minEv);
    vec3 x2 = c * c, x4 = x2 * x2;
    c = 15.5 * x4 * x2 - 40.14 * x4 * c + 31.96 * x4 - 6.868 * x2 * c + 0.4298 * x2 + 0.1191 * c - 0.00232;
    return clamp(outMat * c, 0.0, 1.0); // already display-encoded
}

vec3 post(vec2 uv) {
    vec3 c = source(uv);
    if (bloomIntensity > 0.0) c += texture(bloomTex, uv).rgb * bloomIntensity;
    c *= exposure * colorFilter;
    float l = luminance(c);
    c = max(mix(vec3(l), c, saturation), vec3(0.0));
    c = 0.18 * pow(c / 0.18, vec3(contrast)); // pivot on middle grey
    if (curve == 1) return agx(c);
    if (curve == 2) return toSrgb(c / (1.0 + c));
    return toSrgb(curve == 3 ? clamp(c, 0.0, 1.0) : tonemapAces(c));
}
