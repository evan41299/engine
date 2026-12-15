// CRT screen: curved glass, scanlines on the render's pixel rows, an aperture-grille mask,
// color fringing and vignette. Runs at window resolution so the lines and mask are sharp.
// @stage(output)

// @group(Screen)
uniform float curvature = 0.06;        // @range(0,0.3)
uniform float vignette = 0.3;          // @range(0,1)
uniform float fringe = 0.6;            // @range(0,4) @label(Color Fringe (render px))
// @group(Scanlines)
uniform float scanlines = 0.4;         // @range(0,1) @label(Scanline Strength)
uniform float mask = 0.15;             // @range(0,1) @label(Aperture Mask)
uniform float brightness = 1.15;       // @range(0.5,2) @label(Brightness Boost)

vec2 warp(vec2 uv) {
    vec2 c = uv * 2.0 - 1.0;
    c *= 1.0 + curvature * dot(c, c) * 0.5;
    return c * 0.5 + 0.5;
}

vec3 post(vec2 uv) {
    vec2 w = curvature > 0.0 ? warp(uv) : uv;
    if (any(lessThan(w, vec2(0.0))) || any(greaterThan(w, vec2(1.0)))) return vec3(0.0);
    vec2 off = (w - 0.5) * fringe / renderResolution;
    vec3 c = vec3(source(w + off).r, source(w).g, source(w - off).b);
    // Darken between the render's rows (one dip per row, centered on the gaps).
    float row = fract(w.y * renderResolution.y);
    c *= 1.0 - scanlines * pow(abs(row - 0.5) * 2.0, 2.0);
    // Aperture grille: R, G, B stripes every 3 window pixels.
    int s = pixel().x % 3;
    vec3 grille = vec3(s == 0 ? 1.0 : 1.0 - mask, s == 1 ? 1.0 : 1.0 - mask, s == 2 ? 1.0 : 1.0 - mask);
    c *= grille;
    vec2 v = w * (1.0 - w);
    c *= mix(1.0, pow(clamp(v.x * v.y * 16.0, 0.0, 1.0), 0.35), vignette);
    return c * brightness;
}
